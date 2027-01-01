// SPDX-License-Identifier: BSD-2-Clause-Patent
// Offline difference replay for Ivy. Never classify raw HBP values as differences.
// This is a testable model of the panel, not a calibrated live classifier.
#pragma once
#include "IvyDiff.h"
#include <TouchNative.h>

namespace ivy::gt9966 {

class Contacts {
    // Ivy vnd_algo_config_main.xml:10-28,39-53,864-879. The profile supplies
    // the values. Threshold inclusivity, grouping and tracking are replay choices.
    static constexpr int floor = 18, peak = 180, down = 225;
    static constexpr unsigned broad = 150;
    // ivy-oplus-tp-25928-alor.dtsi:313 in the panel's own portrait axes.
    static constexpr int32_t width = 26880, height = 40320;
    static constexpr unsigned cells = txCount * rxCount, slots = sm8750touch::kScreenSlots;
    static_assert(slots == 8 && cells < 65536);
    static_assert(width == 16 * sm8750touchboard::panel_width &&
                  height == 16 * sm8750touchboard::panel_height);

    // Keep the whole workspace off the kernel stack, one per serialized screen.
    // An ID is one bit, so the union of previous IDs detects merges.
    uint8_t previous[cells]{}, label[cells]{};
    uint16_t pending[cells]{};
    unsigned reserved = 0;

    static int32_t position(uint64_t moment, uint64_t mass, unsigned nodes, unsigned extent)
    {
        const uint64_t scale = mass * (nodes - 1);
        return int32_t((moment * (extent - 1) + scale / 2) / scale);
    }

    template <typename Screen>
    bool interrupt(Screen &screen)
    {
        for (auto &id : previous) id = 0;
        reserved = 0;
        // nativeHold uses a nonzero count as "not all up". A lost scan cannot
        // establish an empty screen, even when no finger was tracked before.
        return screen.hold(1);
    }

public:
    // Same result as TouchScreen::update / hold: whether there are routing
    // notifications. An ordinary drag can produce a report without one.
    template <typename Screen>
    bool replay(Mutual grid, Screen &screen)
    {
        if (!grid) return interrupt(screen);
        return route(grid, screen);
    }

private:
    friend class LegacyReplay;

    template <typename Grid, typename Screen>
    bool route(const Grid &grid, Screen &screen)
    {
        unsigned strong = 0;
        for (unsigned i = 0; i < cells; ++i) {
            const int value = grid.signal(i / rxCount, i % rxCount);
            if (screen.router.blocked && (value > floor || value < -floor)) return interrupt(screen);
            if (value >= peak && ++strong >= broad) return interrupt(screen);
            label[i] = 0;
        }

        sm8750touch::NativeContact contacts[slots]{};
        unsigned count = 0, used = 0;
        constexpr uint8_t visited = 0xff;
        for (unsigned start = 0; start < cells; ++start) {
            if (label[start] || grid.signal(start / rxCount, start % rxCount) <= floor) continue;
            unsigned n = 0, overlaps = 0;
            int maximum = 0;
            uint64_t mass = 0, mx = 0, my = 0;
            auto visit = [&](unsigned i) {
                if (label[i] || grid.signal(i / rxCount, i % rxCount) <= floor) return;
                label[i] = visited; // each cell can enter the queue only once
                pending[n++] = uint16_t(i);
            };
            visit(start);
            // Four-connected positive area. Weight each electrode by its
            // signal above the floor. Replay uses TX for X, RX for Y.
            for (unsigned j = 0; j < n; ++j) {
                const unsigned i = pending[j], x = i / rxCount, y = i % rxCount;
                const int value = grid.signal(x, y);
                if (maximum < value) maximum = value;
                const unsigned weight = unsigned(value - floor);
                mass += weight;
                mx += x * weight;
                my += y * weight;
                overlaps |= previous[i];
                if (x) visit(i - rxCount);
                if (x + 1 < txCount) visit(i + rxCount);
                if (y) visit(i - 1);
                if (y + 1 < rxCount) visit(i + 1);
            }

            if (maximum < (overlaps ? peak : down)) continue;
            if ((overlaps & (overlaps - 1)) || (used & overlaps)) return interrupt(screen);
            unsigned id = overlaps;
            if (!id) {
                // TouchNative.h:140-167. A finger lifting in this frame still
                // owns its slot. Reserve all prior IDs until the next scan.
                id = 1;
                while ((reserved | used) & id) id <<= 1;
                if (id >= (1u << slots)) return interrupt(screen);
            }
            used |= id;
            for (unsigned j = 0; j < n; ++j) label[pending[j]] = uint8_t(id);
            contacts[count++] = {uint8_t(id), false, position(mx, mass, txCount, width),
                                position(my, mass, rxCount, height)};
        }
        for (unsigned i = 0; i < cells; ++i) previous[i] = label[i] == visited ? 0 : label[i];
        reserved = used;
        return screen.update(contacts, count, width, height);
    }
};

} // namespace ivy::gt9966
