// SPDX-License-Identifier: BSD-2-Clause-Patent
// Alor hardware facts are checked in physical coordinates, independent of the driver offsets.
#include "flip_rig.h"
#include "DpuSliceArgs.h"
#include "DpuCold.h"
#include "../../dpu/SleepScanout.h"
#include <cassert>

static_assert(kPanelLinks == 1 && kPanelCommand && kSurveyOnly && !SM8750_DPU_PANEL_CONTROL && !kExternal);
static_assert(kPanelWidth == 1680 && kPanelHeight == 2520 && kSplashStride == 6720);
static_assert(kSplash == 0xfc800000 && kSplashBytes == 0x02b00000);
static_assert(kDscMinor == 2 && kDscBpc == 10 && kDscBpp == 8 && kDscBlockPrediction);
static_assert(kSliceWidth == 840 && kSliceHeight == 24 && kSlicesPerLink == 2);
static_assert(sizeof kModes / sizeof kModes[0] == 1 && kModes[0].hz == 120 && modeVtotal(kModes[0]) == 2688);
static_assert(kModes[0].hfp == 64 && kModes[0].hsync == 32 && kModes[0].hbp == 48);
static_assert(kPanelSleepInMs == 120 && kPanelSleepOutMs == 120 && kPanelDisplayOffMs == 10);
static_assert(kMdp + kMdpBytes == 0x099c8800 && kVbif == 0x09b16000 && kRegDma == 0x09b60000);
static_assert(kCtlCount == 6 && kLmCount == 8 && kDsppCount == 4 && kDscCount == 2 && kIntfCount == 4);
static_assert(kPipeCount == 10 && kUcsc[0] == 0x1600 && kUcsc[1] == 0x3600);
static_assert(kSmmu == 0x15000000 && kStreamDpu == 0x800 && kStreamDpuMask == 2 && kTlmm == 0x0f100000);
static_assert(sleep_scanout::kDispccPage + sleep_scanout::kDispccGdscOff == 0x09bab004);
static_assert(sleep_scanout::kDispccPage + sleep_scanout::kDispccAhbOff == 0x09baa0c4);
static_assert(sleep_scanout::kIntfPage == 0x0998f000);

struct Hardware {
  std::set<uint64_t> reads;
  uint32_t status = 0x10000, byteClock = 0, ahb = 0;

  uint32_t load(uint64_t address)
  {
    assert(!(address & 3));
    reads.insert(address);
    switch (address) {
      case 0x127004: return ahb;
      case 0x12701c: case 0x09baa0c4: case 0x09bae004: case 0x09baa010: case 0x09baa040:
      case 0x09baa004: case 0x09baa008: case 0x09baa04c: case 0x09baa054: case 0x09baa164: case 0x09baa168:
        return 0;
      case 0x09baa044: return byteClock;
      case 0x09bab004: return status;
      default:
        assert((address >= 0x09800000 && address < 0x099c8800) || (address >= 0x09ac0000 && address < 0x09ac1a00));
        return 0;
    }
  }

  Survey capture()
  {
    reads.clear();
    Survey result{};
    survey(result, [&](uint64_t address) { return load(address); });
    return result;
  }
};

static void gates()
{
  Hardware h;
  h.ahb = ~0u;
  assert(!h.capture().clocks.readable && h.reads.size() == 2);
  h.ahb = 0;
  for (uint32_t status : {0u, 0x80000000u, ~0u, 0x10000u}) {
    h.status = status;
    const bool powered = status == 0x10000;
    assert(h.capture().clocks.readable == powered);
    assert(h.reads.count(0x09800000) == powered);
    assert(h.reads.count(0x09bab004) && !h.reads.count(0x09bab000));
    assert(sleep_scanout::clockGateOpen({0, status, 0, 0}, nullptr) == powered);
    if (!powered) assert(h.reads.size() == 14);
  }
  h.byteClock = 0x80000000;
  assert(!h.capture().dsiRead[0] && !h.reads.count(0x09ac0000));
  h.byteClock = 0;
  Survey s = h.capture();
  assert(s.dsiRead[0] && !s.dsiRead[1] && h.reads.count(0x09ac0000));
  assert(h.reads.count(0x09ac1024) && h.reads.lower_bound(0x09ac1500) == h.reads.lower_bound(0x09ac1a00));
  const uint32_t pipes[] = {0x0982c000, 0x09835000, 0x0983e000, 0x09847000, 0x09898000,
                            0x098a1000, 0x098aa000, 0x098b3000, 0x098bc000, 0x098c5000};
  for (unsigned i = 0; i < 10; i++) assert(h.reads.count(pipes[i] + 0x1014));
  for (unsigned i = 0; i < 6; i++) assert(h.reads.count(0x09820014 + 0x1000 * i));
  for (unsigned i = 0; i < 8; i++) assert(h.reads.count(0x09904000 + 0x8000 * i));
  for (unsigned i = 0; i < 4; i++) assert(h.reads.count(0x09906000 + 0x8000 * i + 0x1700));
  assert(h.reads.count(0x09982000) && h.reads.count(0x09984000));
  assert(!h.reads.count(0x09986000));
  // Both internal INTFs can be surveyed. Only the first external DSI host is powered.
  assert(h.reads.count(0x0998f000) && h.reads.count(0x09990000));
}

