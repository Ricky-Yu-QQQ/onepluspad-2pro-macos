#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build the Ivy GT9966 pin survey. Do not select the NT36536 firmware path."""
from pathlib import Path
import runpy
import sys
import tomllib


def write_header(source, header):
    board = tomllib.loads(source.read_text())
    if 'touch' in board:
        raise ValueError('Ivy has no NT36536 boot menu controller')
    pins = board['touch_hbp']
    values = [pins[name] for name in ('miso', 'mosi', 'clk', 'cs', 'irq', 'reset')]
    # pinctrl-alor.c: TLMM ends at GPIO_204. The next pin is UFS_RESET.
    if any(type(v) is not int or not 0 <= v < 205 for v in values) or len(set(values)) != 6:
        raise ValueError('Expected six distinct TLMM pins')
    header.write_text('// SPDX-License-Identifier: BSD-2-Clause-Patent\n#pragma once\n'
                      'namespace ivy { constexpr unsigned pins[] = {' + ', '.join(map(str, values)) + '}; }\n')


if __name__ == '__main__':
    if len(sys.argv) == 4 and sys.argv[1] == '--header':
        write_header(Path(sys.argv[2]), Path(sys.argv[3]))
    else:
        drivers = runpy.run_path('/project/tools/build-support/drivers.py')
        here = Path(__file__).resolve().parent
        include = drivers['INCLUDE']
        include.mkdir(parents=True, exist_ok=True)
        write_header(drivers['BOARD']['TOML'], include / 'IvyTouchBoard.h')
        common = drivers['DRIVERS'] / 'common'
        drivers['compile_driver']('IvyTouchPins', [here / 'IvyTouchPins.cpp'],
                                  [include, common / 'touch', common / 'tlmm'],
                                  descriptor=here / 'IvyTouchPins.json')
