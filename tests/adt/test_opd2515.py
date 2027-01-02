# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Decode the compiled Ivy DTB through the same ADT producer as the loader."""
from contextlib import redirect_stderr
import io
import os
from pathlib import Path
import runpy
import subprocess
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

from .test_cpu_topology import REPO, dt, parse_adt


class MiniHardware(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory() as tmp:
            subprocess.run([sys.executable, REPO / 'tools/build', 'hardware', '--board-dir', REPO / 'boards/opd2515',
                            '--output', tmp], check=True, stdout=subprocess.DEVNULL)
            cls.fdt = dt.read_fdt((Path(tmp) / 'opd2515.dtb').read_bytes())
            cls.adt = (Path(tmp) / 'opd2515.adt').read_bytes()
        cls.root, cls.nodes, cls.end = parse_adt(cls.adt)

    def test_identity(self):
        self.assertEqual(self.fdt.strings('compatible'), ['oppo,opd2515', 'qcom,alor'])
        self.assertEqual(self.end, len(self.adt))
        self.assertEqual(self.root['model'], b'Mac17,11\0')
        self.assertEqual(self.root['compatible'], b'K114cAP\0oppo,opd2515\0qcom,alor\0')
        self.assertEqual(self.nodes['chosen'][0]['chip-id'], struct.pack('<I', 0x6050))
        self.assertEqual(self.nodes['psci'][0]['method'], b'smc\0')

    def test_scanout_window_is_not_a_physical_gop(self):
        self.assertFalse((REPO / 'boards/opd2515/gop.toml').exists())
        self.assertNotIn(b'framebuffer-base', self.adt)
        self.assertNotIn(b'framebuffer-size', self.adt)
        self.assertNotIn(struct.pack('<QQ', 0xfc800000, 0x02b00000), self.adt)

    def test_affinity(self):
        cpus = self.nodes['cpus'][1]
        self.assertEqual(len(cpus), 8)
        for idx, mpidr in enumerate((0, 0x100, 0x200, 0x300, 0x400, 0x500, 0x10000, 0x10100)):
            props, _ = cpus[f'cpu{idx}']
            cluster = mpidr >> 16
            self.assertEqual(props['state'], b'waiting\0' if idx else b'running\0')
            for name, value in [('reg', mpidr), ('timebase-frequency', 19200000),
                                ('die-cluster-id', cluster), ('cluster-core-id', (mpidr >> 8) & 0xff),
                                ('l2-cache-id', cluster), ('cluster-type', ord('EP'[cluster]))]:
                self.assertEqual(props[name], struct.pack('<I', value), (idx, name))
            self.assertNotIn('clock-frequency', props)
            self.assertNotIn('l2-cache-size', props)

    def test_interrupts_and_ufs(self):
        bus, children = self.nodes['arm-io']
        child_base, base, length = struct.unpack('<QQQ', bus['ranges'])

        def spans(name):
            pairs = struct.iter_unpack('<QQ', children[name][0]['reg'])
            result = []
            for address, size in pairs:
                self.assertGreaterEqual(address, child_base)
                self.assertLessEqual(address + size, child_base + length)
                result.append((base + address - child_base, size))
            return result

        self.assertEqual(spans('intc'), [(0x17000000, 0x10000), (0x17080000, 0x200000)])
        gic, ufs = children['intc'][0], children['ufshc'][0]
        self.assertEqual(gic['redistributor-stride'], struct.pack('<Q', 0x40000))
        self.assertEqual(ufs['interrupt-parent'], gic['phandle'])
        self.assertEqual(ufs['interrupts'], struct.pack('<III', 0, 265, 4))
        self.assertEqual(ufs['reg-names'], b'ufs_mem\0ice\0mcq_sqd\0mcq_vs\0')
        self.assertEqual(spans('ufshc'), [(0x1d84000, 0x3000), (0x1d88000, 0x18000),
                                          (0x1da5000, 0x2000), (0x1da4000, 0x10)])
        self.assertEqual(spans('ufsphy'), [(0x1d80000, 0x2000)])
        self.assertEqual(children['ufsphy'][0]['compatible'], b'qcom,ufs-phy-qmp-v4-canoe\0')


class MiniRamImage(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.work = Path(folder.name)
        self.fd = self.work / 'erhai.fd'
        self.kc = self.work / 'kc'
        self.out = self.work / 'ram.img'
        self.script = REPO / 'tools/boot-build-kc.py'
        self.board = REPO / 'boards/opd2515'
        self.enterContext(patch.dict(os.environ, BOARD_DIR=str(self.board)))
        self.api = runpy.run_path(str(self.script))
        self.fd.write_bytes(bytes(self.api['BOARD']['CONFIG']['boot']['firmware']['size']))
        self.kc.write_bytes(b'kc')

    def package(self, *extra):
        # Substitute only the cross compiler. Parse the real CLI's Android image and ADT.
        argv = [str(self.script), '--fd', str(self.fd), '--kc', str(self.kc), '--output', str(self.out),
                '--boot-args=-v msgbuf=1048576', *extra]
        with patch.object(sys, 'argv', argv), patch.dict(self.api['main'].__globals__, loader_shim=lambda *_: bytes(4096)):
            self.api['main']()
        return self.out.read_bytes()

    def test_gki_embedded_adt_and_absent_manager(self):
        size = 0
        for boundary in (False, True):
            if size:
                self.kc.write_bytes(b'K' * (4096 - size % 4096))
            image = self.package()
            magic, used, disk, os_version, hdr = struct.unpack_from('<8s4I', image)
            self.assertEqual((magic, disk, os_version, hdr), (b'ANDROID!', 0, 0, 1584))
            self.assertEqual(struct.unpack_from('<I', image, 40)[0], 4)
            self.assertEqual(len(image), 4096 + ((used + 4095) & ~4095))
            pos = 8192 + self.fd.stat().st_size
            kernel, tree, seed, trust, args = struct.unpack_from('<4I1024s', image, pos)
            self.assertEqual((kernel, seed, trust, args.rstrip(b'\0')), (self.kc.stat().st_size, 0, 0, b'-v msgbuf=1048576'))
            size = 1040 + tree
            end = pos + size + kernel
            if boundary:
                self.assertEqual(end % 4096, 0)
            self.assertEqual(4096 + used, ((end + 7) & ~7) + 16)
            self.assertFalse(any(image[end:]))
            self.assertEqual(image[pos + 1040:end - tree], self.kc.read_bytes())
            root, nodes, length = parse_adt(image[end - tree:end])
            self.assertEqual(length, tree)
            self.assertIn(b'oppo,opd2515\0', root['compatible'])
            self.assertIn('system-firmware-version', nodes['chosen'][0])
            self.assertTrue({'bluetooth', 'gop-display'}.isdisjoint(nodes['arm-io'][1]))

    def test_ram_acm_requires_complete_profile(self):
        args = '-v msgbuf=1048576 erhai-reset-after=300 sm8750-usb=2'
        image = self.package('--boot-args=' + args)
        pos = 8192 + self.fd.stat().st_size
        line = struct.unpack_from('<4I1024s', image, pos)[4]
        self.assertEqual(line.rstrip(b'\0'), args.encode())
        with redirect_stderr(io.StringIO()):
            for bad in ('sm8750-usb=2', '-v sm8750-usb=2', '-v msgbuf=1048576 sm8750-usb=2',
                        args + ' sm8750-usb=1', args + ' sm8750-usb=2', args.replace('=2', '=3'),
                        args + ' sm8750-usb-net=1', args + ' sm8750-usb-shell=1', ' ' + args, args + ' '):
                with self.subTest(bad=bad), self.assertRaises(SystemExit):
                    self.package('--boot-args=' + bad)

    def test_no_alternate_payload_or_installed_profile(self):
        invalid = [
            ('--esp-bundle', 'bundle'), ('--shim', 'loader', '--esp-bundle', 'bundle'),
            ('--board-dtb', 'dtb'), ('--dtb', 'external'), ('--trust-cache', 'trust'),
            ('--board-config', str(REPO / 'boards/erhai/board.toml')), ('--root-volume-uuid', '0'),
            ('--boot-args=-v pstore-console=0x1000',), ('--boot-args=-v sm8750-usb-shell=1',),
            ('--boot-args=-v sm8750-gpu=2',), ('--boot-args=-v -v',), ('--boot-args=-v data-persist=1',),
        ]
        with redirect_stderr(io.StringIO()):
            for flags in invalid:
                with self.subTest(flags=flags), self.assertRaises(SystemExit):
                    self.package(*flags)
            self.kc.write_bytes(b'')
            with self.assertRaises(SystemExit):
                self.package()
        self.assertFalse(self.out.exists())

    def test_no_prebuilt_esp_shim_or_fixed_console(self):
        with self.assertRaisesRegex(ValueError, 'embedded payload'):
            self.api['compile_esp_parts'](self.fd, self.work)
        with self.assertRaisesRegex(ValueError, 'board FD'):
            self.api['loader_shim'](self.work, self.fd.stat().st_size - 16, 1040)
        with patch.dict(self.api['BOARD'], GOP=self.fd), self.assertRaisesRegex(ValueError, 'gop.toml'):
            self.api['inline_console']()
        fw = self.api['BOARD']['CONFIG']['boot']['firmware']
        for key in ('ramoops_base', 'console_offset'):
            with patch.dict(fw, {key: 4096}), self.assertRaises(ValueError):
                self.api['inline_console']()
