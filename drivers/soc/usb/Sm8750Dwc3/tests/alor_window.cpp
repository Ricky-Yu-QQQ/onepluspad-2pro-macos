// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "UsbTestBoard.h"
#include "AlorUsbWindow.h"
#include <cassert>
#include <map>

using namespace sm8750usb;
using namespace sm8750usb::alor;
using namespace sm8750smmu::stage1;

static constexpr uint64_t tables = 0x990000000, arena = 0xa10000000;
static_assert(kUsbWindow.tablePages() == 3 && kUsbWindow.iovaBase == 0x90000000);
static_assert(Layout::kBytes / kPage == 32);

struct Bus {
  std::map<unsigned, uint32_t> r;
  unsigned writes = 0, barriers = 0;
  bool halt = true, timeout = false;
  uint64_t ticks = 0;
  uint64_t pt[3 * 512] = {};
  UsbWindow w;
  Bus() {
    r[kIdr0] = kIdr0S1ts | (1u << 27) | 136;
    r[kIdr1] = (6u << 28) | (16u << 16) | 96u;
    r[kIdr2] = kIdr2Ptfs4k | (2u << 4) | 1;
    for (unsigned i = 0; i < 136; ++i) r[s2crOffset(i)] = 0x0300006e;
  }
  bool stopped() const { return halt; }
  void barrier() { ++barriers; }
  uint64_t nowUs() { return ticks += 1000; }
  uint32_t smmuRead(uint32_t o) { return o == kTlbGStatus && timeout ? 1 : r[o]; }
  void smmuWrite(uint32_t o, uint32_t v) {
    assert(halt && barriers && o < 0x100000);
    if (o >= s2crOffset(0) && o < s2crOffset(136)) assert(v < 96);
    if (o >= smrOffset(0) && o < smrOffset(136)) assert(!v || v == 0x80000040);
    ++writes;
    r[o] = v;
  }
  bool start(uint64_t t = tables, uint64_t a = arena) { return w.attach(*this, pt, t, a); }
  void oldBank() {
    r[smrOffset(3)] = 0x80000040;
    r[s2crOffset(3)] = 21;
    r[cbarOffset(21)] = kCbarStage1;
    r[cba2rOffset(21)] = 1;
  }
};

int main() {
  Bus b;
  assert(b.start() && b.w.pinned && b.w.active && !b.start());
  assert(b.r[smrOffset(b.w.plan.matches[0].slot)] == 0x80000040);
  assert(walk(kUsbWindow, b.pt, tables, 0x8fffffff) == 0);
  for (unsigned i = 0; i < 512; ++i) {
    uint32_t offset = i * 4096;
    uint64_t pa = walk(kUsbWindow, b.pt, tables, 0x90000000 + offset + 27);
    assert(pa == (i < 32 ? arena + offset + 27 : 0));
  }
  assert(walk(kUsbWindow, b.pt, tables, 0x90200000) == 0);
  assert(b.w.detach(b) && !b.w.pinned && !b.w.active);
  assert(b.r[smrOffset(b.w.plan.matches[0].slot)] == 0);
  Bus previous;
  previous.oldBank();
  assert(previous.start() && previous.w.detach(previous));
  assert(previous.r[smrOffset(3)] == 0x80000040 && previous.r[s2crOffset(3)] == 21);

  for (auto pair : {std::pair<uint64_t,uint64_t>{0,arena}, {tables,0}, {tables+1,arena}, {tables,arena+1},
                    {arena,arena}, {arena-8192,arena}, {arena+0x1f000,arena}, {1ull<<40,arena},
                    {tables,(1ull<<40)-4096}, {~4095ull,arena}, {tables,~4095ull}}) {
    Bus fail;
    assert(!fail.start(pair.first, pair.second) && !fail.writes && !fail.w.pinned);
  }
  for (int path = 0; path < 6; ++path) {
    Bus fail;
    fail.oldBank();
    if (path == 0) fail.halt = false;
    if (path == 1) fail.r[smrOffset(129)] = 0x80000040;
    if (path == 2) fail.r[smrOffset(3)] |= 1u << 16;
    if (path == 3) fail.r[s2crOffset(3)] = 2u << 16;
    if (path == 4) fail.r[(128+21)*kPage + kCbSctlr] = 1;
    if (path == 5) fail.r[kScr0] |= 1;
    assert(!fail.start() && !fail.writes && !fail.w.pinned);
  }
  for (int path = 0; path < 6; ++path) {
    Bus fail;
    fail.oldBank();
    assert(fail.start());
    if (path == 0) fail.halt = false;
    if (path == 1) fail.r[(128+21)*kPage + kCbSctlr] = 1;
    if (path == 2) fail.r[fail.w.plan.cb + kCbTtbr0Hi]++;
    if (path == 3) fail.r[smrOffset(3)] = 0x80000051;
    if (path >= 4) {
      fail.r[smrOffset(125)] = 0x80000051;
      fail.r[s2crOffset(125)] = path == 4 ? 21 : fail.w.plan.bank;
    }
    unsigned before = fail.writes;
    assert(!fail.w.detach(fail) && fail.w.pinned && fail.writes == before);
  }
  Bus timeout;
  timeout.timeout = true;
  assert(!timeout.start() && timeout.w.pinned && !timeout.w.detach(timeout));
  Bus late;
  assert(late.start());
  late.timeout = true;
  assert(!late.w.detach(late) && late.w.pinned);
}
