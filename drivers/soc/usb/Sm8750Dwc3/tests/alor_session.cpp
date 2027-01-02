// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "UsbGadgetModel.h"
#include "AlorUsbSession.h"
#include <cassert>
#include <map>

using namespace sm8750usb::alor;
using namespace sm8750smmu::stage1;
using namespace sm8750hw;

struct Io : FakeHal {
  std::map<uint64_t,uint32_t> gates{{0x1fd505c,1},{0x1fd504c,1},{0x139000,0},{0x139004,0},{0x139008,1u<<16},
                                    {0x139018,1},{0x139090,3},{0x139094,3},{0x13902c,1},{0x139028,1}};
  std::map<uint32_t,uint32_t> mmu;
  unsigned coreWrites=0, deviceReads=0, smmuWrites=0, reads=0;
  bool stuckHalt=false, noReset=false, dropClock=false, dropRole=false, originBusy=false;
  uint64_t pt[1536] = {};
  const char text[32] = "Darwin Kernel Version\n";
  struct Guard {
    static inline bool taken=false, denied=false;
    bool held;
    explicit Guard(unsigned owner) : held(!denied) {
      assert(!taken && owner==0x55534231u);
      taken=held;
    }
    ~Guard() { taken=false; }
  };
  Io() {
    base=0x90000000;
    fsm=true;
    regs[GSNPSID]=0x33322000;
    regs[GHWPARAMS3]=(3u<<18)|(6u<<12)|4;
    regs[GEVNTADRLO]=0x85430000;
    regs[GUSB2PHYCFG]=GUSB2PHYCFG_ENBLSLPM|GUSB2PHYCFG_SUSPHY;
    regs[GUSB3PIPECTL]=GUSB3PIPECTL_SUSPHY;
    regs[DCTL]=DCTL_RUN_STOP;
    mmu[kIdr0]=kIdr0S1ts|(1u<<27)|136;
    mmu[kIdr1]=(6u<<28)|(16u<<16)|96u;
    mmu[kIdr2]=kIdr2Ptfs4k|(2u<<4)|1;
    for (unsigned i=0; i<136; ++i) mmu[s2crOffset(i)]=0x0300006e;
  }
  bool readSurvey(uint64_t addr,uint32_t &v) {
    if (gates.count(addr)) v=gates.at(addr);
    else {
      assert(addr==kDwc3+GSNPSID || addr==kDwc3+GCTL);
      v=coreRead(uint32_t(addr-kDwc3));
    }
    return true;
  }
  uint32_t coreRead(uint32_t off) {
    ++reads;
    assert((gates[0x139018]&1) && (gates[0x1fd505c]&1));
    if (isDeviceReg(off)) {
      assert(roleOf(regs[GCTL])==ROLE_DEVICE && !(regs[GSTS]&GSTS_CURMOD_MASK));
      ++deviceReads;
    }
    return regs[off];
  }
  void coreWrite(uint32_t o,uint32_t v) {
    assert(!Guard::taken && roleOf(regs[GCTL])==ROLE_DEVICE && gates[0x139018]&1);
    assert(o>=0xc100 && o<0xca00);
    if (o==GCTL) assert(v==(regs[GCTL]|GCTL_DSBLCLKGTNG));
    ++coreWrites;
    FakeHal::wr(o,v);
    if (o==DCTL && stuckHalt) regs[DSTS]&=~DSTS_DEVCTRLHLT;
    if (o==DCTL && noReset && (v&DCTL_CSFTRST)) regs[DCTL]|=DCTL_CSFTRST;
  }
  void delay(unsigned us) {
    now+=us;
    if (dropClock) gates[0x139018]=0;
    if (dropRole) regs[GCTL]=1u<<12;
    if (originBusy) {
      mmu[smrOffset(9)]=0x80000040;
      mmu[s2crOffset(9)]=23;
      mmu[(128+23)*4096+0]=1;
    }
  }
  uint64_t nowUs() { return ++now; }
  uint32_t smmuRead(uint32_t o) { assert(o<kSmmuBytes); return mmu[o]; }
  void smmuWrite(uint32_t o,uint32_t v) {
    assert(Guard::taken && o<kSmmuBytes && !(regs[DCTL]&(DCTL_CSFTRST|DCTL_RUN_STOP)));
    assert(regs[DSTS]!=~0u && (regs[DSTS]&DSTS_DEVCTRLHLT));
    ++smmuWrites;
    mmu[o]=v;
  }
  unsigned sample(RamLog &l,uint8_t *dst,unsigned cap) {
    assert(!Guard::taken);
    return l.read(text,sizeof(text),unsigned(std::strlen(text)),nowUs(),dst,cap);
  }
};

struct Test : Session<Io> {
  bool beginSession() { return begin(h.pt,0x990000000,0xa10000000); }
};

static void step(Gadget<Test::Port> &g) {
  while (g.poll()) {}
}

static void online() {
  Test t;
  auto &h=t.h;
  auto &g=t.gadget;
  assert(t.beginSession() && t.window.pinned && h.softResets==1);
  assert(h.regs[GUSB2PHYCFG]==0 && h.regs[GUSB3PIPECTL]==0);
  h.now+=15000000;
  assert(t.service() && h.softResets==1 && !g.stats.reconnects && !h.overrideWrites);
  h.devEvent(DEVT_RESET);
  h.devEvent(DEVT_CONNECT_DONE);
  assert(t.service());
  controlNoData(h,g,setupBytes(0,5,7,0,0));
  controlNoData(h,g,setupBytes(0,9,1,0,0));
  assert(t.service() && !h.eps[5].active);
  controlNoData(h,g,setupBytes(0x21,0x22,1,0,0));
  assert(t.service() && h.eps[5].active && !h.eps[4].active);
  assert(h.complete(5)==std::string(kStart)+kTrace+kLog+h.text);
  assert(t.service() && !h.eps[5].active && !h.eps[4].active);
  h.devEvent(DEVT_RESET);
  assert(t.service() && !h.log.dtr && !g.configured());
  assert(t.end() && !t.window.pinned && !t.window.active);
}

