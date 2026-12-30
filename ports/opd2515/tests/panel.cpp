// SPDX-License-Identifier: BSD-2-Clause-Patent
// Built once against the provider and once against the assembled board.
// stdout is a byte trace for comparison, including all unused slots.
#include <cassert>
#include <cstdio>
#include <utility>
#include "Opd2515DisplayProto.h"
#include "Opd2515TouchProto.h"
#include "TouchNative.h"

namespace m = opd2515_touch;
namespace t = sm8750touch;
namespace d = opd2515_disp;

static unsigned le(const uint8_t *p) { return p[0] | (unsigned(p[1]) << 8); }

int main()
{
    static_assert(d::kPanelWidthPx == m::kPanelMaxX + 1 && d::kPanelHeightPx == m::kPanelMaxY + 1);
    static_assert(10 * d::kPanelWidthMm == t::kScreenPhysW && 10 * d::kPanelHeightMm == t::kScreenPhysH);
    static_assert(m::kMaxContacts == 5 && m::kTouchReportLen == 44);
    static_assert(t::kScreenSlots == 8 && t::kScreenReportBytes == 49);
    constexpr uint8_t descriptor[] = {OPD2515_FINGER_SLOT_DESC};
    assert(std::fwrite(descriptor, sizeof descriptor, 1, stdout) == 1);
    m::TouchSlotState state{};
    m::initTouchSlotState(state);
    uint8_t packet[m::kTouchReportLen]{};
    int32_t x[] = {-1, 1680, 0, 1679, 840}, y[] = {0, 0, 2520, 2519, 1260}, id[] = {0, 1, 2, 3, 4};
    uint16_t scan = 65534;
    auto emit = [&](unsigned n) {
        assert(m::encodeTouchReport(state, n, x, y, id, nullptr, scan++, packet));
        assert(packet[sizeof packet - 1] == n);
        assert(std::fwrite(packet, sizeof packet, 1, stdout) == 1);
    };
    t::NativeRouter router{};
    t::NativeOut out{};
    t::NativeContact contact[m::kMaxContacts]{};
    auto route = [&](unsigned n) {
        t::nativeUpdate(router, contact, n, d::kPanelWidthPx, d::kPanelHeightPx, out);
    };
    emit(5);
    for (unsigned i = 0; i < 5; ++i) {
        const auto *slot = packet + 1 + m::kTouchSlotBytes * i;
        assert((slot[0] & m::kFlagTip) && slot[1] == id[i]);
        contact[i] = {slot[1], false, int(le(slot + 2)), int(le(slot + 4))};
    }
    route(5);
    assert(out.count == 1 && router.downs == 5);
    for (unsigned i = 0; i < 4; ++i) {
        const auto *slot = out.report[0] + 1 + i * t::kScreenSlotBytes;
        assert(le(slot + 2) == (i % 2 ? 32767u : 0u));
        assert(le(slot + 4) == (i > 1 ? 32767u : 0u));
    }
    std::swap(contact[1], contact[4]);
    route(5);
    assert(!router.ups && router.downs == 5);
    emit(0);
    assert(packet[1] == m::kFlagConfidence && le(packet + 3 + m::kTouchSlotBytes) == m::kPanelMaxX);
    route(0);
    assert(t::nativeIdle(router) && router.ups == 5);
    int32_t grid[81]{};
    for (auto &v : grid) v = 200;
    route(1);
    contact[0].palm = m::classifyTouchBlob(grid, 9, 9, 4, 4, 100, 0).isPalm;
    route(1);
    assert(out.count == 2 && router.palms == 1 && router.cancels == 1 && router.blocked);
    route(0);
    assert(t::nativeIdle(router));
    for (unsigned axis = 0; axis < 2; ++axis) {
        const int max = axis ? m::kPanelMaxY : m::kPanelMaxX;
        for (int v = 0; v <= max; ++v) {
            (axis ? y : x)[0] = v;
            emit(1);
            int value = int(le(packet + (axis ? 5 : 3)));
            assert(value == v && t::screenScale(value, max + 1) == (v * 32767) / max);
        }
    }
    assert(m::encodeTouchCancelReport(state, scan, packet));
    assert((packet[1] & (m::kFlagTip | m::kFlagConfidence)) == 0);
    assert(std::fwrite(packet, sizeof packet, 1, stdout) == 1);
}
