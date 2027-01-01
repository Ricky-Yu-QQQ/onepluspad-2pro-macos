# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Use the same board-local firmware pins in desktop staging and offline input checks."""
import contextlib
import hashlib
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
TOOLS = ROOT / 'tools'
STOCK = TOOLS / 'stock-inputs.py'
SLOTS = ('gmu.bin', 'sqe.fw', 'aqe.fw', 'zap.mbn')


class StockFirmware(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.inputs = self.root / 'inputs'
        self.source = self.root / 'gpu/StockFirmware.h'
        self.source.parent.mkdir()
        self.board = self.root / 'board'
        shutil.copytree(ROOT / 'boards/opd2515', self.board)
        manifest = self.board / 'modules.toml'
        manifest.write_text(manifest.read_text().replace('../../drivers/board/opd2515', '..')
                            .replace('../../firmware/vendor/opd2515', '../vendor').replace('../../pins', '../pins'))
        env = patch.dict(os.environ, BOARD_DIR=str(self.board))
        env.start()
        self.addCleanup(env.stop)
        self.config = b'local fixture'
        toml = self.board / 'board.toml'
        pins = runpy.run_path(str(TOOLS / 'board.py'))['CONFIG']['boot']['firmware']
        toml.write_text(toml.read_text().replace(pins['secpart_sha256'], hashlib.sha256(self.config).hexdigest()))
        self.inputs.mkdir()
        self.cfg = self.inputs / 'SecParti.cfg'
        self.cfg.write_bytes(self.config)
        self.images = []
        self.rows = []
        for slot in SLOTS:
            name = 'gen80900_' + slot
            data = slot.encode()
            digest = ', '.join(hex(x) for x in hashlib.sha256(data).digest())
            self.rows.append('    {"%s", %d, {%s}},' % (name, len(data), digest))
            for parent in (self.inputs / 'firmware', self.root / 'vendor/Adreno830'):
                parent.mkdir(parents=True, exist_ok=True)
                (parent / name).write_bytes(data)
            self.images.append(self.inputs / 'firmware' / name)
        self.header(self.rows)
        self.collect = runpy.run_path(str(STOCK))['collect']
        self.desktop = runpy.run_path(str(TOOLS / 'build-support/desktop.py'))['firmware_entries']

    def header(self, rows):
        self.source.write_text('static constexpr FirmwareFile kFiles[] = {\n' + '\n'.join(rows) + '\n};\n')

    def check_inputs(self, host=None):
        with contextlib.redirect_stdout(io.StringIO()):
            self.collect(self.inputs, host)

    def test_offline_cli_defaults_and_board_selection(self):
        result = subprocess.run([sys.executable, STOCK, '--inputs', self.inputs], capture_output=True,
                                env=dict(os.environ, PATH=''), timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual([p.name for p, _ in self.desktop()], [p.name for p in self.images])
        for name, prefix in [('erhai', 'gen80000_'), ('opd2515', 'gen80900_')]:
            with patch.dict(os.environ, BOARD_DIR=str(ROOT / 'boards' / name)):
                pins = runpy.run_path(str(TOOLS / 'board.py'))['gpu_firmware']()
                self.assertEqual(list(pins), [prefix + slot for slot in SLOTS])

    def test_loader_and_graphics_key_follow_board_names(self):
        def build():
            with patch.dict(os.environ, MACOS_SDK='/macos-sdk'):
                main = runpy.run_path(str(TOOLS / 'build-support/graphics.py'))['main']
                commands = []
                with patch.dict(main.__globals__, run=lambda *args: commands.append(args)):
                    main()
                flags = [a for a in commands[0] if str(a).startswith('-DADRENO_NAMES=')]
                key = runpy.run_path(str(TOOLS / 'build'))['graphics_version']()
                return flags, key

        keys = set()
        for name, prefix in [('erhai', 'gen80000_'), ('opd2515', 'gen80900_')]:
            with patch.dict(os.environ, BOARD_DIR=str(ROOT / 'boards' / name)):
                flags, key = build()
                self.assertEqual(flags, ['-DADRENO_NAMES=' + ','.join(f'"{prefix}{s}"' for s in SLOTS)])
                keys.add(key)
        self.assertEqual(len(keys), 2)
        self.assertIn(build()[1], keys)
        self.header([row.replace('gen80900', 'other') for row in self.rows])
        with self.assertRaisesRegex(ValueError, 'gen80900'):
            build()

    def test_other_gpu_quartet_rejected_even_when_internally_consistent(self):
        # Both complete fixture sets are present, with matching sizes and digests.
        for image in self.images:
            for folder in (image.parent, self.root / 'vendor/Adreno830'):
                (folder / image.name.replace('gen80900', 'gen80000')).write_bytes(image.read_bytes())
        config = self.board / 'board.toml'
        original = config.read_text()
        out = self.root / 'out'
        (out / 'graphics/TurnipMetal.bundle').mkdir(parents=True)
        for helper in ('adreno-firmware', 'erhai-metal-probe'):
            (out / 'graphics' / helper).write_bytes(b'fixture')
        for soc, chip, right, wrong in [('sm8845', '0x44030a20', 'gen80900', 'gen80000'),
                                        ('sm8750', '0x44050001', 'gen80000', 'gen80900')]:
            config.write_text(original.replace('sm8845', soc))
            self.collect = runpy.run_path(str(STOCK))['collect']
            (self.root / 'shader_abi.h').write_text(f'constexpr uint32_t chipID = {chip};\n')
            self.header([row.replace('gen80900', right) for row in self.rows])
            self.check_inputs()
            self.assertEqual(len(list(self.desktop())), 4)
            with patch.dict(os.environ, MACOS_SDK='/macos-sdk'):
                program = runpy.run_path(str(TOOLS / 'build-support/graphics.py'))['main']
            build = runpy.run_path(str(TOOLS / 'build'))

            def metal():
                return {'LOCAL': str(self.root), 'version': lambda: 'fixture'}

            with patch.dict(build['graphics'].__globals__, turnipmetal=metal, graphics_image=self.fail):
                stamp = out / 'graphics.inputs.sha256'
                stamp.write_text(build['graphics_version']() + '\nprebuilt')
                build['graphics'](out, self.inputs)
                self.header([row.replace('gen80900', wrong) for row in self.rows])
                with self.assertRaisesRegex(ValueError, right):
                    build['graphics'](out, self.inputs)
            with self.assertRaisesRegex(ValueError, right):
                list(self.desktop())
            with patch.dict(program.__globals__, run=self.fail), self.assertRaisesRegex(ValueError, right):
                program()
            with patch('subprocess.check_output', side_effect=AssertionError('unexpected device call')), \
                    self.assertRaisesRegex(ValueError, right):
                self.check_inputs(host='unused')

    def test_both_paths_reject_partial_or_inconsistent_pins(self):
        g, s, a, z = self.rows
        for rows in ([g, s, a], [g, s, s, z], [g, a, s, z], [g, s, a, z, g],
                     [g, s, a, z.replace('7, {', '8, {')], [g.rstrip(','), s, a, z],
                     [g, s, a, z.rsplit(', ', 1)[0] + '}},'], [g, s, a, z.replace('80900', '80000')]):
            with self.subTest(rows=rows):
                self.header(rows)
                with self.assertRaises(ValueError):
                    self.check_inputs()
                with self.assertRaises(ValueError):
                    list(self.desktop())

    def test_missing_and_modified_inputs_never_connect_implicitly(self):
        with patch('subprocess.check_output', side_effect=AssertionError('unexpected device call')):
            for file in self.images + [self.cfg]:
                original = file.read_bytes()
                file.unlink()
                with self.assertRaisesRegex(ValueError, file.name):
                    self.check_inputs()
                file.write_bytes(bytes(len(original)))
                with self.assertRaisesRegex(ValueError, file.name):
                    self.check_inputs()
                file.write_bytes(original)
        with self.assertRaisesRegex(ValueError, 'outside'):
            self.collect(ROOT, None)

    def test_secpart_is_only_repaired_from_a_matching_member(self):
        (self.inputs / 'uefi.img').write_bytes(b'bad')
        with patch.dict(self.collect.__globals__, secpart=lambda _: self.fail('valid cache reparsed')):
            self.check_inputs()
        self.cfg.write_bytes(b'corrupt')
        with self.assertRaisesRegex(ValueError, 'SecParti'):
            self.check_inputs()
        with patch.dict(self.collect.__globals__, secpart=lambda _: b'unexpected'):
            with self.assertRaisesRegex(ValueError, 'SecParti'):
                self.check_inputs()
            self.assertEqual(self.cfg.read_bytes(), b'corrupt')
        with patch.dict(self.collect.__globals__, secpart=lambda _: self.config):
            self.check_inputs()
        self.assertEqual(self.cfg.read_bytes(), self.config)


if __name__ == '__main__':
    unittest.main()