static void records()
{
  static_assert(!ubwc::kSupported);
  static_assert(validRecords(0) && validRecords(3) && validRecords(7) && !validRecords(1) && !validRecords(2));
  constexpr uint64_t b = 0x0982c000;
  Survey s{};
  Hardware hardware;
  survey(s, [&](uint64_t address) -> uint32_t {
    const uint32_t original = hardware.load(address);
    switch (address - b) {
      case 0x10: return 7;
      case 0x14: return 0x4488;
      case 0x28: return 0xb;
      case 0x1000: return 0x23fff;    // eight bytes per pixel
      case 0x1004: case 0x3004: return 0x03020001;
      case 0x1014: case 0x101c: case 0x3014: case 0x301c: return (2520u << 16) | 840;
      case 0x104c: return 0xfc800000;
      case 0x1050: return 0xdeadbeef;
      case 0x105c: return 0x12341a40;
      case 0x1090: return 0x80000000;
      case 0x3000: return 0x237ff;
      case 0x3008: return 1u << 15;
      case 0x304c: return 0xfc800d20;
      case 0x305c: return 0x56781a40;
      default: return original;
    }
  });
  const auto &r = s.pipes[0];
  const auto view = viewPipe(r);
  assert(view.rect1 && view.timeMux && view.addr[0] == 0xfc800000 && view.addr[1] == 0xfc800d20);
  assert(view.stride[0] == 6720 && view.stride[1] == 6720);
  assert(r.addr[1] == 0xdeadbeef && r.fetchConfig == 0x4488 && r.qos == 11 && r.ubwcStatic == 0x80000000);
  assert(view.fmt[0].bpp == 8 && !view.fmt[0].rot90 && !flippableBgra(view.fmt[0]));
  assert(view.fmt[1].bpp == 4 && view.fmt[1].rot90 && !flippableBgra(view.fmt[1]));
  assert(view.src[0].w == 840 && view.src[1].h == 2520);
  assert(!hardware.reads.count(b) && !hardware.reads.count(b + 0x170));

  Ram ram;
  SmmuModel smmu;
  DpuModel dpu;
  HostHw hw{dpu, smmu, ram};
  flip::Shared shared;
  Flipper<HostHw> engine{hw, shared};
  engine.path.count = 1;
  auto &pipe = engine.path.pipe[0];
  pipe.multirect = true;
  pipe.offset[1] = 3360;
  pipe.ystride0 = r.ystride[0];
  pipe.ystrideRec1 = r.ystrideRec1;
  pipe.format[0] = pipe.format[1] = 0x237ff;
  engine.programBase({0x10000000, 6912, true});
  assert(dpu.rd(b + 0x104c) == 0x10000000 && dpu.rd(b + 0x304c) == 0x10000d20);
  assert(dpu.rd(b + 0x105c) == 0x12341b00 && dpu.rd(b + 0x305c) == 0x56781b00);
  assert(dpu.rd(b + 0x1000) == 0x237ff && dpu.rd(b + 0x3000) == 0x237ff);
  for (auto [pa, _] : dpu.writes) assert(pa != b + 0x1050 && pa != b + 0x14);
}

