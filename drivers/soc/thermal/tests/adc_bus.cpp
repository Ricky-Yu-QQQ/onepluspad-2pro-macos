// SPDX-License-Identifier: BSD-2-Clause-Patent
// Run the ADC through the same SPMI map and observer transaction as the kernel build.
#include "PmicAdc.h"
#include <cassert>

using namespace sm8750thermal::adc;

struct Device {
  uint32_t core[QCOM_SPMI_CORE_BYTES / 4]{};
  uint32_t owner[QCOM_SPMI_MAX_APIDS]{};
  unsigned reads = 0, writes = 0;
  static constexpr unsigned last = QCOM_SPMI_MAJOR == 8 ? 8190 : 1023;
  static constexpr unsigned offset = last * 0x20;
  void map(unsigned i, uint32_t ee)
  {
    core[QCOM_SPMI_MAP_OFFSET / 4 + i] = kAdcPpid << QCOM_SPMI_PPID_SHIFT;
    owner[i] = ee;
  }
  Io io()
  {
    return {
      this,
      [](void *, Win w, uint32_t pos) {
        if (w == Win::chnl) {
          assert(pos == kChStatus);
          return kChDone;
        }
        assert(w == Win::obsv && pos < kObserverBytes);
        if (pos == offset + kChStatus) return kChDone;
        assert(pos == offset + kChRdata0);
        return 0xd1u;
      },
      [](void *ctx, Win w, uint32_t pos, uint32_t value) {
        auto &dev = *static_cast<Device *>(ctx);
        if (w == Win::obsv) {
          assert(pos == offset && value == ((1u << 27) | (kRegType << 4)));
          ++dev.reads;
        } else {
          assert(w == Win::chnl && pos < QCOM_SPMI_STRIDE);
          ++dev.writes;
        }
      },
      [](void *, uint32_t) { assert(false); }, nullptr};
  }
};

int main()
{
#if defined(XNU_SOC_SM8845)
  static_assert(kObserverBytes == 0x40000 && QCOM_SPMI_STRIDE == 0x200);
#else
  static_assert(kObserverBytes == 0x8000 && QCOM_SPMI_STRIDE == 4096);
#endif
  Device dev;
  const auto io = dev.io();
  auto denied = [&](Err why) {
    Adc adc;
    assert(adc.find(io, dev.core, dev.owner) == why);
    adc.enableWrites();
    uint8_t start = 1;
    assert(adc.bus.write(kRegConvReq, &start, 1) == Err::refused && !dev.writes);
  };
  dev.core[1] = Device::last + 1;
  denied(Err::badArbiter);
  dev.core[0] = QCOM_SPMI_MAJOR << 28;
  denied(Err::noApid);
  dev.map(0, 3);
  denied(Err::notOwned);
  dev.map(Device::last, 0);
  dev.core[1] = ~0u;
  denied(Err::badArbiter);
  dev.core[1] = (1u << 31) | (Device::last + 1u);
  Adc adc;
  assert(adc.find(io, dev.core, dev.owner) == Err::none && adc.bus.apid == int(Device::last));
  uint8_t value = 0;
  assert(adc.bus.read(kRegType, &value, 1) == Err::none && value == 0xd1 && dev.reads == 1);
  assert(adc.bus.readApid(QCOM_SPMI_MAX_APIDS, kRegType, &value, 1) == Err::refused);
  assert(adc.bus.write(kRegSid, &value, 1) == Err::refused);
  adc.enableWrites();
  assert(adc.bus.write(kRegType, &value, 1) == Err::refused);
  assert(adc.bus.write(kRegDelayCtl, &value, 2) == Err::refused && dev.writes == 0);
  assert(adc.bus.write(kRegSid, &value, 1) == Err::none && dev.writes == 2);
  dev.map(3, 0);
  Adc twin;
  assert(twin.find(io, dev.core, dev.owner) == Err::none);
  // Keep the native v7 first HLOS mapping. Alor v8 prefers the last HLOS mapping.
  assert(twin.bus.apid == (QCOM_SPMI_MAJOR == 8 ? int(Device::last) : 3));
}
