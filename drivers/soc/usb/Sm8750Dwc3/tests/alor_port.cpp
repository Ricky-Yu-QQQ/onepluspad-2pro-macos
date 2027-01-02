// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "UsbGadgetModel.h"
#include "AlorUsbLog.h"

using namespace sm8750usb::alor;
constexpr unsigned kBulkIn = 5, kBulkOut = 4;
static const std::string openLine = setupBytes(0x21, 0x22, 1, 0, 0);
static const std::string closeLine = setupBytes(0x21, 0x22, 0, 0, 0);
static const std::string configureOne = setupBytes(0, 9, 1, 0, 0);
static const std::string header = std::string(kStart) + kTrace + kLog;

struct Io : FakeHal {
  std::string bytes = std::string(131072, 0);
  uint32_t pos = 0;
  void append(const std::string &data) {
    for (char c : data) {
      bytes[pos++] = c;
      if (pos == bytes.size()) pos = 0;
    }
  }
  unsigned sample(RamLog &l, uint8_t *dst, unsigned cap) {
    return l.read(bytes.data(), unsigned(bytes.size()), pos, ++now, dst, cap);
  }
};
using Wire = LogPort<Io>;
struct Session : Gadget<Wire> {
  Wire io;
  Session() {
    io.fsm = true;
    io.base = 0x90000000;
    bind(&io, 1, kProduct);
    io.regs[DSTS] = DSTS_DEVCTRLHLT;
    assert(init() && run(50));
    io.devEvent(DEVT_RESET);
    io.devEvent(DEVT_CONNECT_DONE);
    poll();
    assert(ports() == 1 && !net() && interfaces() == 2 && !wedged());
    assert(!io.eps[kBulkIn].active && !io.eps[kBulkOut].active);
  }
  void connect() {
    controlNoData(io,*this,setupBytes(0,5,9,0,0));
    controlNoData(io,*this,configureOne);
    assert(configured() && !io.log.dtr && !io.eps[kBulkIn].active);
  }
  std::string collect() {
    std::string result;
    for (unsigned i = 0; i < 32; ++i) {
      poll();
      io.service(*this);
      if (!io.eps[kBulkIn].active && !io.log.ring.behind()) return result;
      if (io.eps[kBulkIn].active) result += io.complete(kBulkIn);
    }
    assert(false);
    return result;
  }
};

static void step(Session &s) {
  while (s.poll()) {}
  s.io.service(s);
  assert(!s.io.eps[kBulkOut].active && s.io.hostBulkOut(kBulkOut, "ignore", 512) == 0);
}

static void gate() {
  const unsigned n = sizeof(kTrace)-1;
  assert(n == 150 && logRequested(kArgs,kTrace,n));
  assert(!logRequested(nullptr,kTrace,n) && !logRequested(kArgs,nullptr,n));
  assert(!logRequested(kArgs,kTrace,n-1) && !logRequested(kArgs,kTrace,n+1));
  std::string record(kTrace);
  for (unsigned i = 0; i < n; ++i) {
    record[i] ^= 1;
    assert(!logRequested(kArgs,record.data(),n));
    record[i] ^= 1;
  }
  for (auto args : {"","sm8750-usb=2","-v sm8750-usb=2","-v msgbuf=1048576 erhai-reset-after=300 sm8750-usb=1",
                    "-v msgbuf=1048576 erhai-reset-after=300 sm8750-usb=2 sm8750-usb=1",
                    "-v msgbuf=1048576 erhai-reset-after=300 sm8750-usb=2 sm8750-usb-shell=1"})
    assert(!logRequested(args,kTrace,n));
  assert(!logRequested((std::string(kArgs)+" ").c_str(),kTrace,n));

  uint8_t tmp[512] = {};
  RamLog l;
  l.lineState(1,1);
  assert(!l.read("x",1,0,1,tmp,sizeof(tmp)));
  l.lineState(0,1);
  assert(!l.read(nullptr,0,0,2,tmp,kHeaderSize-1));
  assert(l.read("x",1,1,3,tmp,sizeof(tmp)) == kHeaderSize);
  assert(!l.read(nullptr,9,0,4,tmp,sizeof(tmp)));
  assert(l.read("x",1,0,5,tmp,sizeof(tmp)) == 1 && tmp[0] == 'x');
  assert(l.read("zy",2,1,6,tmp,sizeof(tmp)) == 2 && tmp[0] == 'y' && tmp[1] == 'z');
}

