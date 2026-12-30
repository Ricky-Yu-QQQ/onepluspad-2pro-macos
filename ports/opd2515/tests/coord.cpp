// SPDX-License-Identifier: BSD-2-Clause-Patent
// The same selector and the actual first six Alor OPPs on both sides.
#include <cassert>
#include <cstdio>
#include "Opd2515PowerProto.h"
#include "Alor.h"

namespace co = opd2515_coord;
using namespace opd2515_power;
constexpr uint64_t ms = 1000000, span = 16 * ms, busy = span * 44 / 100;
#ifdef PORT
#include "MiniFrame.h"
#include <thread>
static co::Frames frames{};
static uint64_t active = 3, stamp;
extern "C" uint64_t opd2515_coord_session() { return active; }
extern "C" void opd2515_coord_frame(uint64_t s) { frames.observe(s, stamp); }

static void testOutputs() {
    co::Pending panel{}, dp{};
    stamp = 10;
    panel.arm(active);
    panel.complete(false, true); // still pending
    dp.arm(active);
    dp.arm();                   // failed new submission
    dp.complete(true, true);
    assert(!frames.newest());
    panel.complete(true, true);
    assert(frames.newest() == 10);
    stamp = 20;
    panel.complete(true, true);  // no second credit
    panel.arm(active);
    panel.complete(true, false); // disconnect, hold or ULPS
    panel.complete(true, true);
    dp.arm(active);
    ++active;
    dp.complete(true, true);
    co::encoded(0);
    active = 0;
    co::encoded(100);
    assert(frames.newest() == 10);
    active = 5;
    co::encoded(100);
    assert(frames.newest() == 20);
    auto producer = [](int offset) {
        for (int n = 1; n <= 50000; ++n) frames.observe(active, n + offset);
    };
    std::thread a(producer, 1), b(producer, 2);
    a.join();
    b.join();
    frames.observe(active, 7);
    assert(frames.newest() == 50002);
}

namespace vtwire {
static unsigned appendFillerNal(void *, unsigned n, unsigned, bool) { return n; }
}

static void testCoded() {
    // Run the actual matched-picture block of handleCoded. Either guest
    // exchange can outlive the 70 ms activity window and a change of owner.
    struct Guest { bool describedToGuest, encDpbEnabled; } guest{};
    struct Picture { struct { unsigned format; } view; bool attachDpb; } picture{};
    auto run = [&](bool found, unsigned avccSize) {
        auto *s = &guest;
        auto *f = found ? &picture : nullptr;
        unsigned char avcc[12]{};
        const unsigned capacity = sizeof avcc;
        const bool hevc = false, key = true;
        auto fullRangeFormat = [](unsigned) { return false; };
        auto describeToGuest = [](Guest *, bool) { stamp += 2000 * ms; ++active; return true; };
        auto emitEncoded = [](auto...) { stamp += 2000 * ms; ++active; };
        auto retireFrame = [](Guest *, Picture *) {};
#include "Coded.inc"
    };
    stamp = 100 * ms;
    run(true, 12);
    assert(guest.describedToGuest && frames.newest() == 100 * ms);
    const auto next = stamp;
    run(true, 12);
    assert(frames.newest() == next);
    guest.describedToGuest = false;
    run(false, 12);
    run(true, 0);
    assert(frames.newest() == next);
    const auto changed = stamp;
    guest.describedToGuest = false;
    run(true, 12);
    assert(frames.newest() == changed);
}