static void scaling()
{
  constexpr uint64_t b = 0x0982c000, dma = 0x09898000;
  constexpr uint32_t size = 2520u << 16 | 840;
  struct MMIO {
    std::map<uint64_t, uint32_t> regs;
    std::set<uint64_t> reads, writes;
    uint32_t rd(uint64_t pa) { reads.insert(pa); return regs[pa]; }
    void wr(uint64_t pa, uint32_t val) { writes.insert(pa); regs[pa] = val; }
  } hw;
  hw.regs[b + 0x1014] = hw.regs[b + 0x101c] = size;
  hw.regs[b + 0x2000] = 0x3004;
  scale::Saved saved;
  auto capture = [&] { return scale::capture(hw, b, saved, 1680, 2520); };
  assert(!capture() && hw.reads.size() == 1 && hw.reads.count(b + 0x2000));
  hw.regs[b + 0x2000] = 0x3005;
  hw.regs[b + 0x2004] = 1;
  assert(!capture());
  hw.regs[b + 0x2004] = 0;
  hw.regs[b + 0x2010] = hw.regs[b + 0x2020] = 1;
  assert(capture() && hw.writes.empty());
  const auto before = hw.regs;
  const auto row = scale::program(hw, b, saved, 1440, 2160, {0, 0, 1680, 2520}, 0, 0, false);
  assert(row < scale::kSepLuts && hw.rd(b + 0x2004) == 0x80024001);
  assert(hw.rd(b + 0x2048) == size && hw.rd(b + 0x204c) == 1);
  for (unsigned i = 0; i < 33; ++i)
    assert(hw.writes.count(b + 0x2100 + 4*i) && hw.rd(b + 0x2100 + 4*i) == scale::kSepLut[row][i]);
  for (unsigned off : {0x1008, 0x1014, 0x1018, 0x101c, 0x1020, 0x1024, 0x1028, 0x1040, 0x1044, 0x209c})
    assert(hw.writes.count(b + off));
  for (auto pa : hw.writes) assert(pa >= b + 0x1000 && pa != b + 0x102c && pa != b + 0x1048);
  scale::restore(hw, b, saved);
  for (const auto &[pa, val] : before) assert(hw.rd(pa) == val);
  hw.regs[b + 0x2000] = 0xffffffff;
  hw.writes.clear();
  assert(!capture() && !saved.valid);
  scale::restore(hw, b, saved);
  assert(hw.writes.empty());

  extended::program(hw, 0, true);
  assert(hw.writes.size() == 18 && hw.rd(b + 0x1800) == 1 && hw.writes.count(b + 0x1844));
  assert(!hw.writes.count(b + 0x1a00));
  cursor::startPipe(hw, dma, cursor::PipeDefaults{}, cursor::kFormatValue);
  assert(hw.rd(dma + 0x2c) == 0xffff && hw.rd(dma + 0x30) == 0xff00);
  assert(hw.rd(dma + 0x34) == 0x44556666 && hw.rd(dma + 0x38) == 0x00112233);
  assert(!hw.writes.count(dma + 0x14) && !hw.writes.count(dma + 0x48));
  for (unsigned off : {0x1000, 0x1004, 0x1008, 0x1024, 0x1028, 0x1040, 0x1044}) assert(hw.writes.count(dma + off));

  std::set<uint64_t> savedWords;
  for (unsigned i = 0; i < cold::kDpu.n; ++i) savedWords.insert(0x09800000 + cold::kDpu.off[i]);
  for (unsigned off : {0x1024, 0x1044, 0x1800, 0x1844, 0x2004, 0x209c}) assert(savedWords.count(b + off));
  for (unsigned off : {0x100, 0x330, 0xa04, 0x102c, 0x1048, 0x1a00}) assert(!savedWords.count(b + off));
  for (unsigned i = 0; i < 4; ++i) assert(savedWords.count(0x099090c0 + 0x8000*i));
}

static void noThirdDscCore()
{
  Ram ram;
  SmmuModel smmu;
  struct NoMmio : DpuModel {
    uint32_t rd(uint64_t) override { assert(false && "unexpected external read"); return 0; }
    void wr(uint64_t, uint32_t) override { assert(false && "unexpected external write"); }
  } dpu;
  HostHw hw{dpu, smmu, ram};
  flip::Shared shared;
  Flipper<HostHw, ExternalOutput> output{hw, shared};
  // A board without DP has no external tables. Supply non-null stand-ins to isolate the DSC gate.
  uint64_t page = 0, table = 0;
  shared.smmuOn = true;
  shared.tables.external = &table;
  output.pages = &page;
  const Sm8750DpuTiming timing{3840, 48, 32, 80, 2160, 3, 5, 54, 533250, false, true};
  Sm8750DpuDscConfig config{};
  config.slices = 2;
  assert(sm8750DpuMixers(timing, config.slices));
  assert(!output.start(timing, 4, config));
  assert(dpu.writes.empty());
}

int main()
{
  const auto args = slices::readStartupArgs([](const char *name, uint32_t *value, size_t) {
    *value = !strcmp(name, "native-gop-display-night-shift") ? 1 : 2;
    return true;
  });
  assert(!args.wanted());
  gates();
  records();
  scaling();
  noThirdDscCore();
  puts("Alor DPU: gates, records, scaling, cursor, CSC, save list and external DSC refusal passed");
}
