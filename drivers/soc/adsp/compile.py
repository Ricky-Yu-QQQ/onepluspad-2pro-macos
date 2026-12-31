#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the audio DSP's service, which its audio, power and sensor clients share."""
from pathlib import Path
import runpy


def board_values(config):
    values = dict(config['adsp'])
    regions = []
    for name in ('image', 'dtb'):
        base, size = values[name + '_base'], values[name + '_size']
        if (type(base) is not int or type(size) is not int or min(base, size) <= 0 or
                (base | size) % 4096 or base + size > 1 << 64):
            raise ValueError(f'Invalid ADSP {name} region')
        regions.append((base, base + size))
    (_, end), (other, _) = sorted(regions)
    if end > other:
        raise ValueError('ADSP image overlaps DTB')
    if config.get('project', {}).get('soc') == 'sm8845':
        if any(key.startswith('soccp_') or key == 'sdam_ppid' for key in values):
            raise ValueError('Alor uses an early-boot SoCCP, not the Erhai loader')
        return values
    offset = values.setdefault('soccp_sdam_offset', 0)
    ppid = config.get('boot', {}).get('stage0', {}).get('sdam_ppid', 0) if offset else 0
    if (type(offset) is not int or not 0 <= offset <= 0xff or type(ppid) is not int or
            not 0 <= ppid <= 0xfff or (offset and not ppid)):
        raise ValueError('Invalid SoCCP marker or SDAM peripheral')
    values['sdam_ppid'] = ppid
    return values


def main():
    repo = Path('/project')
    here = Path(__file__).resolve().parent
    adsp = here.parent / 'power/Sm8750Power'
    common = repo / 'drivers/common'
    work = Path('/build/adsp')
    work.mkdir(exist_ok=True)
    drivers = runpy.run_path(str(repo / 'tools/build-support/drivers.py'))
    values = board_values(drivers['BOARD']['CONFIG'])
    (work / 'ErhaiAdspBoard.h').write_text('\n'.join([
        '// SPDX-License-Identifier: BSD-2-Clause-Patent',
        '// Generated from board.toml [adsp] and optional SDAM marker.',
        '#pragma once',
        *(f'#define ERHAI_ADSP_{key.upper()} {value:#x}ULL' for key, value in values.items()),
        '']))
    sources = ['Sm8750Adsp.cpp', 'Sm8750AdspFirmware.c', 'QcomGlink.c', 'QcomQmp.c', 'QcomSmem.c', 'QcomSmp2p.c',
               'Sm8750Qrtr.c', 'QcomQrtr.c', 'QrtrPorts.c']
    drivers['compile_driver']('ErhaiAdsp', [here / 'ErhaiAdsp.cpp', *(adsp / n for n in sources), common / 'fat/FatVolume.c',
                                            common / 'mdt/QcomMdt.c', common / 'scm/Sm8750Scm.c'],
                              [adsp, work, drivers['INCLUDE']], descriptor=here / 'ErhaiAdsp.json')


if __name__ == '__main__':
    main()