static void testPolicy() {
    using G = A830Governor;
    static_assert(G::AloneNs == 70 * ms && G::Windows == 6);
    static_assert(co::kRiseMs == 8 && co::kHoldMs == 64);
    static_assert(sm8750thermal::scmi::kPayloadWords == kScmiMaxPayloadWords);
    for (uint32_t pm = 0; pm <= 1000; ++pm) {
        const auto want = pm >= 900 ? 3000000u : 1500000u * pm / 800u;
        assert(co::cpuKhz(1500000, pm, 3000000) == want);
        for (uint32_t opp = 1; opp <= 17; ++opp) for (bool shown : {false, true}) {
            G oracle{};
            co::GpuWindow w{};
            w.tick(3, mhz[opp], 0, span, 100 * ms);
            if (shown) oracle.shown(110 * ms);
            oracle.window(116 * ms, mhz[opp] * 1000u, pm);
            w.tick(3, mhz[opp], span * pm / 1000, span, 116 * ms, shown ? 110 * ms : 0);
            assert(w.requiredMhz() == (oracle.khz() + 999u) / 1000u);
        }
    }
    co::GpuWindow g{};
    auto tick = [&](uint64_t t, uint64_t shown, uint64_t on = busy) {
        g.tick(3, 403, on, span, t, shown);
        return g.requiredMhz();
    };
    assert(!tick(100 * ms, 0));
    assert(tick(116 * ms, 110 * ms) == 237);
    assert(tick(180 * ms, 0) == 237);
    assert(tick(180 * ms + 1, 0) == 395);
    assert(tick(196 * ms, 0, span) == 806);
    for (unsigned t = 1; t < 6; ++t) assert(tick((196 + t * 16) * ms, 0) == 806);
    assert(tick(292 * ms, 0) == 395);
    assert(!tick(292 * ms, 0)); // invalid time
    assert(tick(308 * ms, 292 * ms) == 395);
    g.tick(4, 403, busy, span, 324 * ms, 310 * ms);
    assert(!g.requiredMhz());
    g.tick(4, 403, busy, span, 340 * ms, 323 * ms);
    assert(g.requiredMhz() == 395);
    assert(!tick(356 * ms, 0));
    assert(tick(372 * ms, 373 * ms) == 395); // future
    for (unsigned i = 1; i <= 5; ++i) tick((372 + i * 16) * ms, 430 * ms, 0);
    assert(!g.requiredMhz());
    assert(tick(468 * ms, 430 * ms) == 395); // old frame inside new 70 ms window
    g.tick(0, 403, span, span, 484 * ms);
    assert(!g.requiredMhz());
    assert(!tick(500 * ms, 0));
    g.tick(3, 403, 0, 80 * ms, 580 * ms);
    assert(!g.requiredMhz());
    assert(!tick(596 * ms, 0));
    g.tick(3, 403, span * 337 / 1000, span, 612 * ms);
    assert(g.work.khz() == 301802 && g.requiredMhz() == 302);
    assert(gpuOppForMhz(mhz, 6, g.requiredMhz()) == 3);

    // Worker measured at 620, an old frame finished at 621, then the screen
    // changed and the worker first saw the new session at 622.
    auto clock = []() -> uint64_t { return 622 * ms; };
    g.tick(5, 403, busy, span, 620 * ms, 621 * ms, clock);
    g.tick(5, 403, busy, span, 636 * ms, 621 * ms, clock);
    assert(g.requiredMhz() == 395);
    g.tick(6, 403, busy, span, 650 * ms, 0, []() -> uint64_t { return 652 * ms; });
    g.tick(6, 403, busy, span, 666 * ms, 653 * ms);
    assert(g.requiredMhz() == 237);
}
#endif

static uint32_t select(bool display, uint32_t thermal = 6, uint32_t bandwidth = 6) {
    GpuDcvsState state{};
    state.init(3, 6, 5);
    state.thermalCapOpp = thermal;
    co::GpuWindow g{};
    for (unsigned i = 0; i < 3; ++i) {
        const uint64_t now = 100 * ms + span * i;
#ifdef PORT
        g.tick(3, 403, busy, span, now, display ? now - ms : 0);
        const auto request = g.requiredMhz();
#else
        (void)display;
        const auto request = g.tick(3, 403, busy, span);
#endif
        if (!i) { assert(!request); continue; }
        gpuDcvsStep(mhz, state, busy, span, false, false, 500, false, 0, now / ms,
                    85, 1050, 1000, nullptr, bandwidth, 0, request);
        if (state.curOpp != 3) break;
    }
    return mhz[state.curOpp];
}

int main() {
    static_assert(mhz[2] == 301 && mhz[3] == 403 && mhz[17] == 1225);
    assert(select(true) == 301);
    assert(select(false, 2) <= 301 && select(false, 6, 2) <= 301);
#ifdef PORT
    testOutputs();
    testCoded();
    testPolicy();
    assert(select(false) == 403);
#else
    assert(select(false) == 301);
#endif
    std::printf("Alor 403 MHz, 44%% busy, 2 windows: display %u, compute %u MHz\n",
                select(true), select(false));
}
