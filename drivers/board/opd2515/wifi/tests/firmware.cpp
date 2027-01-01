// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "IvyWpss.h"
#include <cassert>
#include <cstring>
#include <initializer_list>

using namespace ivy::wlan;
using Result = Wpss::Result;

static void put(uint8_t *p, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) p[i] = uint8_t(v >> (i * 8));
}

struct Input {
    uint8_t data[8192]{};
    unsigned reads = 0, fail = 0;
    static int read(void *arg, uint64_t pos, void *out, size_t n) {
        auto &f = *static_cast<Input *>(arg);
        assert(n && pos <= sizeof f.data && n <= sizeof f.data - pos);
        if (++f.reads == f.fail) return -1;
        memcpy(out, f.data + pos, n);
        return 0;
    }
};

static void image() {
    static Wpss stage;
    Input f;
    auto *e = f.data;
    memcpy(e, "\177ELF\1\1", 6);
    put(e + 28, 52);
    put(e + 42, 32 | (4 << 16));
    auto *first = e + 52, *code = first + 32, *bss = code + 32, *hash = bss + 32;
    put(first + 16, 180);
    put(code, 1);
    put(code + 4, 200);
    put(code + 12, Wpss::base);
    put(code + 16, 2);
    put(code + 20, 4096);
    put(code + 24, QCOM_MDT_RELOCATABLE);
    put(bss, 1);
    put(bss + 12, Wpss::base + 8192);
    put(bss + 20, sizeof stage.memory - 8192);
    put(hash + 4, 300);
    put(hash + 16, 4844 - 180);
    put(hash + 24, QCOM_MDT_TYPE_HASH);
    e[200] = 42;
    e[201] = 17;
    e[300] = 55;
    e[300 + 4844 - 181] = 71;
    const auto load = [&] {
        f.reads = 0;
        return stage.stage(Input::read, &f, sizeof f.data);
    };
    memset(stage.memory, 0x99, sizeof stage.memory);
    assert(load() == Result::Mismatch);  // correctly staged, not the stock image
    assert(stage.memory[0] == 42 && stage.memory[1] == 17);
    for (size_t i = 2; i < sizeof stage.memory; ++i) assert(!stage.memory[i]);
    assert(!memcmp(stage.metadata, e, 180));
    assert(!memcmp(stage.metadata + 180, e + 300, 4844 - 180));
    const unsigned calls = f.reads;
    for (f.fail = 1; f.fail <= calls; ++f.fail) {
        const auto rc = load();
        assert((rc == Result::Invalid || rc == Result::ReadError) && f.reads == f.fail);
    }
    f.fail = 0;
    put(code + 4, sizeof f.data - 1);
    assert(load() == Result::Invalid);
    put(code + 4, 200);
    put(bss + 12, Wpss::base + 1024);
    assert(load() == Result::Invalid);
    put(bss + 12, Wpss::base + 8193);
    assert(load() == Result::Invalid && f.reads == 5);
    put(bss + 12, Wpss::base + 8192);
    put(code + 24, 0);
    assert(load() == Result::Invalid);
    put(code + 24, QCOM_MDT_RELOCATABLE);
    put(hash + 16, 0xffffffff);
    assert(load() == Result::Invalid && f.reads == 5);
    f = {};
    memcpy(e, "\177ELF\2\1", 6);
    put(e + 32, 64);
    put(e + 54, 56 | (3 << 16));
    put(e + 64 + 32, 232);
    put(e + 120, 1);
    put(e + 124, QCOM_MDT_RELOCATABLE);
    put(e + 120 + 24, Wpss::base);
    put(e + 120 + 40, 4096);
    put(e + 176 + 4, QCOM_MDT_TYPE_HASH);
    put(e + 176 + 32, 4844 - 232);
    assert(load() == Result::Invalid && f.reads == 4);
}

static void files() {
    // Three directory blocks, using FatVolume's real name matcher. No file data is needed for open().
    Input f;
    FatVolume v{};
    v.read = Input::read;
    v.context = &f;
    v.size = sizeof f.data;
    v.root_entries = 16;
    v.data_offset = v.cluster_bytes = 512;
    v.clusters = 12;
    const auto entry = [&](unsigned at, const char *name, unsigned cluster, uint32_t bytes) {
        auto *p = f.data + at;
        memcpy(p, name, 11);
        p[11] = bytes ? 0 : 16;
        p[26] = uint8_t(cluster);
        put(p + 28, bytes);
        return p;
    };
    entry(0, "IMAGE      ", 2, 0);
    entry(512, "WCN7750    ", 3, 0);
    auto *bdf = entry(1024, "BDWLAN  E1F", 4, 125420);
    entry(1056, "BDWLAN  B1F", 5, 123600);
    auto *reg = entry(1088, "REGDB   BIN", 6, 24278);
    const auto longName = [&](unsigned at, const char *name, const char *alias, unsigned cluster, uint32_t size) {
        auto *longEntry = f.data + at;
        longEntry[0] = 0x41;
        longEntry[11] = 15;
        const unsigned pos[] = {1,3,5,7,9,14,16,18,20,22,24,28,30};
        for (unsigned i = 0; i < 13; ++i) longEntry[pos[i]] = name[i];
        auto &sum = longEntry[13];
        for (unsigned i = 0; i < 11; ++i) sum = uint8_t((sum >> 1) + ((sum & 1) << 7) + alias[i]);
        return entry(at + 32, alias, cluster, size);
    };
    auto *phy = longName(1120, "phy_ucode.elf", "PHY_UC~1ELF", 7, 283276);
    auto *aux = longName(1184, "aux_ucode.elf", "AUX_UC~1ELF", 8, 53672);
    Files picked;
    assert(picked.open(v, 31, true));
    assert(picked.bdf.first_cluster == 4 && picked.regdb.first_cluster == 6 &&
           picked.phy.first_cluster == 7 && picked.aux.first_cluster == 8);
    const auto refuse = [&](uint32_t board) {
        assert(!picked.open(v, board, true));
        assert(!picked.regdb.size && !picked.bdf.size && !picked.aux.size && !picked.phy.size);
    };
    refuse(0x1e);
    bdf[10] = 'E';
    refuse(0x1e);  // not a member of A.32 even if a misleading entry is added
    bdf[10] = 'F';
    refuse(0xff);
    refuse(0x11f);
    refuse(UINT32_MAX);
    for (auto *p : {bdf, reg, phy, aux}) {
        p[28] ^= 1;
        refuse(31);
        p[28] ^= 1;
        p[11] = 16;
        refuse(31);
        p[11] = 0;
    }
    f.fail = f.reads + 6;  // the second open reaches the directory and gets a read error
    refuse(31);
    reg[0] = 0xe5;
    assert(picked.open(v, 31, true) && !picked.regdb.size);
    aux[0] = 0xe5;
    assert(picked.open(v, 31, false) && !picked.aux.size);
    refuse(31);
    phy[0] = 0xe5;
    assert(!picked.open(v, 31, false));
    entry(1120 + 32, "PHY_UC~1ELF", 7, 283276);
    bdf[0] = 0xe5;
    assert(!picked.open(v, 31, false));
}

int main() {
    image();
    files();
}
