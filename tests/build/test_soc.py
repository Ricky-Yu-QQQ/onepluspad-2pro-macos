# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Kernel recipes and cached outputs belong to one target platform."""
import argparse
import contextlib
import io
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
IVY = ROOT / 'boards/opd2515'


class PlatformBuild(unittest.TestCase):
    def setUp(self):
        out = tempfile.TemporaryDirectory()
        self.addCleanup(out.cleanup)
        self.root = Path(out.name).resolve()
        self.board = self.root / 'board'
        shutil.copytree(IVY, self.board)
        self.build = runpy.run_path(str(ROOT / 'tools/build'))
        self.kernel = self.root / 'builder/out/k27/kernel.macho'
        self.kernel.parent.mkdir(parents=True)
        self.kernel.write_bytes(b'other build')
        self.stamp = self.kernel.with_name('kernel.inputs.sha256')

    def keys(self):
        return (self.build['kernel_version'](), self.build['kernel_toolchain_version'](),
                self.build['audio_tools']()['compiler_inputs']('policy'))

    def test_compile_only_cli(self):
        cli = [sys.executable, ROOT / 'tools/build', '--board-dir', IVY, '--output', self.root]
        inputs = ['--inputs', self.root]
        for argv, expected in [(['kernel'], '--inputs'), (['boot', *inputs], 'installer'),
                               (['prebuilt', *inputs], 'installer'), (['bundle', *inputs], 'installer'),
                               (['hardware', '--output', ROOT], 'outside')]:
            result = subprocess.run([*cli, *argv], text=True, capture_output=True)
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertIn(expected, result.stderr)
        subprocess.run([*cli, 'kernel', '--help'], stdout=subprocess.DEVNULL, check=True)
        main = self.build['main']
        for target, function in [('kernel', 'build_kernel_fresh'), ('kernel-update', 'update_kernel')]:
            destination = self.root / target
            cmd = ['build', target, '--board-dir', str(IVY), '--output', str(destination), '--inputs', str(self.root)]
            run = unittest.mock.Mock()
            with patch.dict(os.environ), patch.object(sys, 'platform', 'linux'), patch.object(sys, 'argv', cmd), \
                    patch.dict(main.__globals__, {function: run}):
                main()
                self.assertEqual(self.build['board_files']()['DIR'], IVY)
                run.assert_called_once_with(destination, self.root)

    def test_same_sdam_different_soc(self):
        with patch.dict(os.environ, BOARD_DIR=str(self.board)):
            ivy = self.keys()
            args = self.build['board_files']()['kernel_flags']()
            self.assertIn('-DXNU_SOC_SM8845=1', args)
            self.assertIn('-DSM8750_SLEEP_SDAM_OFFSET=0x0', args)
            config = self.board / 'board.toml'
            config.write_text(config.read_text().replace('soc = "sm8845"', 'soc = "sm8750"'))
            same_offset = self.keys()
            for old, new in zip(ivy, same_offset):
                self.assertNotEqual(old, new)
            config.write_text(config.read_text() + '\n[sleep]\nsdam_poll_offset = 0x68\n')
            for old, new in zip(same_offset, self.keys()):
                self.assertNotEqual(old, new)
            config.write_text(config.read_text().replace('0x68', '0x82'))
            with self.assertRaisesRegex(ValueError, 'SDAM'):
                self.keys()

    def test_unknown_soc_is_not_an_erhai_kernel(self):
        config = self.board / 'board.toml'
        config.write_text(config.read_text().replace('sm8845', 'unknown'))
        with patch.dict(os.environ, BOARD_DIR=str(self.board)), self.assertRaisesRegex(ValueError, 'unknown'):
            self.keys()

    def test_in_tree_board_reaches_the_compiler_container(self):
        container = self.build['in_container']
        for directory, expected in ((IVY, ['BOARD_DIR=/project/boards/opd2515']), (ROOT / 'boards/erhai', [])):
            with patch.dict(os.environ, BOARD_DIR=str(directory)), patch.dict(container.__globals__, run=unittest.mock.Mock()):
                container(self.root, self.root, 'image', 'kernel.py')
                command = container.__globals__['run'].call_args.args
                self.assertIn(f'{ROOT}:/project:ro', command)
                self.assertEqual([s for s in command if str(s).startswith('BOARD_DIR=')], expected)

    def test_incremental_build_requires_matching_platform(self):
        path = self.root / 'builder'
        for directory in ('toolchains/linux', 'out/k27/xnu/.git'):
            (path / directory).mkdir(parents=True)
        linked = path / 'out/x12377/build/xnu/native-obj/DEVELOPMENT_ARM64_BCM2837/mach.development.bcm2837.unstripped.noctf'
        linked.parent.mkdir(parents=True)
        linked.touch()
        with patch.dict(os.environ, BOARD_DIR=str(ROOT / 'boards/erhai')):
            self.stamp.with_name('kernel.toolchain.sha256').write_text(self.build['kernel_toolchain_version']())
            self.assertTrue(self.build['has_local_kernel_tree'](self.root))
        with patch.dict(os.environ, BOARD_DIR=str(IVY)):
            self.assertFalse(self.build['has_local_kernel_tree'](self.root))

    def test_kernel_refuses_missing_or_mismatched_stamp(self):
        dispatch = self.build['_dispatch']
        with patch.dict(os.environ, BOARD_DIR=str(ROOT / 'boards/erhai')):
            stamp = self.build['kernel_version']()
        with patch.dict(os.environ, BOARD_DIR=str(IVY)):
            for target in ('kernel', 'collection'):
                args = argparse.Namespace(target=target, persistent_data=False)
                for stale in (None, stamp):
                    self.stamp.unlink(missing_ok=True)
                    if stale:
                        self.stamp.write_text(stale)
                    with self.assertRaisesRegex(SystemExit, 'kernel-update'):
                        dispatch(args, self.root, self.root, [], 0)
                    self.assertEqual(self.kernel.read_bytes(), b'other build')
            self.stamp.write_text(self.build['kernel_version']())
            with contextlib.redirect_stdout(io.StringIO()) as message:
                dispatch(argparse.Namespace(target='kernel'), self.root, self.root, [], 0)
            self.assertIn(str(self.kernel), message.getvalue())


if __name__ == '__main__':
    unittest.main()
