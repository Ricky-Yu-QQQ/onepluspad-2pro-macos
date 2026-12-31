// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: lenzhang/UniXNU-xiaomipad8pro@2438556c77c90c22c7b76e57eb8b40c44b35f1af
// Board parameters from sm8750-erhai.dts, pmk8550.dtsi and sm8750.dtsi,
// linux-sm8750 658c139dd9f3f51acd019545febb65f7a7956be2.
#pragma once
#include <stdint.h>
namespace sm8750thermal::envelope {
enum Cdev : uint8_t { kCpu0, kCpu1, kGpu, kCdevs };
}
namespace sm8750thermal::board {
struct Trip { int milliC, hystMilliC; };
struct Controller {
  uint32_t tm;
  unsigned count;
  envelope::Cdev device = envelope::kCdevs;
  unsigned first = 0, last = 0;
  constexpr envelope::Cdev route(unsigned sensor) const {
    return sensor >= first && sensor <= last ? device : envelope::kCdevs;
  }
};
// Native halt guard, independent of thermal pressure and passive cooling.
constexpr int criticalMilliC = 125000;
#if defined(XNU_SOC_SM8845)
// alor-thermal.dtsi: TM, not SROT. Two samples per CPU, eight GPUSS samples.
constexpr Controller tsens[] = {
  {0xc229000,5}, {0xc22a000,12,envelope::kCpu0,0,11}, {0xc22b000,7},
  {0xc22c000,4,envelope::kCpu1,0,3}, {0xc22d000,5}, {0xc22e000,8,envelope::kGpu,0,7}, {0xc22f000,8}};
constexpr uint32_t tmBytes = 0x1ff;
constexpr Trip hotTrip(unsigned c, unsigned s) {
  // CPU and LLC emergency pressure only. No CPU pause/hotplug or frequency binding here.
  if (c == 1 || c == 3 || ((c == 0 || c == 2) && s < 2)) return {112000, 4000};
  return {125000, 0};
}
// GPUSS tj_cfg is the trip bound to msm_gpu. sys-therm-0 has no CPU/GPU binding.
constexpr Trip gpuPassive{105000, 0}, xoHot{90000, 0};
constexpr unsigned gpuPollMs = 12;
#else
constexpr Controller tsens[] = {
  {0xc228000,15,envelope::kCpu0,1,12}, {0xc229000,7,envelope::kCpu1,1,4},
  {0xc22a000,16,envelope::kGpu,1,8}, {0xc22b000,9}};
constexpr uint32_t tmBytes = 4096;
constexpr Trip hotTrip(unsigned c, unsigned s) {
  return tsens[c].route(s) == envelope::kGpu ? Trip{} : Trip{120000, 5000};
}
// Trips in millidegrees, linux-sm8750 e87020348141 (erhai-v1.0.2):
//  every TSENS zone: hot 120/5 C, critical 125 C (sm8750.dtsi 7480-7497 and on); Linux's hot trip has no action here.
//  CPU, TSENS0 s1-12 (CPUs 0-5) and TSENS1 s1-4 (CPUs 6-7): passive 118/8 C, poll 250 ms (sm8750-erhai.dts 381-747).
//  GPU, TSENS2 s1-8: passive 105/5 C (sm8750.dtsi gpuss0-7, 7876 on); unpolled there, every 4 ms in the stock
//  vendor_boot DTB (gpuss-0..7), so evaluated at each TSENS read.
//  XO: passive 88/8 C on both clusters and the GPU from state 5, 90/10 C on both clusters, hot 100 C, poll 5 s
//  (sm8750-erhai.dts 768-822, the stock sys-therm-0 zone).
constexpr Trip cpuPassive{118000, 8000}, gpuPassive{105000, 5000};
constexpr Trip xoPassive0{88000, 8000}, xoPassive1{90000, 10000}, xoHot{100000, 0};
// polling-delay-passive: sm8750-erhai.dts cpu-*-*-thermal and xo-thermal, stock vendor_boot DTB gpuss-0..7.
constexpr unsigned cpuPollMs = 250, gpuPollMs = 4, xoPollMs = 5000;
constexpr unsigned xoGpuLowerState = 5;
#endif
constexpr unsigned controllers = sizeof(tsens) / sizeof(*tsens);
}
namespace sm8750thermal::adc {
enum class Gen : uint8_t { gen3, gen4 };

constexpr uint32_t kPullUpOhms = 100000;
constexpr uint32_t kFullScaleGen3 = 1u << 14, kFullScaleGen4 = 0xffff;
constexpr uint16_t kInvalidCodeGen3 = 0x8000;   // Gen3's "no data" marker (a valid mid-scale ratio on Gen4)

struct ChannelDesc {
  const char *name;        // short name: the console and the IORegistry
  const char *label;       // DT label
  uint16_t reg;            // DT reg: bus << 13 | SID << 8 | ADC channel
  Gen gen;
  uint16_t decimation;     // DT qcom,decimation
  uint16_t settleUs;       // DT qcom,hw-settle-time
  constexpr uint8_t bus() const { return uint8_t((reg >> 13) & 3); }
  constexpr uint8_t sid() const { return uint8_t((reg >> 8) & 0x1f); }
  constexpr uint8_t channel() const { return uint8_t(reg & 0xff); }
  constexpr uint32_t fullScale() const { return gen == Gen::gen4 ? kFullScaleGen4 : kFullScaleGen3; }
};

#if defined(XNU_SOC_SM8845)
// alor-pmic-overlay.dtsi does not identify sys-therm-3 as a skin sensor.
constexpr ChannelDesc xo={"xo","pmk8550_sys_therm_0",0x44,Gen::gen3,1360,200};
constexpr ChannelDesc secondary={"sys-therm-3","pm8550_sys_therm_3",0x144,Gen::gen3,1360,200};
constexpr const char *secondaryKey = "sys-therm-3-mC";
#else
constexpr ChannelDesc xo={"xo","xo-therm",0x44,Gen::gen3,1360,200};
// sm8750-erhai.dts pmk8550_vadc channel@144: PM8550 (SID 1) skin NTC, set up as xo-therm. Telemetry only: the stock
// zone on it (sys-therm-2, 60 C) skips GPU snapshots and cools nothing.
constexpr ChannelDesc secondary={"skin","skin-therm",0x144,Gen::gen3,1360,200};
constexpr const char *secondaryKey = "skin-mC";
#endif
constexpr uint16_t kDecimations[3] = {85, 340, 1360};
constexpr uint32_t kSettleUs[16] = {15, 100, 200, 300, 400, 500, 600, 700, 1000, 2000, 4000, 8000, 16000, 32000, 64000, 128000};

constexpr int decimationIndex(uint16_t d)
{
  for (int i = 0; i < 3; ++i)
    if (kDecimations[i] == d) return i;
  return -1;
}
constexpr int settleIndex(uint32_t us)
{
  for (int i = 0; i < 16; ++i)
    if (kSettleUs[i] == us) return i;
  return -1;
}
}
