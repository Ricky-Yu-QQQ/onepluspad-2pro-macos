// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host check of the board's PMIC ADC channel descriptions and their conversion (PmicAdc.h) against the Linux driver:
// Run the thermal-channels recipe in tests/host-tests.toml for both board selections.
// The command bytes are those of adc5_gen3_configure() and the temperatures those of
// qcom_adc5_gen4_scale_hw_calib_therm() and qcom_vadc_map_voltage_temp() (linux-sm8750
// 923afcd8b90b809a1a2925408b03434fe92df3ce, drivers/iio/adc/qcom-spmi-adc5-gen3.c, qcom-vadc-common.c).
#include <cstdio>
#include <cstring>
#include "PmicAdc.h"
#include "ErhaiThermalConnectors.h"

using namespace sm8750thermal;
using namespace sm8750thermal::adc;

namespace {
int failures = 0;
void check(bool ok, const char *what)
{
  if (!ok) {
    std::printf("FAIL %s\n", what);
    ++failures;
  }
}

// Independent interpolation using the full-scale code of each ADC generation.
int linuxMilliC(uint16_t code, unsigned fs)
{
  const int64_t r = int64_t(code) * 100000 / (fs - code);
  const unsigned n = sizeof ntc::resistance / sizeof *ntc::resistance;
  unsigned i = 0;
  while (i < n && ntc::resistance[i] > r) ++i;
  auto y = [](unsigned k) { return -40960 + 1024 * int(k); };
  if (i == 0) return y(0);
  if (i == n) return y(n - 1);
  const int64_t x0 = ntc::resistance[i - 1], x1 = ntc::resistance[i];
  if (r == x0) return y(i - 1);
  if (r == x1) return y(i);
  return int(y(i - 1) + (int64_t(y(i)) - y(i - 1)) * (r - x0) / (x1 - x0));
}
}  // namespace

int main()
{
  // DIG_PARAM's other bits are kept as found (0xc3 here); ratiometric calibration, decimation index, one sample.
  const uint8_t found[kConfigBytes] = {0, 0, 0, 0xc3, 0, 0, 0};
  struct { const ChannelDesc &c; uint8_t bytes[kConfigBytes]; } expect[] = {
    {xo, {0x00, 0x80, 0x01, 0xdb, 0x80, 0x44, 0x02}},             // PMK8550 xo-therm, decimation 1360, settle 200 us
    {secondary, {0x01, 0x80, 0x01, 0xdb, 0x80, 0x44, 0x02}},
#if defined(XNU_SOC_SM8845)
    {connectors[0], {0x07, 0x80, 0x01, 0xdb, 0x80, 0x47, 0x02}},
    {connectors[1], {0x01, 0x80, 0x01, 0xdb, 0x80, 0x49, 0x02}},
#else
    {connectors[0], {0x07, 0x80, 0x01, 0xd7, 0x80, 0x47, 0x02}},  // PMIH0108 (SID 7) channel 0x47, decimation 340
    {connectors[1], {0x07, 0x80, 0x01, 0xd7, 0x80, 0x4c, 0x02}},  // PMIH0108 (SID 7) channel 0x4c, decimation 340
#endif
  };
  for (const auto &e : expect) {
    uint8_t out[kConfigBytes];
    commandBytes(e.c, found, out);
    char what[64];
    std::snprintf(what, sizeof what, "%s command bytes", e.c.name);
    check(!std::memcmp(out, e.bytes, sizeof out), what);
  }
  check(std::strcmp(connectors[0].label, "usb_con_therm_adc") == 0 && connectors[0].reg == 0x747, "usb connector channel");
  check(std::strcmp(connectors[1].label, "batt_con_therm_adc") == 0, "battery connector label");
#if defined(XNU_SOC_SM8845)
  check(connectors[1].reg == 0x149 && !std::strcmp(secondaryKey, "sys-therm-3-mC"), "Ivy channels");
  constexpr unsigned fs = 0x4000;
#else
  check(connectors[1].reg == 0x74c && !std::strcmp(secondaryKey, "skin-mC"), "Erhai channels");
  constexpr unsigned fs = 0xffff;
#endif
  for (const ChannelDesc &c : connectors) {
    check(c.fullScale() == fs, "connector full scale");
    uint8_t kept[kConfigBytes] = {0, 0, 0, 0xc3, 0x7f, 0, 0xf0}, command[kConfigBytes];
    commandBytes(c, kept, command);
    check(command[4] == 0xf8 && command[6] == 0xf2, "preserve other sample and settle bits");
    unsigned mismatches = 0;
    for (uint32_t code = 1; code < fs; ++code) {
      Reading r;
      r.code = uint16_t(code);
      if (scale(c, r) != Err::none || r.milliC != linuxMilliC(uint16_t(code), fs)) ++mismatches;
    }
    check(mismatches == 0, "connector conversion");
    Reading open, shorted, mid;
    open.code = fs;
    check(scale(c, open) == Err::open, "connector open input");
    check(scale(c, shorted) == Err::shorted, "connector shorted input");
    mid.code = 0x8000;
    if (c.gen == Gen::gen3) {
      check(scale(c, mid) == Err::invalidData, "missing Gen3 data");
      mid.code = 0x2000;
      check(scale(c, mid) == Err::none && mid.milliC == 25600, "Gen3 mid scale");
    } else {
      check(scale(c, mid) == Err::none && mid.milliC == 25599, "Gen4 mid scale");
    }
  }
  if (!failures) std::printf("channels: ok\n");
  return failures != 0;
}
