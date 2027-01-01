// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPD2515 CN01 16.0.8.310 A.32, file-backed preflight only. No PAS call, memory mapping or live UFS access.
#pragma once
#include "FatVolume.h"
#include "QcomMdt.h"
#include "WifiSha256.h"

namespace ivy::wlan {

// alor.dtsi:1578 and alor-reserved-memory.dtsi:172–179. Camera RAM starts immediately after WPSS.
// This buffer is ordinary scratch RAM, off stack and disjoint from the immutable input stream.
struct Wpss {
    static constexpr uint32_t base = 0x99f00000;
    uint8_t memory[0x1900000];
    uint8_t metadata[4844];  // image/wcn7750/wpss.mdt = .b00 + .b12
    QcomMdtImage mdt;

    enum class Result { Invalid, ReadError, Mismatch, Stock };
    // Input is sm8750_fw_open("wcn7750/wpss")'s joined stream. Discard all output on failure.
    Result stage(QcomMdtRead read, void *context, uint64_t bytes) {
        if (qcom_mdt_parse(&mdt, bytes, read, context) || mdt.elf64 || !mdt.relocatable ||
            mdt.min_address != base || qcom_mdt_span(&mdt) > sizeof memory ||
            qcom_mdt_metadata_size(&mdt) != sizeof metadata) return Result::Invalid;
        if (qcom_mdt_metadata(&mdt, read, context, metadata, sizeof metadata)) return Result::ReadError;
        __builtin_memset(memory, 0, sizeof memory);
        uint64_t end = 0;
        for (unsigned i = 0; i < mdt.count; ++i) {
            const auto &s = mdt.segment[i];
            if (!s.load) continue;
            uint64_t at;
            if (qcom_mdt_place(&mdt, i, base, sizeof memory, &at) || at < end) return Result::Invalid;
            if (s.file_size && read(context, s.file_offset, memory + at, s.file_size)) return Result::ReadError;
            end = at + s.memory_size;
        }
        // SHA-256 over stock .mdt followed by the full zero-initialized extent with load bytes at p_paddr - base.
        // This identifies a known build. Only the device's PAS can authenticate the image.
        static constexpr uint8_t stock[] = {
            0xc0,0xd1,0x2c,0xf3,0xf4,0x40,0x27,0xbe,0x08,0xd7,0x1e,0x9f,0xe7,0x0f,0x6b,0x43,
            0x96,0xd9,0xbd,0xf5,0x7f,0x63,0x26,0xfb,0xb4,0xce,0x0f,0x27,0x4e,0x57,0x40,0x2b
        };
        sm8750wifi::Sha256 hash;
        uint8_t digest[32];
        sm8750wifi::sha256Update(hash, metadata, sizeof metadata);
        sm8750wifi::sha256Update(hash, memory, sizeof memory);
        sm8750wifi::sha256Final(hash, digest);
        return sm8750wifi::sha256Same(digest, stock) ? Result::Stock : Result::Mismatch;
    }
};

// alor-wcn7750.dtsi:143 and OPPO ICNSS2 main.c:94,1454–1490,6267–6269,6756, qmi.c:839–842,894–896,1206–1222.
// A.32 modem FAT file names and byte counts. These checks select files, they do not authenticate their contents.
struct Files {
    static constexpr uint32_t phyBytes = 283276, auxBytes = 53672;
    FatFile regdb, bdf, phy, aux, trace;

    bool open(FatVolume &volume, uint32_t board, bool needsAux) {
        *this = {};
        // Only the explicit .eXX files present on this volume. Never substitute a region, a .bXX or a default.
        if (!board || board > 0x25 || board == 0x1e) return false;
        constexpr char hex[] = "0123456789abcdef";
        char path[] = "image/wcn7750/bdwlan.e00";
        path[sizeof path - 3] = hex[board >> 4];
        path[sizeof path - 2] = hex[board & 15];
        Files files{};
        const auto file = [&](const char *name, FatFile &f, uint32_t bytes, bool optional = false) {
            const int rc = fat_open(&volume, name, &f);
            if (optional && rc == FatNotFound) return true;
            return !rc && !f.directory && f.size == bytes;
        };
        if (!file(path, files.bdf, 125420) ||
            !file("image/wcn7750/regdb.bin", files.regdb, 24278, true) ||
            !file("image/wcn7750/phy_ucode.elf", files.phy, phyBytes) ||
            (needsAux && !file("image/wcn7750/aux_ucode.elf", files.aux, auxBytes)) ||
            // Non-debug ICNSS2 qmi.c:55–65,1536–1550. No debug config fallback.
            !file("image/wcn7750/qdss_trace_config_perf_v1.cfg", files.trace, 4702, true)) return false;
        *this = files;
        return true;
    }
};

}  // namespace ivy::wlan
