#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the suspend arm/disarm functions unchanged against the host PMIC fixture."""
from pathlib import Path
import re
import sys

source = Path(sys.argv[1]).read_text()
for name in ('rtc_read_raw', 'qpnpint_config_edge_rising', 'qpnpint_unmask', 'qpnpint_mask_clear',
             'rtc_alarm_disarm', 'rtc_alarm_next', 'pdc_arm_s2idle', 'pdc_disarm_s2idle'):
    [function] = re.findall(rf'^static (?:int|bool|void)\nsm8750_{name}\([^\n]*\)\n\{{.*?^\}}$', source, re.M | re.S)
    print(function)
