// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "CmdDb.h"

// Alor asks both LPI rails for RPMH_REGULATOR_LEVEL_NOM during ADSP startup.
// cmd-db reports corner values. RPMh accepts the index of the first sufficient level.
inline bool adspStartLevel(const Sm8750CmdDbArc &arc, uint32_t &level)
{
    if (!arc.count || arc.count > Sm8750CmdDbMaxLevels) return false;
#if defined(XNU_SOC_SM8845)
    return sm8750_cmd_db_level(&arc, 256, &level) == Sm8750CmdDbOk;
#else
    level = arc.count - 1;
    return true;
#endif
}
