// SPDX-License-Identifier: BSD-2-Clause-Patent
// Local output from a storage-free diagnostic boot. One CDC function, no
// bulk OUT transfers. EP0 still serves the standard ACM control requests.
#pragma once
#include "Dwc3Gadget.h"
#include "LogCursor.h"

namespace sm8750usb::alor {
constexpr char kArgs[] = "-v msgbuf=1048576 erhai-reset-after=300 sm8750-usb=2";
constexpr char kStart[] = "[IVYDBG RAM 1]\n";
// Exact bytes of /chosen/erhai-ram-log (boot/darwin/MemoryHandoff.inc).
constexpr char kTrace[] = "UEFI SHIM armed\nFD enter\nSEC enter\n"
    "DarwinBoot enter\nDarwinBoot KC loaded\nDarwinBoot ADT ready\n"
    "DarwinBoot before ExitBootServices\nDarwinBoot XNU entry\n";
constexpr char kLog[] = "[IVYDBG XNU msgbuf]\n";
constexpr char kLoss[] = "\n[IVYDBG kernel log overrun]\n";
constexpr unsigned kHeaderSize = sizeof(kStart) + sizeof(kTrace) + sizeof(kLog) - 3;
static_assert(kHeaderSize < Layout::kInBytes);

inline bool logRequested(const char *args, const void *record, unsigned size) {
  if (!args || !record || size != sizeof(kTrace) - 1) return false;
  for (unsigned i = 0; i < sizeof(kArgs); ++i) if (args[i] != kArgs[i]) return false;
  for (unsigned i = 0; i < size; ++i) if (static_cast<const char *>(record)[i] != kTrace[i]) return false;
  return true;
}

struct RamLog {
  bool dtr = false, banner = false;
  uintptr_t source = 0;
  LogCursor ring{};

  void lineState(unsigned port, uint16_t state) {
    if (port || bool(state & 1) == dtr) return;
    dtr = banner = state & 1;
    ring = {};
    source = 0;
  }

  // Under bsd_log_lock_safe in the USB thread. Only touch the live ring
  // and prepared coherent memory. A busy IN still observes the writer.
  unsigned read(const char *data, uint32_t size, uint32_t start, uint64_t now, uint8_t *dst, unsigned cap) {
    if (!dtr) return 0;
    unsigned n = 0;
    auto put = [&](const char *p) { while (*p) dst[n++] = uint8_t(*p++); };
    if (banner && dst && cap >= kHeaderSize) {
      put(kStart);
      put(kTrace);
      put(kLog);
      banner = false;
    }
    if (!data || !size || start >= size) {
      source = 0;
      return n;
    }
    if (source != uintptr_t(data) || ring.cap != size) {
      source = uintptr_t(data);
      ring.init(size, start, size, now);
      ring.rewind(true);
    } else {
      ring.sync(start, size, now);
    }
    if (!dst || banner || n == cap) return n;
    if (ring.sent < ring.oldest()) {
      if (cap - n < sizeof(kLoss) - 1) return n;
      put(kLoss);
    }
    unsigned available = ring.readable(), used = 0, at = ring.index(ring.sent);
    while (used < available && used < Layout::kInBytes && n < cap) {
      uint8_t c = uint8_t(data[at]);
      if ((c >= 32 && c != 127) || c == '\n' || c == '\r' || c == '\t') dst[n++] = c;
      if (++at == size) at = 0;
      ++used;
    }
    ring.consume(used);
    return n;
  }
};

template <class Io>
struct LogPort : Io {
  RamLog log{};
  void lineState(unsigned p, uint16_t state) { log.lineState(p, state); }
  unsigned txFill(unsigned port, uint8_t *dst, unsigned cap) {
    return port || !log.dtr ? 0 : this->sample(log, dst, cap);
  }
  void service(Gadget<LogPort> &g) {
    if (g.wedged()) return;
    if (g.inBusy(0) && log.dtr) this->sample(log, nullptr, 0);
    g.pump();
  }
  unsigned rxSpace(unsigned) { return 0; }
  void rxData(unsigned, const uint8_t *, unsigned) {}
  unsigned netTxNext(uint8_t *, unsigned) { return 0; }
  unsigned netRxSpace() { return 0; }
  bool netRxFrame(const uint8_t *, unsigned) { return false; }
  void netRxDone() {}
  void netLink(bool, uint32_t) {}
};
} // namespace sm8750usb::alor
