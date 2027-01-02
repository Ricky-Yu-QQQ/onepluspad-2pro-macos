# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Kernel recipes and cached outputs belong to one target platform."""
import argparse
import contextlib
import io
import json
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

    def local_secpart(self):
        modules = self.board / 'modules.toml'
        modules.write_text(modules.read_text().replace('../../firmware/vendor/erhai/SecParti.cfg', './stock.cfg'))
        return self.board / 'stock.cfg'

    def test_verified_secpart_precedes_firmware_cache(self):
        with patch.dict(os.environ, BOARD_DIR=str(IVY)):
            board = self.build['board_files']()
            self.assertEqual(board['SECPART'], ROOT / 'firmware/vendor/erhai/SecParti.cfg')
            self.assertEqual(self.build['digest'](board['SECPART']), board['CONFIG']['boot']['firmware']['secpart_sha256'])
            self.assertEqual(board['FIRMWARE'], ROOT / 'firmware/vendor/opd2515')
        local = self.local_secpart()
        output = self.root / 'output'
        output.mkdir()
        fd = output / 'erhai.fd'
        fd.write_bytes(b'cached')
        stamp = fd.with_suffix('.inputs.sha256')
        pc = self.build['product_cache_tools']()
        with patch.dict(os.environ, BOARD_DIR=str(self.board)):
            for remove in (True, False):
                local.write_bytes(board['SECPART'].read_bytes() if remove else b'modified')
                key = self.build['firmware_version'](False)
                if remove:
                    local.unlink()
                stamp.write_text(key)
                pc['store_tree'](pc['resolve'](self.root), 'firmware', key, [(fd.name, fd)])
                for stamped in (True, False):
                    if not stamped:
                        stamp.unlink()
                    with self.assertRaisesRegex(SystemExit, 'stock.cfg'):
                        self.build['firmware'](output, self.root)
                    self.assertEqual(fd.read_bytes(), b'cached')

    def test_menu_inputs_are_from_one_board(self):
        toml = self.board / 'board.toml'
        source = toml.read_text()
        self.local_secpart().write_bytes(b'fixture')
        stage = ROOT / 'tools/boot-stage-darwin.py'
        render = runpy.run_path(str(stage))['render_boot_board_header']
        firmware = self.build['firmware_version']

        def inputs():
            cfg = runpy.run_path(str(ROOT / 'tools/board.py'))['CONFIG']
            return render(cfg), firmware(False)

        with patch.dict(os.environ, BOARD_DIR=str(self.board)):
            text, key = inputs()
            macros = {row.split()[1]: row.split()[2] for row in text.splitlines() if row.startswith('#define')}
            self.assertEqual(macros['ERHAI_SPMI_CONFIG'], '0xc42a000UL')
            self.assertEqual(macros['ERHAI_DISPLAY_SCALE'], '0x2U')
            self.assertNotIn('ERHAI_TOUCH_TLMM', macros)
            self.assertEqual(macros['ERHAI_RAMOOPS_BASE'], '0x0ULL')
            for name in ('SDAM_PPID', 'SDAM_OFFSET', 'SDAM_STAGE_OFFSET', 'REBOOT_REASON_PPID'):
                self.assertEqual(macros['ERHAI_' + name], '0x0U')
            for value in ('0x0c400000', '0x0c4c0000', '0x0c900000'):
                toml.write_text(source.replace(value, hex(int(value, 0) + 4096)))
                changed, changed_key = inputs()
                self.assertNotEqual(text, changed)
                self.assertNotEqual(key, changed_key)
            for bad, reason in [(source.replace('0x0c42a000', '0x0c426000'), 'chnl_owner'),
                                (source + '\n[boot.stage0]\nsdam_offset = 0x50\n', 'SDAM'),
                                (source + '\n[boot.menu]\nreboot_reason_ppid = 0x71\n', 'SDAM')]:
                toml.write_text(bad)
                with self.assertRaisesRegex(ValueError, reason):
                    inputs()
                with self.assertRaisesRegex(ValueError, reason):
                    firmware(False)
            toml.write_text(source)
            overlay = self.board / 'uefi.patch'
            overlay.write_text(overlay.read_text() + '\n')
            self.assertNotEqual(key, firmware(False))
            output = self.root / 'wrong-board'
            result = subprocess.run([sys.executable, stage, output, '--esp-name', 'test', '--board-config',
                                     ROOT / 'boards/erhai/board.toml'], capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(b'BOARD_DIR', result.stderr)
            self.assertFalse(output.exists())

    def keys(self):
        return (self.build['kernel_version'](), self.build['kernel_toolchain_version'](),
                self.build['audio_tools']()['compiler_inputs']('policy'))

    def test_ivy_observer_has_no_charge_controller(self):
        write = runpy.run_path(str(ROOT / 'drivers/board/opd2515/battery/compile.py'))['write_header']
        with patch.dict(os.environ, BOARD_DIR=str(IVY)):
            board = self.build['board_files']()
            self.assertIn('battery', self.build['driver_groups']())
            self.assertTrue(self.build['board_driver_version']('battery'))
        self.assertNotIn('ErhaiPower', board['MODULES'])
        self.assertNotIn('power', board['CONFIG'])
        source, header = self.root / 'board.toml', self.root / 'ErhaiPowerBoard.h'
        cfg = board['TOML'].read_text()
        for mutation in (cfg + '\n[power]\n', cfg.replace('"qbg"', '"external"'),
                         cfg.replace('series = 1', 'series = 2')):
            source.write_text(mutation)
            with self.assertRaises(ValueError):
                write(source, header)
        for bad in ('0', '-1', '4294967296', 'true', '1.5'):
            source.write_text(cfg.replace('interval_ms = 5000', 'interval_ms = ' + bad))
            with self.assertRaises(ValueError):
                write(source, header)
        for limit in (1, 0xffffffff):
            source.write_text(cfg.replace('interval_ms = 5000', f'interval_ms = {limit}'))
            write(source, header)
            self.assertIn(f'kGaugeIntervalMs = {limit};', header.read_text())
        write(board['TOML'], header)
        self.assertIn('8000', header.read_text())
        self.assertIn('kGaugeIntervalMs = 5000;', header.read_text())

    def test_ivy_uses_the_alor_dsp_without_a_soccp_image(self):
        values = runpy.run_path(str(ROOT / 'drivers/soc/adsp/compile.py'))['board_values']
        with patch.dict(os.environ, BOARD_DIR=str(IVY)):
            board = self.build['board_files']()['CONFIG']
        expected = dict(image_base=0x9f100000, image_size=0x04b00000, dtb_base=0x9f080000, dtb_size=0x80000,
                        smem=0x81d00000, smem_size=0x200000, mutex=0x01f43000, ipcc=0x01106000, aoss=0x0c300000)
        self.assertEqual(values(board), expected)
        for key in ('soccp_base', 'soccp_size', 'soccp_sdam_offset', 'sdam_ppid'):
            with patch.dict(board['adsp'], {key: 1}), self.assertRaises(ValueError):
                values(board)

    def test_dsp_regions_and_cache_include_the_enabled_marker(self):
        values = runpy.run_path(str(ROOT / 'drivers/soc/adsp/compile.py'))['board_values']
        with patch.dict(os.environ, BOARD_DIR=str(ROOT / 'boards/erhai')):
            board = self.build['board_files']()['CONFIG']
        self.assertEqual(values(board)['sdam_ppid'], 0x71)
        with patch.dict(self.build['adsp_version'].__globals__, board=lambda: board):
            first = self.build['adsp_version']()
            board['boot']['stage0']['sdam_ppid'] = 0x72
            self.assertNotEqual(first, self.build['adsp_version']())
        for ppid in (0, -1, True, 0x1000):
            board['boot']['stage0']['sdam_ppid'] = ppid
            with self.assertRaises(ValueError):
                values(board)
        board.pop('boot')
        with self.assertRaises(ValueError):
            values(board)
        for offset in (-1, 0x100, 0.5):
            board['adsp']['soccp_sdam_offset'] = offset
            with self.assertRaises(ValueError):
                values(board)
        board['adsp'].pop('soccp_sdam_offset')
        self.assertEqual(values(board)['sdam_ppid'], 0)
        for key, invalid in (('image_base', board['adsp']['dtb_base']), ('dtb_size', 0),
                             ('image_size', 1), ('dtb_base', (1 << 64) - 4096)):
            with patch.dict(board['adsp'], {key: invalid}), self.assertRaises(ValueError):
                values(board)

    def test_gt9966_excludes_the_boot_time_nt36536_driver(self):
        write = runpy.run_path(str(ROOT / 'drivers/board/opd2515/touch/compile.py'))['write_header']
        with patch.dict(os.environ, BOARD_DIR=str(IVY)):
            board = self.build['board_files']()
        self.assertNotIn('touch', board['CONFIG'])
        self.assertNotIn('firmware', board['GROUPS']['touch'])
        cfg = board['TOML'].read_text()
        source, header = self.root / 'board.toml', self.root / 'IvyTouchBoard.h'
        for mutation in (cfg + '\n[touch]\n', cfg.replace('reset = 161', 'reset = 50'),
                         cfg.replace('reset = 161', 'reset = 205'), cfg.replace('reset = 161', 'reset = 255'),
                         cfg.replace('irq = 55', 'irq = true'), cfg.replace('clk = 50', 'clk = -1')):
            source.write_text(mutation)
            with self.assertRaises(ValueError):
                write(source, header)
            self.assertFalse(header.exists())
        source.write_text(cfg.replace('reset = 161', 'reset = 204'))
        write(source, header)
        self.assertIn(', 204};', header.read_text())

    def test_display_survey_excludes_unconfirmed_panel_and_gop(self):
        generate = runpy.run_path(str(ROOT / 'drivers/soc/display/dpu/board-header.py'))['generate']
        board = self.root / 'board.toml'
        cfg = (IVY / 'board.toml').read_text()
        board.write_text(cfg)
        header = generate(board)
        for key in ('kPanelIdentity', 'kModeSwitch', 'kLuminance', 'kBrightnessDefault'):
            self.assertNotIn(key, header)
        for field in ('identity = [[10,156]]', 'brightness = {}', 'switch = [[0x60, 0]]',
                      'stride = 6719', 'bytes = 4096', 'iova = 0xfffffffc'):
            with self.subTest(field=field):
                key = field.partition(' ')[0]
                if key in ('identity', 'brightness', 'switch'):
                    section = '[[display.panel.modes]]' if key == 'switch' else '[display.panel]'
                    mutation = cfg.replace(section, section + '\n' + field)
                else:
                    mutation = '\n'.join(field if line.startswith(key + ' = ') else line for line in cfg.splitlines())
                board.write_text(mutation)
                with self.assertRaisesRegex(ValueError, 'display.survey'):
                    generate(board)
        board.write_text(cfg)
        (self.root / 'gop.toml').touch()
        with self.assertRaisesRegex(ValueError, 'display.survey'):
            generate(board)

    def test_external_display_key_tracks_the_scanout_source(self):
        key = self.build['display_version']
        with patch.dict(os.environ, BOARD_DIR=str(self.board)):
            board = self.board / 'board.toml'
            original = key()
            board.write_text(board.read_text().replace('stride = 6720', 'stride = 6784'))
            self.assertNotEqual(key(), original)
            gop = self.board / 'gop.toml'
            gop.touch()
            with self.assertRaisesRegex(ValueError, 'display.survey'):
                key()

        erhai = self.root / 'erhai'
        shutil.copytree(ROOT / 'boards/erhai', erhai)
        with patch.dict(os.environ, BOARD_DIR=str(erhai)):
            gop = erhai / 'gop.toml'
            original = key()
            gop.write_text(gop.read_text().replace('framebuffer-stride = 13568', 'framebuffer-stride = 13632'))
            self.assertNotEqual(key(), original)

    def test_graphics_checks_chip_before_accepting_cached_products(self):
        source = self.root / 'metal'
        subprocess.run(['git', 'init', '-q', source], check=True)
        (source / 'gpu_abi.h').touch()
        header = source / 'shader_abi.h'
        out = self.root / 'out'
        (out / 'graphics/TurnipMetal.bundle').mkdir(parents=True)
        for name in ('adreno-firmware', 'erhai-metal-probe'):
            (out / 'graphics' / name).write_bytes(b'fixture')
        stamp = out / 'graphics.inputs.sha256'
        main = self.build['main']

        def invoke(board, local=True, cached=True):
            cli = ['build', 'graphics', '--board-dir', str(board), '--inputs', str(self.root), '--output', str(out)]
            with patch.dict(os.environ, BOARD_DIR=str(board)), patch.object(sys, 'argv', cli), \
                    patch.object(sys, 'platform', 'linux'), patch.dict(main.__globals__, graphics_image=self.fail):
                os.environ.pop('TURNIPMETAL_DIR', None)
                if local:
                    cli.extend(['--turnipmetal', str(source)])
                    os.environ['TURNIPMETAL_DIR'] = str(source)
                if cached:
                    stamp.write_text(self.build['graphics_version']() + '\nprebuilt')
                else:
                    stamp.unlink(missing_ok=True)
                # Only the CLI should select the sources.
                os.environ.pop('TURNIPMETAL_DIR', None)
                os.environ.pop('BOARD_DIR', None)
                main()

        erhai = ROOT / 'boards/erhai'
        invoke(erhai, local=False)
        config = self.board / 'board.toml'
        config.write_text(config.read_text().replace('sm8845', 'sm0000'))
        with self.assertRaisesRegex(SystemExit, 'No Metal target for sm0000'):
            invoke(self.board, cached=False)
        for cached in (True, False):
            with self.assertRaisesRegex(SystemExit, '--turnipmetal.*0x44030a20'):
                invoke(IVY, local=False, cached=cached)
        with self.assertRaisesRegex(SystemExit, 'shader_abi.h'):
            invoke(IVY)
        for board, other, chip, wrong in ((IVY, erhai, '0x44030a20', '0x44050001'),
                                          (erhai, IVY, '0x44050001', '0x44030a20')):
            literal = f'constexpr uint32_t chipID = {chip};\n'
            header.write_text(f'namespace shader {{\n{literal}}}\n')
            invoke(board)
            with self.assertRaisesRegex(SystemExit, f'{wrong}.*{chip}'):
                invoke(other)
            for bad in ('', literal * 2, f'/*\n{literal}*/', f'#if 0\n{literal}#endif'):
                header.write_text(bad)
                with self.assertRaisesRegex(SystemExit, 'chipID'):
                    invoke(board)

    def test_compile_only_cli(self):
        cli = [sys.executable, ROOT / 'tools/build', '--board-dir', IVY, '--output', self.root]
        inputs = ['--inputs', self.root]
        for argv, expected in [(['kernel'], '--inputs'), (['boot', *inputs], 'installer'),
                               (['collection', *inputs, '--persistent-data'], 'installer'),
                               (['firmware', *inputs, '--esp'], 'installer'), (['firmware'], '--inputs'),
                               (['prebuilt', *inputs], 'installer'), (['bundle', *inputs], 'installer'),
                               (['desktop', *inputs], 'installer'), (['graphics'], '--inputs'),
                               (['graphics', *inputs, '--esp'], 'installer'),
                               (['graphics', *inputs, '--persistent-data'], 'installer'),
                               (['hardware', '--output', ROOT], 'outside')]:
            result = subprocess.run([*cli, *argv], text=True, capture_output=True)
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertIn(expected, result.stderr.splitlines()[-1])
        subprocess.run([*cli, 'kernel', '--help'], stdout=subprocess.DEVNULL, check=True)
        main = self.build['main']
        for target, function, extra in [('kernel', 'build_kernel_fresh', ()), ('kernel-update', 'update_kernel', ()),
                                        ('firmware', 'firmware', (False,))]:
            destination = self.root / target
            cmd = ['build', target, '--board-dir', str(IVY), '--output', str(destination), '--inputs', str(self.root)]
            run = unittest.mock.Mock()
            with patch.dict(os.environ), patch.object(sys, 'platform', 'linux'), patch.object(sys, 'argv', cmd), \
                    patch.dict(main.__globals__, {function: run}):
                main()
                self.assertEqual(self.build['board_files']()['DIR'], IVY)
                run.assert_called_once_with(destination, self.root, *extra)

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

    def test_sensor_cache_keys_validate_the_generated_header_inputs(self):
        driver = self.build['sensors_version']
        agent = runpy.run_path(str(ROOT / 'tools/build-support/rotate.py'))['version']
        toml = self.board / 'board.toml'
        ivy = toml.read_text()
        erhai = (ROOT / 'boards/erhai/board.toml').read_text()

        def keys(text):
            toml.write_text(text)
            return driver(), agent()

        with patch.dict(os.environ, BOARD_DIR=str(self.board)):
            baseline = keys(ivy)
            self.assertEqual(keys(ivy.replace('[audio]', '[audio]\ncodec = "ignored"')), baseline)
            axes = keys(ivy.replace('[0, 1, 0], [-1, 0, 0]', '[0, -1, 0], [1, 0, 0]'))
            self.assertTrue(all(a != b for a, b in zip(baseline, axes)))
            old = keys(erhai)
            for token in ('smmu = 0x15000000', 'smmu_size = 0x100000'):
                changed = keys(erhai.replace(token, token + '0', 1))
                self.assertTrue(all(a != b for a, b in zip(old, changed)))
            mixed = erhai.replace('[project]', '[project]\nsoc = "sm8845"')
            for wrong in (mixed, ivy.replace('0x15000000', '0x14000000'), ivy.replace('smmu_size = 0x100000', 'smmu_size = 0'),
                          ivy.replace('[[0x1005, 0x80], [0x1045, 0x20]]', '[[0x1003, 0x80], [0x1043, 0x20]]')):
                toml.write_text(wrong)
                for key in (driver, agent):
                    with self.assertRaisesRegex(ValueError, 'Alor'):
                        key()

    def test_sensor_tables_belong_to_the_selected_soc(self):
        sensors = ROOT / 'drivers/soc/sensors'
        generate = runpy.run_path(str(sensors / 'board-header.py'))['main']
        toml = self.board / 'board.toml'
        header = self.root / 'ErhaiSensorsBoard.h'
        src = toml.read_text()
        for token in ('0x1005', '0x1045', '0x9d700000', '0x880000000', '0x15000000'):
            with self.subTest(token=token):
                toml.write_text(src.replace(token, '0'))
                with self.assertRaisesRegex(ValueError, 'Alor'):
                    generate(toml, header)
        toml.write_text(src)
        for board, other in ((toml, 'SM8750'), (ROOT / 'boards/erhai/board.toml', 'SM8845')):
            generate(board, header)
            result = subprocess.run(['cc', '-std=c11', '-fsyntax-only', f'-DXNU_SOC_{other}=1', '-I', str(self.root),
                                     '-I', str(ROOT / 'drivers/common/include'), str(sensors / 'Sm8750Sensors/SensorsPolicy.c')],
                                    capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("Sensor board does not match the kernel SoC", result.stderr)

    def test_sensor_context_field_is_one_byte(self):
        generate = runpy.run_path(str(ROOT / 'drivers/soc/sensors/board-header.py'))['main']
        toml = self.root / 'board.toml'
        header = self.root / 'ErhaiSensorsBoard.h'
        src = (ROOT / 'boards/erhai/board.toml').read_text()
        for bank in ('-1', '256', 'true'):
            toml.write_text(src.replace('context_bank = 3', 'context_bank = ' + bank))
            with self.assertRaisesRegex(ValueError, '8-bit FastRPC'):
                generate(toml, header)
        toml.write_text(src)
        generate(toml, header)
        self.assertIn('#define PS_CONTEXT_BANK 3u', header.read_text())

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

    def test_driver_target_is_object_only(self):
        cmd = ['build', 'drivers', '--board-dir', str(IVY), '--inputs', str(self.root), '--output', str(self.root)]
        main = self.build['main']
        for cached in (True, False):
            driver_build, kernel_build = unittest.mock.Mock(), unittest.mock.Mock()
            no_link = unittest.mock.Mock(side_effect=AssertionError('link or package'))
            if cached:
                with patch.dict(os.environ, BOARD_DIR=str(IVY)):
                    self.stamp.write_text(self.build['kernel_version']())
            else:
                self.kernel.unlink()
            with patch.dict(os.environ), patch.object(sys, 'platform', 'linux'), patch.object(sys, 'argv', cmd), \
                    patch.dict(main.__globals__, dict(ensure_driver_groups=driver_build, build_kernel_fresh=kernel_build,
                                                     collection=no_link, firmware=no_link)), \
                    contextlib.redirect_stdout(io.StringIO()) as message:
                main()
            self.assertEqual(kernel_build.call_count, int(not cached))
            self.assertIn(str(self.root / 'native-kexts'), message.getvalue())
            driver_build.assert_called_once()
            output, inputs, groups, versions = driver_build.call_args.args
            self.assertEqual((output, inputs), (self.root, self.root))
            self.assertEqual(groups, versions)
            self.assertTrue({'thermal', 'policy', 'storage', 'gpu', 'display', 'input', 'touch', 'adsp'} <= set(versions))
            self.assertTrue(all(len(digest) == 64 for digest in versions.values()))

    def test_read_only_link_uses_providers_before_consumers(self):
        main = self.build['main']
        cmd = ['build', 'collection', '--board-dir', str(IVY), '--inputs', str(self.root), '--output', str(self.root)]
        link = unittest.mock.Mock()
        forbidden = unittest.mock.Mock(side_effect=AssertionError('unexpected rebuild or packaging'))
        with patch.dict(os.environ, BOARD_DIR=str(IVY)), patch.object(sys, 'platform', 'linux'), patch.object(sys, 'argv', cmd), \
                patch.dict(main.__globals__, dict(collection=link, build_kernel_fresh=forbidden, firmware=forbidden)):
            self.stamp.write_text(self.build['kernel_version']())
            main()
            modules = self.build['board_files']()['MODULES']
            for provider, consumer in [('ARMPlatformStandIn', 'Sm8750Gpu'), ('Sm8750Gpu', 'Sm8750Thermal'),
                                       ('Sm8750Thermal', 'NativeUfs'), ('NativeUfs', 'NativeRamBlock'),
                                       ('NativeGopDisplay', 'Sm8750Dpu'), ('Sm8750Dpu', 'ErhaiButtons'),
                                       ('ErhaiButtons', 'IvyTouchPins'), ('IvyTouchPins', 'Sm8750Dwc3'),
                                       ('Sm8750Dwc3', 'ErhaiAdsp'), ('NativeUfs', 'ErhaiAdsp'),
                                       ('ErhaiAdsp', 'IvyBattery'), ('IvyBattery', 'Sm8750Policy')]:
                self.assertLess(modules.index(provider), modules.index(consumer))
            self.assertNotIn('ErhaiBootMailbox', modules)
        link.assert_called_once_with(self.root, self.root, False)

    def test_usb_manifest_rejects_partial_host_or_alor_host_before_filtering(self):
        names = ['Sm8750Dwc3', 'Sm8750UsbHost', 'Sm8750UsbHostStackA2', 'Sm8750XhciHost']
        manifest = self.board / 'modules.toml'
        original = manifest.read_text()
        with patch.dict(os.environ, BOARD_DIR=str(self.board)):
            for mask in range(2, 16):
                modules = ', '.join(f'"{name}"' for i, name in enumerate(names) if mask & 1 << i)
                manifest.write_text(original.replace('"Sm8750Dwc3"', modules))
                with self.subTest(mask=mask), self.assertRaisesRegex(ValueError, 'USB host|DWC3 survey'):
                    self.build['driver_groups']()

    def test_usb_device_does_not_build_host_or_match_a_keyboard_on_ivy(self):
        keys = []
        for board, host in [(IVY, False), (ROOT / 'boards/erhai', True)]:
            with patch.dict(os.environ, BOARD_DIR=str(board)):
                self.assertIn('usb', self.build['driver_groups']())
                keys.append(self.build['usb_version']())
                artifacts = self.build['_driver_artifacts'](self.root, 'usb')
                files = {path.name for _, path in artifacts}
                expected = {'Sm8750Dwc3', 'Sm8750Dwc3.json'}
                if host:
                    expected.update({'Sm8750UsbHost', 'Sm8750XhciHost', 'Sm8750UsbHost.json',
                                     'Sm8750XhciHost.json', 'Sm8750UsbHostStackA2.json'})
                self.assertEqual(files, expected)
                usb = runpy.run_path(str(ROOT / 'tools/build-support/drivers.py'))['usb_driver']
            build = usb.__globals__['compile_driver']
            stage = self.root / board.name
            stage.mkdir()
            compile_sources = unittest.mock.Mock()
            host_build = unittest.mock.Mock()
            with patch.dict(usb.__globals__, INCLUDE=stage, MACOS_SDK=stage / 'absent',
                            stage_common_headers=unittest.mock.Mock(), _compile_objects=compile_sources,
                            compile_driver=lambda *a, **kw: build(*a, **kw, destination=stage), usb_host=host_build):
                usb()
            self.assertEqual(host_build.call_count, int(host))
            spec = json.loads((stage / 'Sm8750Dwc3.json').read_text())
            self.assertIn('Sm8750Dwc3', spec['personalities'])
            self.assertEqual('Sm8750UsbHIDEventDriver' in spec['personalities'], host)
            self.assertEqual(spec['personalities']['Sm8750Dwc3']['IOProviderClass'], 'IOPlatformExpertDevice')
            sources = [p.name for p in compile_sources.call_args.args[1]]
            self.assertEqual(sources, ['Sm8750Dwc3.cpp'] + (['Sm8750UsbNet.cpp'] if host else []) + ['NativeKextGlue.cpp'])
            for key in ('vtable', 'extra_vtables'):
                self.assertEqual(key in spec, host)
            for library in ('IOHIDFamily', 'IONetworkingFamily'):
                self.assertEqual('com.apple.iokit.' + library in spec['libraries'], host)
        self.assertNotEqual(*keys)

    def test_partial_driver_cache_keeps_desktop_abi_for_radio_and_usb(self):
        prepare = self.build['ensure_driver_compile_env']
        for missing in (['policy', 'thermal'], ['storage'], ['gpu'], ['thermal', 'storage', 'policy', 'gpu'],
                        ['usb'], ['wifi'], ['display'], ['thermal', 'usb'], ['storage', 'display'], ['gpu', 'usb']):
            abi = unittest.mock.Mock()
            with patch.dict(prepare.__globals__, dict(ensure_kernel_sdk=unittest.mock.Mock(),
                            ensure_mac_sdk=unittest.mock.Mock(), ensure_display_abi=abi)):
                prepare(self.root, self.root, missing)
            if 'usb' in missing or 'wifi' in missing or 'display' in missing:
                abi.assert_called_once_with(self.root, self.root, need_header=True)
            else:
                abi.assert_not_called()

    def test_shared_header_staging_does_not_reuse_other_boards_radio(self):
        include = self.root / 'include'
        wifi = include / 'ErhaiWifiBoard.h'
        for board in (ROOT / 'boards/erhai', self.board, ROOT / 'boards/erhai'):
            with patch.dict(os.environ, BOARD_DIR=str(board)):
                stage = runpy.run_path(str(ROOT / 'tools/build-support/drivers.py'))['stage_common_headers']
                with patch.dict(stage.__globals__, INCLUDE=include):
                    stage()
                self.assertTrue((include / 'FrameTrace.h').is_file())
                self.assertEqual(wifi.is_file(), board != self.board)

    def test_kernel_refuses_missing_or_mismatched_stamp(self):
        dispatch = self.build['_dispatch']
        with patch.dict(os.environ, BOARD_DIR=str(ROOT / 'boards/erhai')):
            stamp = self.build['kernel_version']()
        with patch.dict(os.environ, BOARD_DIR=str(IVY)):
            for target in ('kernel', 'drivers', 'collection'):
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


class InterruptedBuild(unittest.TestCase):
    def setUp(self):
        out = tempfile.TemporaryDirectory()
        self.addCleanup(out.cleanup)
        self.root = Path(out.name).resolve()
        self.kdir = self.root / 'builder/out/k27'
        self.kdir.mkdir(parents=True)
        self.macho = self.kdir / 'kernel.macho'
        self.macho.write_bytes(b'A')
        self.kstamps = [self.kdir / f'kernel.{k}.sha256' for k in ('inputs', 'local-sdk', 'toolchain')]
        for stamp in self.kstamps:
            stamp.write_text('A')
        self.cache = dict(resolve=lambda _: self.root, store_tree=unittest.mock.Mock(), restore_tree=lambda *a, **kw: None)
        self.build = runpy.run_path(str(ROOT / 'tools/build'))['ensure_driver_groups'].__globals__
        self.build.update(product_cache_tools=lambda: self.cache, kernel_version=lambda: 'B',
                          ensure_driver_compile_env=lambda *a: None, container_image=lambda *a: 'image')

    def driver(self, group, value):
        for _, path in self.build['_driver_artifacts'](self.root, group):
            if path.suffix != '.json':
                path.mkdir(parents=True, exist_ok=True)
                path /= 'test.o'
            path.write_text(value)

    def test_failure_after_first_group_then_switch_back(self):
        groups = ('gpu', 'adsp')
        versions = dict.fromkeys(groups, 'A')
        for group in groups:
            self.driver(group, 'A')
            self.build['_driver_stamp'](self.root, group).write_text('A')
        history = []

        def compile_group(output, inputs, image, script, *args, **kwargs):
            group = 'gpu' if script == 'drivers.py' else 'adsp'
            history.append(group)
            if group == 'adsp' and versions[group] == 'B':
                raise OSError('late failure')
            self.driver(group, versions[group])

        self.build.update(in_container=compile_group, turnipmetal_source=lambda *a: self.root)
        ensure = self.build['ensure_driver_groups']
        ensure(self.root, self.root, groups, versions)
        self.assertEqual(history, [])
        versions.update(dict.fromkeys(groups, 'B'))
        with self.assertRaisesRegex(OSError, 'late failure'):
            ensure(self.root, self.root, groups, versions)
        obj = self.root / 'native-kexts/Sm8750Gpu/test.o'
        self.assertEqual(obj.read_text(), 'B')
        versions.update(dict.fromkeys(groups, 'A'))
        ensure(self.root, self.root, groups, versions)
        self.assertEqual(obj.read_text(), 'A')
        ensure(self.root, self.root, groups, versions)
        self.assertEqual(history, ['gpu', 'adsp', 'gpu', 'adsp'])

    def test_partial_storage_restore_invalidates_both_modes(self):
        self.driver('storage', 'A')
        stamps = [self.build['_driver_stamp'](self.root, 'storage', p) for p in (False, True)]
        for stamp in stamps:
            stamp.parent.mkdir(exist_ok=True)
            stamp.write_text('A')

        def partial(root, category, key, items):
            (items[0][1] / 'test.o').write_text('B')
            raise OSError('partial')

        self.cache['restore_tree'] = partial
        with self.assertRaisesRegex(OSError, 'partial'):
            self.build['ensure_driver_groups'](self.root, self.root, ('storage',), {'storage': 'B'}, True)
        self.assertFalse(any(stamp.exists() for stamp in stamps))

    def test_sdk_sync_interrupted(self):
        self.cache['restore_tree'] = lambda *a, **kw: {}
        self.build.update(checkout=lambda *a: None, _sync_xnu_headers=unittest.mock.Mock(side_effect=OSError))
        with self.assertRaises(OSError):
            self.build['ensure_kernel_sdk'](self.root, self.root)
        self.assertFalse(self.kstamps[1].exists())
        self.assertFalse(self.kstamps[2].exists())

    def test_replace_aborted_during_cleanup(self):
        pin = self.build['PIN']['sdk']
        settings = self.root / pin['directory'] / 'SDKSettings.json'
        settings.parent.mkdir()
        settings.touch()
        self.build['digest'] = lambda _: pin['settings_sha256']
        header = self.root / 'builder/out/x12377/fakeroot/api.h'
        header.parent.mkdir(parents=True)
        header.touch()

        def interrupt(path, **kw):
            header.unlink()
            raise OSError('interrupted')

        with patch.object(shutil, 'rmtree', side_effect=interrupt), self.assertRaisesRegex(OSError, 'interrupted'):
            self.build['build_kernel_fresh'](self.root, self.root, replace=True)
        self.assertFalse(any(stamp.exists() for stamp in self.kstamps))

    def test_incremental_header_refresh_interrupted(self):
        self.build.update(restore_kernel_cache=lambda *a: False, has_local_kernel_tree=lambda _: True, run=lambda *a: None,
                          in_container=unittest.mock.Mock(side_effect=OSError))
        with patch.object(subprocess, 'check_output', side_effect=['', 'osfmk/arm64/header.h\n']), self.assertRaises(OSError):
            self.build['update_kernel'](self.root, self.root)
        self.assertFalse(any(stamp.exists() for stamp in self.kstamps))

    def test_link_failure_or_changed_kernel_never_publishes(self):
        stamp = self.root / 'kernelcollection.link-version'
        self.build.update(driver_versions=lambda: {}, collection_link_version=lambda mode, digest, drivers: digest,
                          ensure_collection_env=lambda *a: None, ensure_driver_groups=lambda *a: None)
        stamp.write_text('A')
        self.build['run'] = unittest.mock.Mock(side_effect=OSError)
        with self.assertRaises(OSError):
            self.build['collection'](self.root, self.root, False)
        self.assertFalse(stamp.exists())
        self.build.update(run=lambda *a, **kw: None, ensure_driver_groups=lambda *a: self.macho.write_bytes(b'changed'))
        with self.assertRaises(SystemExit):
            self.build['collection'](self.root, self.root, False)
        self.cache['store_tree'].assert_not_called()
        self.assertFalse(stamp.exists())

    def test_link_only_abi_never_certifies_old_header(self):
        directory = self.root / 'driver-inputs'
        directory.mkdir()
        base = directory / 'desktop_collection.bin'
        stamp = directory / '.display-abi.sha256'
        header = self.root / 'native-kexts/include/IOMobileFramebufferABI.h'
        header.parent.mkdir(parents=True)
        header.write_text('A')
        stamp.write_text('A')
        base.write_text('A')
        cached = self.root / 'cached-A'
        cached.hardlink_to(base)
        pin = self.build['PIN']['desktop_collection']
        local = self.root / 'apple' / pin['build'] / pin['member']
        local.parent.mkdir(parents=True)
        local.touch()

        def decompress(python, script, source, target, *args):
            self.assertEqual(script.name, 'decompress-kernelcache.py')
            target.write_text('B')

        self.build.update(display_abi_version=lambda: 'B', digest=lambda _: 'verified', run=decompress)
        member = {'file': pin['member'], 'source': pin['build'], 'sha256': 'verified'}
        ensure = self.build['ensure_display_abi']
        self.cache['restore_tree'] = unittest.mock.Mock(side_effect=OSError)
        with self.assertRaises(OSError):
            ensure(self.root, self.root)
        self.assertFalse(stamp.exists())
        self.cache['restore_tree'] = lambda *a, **kw: None
        with patch.object(self.build['tomllib'], 'loads', return_value={'member': [member]}):
            ensure(self.root, self.root, need_header=False)
        self.assertEqual((base.read_text(), stamp.read_text(), cached.read_text()), ('B', 'B', 'A'))
        self.assertFalse(header.exists())

    def test_partial_firmware_restores(self):
        self.build.update(stage0_version=lambda _: 'B', firmware_version=lambda _: 'B')
        self.cache['restore_tree'] = unittest.mock.Mock(side_effect=OSError)
        for name, entry, args in (('erhai-esp.inputs.sha256', 'build_firmware', (self.root, True)),
                                  ('.stage0-version', 'stage0', ())):
            with self.subTest(entry=entry):
                stamp = self.root / name
                stamp.write_text('A')
                with self.assertRaises(OSError):
                    self.build[entry](self.root, self.root, *args)
                self.assertFalse(stamp.exists())

    def test_kernel_restore_interrupted(self):
        (self.root / 'kernel/B').mkdir(parents=True)
        self.build['checkout'] = lambda *a: None
        self.cache.update(_verify_entry=lambda *a, **kw: {}, restore_tree=unittest.mock.Mock(side_effect=OSError))
        with self.assertRaises(OSError):
            self.build['restore_kernel_cache'](self.root, self.root, 'B')
        self.assertFalse(self.kstamps[0].exists())


if __name__ == '__main__':
    unittest.main()
