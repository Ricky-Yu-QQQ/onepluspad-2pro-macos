/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <string.h>
#include "QcomSmp2p.h"
#include "AdspHealth.h"

static void exercise(uint32_t version)
{
    uint32_t remote[85] = {0}, local[85] = {0};
    QcomSmp2p peer, ap = {0};
    assert(sizeof remote == QCOM_SMP2P_ITEM_BYTES);
    assert(!qcom_smp2p_init_out(&peer, remote, 19, 0, NULL));
    assert(qcom_smp2p_add_entry(&peer, "slave-kernel") == 0);
    remote[1] = version | (1u << 8);
    remote[9] = 2;
    local[0] = 0xface;
    assert(qcom_smp2p_init_out(&ap, local, 0, 13, remote) && local[0] == 0xface);
    assert(qcom_smp2p_init_out(&ap, remote, 0, 19, remote));
    int supported = version == 1;
#if defined(XNU_SOC_SM8845)
    supported |= version == 2;
#endif
    if (!supported) {
        assert(qcom_smp2p_init_out(&ap, local, 0, 19, remote));
        assert(local[0] == 0xface && !ap.out);
        return;
    }
    assert(!qcom_smp2p_init_out(&ap, local, 0, 19, remote));
    assert(local[1] == remote[1] && local[2] == 19u << 16);
    assert(qcom_smp2p_update_out(&ap, 0, ~0u, 0));
    assert(qcom_smp2p_add_entry(&ap, "master-kernel") == 0);
    assert(qcom_smp2p_update_out(&ap, -1, ~0u, 1) && qcom_smp2p_update_out(&ap, 16, ~0u, 1));
    local[9] = 0x400;
    assert(!qcom_smp2p_update_out(&ap, 0, 0x100, ~0u) && local[9] == 0x500);
    assert(!qcom_smp2p_update_out(&ap, 0, 0x100, 0) && local[9] == 0x400);

    uint32_t value, changed;
    assert(!qcom_smp2p_service(&ap, "slave-kernel", &value, &changed));
    assert(value == 2 && changed == 2 && ap.ssr_ack_enabled);
    for (unsigned restart = 1; restart <= 2; ++restart) {
        remote[4] ^= 1;
        assert(qcom_smp2p_service(&ap, "slave-kernel", &value, &changed));
        assert(value == 2 && changed == (version == 2 ? 2u : 0u));
        assert(local[4] == (remote[4] << 1));
        assert(!qcom_smp2p_service(&ap, "slave-kernel", &value, &changed) && !changed);
    }
    remote[1] = version == 1 ? 2 : 1;
    assert(!qcom_smp2p_service(&ap, "slave-kernel", &value, &changed) && !value && !changed);
    remote[1] = version | 0x100;
    assert(qcom_smp2p_add_entry(&peer, "slave-kernel") == 1);
    assert(qcom_smp2p_find_in(&ap, "slave-kernel") < 0);
    remote[3] = 17u << 16 | 16;
    assert(qcom_smp2p_check_in(remote, 0, 19));
}

static void before_load(void)
{
    uint32_t remote[QCOM_SMP2P_ITEM_BYTES / 4] = {0};
    QcomSmp2p peer, view = {0};
    int32_t bits = -1;
    view.remote_pid = 2;
    assert(!adsp_can_load(&view, &bits));
    view.in = remote;
    assert(adsp_can_load(&view, &bits) && bits == -1);
    for (unsigned i = 0; i < 5; ++i) {
        remote[i] = 1;
        assert(!adsp_can_load(&view, &bits));
        remote[i] = 0;
    }
    assert(!qcom_smp2p_init_out(&peer, remote, 2, 0, NULL));
    assert(!adsp_can_load(&view, &bits));
    assert(qcom_smp2p_add_entry(&peer, "other") == 0);
    assert(!adsp_can_load(&view, &bits));
    assert(qcom_smp2p_add_entry(&peer, "slave-kernel") == 1);
    assert(adsp_can_load(&view, &bits) && bits == 0);
    const uint32_t counts = remote[3];
    remote[3] = 2u << 16 | 1;
    assert(!adsp_can_load(&view, &bits));
    remote[3] = counts;
    remote[2] = 19;
    assert(!adsp_can_load(&view, &bits));
    remote[2] = 2;
    remote[1] = 3;
    assert(!adsp_can_load(&view, &bits));
    remote[1] = 2;
#if defined(XNU_SOC_SM8845)
    assert(adsp_can_load(&view, &bits));
#else
    assert(!adsp_can_load(&view, &bits));
#endif
    remote[1] = 1;
    for (unsigned bit = 0; bit < 32; ++bit) {
        remote[14] = 1u << bit;
        assert(!adsp_can_load(&view, &bits) && (uint32_t)bits == remote[14]);
    }
    remote[14] = 2;
    assert(qcom_smp2p_add_entry(&peer, "slave-kernel") == 2);
    assert(!adsp_can_load(&view, &bits));
    remote[14] = 0;
    remote[19] = 2;
    assert(!adsp_can_load(&view, &bits));
    remote[19] = 0;
    assert(!adsp_can_load(&view, &bits));
}

int main(void)
{
    before_load();
    for (unsigned v = 0; v <= 3; ++v) exercise(v);
    return 0;
}
