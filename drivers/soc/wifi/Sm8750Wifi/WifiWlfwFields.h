// SPDX-License-Identifier: BSD-2-Clause-Patent
// WLFW file fields shared by the PCIe and integrated clients. Each caller owns its size convention and source.
#pragma once
#include "WifiQmi.h"
#include "WifiWlfwIds.h"

namespace sm8750wifi {

// Fill the TLV directly in the writer's buffer, after its 16-bit byte count.
template <class Fill>
inline void wlfwData(QmiWriter &w, uint8_t tag, uint32_t take, Fill fill)
{
  qmiTlvBegin(w, tag);
  qmiLe(w, take, 2);
  if (w.overflow || !take || take > kWlfwMaxDataBytes || take > w.capacity - w.length || !fill(w.buffer + w.length))
    w.overflow = true;
  else
    w.length += take;
  qmiTlvEnd(w);
}

template <class Fill>
inline void wlfwBdf(QmiWriter &w, uint32_t board, uint32_t size, uint32_t segment, uint32_t take,
                    bool last, uint8_t type, Fill fill)
{
  qmiU8(w, 0x01, 1);
  qmiU32(w, 0x10, board);
  qmiU32(w, 0x11, size);
  qmiU32(w, 0x12, segment);
  wlfwData(w, 0x13, take, fill);
  qmiU8(w, 0x14, last);
  qmiU8(w, 0x15, type);
}

template <class Fill>
inline void wlfwQdss(QmiWriter &w, uint32_t left, uint32_t segment, uint32_t take, Fill fill)
{
  qmiU32(w, 0x10, left);
  qmiU32(w, 0x11, segment);
  wlfwData(w, 0x12, take, fill);
  qmiU8(w, 0x13, take == left);
}

inline void wlfwUcode(QmiWriter &w, uint64_t address, uint32_t bytes)
{
  qmiU64(w, 0x01, address);
  qmiU32(w, 0x02, bytes);
}

}  // namespace sm8750wifi
