/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Scalar and notification formats from qcom_battmgr.c, erhai-v0.12.2.
 * The dispatcher also checks the channel epoch and charger service generation. */
#pragma once
#include "BatteryBattmgr.h"
#include "BatteryText.h"

static inline void erhai_battery_init(PbmState *state)
{
    pagani_bm_init(state);
    state->layout = PbmLayoutOplus;
}

static inline int erhai_battery_receive(PbmState *state, const uint8_t *data, uint32_t length)
{
    if (data && length >= 12 && pbat_le32(data) == PBM_OWNER) {
        uint32_t op = pbat_le32(data + 8), type = pbat_le32(data + 4);
        if (op == PBM_OP_SET_NOTIFY && (type == PBM_TYPE_REQUEST || type == PBM_TYPE_NOTIFY)) {
            /* This acknowledgment carries no scalar payload in the board kernel ABI. */
            return pagani_bm_receive(state, data, length);
        }
        if (op == PBM_OP_NOTIFY && type == PBM_TYPE_NOTIFY && length == 16)
            return pagani_bm_receive(state, data, length);
        if (type == PBM_TYPE_REQUEST && length == PBM_REQUEST_BYTES) {
            if (op == PBM_OP_BATTERY_GET || op == PBM_OP_USB_GET)
                return pagani_bm_receive(state, data, length);
            if ((op == PBM_OP_BATTERY_SET || op == PBM_OP_USB_SET) &&
                state->set_in_flight && pbat_le32(data + 12) == state->flight.property)
                return pagani_bm_receive(state, data, length);
        }
    }
    ++state->ignored;
    return PbmIgnored;
}

/* SM8845 QBG: OEM_READ_BUFFER (oplus_hal_adsp.h:41-49,135-145 and .c:447-456,6814-6827).
 * This gives a cycle count separately from the scalar GETs. Not a PD or charge command. */
#define IVY_READ_BUFFER 0x10000u
static inline void ivy_cycle_request(uint8_t out[16])
{
    pbat_put32(out, PBM_OWNER);
    pbat_put32(out + 4, PBM_TYPE_REQUEST);
    pbat_put32(out + 8, IVY_READ_BUFFER);
    pbat_put32(out + 12, 512);
}

static inline int ivy_read_cycles(PbmState *b, const uint8_t *bytes, unsigned len)
{
    if (!bytes || len != 528 || pbat_le32(bytes) != PBM_OWNER || pbat_le32(bytes + 4) != PBM_TYPE_REQUEST ||
        pbat_le32(bytes + 8) != IVY_READ_BUFFER) return 0;
    const unsigned size = pbat_le32(bytes + 524);
    if (size < 32 || size > 512 || (size & 3)) return 0;
    const uint32_t count = pbat_le32(bytes + 12 + 7 * 4);
    if (count > INT32_MAX) return 0;
    b->value[PbmCycles] = (int32_t)count;
    b->valid |= pagani_bm_bit(PbmCycles);
    return 1;
}

/* OPLUS READ_PDOS. The first two words are PPS imax/vmax, followed by raw
 * source objects in wire order. The advertised list alone is never a contract. */
#define ERHAI_READ_PDOS 0x10004u
static inline unsigned erhai_source_pdos(const uint8_t *bytes, unsigned len, uint32_t out[7])
{
    if (len != 528 || pbat_le32(bytes) != PBM_OWNER || pbat_le32(bytes+4) != PBM_TYPE_REQUEST ||
        pbat_le32(bytes+8) != ERHAI_READ_PDOS) return 0;
    unsigned size = pbat_le32(bytes + 524);
    if (size < 12 || size > 512 || (size & 3)) return 0;
    unsigned count = size / 4 - 2;
    if (count > 7) count = 7;
    uint32_t first = pbat_le32(bytes + 20);
    if ((first >> 30) || ((first >> 10) & 1023) != 100 || !(first & 1023)) return 0;
    for (unsigned i = 0; i < count; i++) out[i] = pbat_le32(bytes + 20 + 4*i);
    return count;
}
