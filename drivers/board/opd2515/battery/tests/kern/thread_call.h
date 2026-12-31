// SPDX-License-Identifier: BSD-2-Clause-Patent
// One deterministic callout. All rearming/enter operations replace the queued event.
#pragma once
#include <cassert>
#include <cstdint>

struct IOLock { bool held; };
inline IOLock *IOLockAlloc() { return new IOLock{}; }
inline void IOLockFree(IOLock *lock) { delete lock; }
inline void IOLockLock(IOLock *l) { assert(!l->held); l->held = true; }
inline void IOLockUnlock(IOLock *l) { assert(l->held); l->held = false; }

using thread_call_param_t = void *;
using CallFn = void (*)(void *, void *);
struct Call { CallFn fn; void *context; uint64_t due; bool running; };
using thread_call_t = Call *;
constexpr int THREAD_CALL_PRIORITY_KERNEL = 1, THREAD_CALL_OPTIONS_ONCE = 1, kMillisecondScale = 1000000;
inline uint64_t uptime = 10;
inline Call call = {};
inline uint64_t mach_absolute_time() { return uptime; }
inline void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns) { *ns = t * kMillisecondScale; }
inline void clock_interval_to_deadline(unsigned ms, int scale, uint64_t *out) {
    assert(scale == kMillisecondScale);
    *out = uptime + ms;
}
inline thread_call_t thread_call_allocate_with_options(CallFn fn, void *ctx, int, int flags) {
    assert(flags == THREAD_CALL_OPTIONS_ONCE);
    call = {fn, ctx, 0, false};
    return &call;
}
inline void thread_call_enter(Call *c) { c->due = uptime; }
inline void thread_call_enter_delayed(Call *c, uint64_t deadline) { assert(deadline > uptime); c->due = deadline; }
inline void thread_call_cancel(Call *c) { c->due = 0; }
inline void thread_call_cancel_wait(Call *c) { assert(!c->running); c->due = 0; }
inline void thread_call_free(Call *c) { assert(!c->running && !c->due); *c = {}; }

inline void dispatchDue() {
    assert(!call.running && call.due && call.due <= uptime);
    call.due = 0;
    call.running = true;
    call.fn(call.context, nullptr);
    call.running = false;
}