static void refuse() {
  for (int i=0; i<19; ++i) {
    Test t;
    auto &h=t.h;
    switch(i) {
    case 0: h.gates[0x139018]=0; break;
    case 1: h.gates[0x1fd505c]=0; break;
    case 2: h.regs[GCTL]=1u<<12; break;
    case 3: h.regs[GSTS]=1; break;
    case 4: h.regs[GSNPSID]=0xf00d0200; break;
    case 5: h.regs[GCTL]|=GCTL_CORESOFTRESET; break;
    case 6: h.regs[GUSB2PHYCFG]|=1u<<31; break;
    case 7: h.regs[GUSB3PIPECTL]|=1u<<31; break;
    case 8: h.regs[GHWPARAMS3]=2u<<18|6u<<12; break;
    case 9: h.regs[GHWPARAMS3]=4u<<18|6u<<12; break;
    case 10: h.regs[GEVNTADRLO]=0; break;
    case 11: h.regs[GEVNTADRHI]=~0u; break;
    case 12: h.regs[DCTL]=DCTL_CSFTRST; break;
    case 13: h.regs[DSTS]=~0u; break;
    case 14: h.mmu[kScr0]=1; break;
    case 15: h.mmu[kScr0]=8; break;
    case 16: h.mmu[smrOffset(8)]=0x80000040; h.mmu[s2crOffset(8)]=17; h.mmu[(128+17)*4096]=1; break;
    case 17: h.mmu[smrOffset(130)]=0x80000040; break;
    case 18: Io::Guard::denied=true; break;
    }
    assert(!t.beginSession() && !h.coreWrites && !h.smmuWrites && t.end());
    if (i<2) assert(!h.reads);
    if (i<8) assert(!h.deviceReads);
    Io::Guard::denied=false;
  }
}

static void failedStart() {
  for (int i=0; i<8; ++i) {
    Test t;
    auto &h=t.h;
    if (i<=2) h.stuckHalt=true;
    if (i==1) h.dropClock=true;
    if (i==2) h.dropRole=true;
    if (i==3) h.noReset=true;
    if (i==4) h.originBusy=true;
    if (i==5) h.failCmd=CMD_SETEPCONFIG;
    if (i==6) h.holdHalt=true;
    if (i==7) h.failCmd=CMD_STARTTRANSFER;
    assert(!t.beginSession());
    assert((i<5)==(!h.smmuWrites));
    assert(t.end() && !t.window.pinned);
  }
}

static void failedLive() {
  for (int i=0; i<17; ++i) {
    Test t;
    assert(t.beginSession());
    auto &h=t.h;
    unsigned writes=h.smmuWrites;
    switch(i) {
    case 0: h.gates[0x139018]=0; break;
    case 1: h.regs[GCTL]=1u<<12; break;
    case 2: h.regs[DSTS]=~0u; break;
    case 3: h.regs[DCTL]=~0u; break;
    case 4: h.mmu[kScr0]=8; break;
    case 5: h.mmu[kScr0]=1; break;
    case 6: h.mmu[t.window.plan.cb+kCbTcr]++; break;
    case 7: h.mmu[t.window.plan.cb+kCbTtbr0Lo]+=4096; break;
    case 8: h.regs[DCTL]|=DCTL_CSFTRST; break;
    case 9: Io::Guard::denied=true; h.devEvent(DEVT_ERRATIC); break;
    case 10: h.stuckHalt=true; h.dropClock=true; h.devEvent(DEVT_ERRATIC); break;
    case 11: h.stuckHalt=true; h.dropRole=true; h.devEvent(DEVT_ERRATIC); break;
    case 12: h.stuckHalt=true; h.devEvent(DEVT_ERRATIC); break;
    case 13: h.mmu[t.window.plan.cb+kCbFsr]=2; break;
    case 14: h.devEvent(DEVT_ERRATIC); break;
    case 15: h.regs[GEVNTCOUNT]=Layout::kEventBytes+4; break;
    case 16: h.regs[GEVNTCOUNT]=7; break;
    }
    assert(!t.service());
    if (i<=12) assert(!t.end() && t.window.pinned && h.smmuWrites==writes);
    else assert(t.end() && !t.window.pinned);
    Io::Guard::denied=false;
  }
}
static void ringChanged() {
  for (uint32_t reg : {GEVNTADRLO, GEVNTADRHI, GEVNTSIZ}) {
    for (bool duringPoll : {true, false}) {
      Test t;
      assert(t.beginSession());
      auto &h=t.h;
      auto writes=h.coreWrites, maps=h.smmuWrites;
      h.regs[reg]^=4;
      if (duringPoll) {
        assert(!t.service());
        h.regs[reg]^=4; // a transient change still loses ownership
      }
      assert(!t.end() && t.window.pinned);
      assert(h.coreWrites==writes && h.smmuWrites==maps);
    }
  }
}

int main() {
  ringChanged();
  online();
  refuse();
  failedStart();
  failedLive();
  return failures ? 1 : 0;
}
