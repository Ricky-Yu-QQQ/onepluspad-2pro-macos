// SPDX-License-Identifier: BSD-2-Clause-Patent
// Alor hardware facts are checked in physical coordinates, independent of the driver offsets.
#include "flip_rig.h"
#include "DpuSliceArgs.h"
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
  for (unsigned i = 0; i < 10; i++) assert(h.reads.count(pipes[i]));
  for (unsigned i = 0; i < 6; i++) assert(h.reads.count(0x09820014 + 0x1000 * i));
  for (unsigned i = 0; i < 8; i++) assert(h.reads.count(0x09904000 + 0x8000 * i));
  for (unsigned i = 0; i < 4; i++) assert(h.reads.count(0x09906000 + 0x8000 * i + 0x1700));
  assert(h.reads.count(0x09982000) && h.reads.count(0x09984000));
  assert(!h.reads.count(0x09986000));
  // Both internal INTFs can be surveyed. Only the first external DSI host is powered.
  assert(h.reads.count(0x0998f000) && h.reads.count(0x09990000));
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
  noThirdDscCore();
  puts("Alor DPU: clock gates, register ranges and external DSC refusal passed");
}
