// SPDX-License-Identifier: BSD-2-Clause-Patent
// Run both real flip/flush pairs over a fake register bank. Only the state
// the functions read or write is modeled. No hardware addresses or firmware.
#include <cassert>
#include <cstdint>
#include "MiniFrame.h"

static uint64_t owner = 1, count;
static opd2515_coord::Pending gInternal{}, gExternal{};
extern "C" uint64_t opd2515_coord_session() { return owner; }
extern "C" void opd2515_coord_frame(uint64_t token) {
    if (token && token == owner) ++count;
}

static bool held, paced, cut = true, fault;
static unsigned gFlipHold, gUlpsActive, ctl[3], reads;
struct MdssUse { bool ok = !held; };
struct DpoIo {};
struct {
    unsigned live = 1, mdss = 1, smmu = 2, cbOff = 4;
    unsigned lastIova, lastStride, flipCount, faultCount, bank;
} gDir;
struct {
    unsigned inited = 1, hwOn = 1, flipLock = 0, mixers = 1;
    unsigned directFaults, notCut, directFlips, lastIova, lastStride;
    unsigned lastDstX, lastDstY, lastDstW, lastDstH;
} gDpo;
static constexpr unsigned kPanelStride = 1, kFsrFault = 1, kFlushMask = 1;
static constexpr unsigned kVigRec0[] = {3, 7}, kRecAddr = 0, kRecStride = 1;
static constexpr unsigned kCtl0FlushOff = 1, kDpoCtl1Off = 10;
void IOLockLock(unsigned) {}
void IOLockUnlock(unsigned) {}
void arefSet(bool) {}
void sm8845_usbcon_printf(const char *, ...) {}
void opd2515_dpu_direct_undo() {}
bool opd2515_buttons_is_sleep_paced() { return paced; }
unsigned mmioRd32(unsigned base, unsigned offset) {
    ++reads;
    if (base == gDir.smmu) return fault;
    assert(offset == kCtl0FlushOff || offset == kDpoCtl1Off + 0x18);
    return ctl[offset == kCtl0FlushOff ? 1 : 2];
}
void mmioWr32(unsigned, unsigned offset, unsigned value) {
    if (offset == kCtl0FlushOff) ctl[1] = value;
}
namespace opd2515_dpwide {
struct Part { unsigned x, y, w, h; };
constexpr unsigned kFlushPipe[] = {0, 1, 3};
bool cutPicture(Part, Part, unsigned, Part *) { return cut; }
void showPicture(DpoIo &, unsigned n, Part *, unsigned, unsigned) { ctl[2] = kFlushPipe[n]; }
}
#include "Flip.inc"

int main() {
    auto internal = [] { return opd2515_dpu_flip(1, 2); };
    auto external = [] { return opd2515_dpout_flip(1, 2, 0, 0, 3, 3, 0, 0, 3, 3); };
    assert(internal() && external());
    reads = 0;
    assert(!opd2515_dpu_flushed() && !opd2515_dpout_flushed());
    assert(reads == 2 && !count); // the original one read per CTL
    ctl[1] = ctl[2] = 0;
    assert(opd2515_dpout_flushed() && opd2515_dpu_flushed());
    assert(opd2515_dpu_flushed() && count == 2);

    for (int i = 0; i < 7; ++i) {
        assert(internal() && external());
        if (i == 0) { held = true; assert(internal()); }
        if (i == 1) { gFlipHold = 1; assert(internal()); }
        if (i == 2) gUlpsActive = 1;
        if (i == 3) { gUlpsActive = 1; paced = true; }
        if (i == 4) { fault = true; assert(!internal() && !external()); }
        if (i == 5) ++owner;
        if (i == 6) gDir.live = 0;
        if (i == 0 || i == 1) { cut = false; assert(!external()); }
        if (i == 2 || i == 3) gDpo.hwOn = 0;
        ctl[1] = ctl[2] = 0;
        assert(opd2515_dpu_flushed() && opd2515_dpout_flushed());
        held = paced = fault = false;
        cut = true;
        gDir.live = gDpo.hwOn = 1;
        gFlipHold = gUlpsActive = 0;
        assert(opd2515_dpu_flushed() && opd2515_dpout_flushed() && count == 2);
    }
    owner = 0;
    assert(internal() && external());
    owner = 9;
    ctl[1] = ctl[2] = 0;
    assert(opd2515_dpu_flushed() && opd2515_dpout_flushed() && count == 2);
}
