// SPDX-License-Identifier: BSD-2-Clause-Patent
// In-place reset for the wireless protocol owners, including the kernel build without <new>.
#pragma once
#include <stddef.h>
#if __has_include(<new>)
#include <new>
#else
// The kernel has no <new>: XNU's own forward declaration (libkern/c++/safe_allocation.h). The reserved placement form, which the
// compiler emits as its pointer argument (no call, no import).
void *operator new(size_t, void *) noexcept;
#endif

namespace sm8750wifi {

// Construct large values such as HttRx in place to avoid a temporary on the kernel stack.
template <class T>
inline void renew(T &x)
{
  x.~T();
  ::new (static_cast<void *>(&x)) T();
}

}  // namespace sm8750wifi
