#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Ivy's built-in QBG battery. This configuration cannot select a charge controller."""
from pathlib import Path
import runpy
import sys
import tomllib


def write_header(source, target):
    config = tomllib.loads(source.read_text())
    values = config['battery']
    if config['project']['soc'] != 'sm8845' or 'power' in config or values['gauge'] != 'qbg':
        raise ValueError('Expected the SM8845 QBG observer')
    series, capacity, interval = (values[name] for name in ('series', 'capacity_mah', 'interval_ms'))
    # PowerSourceMap.h bounds the cell. IvyGauge::Work::delayMs is unsigned and zero would retry immediately.
    if (any(type(n) is not int for n in (series, capacity, interval)) or series != 1 or
            not 4000 <= capacity <= 20000 or not 0 < interval <= 0xffffffff):
        raise ValueError('Invalid single-cell gauge configuration')
    target.write_text('// SPDX-License-Identifier: BSD-2-Clause-Patent\n#pragma once\n'
                      'namespace erhaipower {\n'
                      'struct QbgCell { int series, capacityMah; };\n'
                      f'constexpr QbgCell kCell = {{{series}, {capacity}}};\n'
                      f'constexpr unsigned kGaugeIntervalMs = {interval};\n'
                      '}\n')


if __name__ == '__main__':
    if len(sys.argv) == 4 and sys.argv[1] == '--header':
        write_header(Path(sys.argv[2]), Path(sys.argv[3]))
    else:
        drivers = runpy.run_path('/project/tools/build-support/drivers.py')
        here = Path(__file__).resolve().parent
        power = drivers['DRIVERS'] / 'soc/power'
        work = Path('/build/ivy-battery')
        work.mkdir(exist_ok=True)
        write_header(drivers['BOARD']['TOML'], work / 'ErhaiPowerBoard.h')
        drivers['compile_driver'](
            'IvyBattery', [here / 'IvyBattery.cpp', power / 'PowerSource.cpp', power / 'protocol/BatteryBattmgr.c'],
            [work, power, power / 'protocol', power / 'Sm8750Power', drivers['DRIVERS'] / 'common/include'],
            ['U:TARGET_OS_OSX', 'TARGET_OS_OSX=1'], descriptor=here / 'IvyBattery.json')
