#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the staged device without private firmware, a kernel build or any device."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import tomllib
import unittest
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import build
from verify import check_identity, trace


def compare_policy(provider, candidate, tmp):
    kit = build.DEVICE / 'package'
    for root in (provider, candidate):
        probe = (root / kit / 'Opd2515GpuProbe.cpp').read_text()
        opp = probe.split('constexpr GpuOpp kAlorGpuOpps[] = {')[1].split('};')[0]
        clocks = re.findall(r'^\s*\{\s*(\d+),', opp, re.M)
        build.require(len(clocks) == 17, 'unexpected Alor OPP table')
        (tmp / 'Alor.h').write_text('constexpr unsigned mhz[] = {0,' + ','.join(clocks) + '};\n')
        args = ['c++', '-std=c++17', '-O1', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                '-fno-sanitize-recover=all', '-I', root / kit, '-I', tmp]
        if root == candidate:
            args.append('-DPORT')
            build.run(*args, root / 'tests/coord_host_test.cpp', '-o', tmp / 'original')
            build.run(tmp / 'original')
            source = (root / kit / 'Opd2515DpuProbe.cpp').read_text()
            with (tmp / 'Flip.inc').open('w') as out:
                for output in ('dpu', 'dpout'):
                    for func in ('flip', 'flushed'):
                        start = source.index(f'bool opd2515_{output}_{func}(')
                        out.write(source[start:source.index('\n}', start) + 2] + '\n')
            build.run(*args, HERE / 'display.cpp', '-o', tmp / 'flip')
            build.run(tmp / 'flip')
            source = (root / kit / 'qcom_iris/kernel/VtHost.cpp').read_text()
            start = source.index('    if (f) {', source.index('Session::Frame *f = picture ? findFrame'))
            (tmp / 'Coded.inc').write_text(source[start:source.index('    IOFree(avcc, capacity);', start)])
        build.run(*args, HERE / 'coord.cpp', '-o', tmp / 'opd-compare')
        build.run(tmp / 'opd-compare')


class BoardTests(unittest.TestCase):
    def test_image_identity(self):
        rev = build.git(build.REPO, 'rev-parse', 'HEAD')
        info = dict(git_sha=rev[:8], release='mini-' + (build.REPO / 'VERSION').read_text().strip(),
                    build_id=rev[:8] + '-1234abcd', dirty=True)
        check_identity(info, info, rev, True)
        with self.assertRaisesRegex(ValueError, 'source revision'):
            check_identity(info, info, build.PROVIDER, True)
        for field in info:
            with self.assertRaisesRegex(ValueError, 'identities differ'):
                check_identity(info, {**info, field: None}, rev, True)
        stock = dict(info, build_id=rev[:8] + '-clean', dirty=False)
        check_identity(stock, stock, rev, False)
        with self.assertRaisesRegex(ValueError, 'source revision'):
            check_identity(stock, stock, rev, True)

    def test_isolated_build(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td).resolve()
            original, staged = (root / tree / 'work/UniXNU' for tree in ('old', 'new'))
            board = root / 'new' / build.DEVICE
            with patch.dict(os.environ, UNIXNU_OUT=str(original), UNIXNU_DEVICE='old', UNIXNU_DTB='old.dtb'):
                env = build.build_env(staged, board, build.PROVIDER)
                self.assertEqual(env['UNIXNU_OUT'], str(staged / 'out'))
                self.assertEqual(env['UNIXNU_DEVICE'], str(board))
                self.assertNotIn('UNIXNU_DTB', env)
            with patch.dict(os.environ, GIT_DIR=str(original)):
                with self.assertRaisesRegex(ValueError, 'worktree'):
                    build.git(staged, 'init')
            staged.mkdir(parents=True)
            path = staged / 'unixnu.local.toml'
            settings = '[build]\ndevice = "../../board/opd2515"\n'
            for name in ('data_ramdisk', 'owner_trust_cache', 'gpu_addon'):
                settings += f'{name} = "{build.PROFILE}/runtime/{name}"\n'
            path.write_text(settings)
            build.check_config(staged)
            for setting in ['kernel = "other"', 'out = "old"', 'kernel_args = ["other"]', 'dtb = "other"']:
                path.write_text(settings + setting + '\n')
                with self.assertRaisesRegex(ValueError, 'overrides'):
                    build.check_config(staged)
            path.write_text(settings.replace('"out/', f'"{original}/out/'))
            with self.assertRaisesRegex(ValueError, 'data_ramdisk'):
                build.check_config(staged)
            self.assertFalse(original.exists())

    def test_prepare(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td).resolve()
            target = root / 'candidate'
            saved = os.environ.get('BOARD_DIR')
            b = build.prepare(PROVIDER_DIR, target)
            self.assertEqual(saved, os.environ.get('BOARD_DIR'))
            self.assertEqual(b['DTS'].resolve(), target / build.DEVICE / 'dts/opd2515.dts')
            self.assertEqual(b['FIRMWARE'], target / 'inputs')
            manifest = tomllib.loads((b['DIR'] / 'modules.toml').read_text())
            upstream = tomllib.loads((build.REPO / 'boards/erhai/modules.toml').read_text())
            self.assertLessEqual(manifest['native'].keys(), set(upstream['modules']))
            self.assertNotIn('ErhaiKeyboard', manifest['native'])
            pairs = [tuple(row) for row in manifest['native'].values()] + list(manifest['additional'].items())
            self.assertEqual(len(pairs), len(set(pairs)))
            for obj, symbol in pairs:
                self.assertTrue(obj.endswith('.o') and symbol.startswith('_'))
            self.assertIn('BOARD_DIR=/board/board/opd2515', b['docker_args']())
            self.assertFalse((target / 'work').exists())
            before = trace(PROVIDER_DIR, target, root / 'reference')
            self.assertEqual(before, trace(target, target, root / 'consumer'))
            compare_policy(PROVIDER_DIR, target, root)
            for text in ('HoldMs = 8 + 56,', 'HoldMs = 64,\nHoldMs = 8,'):
                path = root / 'bad.h'
                path.write_text(text)
                with self.assertRaises(ValueError):
                    build.coord.literal(path, 'HoldMs')
            with self.assertRaises(FileExistsError):
                build.prepare(PROVIDER_DIR, target)
            with self.assertRaisesRegex(ValueError, 'modified'):
                build.prepare(target, root / 'dirty')
            with self.assertRaisesRegex(ValueError, 'expected'):
                build.pinned(PROVIDER_DIR, build.UNIXNU)
            with self.assertRaisesRegex(ValueError, 'outside'):
                build.prepare(PROVIDER_DIR, PROVIDER_DIR / 'nested')
            with self.assertRaisesRegex(ValueError, 'archive'):
                build.panel(dict(b, MODULES=('Sm8750Gpu',)))
            with self.assertRaisesRegex(ValueError, 'unexpected Erhai'):
                build.panel(dict(b, CONFIG=dict(b['CONFIG'], touch={})))
            # A transposed upstream projection must fail inside the real display consumer.
            header = b['DRIVERS'] / 'TouchBoard.h'
            build.change(header, [('panel_width = 1680;', 'panel_width = 2520;')])
            result = subprocess.run(['c++', '-std=c++17', '-x', 'c++', '-fsyntax-only', '-I', b['DRIVERS'], '-'],
                                    input='#include "Opd2515DisplayProto.h"\n', text=True, capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('static assertion', result.stderr)
            self.assertIn('kPanelWidthPx', result.stderr)


if __name__ == '__main__':
    PROVIDER_DIR = Path(sys.argv.pop(1)).resolve()
    unittest.main()
