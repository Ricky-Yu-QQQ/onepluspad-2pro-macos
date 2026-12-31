// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <Sm8750TlmmIrq.h>

int main()
{
    using namespace sm8750irq;
    using namespace sm8750irq::tlmm;
    using sm8750tlmm::ReservedRanges;
    static_assert(kBase == 0x0f100000 && kBytes == 0xcd000 && kStride == 4096 && kGpios == 205);
    static_assert(kSpiTlmmSummary == 208 && kTlmmWake[0].gpio == 55 && kTlmmWake[0].pdcPin == 182);
    assert(pdcSpi(182) == 506);
    assert(intrCfg(0, Trigger::falling, true) == 0x31b);

    // Additional firmware exclusions can take a pin away, never give one back.
    const uint8_t be[] = {0, 0, 0, 55, 0, 0, 0, 1};
    const uint8_t le[] = {204, 0, 0, 0, 1, 0, 0, 0};
    const uint8_t reset[] = {204, 0, 0, 0, 2, 0, 0, 0};
    ReservedRanges fdt{}, adt{};
    assert(ReservedRanges::parseDtProperty(be, sizeof be, fdt));
    assert(ReservedRanges::parseDtProperty(le, sizeof le, adt));
    assert(!ReservedRanges::parseDtProperty(reset, sizeof reset, adt));

    // qcom,gpios-reserved as published, independent of the compressed predicate.
    bool expected[205] = {};
    const unsigned pins[] = {36, 37, 38, 39, 46, 74, 75, 148, 149, 56, 58, 59, 188, 189, 190, 191, 196, 197};
    for (unsigned g : pins) expected[g] = true;
    for (unsigned g = 0; g < 205; ++g) {
        assert(reserved(g) == expected[g]);
        assert(sm8750tlmm::isReservedGpio(g) == expected[g]);
        assert(fdt.excludes(g) == (expected[g] || g == 55));
        assert(adt.excludes(g) == (expected[g] || g == 204));
    }
}
