/* SPDX-License-Identifier: MIT */
/* host-test: platform/sm8750/Sm8750SocInfo.c platform/sm8750/Sm8750Tsens.c */
#include "Sm8750SocInfo.h"
#include "Sm8750Tsens.h"
#include "Adreno830Board.h"
#include "GpuInputs.h"
#include "platform/sm8845/AlorGpuTopology.h"
#include <cassert>
#include <cstdio>

namespace {
constexpr Adreno830Window tm = SM8750_GPU_WINDOW_TSENS_TM;
constexpr Adreno830Window zap = SM8750_GPU_WINDOW_ZAP;
constexpr Adreno830Window ipcc = SM8750_GPU_WINDOW_IPCC;
constexpr Adreno830Window drv = SM8750_GPU_WINDOW_RSC_DRV2;
constexpr uint32_t supported[] = SM8750_GPU_SOC_IDS;
static_assert(!SM8750_GPU_CHIP_ID && !SM8750_GPU_SOC_ID && !SM8750_GPU_SPEEDBIN_BITS);
static_assert(SM8750_GPU_IRQ_HFI == 336 && SM8750_GPU_IRQ_SMMU_GLOBAL == 706 && SM8750_GPU_SID_GMU == 5);
static_assert(tm.phys == 0xc22e000 && tm.bytes == Sm8750TsensTmBytes && SM8750_GPU_UBWC_MODE == 6);
static_assert(zap.phys == 0x9959a000 && zap.bytes == 0x2000 && ipcc.phys == 0x1106000 && drv.phys == 0x18920000);
static_assert(supported[0] == 0x2ad && supported[1] == 0x2d7);
constexpr uint32_t rawId = 0x44030a00;
static_assert(!alorTopology(0, 3).chipId && !alorTopology(rawId, 0).chipId);
static_assert(alorTopology(rawId, 1).gmemBytes == 1216 * 1024);
static_assert(alorTopology(rawId, 2).chipId == 0x44030a10);
static_assert(alorTopology(rawId, 3).chipId == 0x44030a20);
static_assert(alorTopology(rawId, 0xfffffffbu).gmemBytes == 2432 * 1024);
static_assert(alorTopology(rawId, 4).gmemBytes == 1216 * 1024);
static_assert(alorTopology(rawId, 5).gmemBytes == 2432 * 1024);
static_assert(alorTopology(rawId, 6).gmemBytes == 2432 * 1024);
static_assert(alorTopology(rawId, 3).firstSlice == 0 && alorTopology(rawId, 5).firstSlice == 0);
static_assert(alorTopology(rawId, 6).firstSlice == 1);
static_assert(!alorTopology(rawId, 7).chipId && !alorTopology(rawId, 8).chipId);
static_assert(alorTopology(0x44030a20, 3).chipId == 0x44030a20);
static_assert(alorMesaProfile(alorTopology(rawId, 3)) && alorMesaProfile(alorTopology(rawId, 5)));
static_assert(alorMesaProfile(alorTopology(rawId, 6)) && !alorMesaProfile(alorTopology(rawId, 2)));
static_assert(!alorMesaProfile(alorTopology(0x44050001, 3)) && !alorMesaProfile(alorTopology(rawId | 1, 3)));
static_assert(!alorTopology(0x44030a10, 3).chipId && !alorTopology(0x44030a20, 1).chipId);

constexpr uint32_t toc = 0x1ff000, base = 0x1000, item = base + 0x30;
uint32_t words[0x200000/4];
unsigned reads, fail;
void put(uint32_t offset, uint32_t value) { words[offset/4] = value; }

int readWord(void *, uint32_t at, uint32_t *result)
{
    assert(!(at & 3) && ((at >= toc && at < toc+0x1000) || (at >= base && at < base+0x1000)));
    if (++reads == fail) return -1;
    *result = words[at/4];
    return 0;
}

void layout(uint32_t format, uint32_t soc)
{
    put(toc, 0x434f5424);
    put(toc+4, 1);
    put(toc+8, 1);
    put(toc+32, base);
    put(toc+36, 0x1000);
    put(toc+44, 0xfffefffe);
    put(toc+48, 64);
    put(base, 0x54525024);
    put(base+4, 0xfffefffe);
    put(base+8, 0x1000);
    put(base+12, 0x180);
    put(base+16, 0x1000);
    put(base+32, (137 << 16) | 0xa5a5);
    put(base+36, 0x150);
    put(item, format);
    put(item+4, soc);
    put(item+0xb8, 0xf8);
    put(item+0xbc, 2);
    put(item+0xf8, 4);
    put(item+0xfc, 0x53000002);
    put(item+0x124, 1);
    put(item+0x128, 0x12345abc); // synthetic ID, must not be replaced by a constant
}

Sm8750SocInfoStatus probe(unsigned denied = 0)
{
    const Sm8750SocInfoIo io = {nullptr, readWord};
    Sm8750SocInfo info{};
    reads = 0;
    fail = denied;
    auto status = Sm8750SocInfoRead(&io, &info);
    if (status == Sm8750SocInfoOk) {
        assert(info.gpu_chip_id == 0x12345abc && info.id == words[(item+4)/4]);
    } else {
        assert(info.gpu_chip_id == 0);
    }
    return status;
}

uint32_t temperature(void *, uint32_t offset)
{
    assert(offset == 0xa0 + 4 * reads && reads < 8);
    return (1u << 21) | (740 + reads++);
}
} // namespace

int main()
{
    for (uint32_t id : supported) {
        for (unsigned version = 16; version <= 23; ++version) {
            layout(version, id);
            assert(probe() == Sm8750SocInfoOk);
        }
    }
    const auto count = reads;
    for (unsigned i = 1; i <= count; ++i) assert(probe(i) == Sm8750SocInfoIoError);
    const struct { uint32_t at, bad; } cases[] = {
        {0, 15}, {0, 24}, {0, 0x10010}, {0xb8, 0xc0}, {0xb8, 0xf9}, {0xb8, 0xfc},
        {0xb8, 0xfffffffc}, {0xbc, 0}, {0xbc, 18}, {0xbc, 0xffffffff}, {0xf8, 1}, {0x124, 4}, {0x128, 0}
    };
    for (auto &test : cases) {
        layout(23, 685);
        put(item + test.at, test.bad);
        assert(probe() != Sm8750SocInfoOk);
    }
    reads = 0;
    Sm8750TsensIo io = {nullptr, temperature};
    Sm8750TsensSample sample{};
    assert(Sm8750TsensReadGpu(&io, &sample) == Sm8750TsensOk);
    assert(reads == 8 && sample.hottest == 7 && sample.valid == 255 && sample.max_deci == 747);
    std::puts("PASS Alor GPU: board resources, bounded socinfo and TSENS5");
}