static std::string enumerate() {
  Session s;
  Wire &h = s.io;
  auto desc = controlIn(h,s,setupBytes(0x80,6,0x100,0,18));
  assert(desc.size()==18 && uint8_t(desc[8])==9 && uint8_t(desc[9])==0x12 && desc[10]==1 && !desc[11]);
  auto config = controlIn(h,s,setupBytes(0x80,6,0x200,0,255));
  assert(config.size()>9 && config[4]==2);
  std::string expected[] = {"UniXNU","ivy macOS debug","IVYDBG"};
  for (unsigned i=0; i<3; ++i) {
    auto reply = controlIn(h,s,setupBytes(0x80,6,uint16_t(0x301+i),0x409,255));
    std::string text;
    for (unsigned j=2; j<reply.size(); j+=2) text += reply[j];
    assert(text==expected[i]);
  }
  assert(stalls(h,s,openLine));
  s.connect();
  assert(stalls(h,s,setupBytes(0x21,0x22,1,1,0)) && stalls(h,s,setupBytes(0x21,0x22,4,0,0)));
  std::string coding("\0\xc2\x01\0\0\0\x08",7);
  controlOut(h,s,setupBytes(0x21,0x20,0,0,7),coding);
  assert(controlIn(h,s,setupBytes(0xa1,0x21,0,0,7))==coding);
  const std::string log = "kernel info: \t测试\r\n";
  h.append(std::string("\0\1\33\177",4)+log);
  controlNoData(h,s,setupBytes(0x21,0x22,2,0,0));
  assert(!h.eps[kBulkIn].active);
  controlNoData(h,s,openLine);
  assert(h.log.dtr && h.eps[kBulkIn].active);
  std::string result = s.collect();
  assert(result==header+log);
  controlNoData(h,s,setupBytes(0x21,0x22,3,0,0));
  assert(s.collect().empty());
  const std::string live(32768,'a');
  h.append(live);
  auto stream = s.collect();
  assert(stream==live);
  controlNoData(h,s,closeLine);
  h.append("closed\n");
  step(s);
  assert(!h.eps[kBulkIn].active);
  controlNoData(h,s,openLine);
  assert(s.collect()==result+live+"closed\n");
  controlNoData(h,s,setupBytes(0,9,0,0,0));
  assert(!s.configured() && !h.log.dtr && !s.lineState[0]);
  assert(stalls(h,s,openLine));
  controlNoData(h,s,configureOne);
  assert(!h.eps[kBulkIn].active && !h.log.dtr);
  controlNoData(h,s,openLine);
  h.devEvent(DEVT_RESET);
  step(s);
  assert(!h.log.dtr && !s.configured() && !h.eps[kBulkIn].active && !s.wedged());
  s.connect();
  controlNoData(h,s,openLine);
  assert(s.collect()==result+live+"closed\n");
  assert(!h.count(CMD_STARTTRANSFER,kBulkOut) && h.netTx.empty() && !h.linkUp && !s.stats.outTransfers);
  return result+stream;
}

static void backPressure() {
  Session s;
  Wire &h = s.io;
  s.connect();
  h.bytes.assign(32,'a');
  controlNoData(h,s,openLine);
  assert(s.inBusy(0));
  for (int i=0; i<4; ++i) {
    h.append(std::string(13,'b'));
    step(s); // observe writer even with pending IN, >1 complete lap
  }
  assert(h.complete(kBulkIn)==header+std::string(28,'a'));
  assert(s.collect()==kLoss+std::string(28,'b'));
  assert(h.log.ring.lost==24);
}

static void closeInFlight() {
  for (int fault=0; fault<4; ++fault) {
    Session s;
    Wire &h = s.io;
    s.connect();
    if (fault==3) {
      h.failCmd = CMD_STARTTRANSFER;
      h.failCmdPhys = kBulkIn;
    }
    controlNoData(h,s,openLine);
    if (fault==3) {
      assert(s.wedged() && s.stats.startErrors==1 && !h.eps[kBulkIn].active);
      continue;
    }
    assert(h.eps[kBulkIn].active);
    sendSetup(h,s,closeLine);
    h.epEvent(1,EPT_XFER_NOT_READY,EP0_NOTREADY_STATUS);
    step(s);
    assert(!h.hostSetup(openLine)); // new SETUP is held until rearm
    h.complete(1);
    if (fault==1) {
      h.failCmd = CMD_ENDTRANSFER;
      h.failCmdPhys = kBulkIn;
    }
    if (fault==2) h.stuck = true;
    step(s);
    assert(!h.log.dtr);
    if (fault) {
      assert(s.wedged() && s.inBusy(0) && h.eps[kBulkIn].active);
      assert(fault==1 ? s.stats.cmdErrors==1 : s.stats.cmdTimeouts==1);
      auto old = h.mem;
      step(s);
      assert(h.mem==old);
    } else {
      assert(!s.wedged() && !s.inBusy(0) && !h.eps[kBulkIn].active && !h.stuckCmds && h.held.empty());
      h.epEvent(1,EPT_XFER_NOT_READY,EP0_NOTREADY_STATUS);
      step(s);
      h.complete(1);
      step(s);
      assert(h.log.dtr && s.collect()==header);
    }
  }
}

int main(int argc,char **argv) {
  gate();
  auto result = enumerate();
  backPressure();
  closeInFlight();
  if (argc==2) { // optional PTY fixture from real IN transfers
    FILE *out = std::fopen(argv[1],"wb");
    assert(out && std::fwrite(result.data(),1,result.size(),out)==result.size() && !std::fclose(out));
  }
  return failures ? 1 : 0;
}
