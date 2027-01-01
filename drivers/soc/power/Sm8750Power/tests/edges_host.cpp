// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "AdspEdges.h"
#include "GlinkFixture.h"

#if defined(XNU_SOC_SM8845)
struct Observer {
    AdspEdges edges = {};
    AdspQueue queue = {};
    unsigned ups = 0, downs = 0;

    static void event(void *context, QcomGlinkChannel *channel, int up) {
        auto &o = *static_cast<Observer *>(context);
        assert(!o.queue.dsp(o.edges));
        o.queue.powerState(up);
        assert(o.queue.room(o.edges, 16, 0) == bool(up));
        if (up) {
            assert(!o.queue.count);
            ++o.ups;
            o.queue.count = 3;
        } else {
            assert(!channel->up && !o.queue.count && !o.queue.head);
            ++o.downs;
        }
    }
};

static volatile uint32_t *coldDsp(GlinkFixture &f, AdspEdges &edges)
{
    // Install a separate AP/2 partition into the same synthetic SMEM.
    auto *t = f.ram + f.toc / 4;
    t[2] = 2;
    t[20] = 0x11000;
    t[21] = 0x10000;
    t[23] = 2u << 16;
    t[24] = 64;
    t[32] = 0x49494953;
    t[36] = 618;
    auto *p = f.ram + 0x11000 / 4;
    p[0] = 0x54525024;
    p[1] = 2u << 16;
    p[2] = p[4] = 0x10000;
    p[3] = 32;
    QcomSmemPartition dsp;
    assert(!qcom_smem_partition(&f.mem, 0, 2, &dsp));
    assert(!edges.dsp.open(f.mem, dsp, [&f](const auto &part, unsigned id, unsigned bytes) {
        return qcom_smem_alloc(&f.mem, &part, id, bytes);
    }, false, nullptr));
    return qcom_smem_words(&f.mem, &dsp, 478, 32);
}

static void independent()
{
    GlinkFixture f;
    Observer o;
    auto &edges = o.edges;
    o.queue.edge = edges.route("PMIC_RTR_SOCCP_APPS");
    assert(o.queue.edge == &edges.soccp && !o.queue.room(edges, 16, 0));
    assert(!o.queue.powerGeneration);
    assert(!edges.route("PMIC_RTR_ADSP_APPS"));
    f.attach();
    f.publish();
    f.message(QCOM_GLINK_VERSION, 1);
    f.message(QCOM_GLINK_OPEN, 7, "PMIC_RTR_SOCCP_APPS");
    assert(!f.open());
    edges.soccp = f.edge;
    assert(edges.pending());
    edges.poll(f.mem);
    auto &power = edges.soccp.bus;
    const QcomGlinkClient client = {Observer::event, nullptr};
    auto *c = qcom_glink_channel(&power, AdspEdges::power, 64, 4, f.storage, &client, &o, 0);
    assert(c && power.late_opens == 1);
    edges.poll(f.mem);
    f.message(QCOM_GLINK_OPEN_ACK, c->lcid);
    edges.poll(f.mem);
    assert(o.ups == 1 && !o.downs && !edges.dsp.started && !edges.dspChannelUp());
    assert(o.queue.powerGeneration == 1);
    o.queue.powerState(true);
    assert(o.queue.powerGeneration == 1);
    assert(o.queue.count == 3 && !o.queue.room(edges, 16, 13) && !o.queue.room(edges, 16, UINT32_MAX));

    auto *dsp = coldDsp(f, edges);
    assert(dsp && dsp != f.d);
    f.message(QCOM_GLINK_OPEN, 9, "PMIC_RTR_SOCCP_APPS");
    edges.poll(f.mem);
    assert(o.downs == 1 && !o.queue.count && dsp[1] == 8 && !edges.dspChannelUp());
    assert(o.queue.powerGeneration == 1 && !o.queue.connected);
    f.message(QCOM_GLINK_OPEN_ACK, c->lcid);
    edges.poll(f.mem);
    assert(o.ups == 2 && !edges.dspChannelUp());
    assert(o.queue.powerGeneration == 2 && o.queue.connected);
    power.retry_pending = 1;
    assert(edges.retry());
    f.d[3] = 513;
    edges.poll(f.mem);
    assert(o.downs == 2 && !o.queue.connected && !o.queue.count && power.broken);
    assert(o.queue.powerGeneration == 2);
    assert(!edges.retry() && !edges.pending() && edges.dsp.active());
    edges.poll(f.mem);
    assert(o.downs == 2 && dsp[1] == 8);
}
#endif

int main()
{
    AdspEdges edges = {};
    assert(AdspEdges::reserved("IPCRTR") && AdspEdges::reserved(AdspEdges::power));
    assert(edges.route("IPCRTR") == &edges.dsp && edges.route("adsp_apps") == &edges.dsp);
    assert(edges.route("fastrpcglink-apps-dsp") == &edges.dsp);
    AdspQueue queue = {};
    queue.edge = &edges.dsp;
    assert(queue.room(edges, 16, 15) && !queue.room(edges, 16, 16));
#if defined(XNU_SOC_SM8845)
    independent();
#else
    assert(!edges.route("PMIC_RTR_SOCCP_APPS"));
    assert(edges.route("PMIC_RTR_ADSP_APPS") == &edges.dsp);
#endif
}
