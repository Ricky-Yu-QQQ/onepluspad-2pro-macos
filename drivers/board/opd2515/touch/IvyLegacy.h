// SPDX-License-Identifier: BSD-2-Clause-Patent
// A narrow offline subset of Ivy A.32. Wire facts: gt99x6_core.c:181–233 and
// libafepanel_gt9966 ParseFramedata (legacy section lengths and trailing index).
// No live capture or calibration. The caller marks a known untouched reference
// and chooses the polarity. Replay assumes TX-major, unsigned, unit-scale words.
#pragma once
#include "IvyGoodix.h"
#include "IvyContacts.h"

namespace ivy::gt9966 {

class LegacyReplay {
public:
    enum class Change { Rising, Falling };

    // One serialized session per fresh screen. Keep the entire object off stack.
    explicit LegacyReplay(Change sign) : polarity(sign) {}
    bool anchored() const { return length != 0; }

    // Supply the result of the same Stream::capture even when it failed. The
    // second read could itself be a valid frame, but differ from the first.
    // Returns routing notes, just like Contacts::replay. A wire fault drops
    // the anchor; a model hold (e.g. merged contacts) keeps it.
    template <typename Screen>
    bool replay(const Controller &chip, Frame captured, const uint8_t *p, size_t bytes,
                bool quiet, Screen &screen)
    {
        if (!accept(chip, captured, p, bytes)) return lose(screen);
        if (!anchored()) {
            if (!quiet) return lose(screen);
            for (unsigned i = 0; i < bytes; ++i) reference[i] = p[i];
            length = unsigned(bytes);
        } else if (quiet || bytes != length || le16(p + 4) != uint16_t(index + 1) ||
                   !samePrefix(p, 14) || (length == withSelf && !samePrefix(p, endMutual))) {
            return lose(screen);
        }
        index = le16(p + 4);
        const Difference grid{p + start, reference + start, polarity};
        for (unsigned i = 0; i < txCount * rxCount; ++i) {
            const int change = grid.delta(i);
            if (change < -32768 || change > 32767) return lose(screen);
        }
        return contacts.route(grid, screen);
    }

private:
    static constexpr unsigned start = 14 + 6, endMutual = start + 2 * txCount * rxCount;
    static constexpr unsigned mutualOnly = endMutual + 2;
    static constexpr unsigned withSelf = mutualOnly + 6 + 2 * (txCount + rxCount);
    static_assert(withSelf <= maxBytes);

    const Change polarity;
    Contacts contacts;
    uint8_t reference[withSelf]{};
    unsigned length = 0;
    uint16_t index = 0;

    struct Difference {
        const uint8_t *current, *base;
        Change sign;
        int delta(unsigned i) const
        {
            const int d = int(le16(current + 2 * i)) - int(le16(base + 2 * i));
            return sign == Change::Rising ? d : -d;
        }
        int signal(unsigned tx, unsigned rx) const { return delta(tx * rxCount + rx); }
    };

    static bool accept(const Controller &chip, Frame result, const uint8_t *p, size_t bytes)
    {
        if (!chip.command || chip.frame != frameAddress || chip.headerBytes != 14 ||
            result.format != Format::Legacy || result.event != Event::Data || !p ||
            result.bytes != bytes || (bytes != mutualOnly && bytes != withSelf)) return false;
        uint8_t h[16];
        for (unsigned i = 0; i < sizeof(h); ++i) h[i] = p[i];
        Frame packet = header(h, Format::Legacy, bytes);
        // Require an unambiguous 14-byte header, state 1, mutual with optional
        // self, no extension flags and exactly two bytes for the final index.
        if (packet.bytes != bytes || packet.event != Event::Data || validSum(h, 16) ||
            h[1] != 1 || h[2] != (bytes == withSelf ? 3 : 1) || h[3] ||
            h[8] || h[9] || h[10] || h[11] || le16(h + 4) != le16(p + bytes - 2)) return false;
        // Five zero leading words fail the panel check. Also reject a flat bus.
        unsigned any = 0;
        for (unsigned i = 0; i < 5; ++i) any |= le16(p + start + i * 2);
        if (!any) return false;
        for (unsigned i = start + 2; i < endMutual; i += 2)
            if (le16(p + i) != le16(p + start)) return true;
        return false;
    }

    bool samePrefix(const uint8_t *p, unsigned offset) const
    {
        for (unsigned i = offset; i < offset + 6; ++i)
            if (reference[i] != p[i]) return false;
        return true;
    }

    template <typename Screen>
    bool lose(Screen &screen)
    {
        length = 0;
        return contacts.interrupt(screen);
    }
};

} // namespace ivy::gt9966
