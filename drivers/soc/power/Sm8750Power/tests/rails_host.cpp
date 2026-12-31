// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include "AdspRails.h"

int main()
{
    Sm8750CmdDbArc arc{0x30000, {0, 48, 128, 256, 288, 384}, 6};
    uint32_t level = 0;
#if defined(XNU_SOC_SM8845)
    assert(adspStartLevel(arc, level) && level == 3);
    arc.vlvl[3] = 224;
    assert(adspStartLevel(arc, level) && level == 4);
    arc.count = 4;
    assert(!adspStartLevel(arc, level));
#else
    assert(adspStartLevel(arc, level) && level == 5);
#endif
    arc.count = 0;
    assert(!adspStartLevel(arc, level));
    arc.count = Sm8750CmdDbMaxLevels + 1;
    assert(!adspStartLevel(arc, level));
}
