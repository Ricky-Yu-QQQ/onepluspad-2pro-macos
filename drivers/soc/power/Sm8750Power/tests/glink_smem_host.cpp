// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <initializer_list>
#include "GlinkFixture.h"

int main()
{
    for (unsigned n : {0u, 1u, 2u}) {
        GlinkFixture f;
        f.d[n] = 8;
        assert(f.open() == QcomSmemCorrupt && f.d[n] == 8 && !f.edge.started);
    }
    for (unsigned n : {28u, 36u}) {
        PeerFixture f;
        f.add(478, n);
        SmemGlink edge = {};
        assert(edge.open(f.mem, f.part, [](auto &, auto, auto) { return 0; }, true, nullptr) == QcomSmemCorrupt);
    }
    {
        GlinkFixture f;
        f.add(479, 0x3ff8);
        assert(f.open() == QcomSmemCorrupt);
    }
    {
        GlinkFixture f;
        f.add(480, 12);
        assert(f.open() == QcomSmemCorrupt);
    }
    {
        GlinkFixture f;
        f.d[1] = 24;
        f.d[2] = 24;
        assert(!f.open(false) && !f.d[1] && !f.d[2]);  // cold DSP
        assert(f.open(false) == QcomSmemExists);
        f.edge.poll(f.mem);
        assert(f.d[1] == 8 && !f.edge.bus.rx.data && !f.edge.pending());
        f.publish();
        f.message(QCOM_GLINK_VERSION_ACK, 1);
        f.edge.poll(f.mem);
        assert(f.edge.bus.version_agreed && f.d[2] == 8 && !f.edge.pending());
        f.d[0] = 0x4000;
        f.edge.poll(f.mem);
        assert(!f.edge.active() && !f.edge.pending());
    }
    for (unsigned head : {1u, 512u, 520u}) {
        GlinkFixture f;
        f.publish();
        f.d[3] = head;
        assert(f.open() == QcomSmemCorrupt);
    }
    {
        GlinkFixture f;
        f.publish();
        const char name[] = "PMIC_RTR_SOCCP_APPS";
        f.message(QCOM_GLINK_VERSION, 1);
        f.message(QCOM_GLINK_OPEN, 7, name);
        assert(!f.open() && f.edge.pending() && f.d[3] == 40);
        f.edge.poll(f.mem);
        assert(f.d[2] == f.d[3] && !f.edge.pending());
        auto *c = f.channel(name, {}, nullptr);
        assert(f.edge.bus.late_opens == 1 && c->remote_open && !c->up);
        f.edge.poll(f.mem);
        assert(c->open_sent == 1);
        f.message(QCOM_GLINK_OPEN_ACK, c->lcid);
        f.edge.poll(f.mem);
        assert(c->up);
    }
}
