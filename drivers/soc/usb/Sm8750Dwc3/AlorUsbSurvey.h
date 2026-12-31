// SPDX-License-Identifier: BSD-2-Clause-Patent
// Alor's inherited DWC3 state. This path never votes clocks, changes role, or programs DMA.
#pragma once
#include "UsbCold.h"

namespace sm8750usb {
namespace alor {
// PE_parse_boot_argn maps both a bare switch and a truncated large integer to 1.
// Require exactly one explicit selector in the merged boot arguments. Separators
// follow XNU pexpert/gen/bootargs.c:isargsep.
inline bool requested(const char *args)
{
  if (!args) return false;
  constexpr char key[] = "sm8750-usb";
  bool seen = false;
  while (*args) {
    if (*args == ' ' || *args == '\t') { ++args; continue; }
    const char *word = args;
    while (*args && *args != ' ' && *args != '\t') ++args;
    unsigned n = 0;
    while (word != args && key[n] && *word == key[n]) { ++word; ++n; }
    if (key[n] || (word != args && *word != '=')) continue;
    if (seen || args - word != 2 || word[1] != '1') return false;
    seen = true;
  }
  return seen;
}

struct Survey {
  uint32_t ref2, ref3, bcr, gdsc, cfg, master, iface, bus, utmi, sleep;
  uint32_t id, gctl;
  enum Status { NoMap, Gated, UnknownCore, Configured };

  // alor-usb.dtsi:10-32,68-93 (OPPO ffca9066) lists the five wrapper clocks.
  // gcc-alor.c:3760-3770 uses POLL_CFG_GDSCR. See gdsc.c:32-36,62-86.
  // Even an unhalted branch is inconclusive without the local vote.
  template <class Read> Status sample(Read &read)
  {
    using namespace sm8750hw;
    if (!read(kTcsrUsb2ClkRef, ref2) || !read(kTcsrUsb3ClkRef, ref3) ||
        !read(kGcc + kGccUsb30Bcr, bcr) || !read(kGcc + kGccUsb30Gdsc, gdsc) ||
        !read(kGcc + kGccUsb30Gdsc + kGdscCfgOff, cfg) ||
        !read(kGcc + kGccUsb30Master, master) || !read(kGcc + kGccCfgNocUsb3Axi, iface) ||
        !read(kGcc + kGccAggreUsb3Axi, bus) || !read(kGcc + kGccUsb30MockUtmi, utmi) ||
        !read(kGcc + kGccUsb30Sleep, sleep)) return NoMap;
    auto on = [](uint32_t v) { return (v & (kCbcrClkOff | kCbcrClkEnable)) == kCbcrClkEnable; };
    if (ref2 == ~0u || ref3 == ~0u || (bcr & 1) || (gdsc & kGdscSwCollapse) ||
        cfg == ~0u || !(cfg & kGdscPowerUpComplete) ||
        !on(master) || !on(iface) || !on(bus) || !on(utmi) || !on(sleep)) return Gated;

    if (!read(kDwc3 + dwc3::GSNPSID, id)) return NoMap;
    if (!cold::isDwc3(id)) return UnknownCore;
    if (!read(kDwc3 + dwc3::GCTL, gctl)) return NoMap;
    return gctl == ~0u ? UnknownCore : Configured;
  }
};
} // namespace alor
} // namespace sm8750usb
