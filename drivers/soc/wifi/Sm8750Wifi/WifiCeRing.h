// SPDX-License-Identifier: BSD-2-Clause-Patent
// WCN7860 and WCN7750 copy-engine ring storage. Only the owner supplies the device-visible addresses.
// See WifiHw.h and OPPO wcn7750/v1/{msmhwiobase,msmhwioreg,ce_src_desc,ce_stat_desc}.h,
// hal_internal.h:235–285 and hal_wcn7750.c:2855–2921. No board, MMIO or interrupt policy here.
#pragma once
#include <stdint.h>

namespace sm8750wifi {

// UMAC ring pointer offsets shared with the two data paths. WCN7750 hal_wcn7750.c:2677–2974,
// wcss_seq_hwioreg_umac.h and wcss_seq_hwiobase.h. A destination's tail is four bytes above its head.
constexpr uint32_t kUnitReo = 0x00a38000, kUnitTcl = 0x00a44000, kUnitWbm = 0x00a34000;
constexpr uint32_t kDpTcl1R2 = kUnitTcl + 0x2000;
constexpr uint32_t kDpWbm2Sw0R2 = kUnitWbm + 0x30c8;
constexpr uint32_t kDpWbm2SwR2Stride = 8;
constexpr uint32_t kDpReo2Sw1R2 = kUnitReo + 0x3048;
constexpr uint32_t kDpReo2Sw0R2 = kUnitReo + 0x3088;
constexpr uint32_t kDpIdleLinkR2 = kUnitWbm + 0x30b8;
constexpr uint32_t kDpSw2Wbm0R2 = kUnitWbm + 0x3010;

constexpr uint32_t kUnitCe0Src = 0x01b80000, kUnitCe0Dst = 0x01b81000;
constexpr uint32_t kCeUnitStride = 0x2000;        // between pipe n's and pipe n+1's source (and destination) unit
constexpr uint32_t kCeStatusRingBase = 0x58;      // the destination-status ring's register block, in the destination unit
constexpr uint32_t kCeR2Hp = 0x400, kCeR2Tp = 0x404;             // the host's pointer, in the unit's register block
constexpr uint32_t kCeStatusR2Hp = 0x408, kCeStatusR2Tp = 0x40c;  // the destination-status ring's, in the destination unit
constexpr uint32_t kCeRingSizeMaxWords = 0xffffu;
// The ring identifiers this chip gives its copy-engine rings (a destination-direction ring carries its own in its register).
constexpr uint32_t kRingIdCe0Src = 64, kRingIdCe0Dst = 81, kRingIdCe0DstStatus = 100;
// A source descriptor is four words, a destination descriptor two, a destination-status descriptor four.
constexpr uint32_t kCeSrcDescWords = 4, kCeDstDescWords = 2, kCeStatusDescWords = 4;
// source: word0 address low, word1 address high (7:0) | byte swap (9) | gather (11) | length (31:16), word2 an identifier the
// status entry carries back (15:0), word3 the ring identifier (27:20) and the loop count (31:28).
constexpr uint32_t kRingAddrLowMask = 0xffffffffu, kRingAddrHiShift = 32;
constexpr uint32_t kCeDescAddrHiMask = 0xffu, kCeDescLenShift = 16, kCeDescLenMask = 0xffffu;
constexpr uint32_t kCeDescMetaMask = 0xffffu, kCeDescRingIdShift = 20;
// status: word0 length (31:16) and the same flags, word3 the identifier (15:0) the source descriptor carried.
constexpr uint32_t kCeStatusLenShift = 16, kCeStatusLenMask = 0xffffu;

// One caller-owned window. The virtual and device bases have the same low alignment bits for 64-bit stores.
struct Arena {
  uint8_t *va = nullptr;
  uint64_t bus = 0;
  uint32_t bytes = 0, used = 0, allocations = 0, failures = 0;
};
inline uint64_t arenaAlign(uint64_t n)
{
  uint64_t a = 64;
  while (a < n) a <<= 1;
  return a;
}
inline void arenaInit(Arena &a, uint8_t *va, uint64_t bus, uint32_t bytes)
{
  a = Arena{va, bus, bytes, 0, 0, 0};
}
inline uint8_t *arenaAlloc(Arena &a, uint32_t n, uint64_t *bus)
{
  if (!a.va || !n) { ++a.failures; return nullptr; }
  const uint64_t align = arenaAlign(n);
  const uint64_t at = (a.bus + a.used + align - 1) & ~(align - 1);
  const uint64_t offset = at - a.bus;
  if (offset + n > a.bytes) { ++a.failures; return nullptr; }
  a.used = uint32_t(offset + n);
  ++a.allocations;
  if (bus) *bus = at;
  uint8_t *p = a.va + offset;
  // Clear aligned words first, then any byte tail. This also avoids byte-wise writes on write-combined mappings.
  uint32_t i = 0;
  for (; i + 8 <= n; i += 8) *reinterpret_cast<uint64_t *>(p + i) = 0;
  for (; i < n; ++i) p[i] = 0;
  return p;
}

struct CeRing {
  uint8_t *va = nullptr;
  uint64_t bus = 0;
  uint32_t entries = 0, words = 0;        // descriptors in the ring, 32-bit words per descriptor
  uint32_t r0 = 0, r2 = 0;                // the chip's register blocks of this ring
  uint32_t ringId = 0;
  uint32_t ours = 0;                      // our own pointer: the next slot we write (producer) or read (the status ring)
  uint32_t taken = 0;                     // producer rings: the next slot whose completion we have not taken yet
  volatile uint32_t *theirs = nullptr;    // where the chip writes its own pointer (a word offset into the ring)
  uint64_t theirsBus = 0;
};

struct CeBuffer {
  uint8_t *va = nullptr;
  uint64_t bus = 0;
  uint32_t bytes = 0, length = 0;
  bool busy = false;
};

namespace cedetail {

inline void put32(uint8_t *at, uint32_t v)
{
  for (unsigned i = 0; i < 4; ++i) at[i] = uint8_t(v >> (8 * i));
}
inline uint32_t get32(const uint8_t *at)
{
  uint32_t v = 0;
  for (unsigned i = 0; i < 4; ++i) v |= uint32_t(at[i]) << (8 * i);
  return v;
}

// Address, size and flags describe a contiguous little-endian buffer. The descriptor's optional ID is
// written on Erhai. Ivy leaves it zero, independently of the hardware ring ID used for pointer storage.
inline void destination(uint8_t *desc, uint64_t bus, uint32_t id)
{
  put32(desc, uint32_t(bus & kRingAddrLowMask));
  put32(desc + 4, uint32_t((bus >> kRingAddrHiShift) & kCeDescAddrHiMask) |
                    (id & 0xffu) << kCeDescRingIdShift);
}

inline void source(uint8_t *desc, uint64_t bus, uint32_t length, uint32_t meta, uint32_t id)
{
  put32(desc, uint32_t(bus & kRingAddrLowMask));
  put32(desc + 4, uint32_t((bus >> kRingAddrHiShift) & kCeDescAddrHiMask) | (length & kCeDescLenMask) << kCeDescLenShift);
  put32(desc + 8, meta & kCeDescMetaMask);
  put32(desc + 12, (id & 0xffu) << kCeDescRingIdShift);
}

inline uint32_t statusLength(uint32_t flags) { return (flags >> kCeStatusLenShift) & kCeStatusLenMask; }

// One ring of a pipe, out of the arena: its descriptors and the word the chip writes its pointer into.
inline bool planRing(CeRing &r, Arena &arena, uint32_t entries, uint32_t words, uint32_t r0, uint32_t r2, uint32_t ringId,
                     uint8_t *pointers, uint64_t pointersBus, uint32_t &pointerIndex)
{
  const uint32_t bytes = entries * words * 4;
  if (!entries || (entries & (entries - 1)) || entries * words > kCeRingSizeMaxWords) return false;
  uint64_t bus = 0;
  uint8_t *va = arenaAlloc(arena, bytes, &bus);
  if (!va) return false;
  r.va = va;
  r.bus = bus;
  r.entries = entries;
  r.words = words;
  r.r0 = r0;
  r.r2 = r2;
  r.ringId = ringId;
  r.ours = 0;
  r.taken = 0;
  r.theirs = reinterpret_cast<volatile uint32_t *>(pointers + 4 * pointerIndex);
  r.theirsBus = pointersBus + 4 * pointerIndex;
  ++pointerIndex;
  return true;
}

// Both pointers of a ring count 32-bit words, not bytes and not descriptors (the ring's size register counts words too): the
// slot an index stands for begins at `slot * words` words into the ring. These two turn one into the other.
inline uint32_t pointerOf(const CeRing &r, uint32_t slot) { return slot * r.words; }
inline uint32_t slotOf(const CeRing &r, uint32_t pointer)
{
  const uint32_t size = r.entries * r.words;
  return size ? (pointer % size) / r.words : 0;
}

}  // namespace cedetail

}  // namespace sm8750wifi
