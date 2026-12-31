# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Decode the compiled Ivy DTB through the same ADT producer as the loader."""
from pathlib import Path
import subprocess
import struct
import sys
import tempfile
import unittest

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
