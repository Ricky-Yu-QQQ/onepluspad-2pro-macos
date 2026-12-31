// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only PMIC observer access through Qualcomm's SPMI arbiter (EE 0).
#ifndef SM8750_SPMI_OBSERVER_H
#define SM8750_SPMI_OBSERVER_H
#include <stdint.h>
#include "Sm8750Spmi.h"
#if defined(XNU_SOC_SM8845)
#include <arm64/qcom_spmi.h>
#endif

namespace sm8750spmi {

#if defined(XNU_SOC_SM8845)
// On v8, Window::cnfg holds the separate owner table.
constexpr uint64_t kSpmiCore = QCOM_SPMI_CORE, kSpmiCnfg = QCOM_SPMI_OWNER, kSpmiObsv = QCOM_SPMI_OBS;
constexpr uint32_t kSpmiCoreBytes = QCOM_SPMI_CORE_BYTES, kSpmiCnfgBytes = QCOM_SPMI_TABLE_BYTES, kSpmiMaxApids = QCOM_SPMI_MAX_APIDS;
constexpr uint32_t kSpmiApidMap = QCOM_SPMI_MAP_OFFSET, kObsvStride = QCOM_SPMI_OBS_STRIDE, kSpmiObsvBytes = kObsvStride * kSpmiMaxApids;
#else
constexpr uint64_t kSpmiCore = 0x0c400000, kSpmiCnfg = 0x0c42d000, kSpmiObsv = 0x0c440000;
constexpr uint32_t kSpmiCoreBytes = 0x3000, kSpmiCnfgBytes = 0x1000, kSpmiObsvBytes = 0x8000, kSpmiMaxApids = 1024;
constexpr uint32_t kSpmiApidMap = 0x2000, kObsvStride = 0x20;
#endif
constexpr uint32_t kObsvCmd = 0x00, kObsvStatus = 0x08, kObsvData0 = 0x18, kObsvData1 = 0x1c, kObsvData = kObsvData0;
constexpr uint32_t kStatusDone = 1u << 0, kStatusErrors = 0xeu;

enum class Window : uint8_t { core, cnfg, obsv };

struct Io {
  void *ctx;
  uint32_t (*rd)(void *ctx, Window w, uint32_t offset);
  void (*wr)(void *ctx, Window w, uint32_t offset, uint32_t value);
  void (*delayUs)(void *ctx, unsigned us);
};

struct Arbiter {
  uint32_t version = 0, count = 0;
  bool v7 = false;
};

inline Arbiter spmiArbiter(const Io &io)
{
  Arbiter a;
  a.version = io.rd(io.ctx, Window::core, 0);
#if defined(XNU_SOC_SM8845)
  // Keep v7-only consumers disabled on this target, even on a mismatched arbiter.
  const uint32_t features = io.rd(io.ctx, Window::core, 4);
  if (features != ~0u) a.count = qcom_spmi_count(a.version, features);
#else
  a.count = io.rd(io.ctx, Window::core, 4) & 0x7ffu;
  a.v7 = a.version >= 0x70000000u && a.version < 0x80000000u && a.count && a.count <= kSpmiMaxApids;
#endif
  return a;
}

inline uint32_t spmiMap(const Io &io, uint32_t apid) { return io.rd(io.ctx, Window::core, kSpmiApidMap + 4 * apid); }
inline uint16_t spmiPpid(uint32_t map)
{
#if defined(XNU_SOC_SM8845)
  return uint16_t(qcom_spmi_ppid(map));
#else
  return uint16_t((map >> 8) & 0xfffu);
#endif
}
inline uint32_t spmiOwner(const Io &io, uint32_t apid) { return io.rd(io.ctx, Window::cnfg, 4 * apid) & 7u; }

struct Apid {
  int apid = -1;
  uint32_t owner = 0;
};

inline Apid spmiFindApid(const Io &io, const Arbiter &a, uint16_t ppid)
{
  Apid found;
  for (uint32_t i = 0; i < a.count; ++i) {
    const uint32_t map = spmiMap(io, i);
    if (!map || spmiPpid(map) != ppid) continue;
    const uint32_t owner = spmiOwner(io, i);
    if (found.apid < 0 || (owner == 0 && found.owner != 0)) {
      found.apid = int(i);
      found.owner = owner;
    }
  }
  return found;
}

enum class ReadResult : uint8_t { ok, error, timeout };
inline ReadResult fromShared(Result r) { return ReadResult(uint8_t(r)); }

inline ReadResult spmiReadOnce(const Io &io, int apid, uint8_t reg, uint8_t *value, unsigned bytes, uint32_t *status = nullptr)
{
  if (apid < 0 || uint32_t(apid) >= kSpmiMaxApids) return ReadResult::error;
  const uint32_t ch = kObsvStride * uint32_t(apid);
  return fromShared(readOnce([&](uint32_t off) { return io.rd(io.ctx, Window::obsv, ch + off); },
                             [&](uint32_t off, uint32_t v) { io.wr(io.ctx, Window::obsv, ch + off, v); },
                             [&](unsigned us) { io.delayUs(io.ctx, us); }, reg, value, bytes, status));
}

inline ReadResult spmiRead8(const Io &io, int apid, uint8_t reg, uint8_t *value, uint32_t *status = nullptr)
{
  return spmiReadOnce(io, apid, reg, value, 1, status);
}

inline ReadResult spmiRead(const Io &io, int apid, uint8_t reg, uint8_t *value, unsigned bytes, uint32_t *status = nullptr)
{
  if (apid < 0 || uint32_t(apid) >= kSpmiMaxApids) return ReadResult::error;
  const uint32_t ch = kObsvStride * uint32_t(apid);
  return fromShared(read([&](uint32_t off) { return io.rd(io.ctx, Window::obsv, ch + off); },
                         [&](uint32_t off, uint32_t v) { io.wr(io.ctx, Window::obsv, ch + off, v); },
                         [&](unsigned us) { io.delayUs(io.ctx, us); }, reg, value, bytes, status));
}

inline ReadResult spmiReadStable(const Io &io, int apid, uint8_t reg, uint8_t *value, unsigned bytes, uint32_t *status = nullptr)
{
  if (apid < 0 || uint32_t(apid) >= kSpmiMaxApids) return ReadResult::error;
  const uint32_t ch = kObsvStride * uint32_t(apid);
  return fromShared(readStable([&](uint32_t off) { return io.rd(io.ctx, Window::obsv, ch + off); },
                               [&](uint32_t off, uint32_t v) { io.wr(io.ctx, Window::obsv, ch + off, v); },
                               [&](unsigned us) { io.delayUs(io.ctx, us); }, reg, value, bytes, status));
}

inline const char *resultName(ReadResult r) { return r == ReadResult::ok ? "ok" : r == ReadResult::error ? "error" : "timeout"; }

}  // namespace sm8750spmi
#endif
