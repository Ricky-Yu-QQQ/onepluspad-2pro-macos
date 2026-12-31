// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cstring>
#include <initializer_list>
#include "AlorPeerFixture.h"

static void reject(PeerFixture &f)
{
    uint8_t copy[sizeof f.ram];
    memcpy(copy, f.ram, sizeof copy);
    assert(!f.soccp.prepare(f.mem) && !memcmp(copy, f.ram, sizeof copy));
    f.step();
    assert(!f.rings);
}

int main()
{
    for (unsigned version : {1, 2}) {
        PeerFixture f(version);
        f.attach();
        f.in[9] = 2;
        f.step();
        assert(f.soccp.state == AlorSoccp::Attached);
        f.in[4] = 1; // restart, even if ready remained high
        f.step();
        assert(f.soccp.state == AlorSoccp::Lost && f.soccp.peer.out[4] == 2);
        f.in[9] = 0x202;
        f.step();
        assert(f.soccp.state == AlorSoccp::Lost && !f.soccp.prepare(f.mem));
    }
    for (unsigned bits : {0u, 3u, 0x202u}) {
        PeerFixture f;
        f.in[9] = bits;
        reject(f);
    }
    for (unsigned n : {336u, 344u}) {
        PeerFixture shortIn(1, n), shortOut;
        reject(shortIn);
        shortOut.add(616, n);
        reject(shortOut);
    }
    for (unsigned index : {0u, 9u, 84u}) {
        PeerFixture f;
        f.add(616, 340)[index] = 0x100;
        reject(f);
        assert(f.soccp.state == AlorSoccp::Busy);
    }
    for (unsigned n : {0u, 1u, 2u, 3u, 5u}) {
        PeerFixture f;
        f.in[n] = n == 2 ? 13 : 0;
        reject(f);
    }
    {
        PeerFixture f;
        assert(f.soccp.prepare(f.mem));
        f.in[9] = 0x202;  // stale high between publication and the request
        f.step();
        assert(!f.rings && f.soccp.state == AlorSoccp::Lost && !f.soccp.peer.out[9]);
    }
    for (unsigned delay : {499u, 500u, 501u, 2000u}) {
        PeerFixture f;
        f.begin();
        f.soccp.peer.out[9] = 0x500;
        f.in[9] = 0x402;  // unrelated edge
        f.step();
        assert(f.soccp.state == AlorSoccp::Waiting && f.rings == 1);
        f.now += delay;
        if (delay != 2000) f.in[9] = 0x602;
        f.step();
        assert(f.soccp.state == (delay < 500 ? AlorSoccp::Attached : AlorSoccp::Timeout));
        assert(f.soccp.peer.out[9] == 0x400 && f.rings == 2);
        f.in[9] = 0x602;
        f.step();
        assert(f.rings == 2);
    }
    for (unsigned event = 0; event < 5; ++event) {
        PeerFixture f;
        f.begin();
        f.in[9] = 0x202;
        if (event == 0) f.in[4] = 1;
        if (event == 1) f.in[9] = 0x203;
        if (event == 2) f.in[9] = 0x200;
        if (event == 3) f.in[2] = 13;
        if (event == 4) f.in[1] = 1;
        f.step();
        assert(f.soccp.state == AlorSoccp::Lost && !f.soccp.peer.out[9] && f.rings == 2);
    }
}
