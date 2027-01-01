// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic TX-major snapshots through the same slot and report code as TouchScreen.cpp.
#pragma once
#include "record.h"
#include "IvyContacts.h"
#include <cassert>

using namespace ivy::gt9966;
using namespace sm8750touch;
static_assert(kScreenPhysW == 1240 && kScreenPhysH == 1860 && kScreenReportBytes == 49);

struct Screen {
    NativeRouter router{};
    NativeOut out{};
    bool update(const NativeContact *p, unsigned n, int32_t w, int32_t h)
    {
        assert(w == 26880 && h == 40320);
        nativeUpdate(router, p, n, w, h, out);
        assert(!router.full);
        return out.noteCount != 0;
    }
    bool hold(unsigned n)
    {
        nativeHold(router, n, out);
        return out.noteCount != 0;
    }
    const uint8_t *slot(unsigned s, unsigned report = 0) const
    {
        assert(report < out.count && out.report[report][0] == 1 && s < 8);
        const uint8_t *p = out.report[report] + 1 + s * 6;
        assert(p[1] == s + 1);
        return p;
    }
    void cancelled(unsigned n) const
    {
        assert(router.blocked && router.full == 0 && router.ups == 0);
        assert(out.count == 2 && out.noteCount == n);
        for (unsigned i = 0; i < n; ++i) {
            assert(slot(i)[0] == 15 && slot(i, 1)[0] == 4);
            assert(out.notes[i].kind == NativeNoteKind::cancel);
        }
    }
};

struct Replay : Screen {
    Contacts model;
    trace::Scan scan;
    bool step()
    {
        return model.replay(scan.records().samples({0x10280, 0x1036c, 16}), *this);
    }
};
