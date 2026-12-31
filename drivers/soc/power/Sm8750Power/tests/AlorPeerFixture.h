// SPDX-License-Identifier: BSD-2-Clause-Patent
// One v12 AP/19 partition and a pre-booted peer. All addresses here are offsets in a test buffer.
#pragma once
#include <cassert>
#include "AlorSoccp.h"

struct PeerFixture {
    static constexpr unsigned base = 0x1000, toc = 0x11000;
    uint32_t ram[(toc + 0x1000) / 4] = {};
    QcomSmem mem = {reinterpret_cast<uint8_t *>(ram), sizeof ram};
    QcomSmemPartition part = {};
    AlorSoccp soccp = {};
    volatile uint32_t *in;
    uint64_t now = 100;
    unsigned rings = 0;

    PeerFixture(uint32_t version = 2, unsigned bytes = 340) {
        auto *t = ram + toc / 4;
        t[0] = 0x434f5424;
        t[1] = t[2] = 1;
        t[8] = base;
        t[9] = 0x10000;
        t[11] = 19u << 16;
        t[12] = 64;
        t[20] = 0x49494953;
        t[24] = 618;
        auto *p = ram + base / 4;
        p[0] = 0x54525024;
        p[1] = t[11];
        p[2] = p[4] = t[9];
        p[3] = 32;
        assert(!qcom_smem_partition(&mem, 0, 19, &part));
        in = add(617, bytes);
        if (bytes < 340) return;
        in[0] = 0x504d5324;
        in[1] = 0x100 | version;
        in[2] = 19;
        in[3] = 0x10010;
        in[5] = 0x76616c73;
        in[6] = 0x656b2d65;
        in[7] = 0x6c656e72;
        in[9] = 2;
    }

    volatile uint32_t *add(unsigned id, unsigned bytes) {
        assert(!qcom_smem_alloc(&mem, &part, id, bytes));
        auto *result = qcom_smem_words(&mem, &part, id, bytes);
        assert(result);
        return result;
    }

    void step() { soccp.step([this] { return now; }, [this] { ++rings; }); }
    void begin() {
        assert(soccp.prepare(mem));
        assert(soccp.peer.out[9] == 0 && soccp.peer.out[1] == in[1]);
        step();
        assert(soccp.state == AlorSoccp::Waiting && rings == 1 && soccp.peer.out[9] == 0x100);
    }
    void attach() {
        begin();
        in[9] = 0x202;
        now += 499;
        step();
        assert(soccp.state == AlorSoccp::Attached && rings == 2 && !soccp.peer.out[9]);
    }
};
