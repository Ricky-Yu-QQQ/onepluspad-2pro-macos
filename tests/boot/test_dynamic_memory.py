#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host ASan+UBSan oracle tests for boot/darwin/ErhaiMemoryFdt.c and dynamic ADT memory patching."""
import json
import os
import shutil
from pathlib import Path
import re
import runpy
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch

REPO = Path(__file__).resolve().parents[2]
MEMORY = runpy.run_path(str(REPO / 'tools/erhai-memory.py'))
ORACLE = runpy.run_path(str(REPO / 'tests/boot/memory_oracle.py'))
LIVE_16G = REPO / 'tests/linux_uefi/fixtures/android-live-sanitized.dtb'
ROW_RE = re.compile(r'\s*\{"([^"]+)",\s*(0x[0-9a-fA-F]+)\w*,\s*(0x[0-9a-fA-F]+)\w*,\s*(.+?)\},?\s*$')


def board_table_text(file='Library/MemoryMapLib/MemoryMapLib.c'):
    patch = (REPO / 'firmware/erhai/uefi-erhai.patch').read_text()
    body = patch.split('+++ b/Platforms/OnePlus/erhaiPkg/' + file + '\n', 1)[1]
    body = body.split('\ndiff --git', 1)[0].splitlines()[1:]
    return ''.join(line[1:] + '\n' for line in body if line.startswith('+'))


def parse_base_regions(text):
    rows = []
    idx = 0
    for line in text.splitlines():
        m = ROW_RE.fullmatch(line)
        if not m:
            continue
        name, addr, size, attrs = m.groups()
        a = int(addr, 16)
        b = a + int(size, 16)
        if name == 'DXE_Heap':
            kind = 2
        elif name in ('Kernel', 'PIL_Reserved'):
            kind = 3
        elif any(w in attrs.split(',')[0] for w in ('NoHob', 'AddDev')) or re.search(r'\b(Reserv|RtData|RtCode|MmIO)\b', attrs):
            kind = 1
        else:
            kind = 0
        rows.append((a, b, kind, idx, name, attrs))
        idx += 1
    return rows


def build_fdt(nodes_spec, *, mem_reserves=(), magic=0xd00dfeed):
    """Build a valid big-endian FDT blob from a nested (name, props_list, children_list) tree."""
    strings = bytearray()
    str_cache = {}

    def str_off(s):
        if s not in str_cache:
            str_cache[s] = len(strings)
            strings.extend(s.encode('ascii') + b'\0')
        return str_cache[s]

    struct_buf = bytearray()

    def emit(node):
        name, props, children = node
        struct_buf.extend(struct.pack('>I', 1))
        raw_name = name.encode('ascii') + b'\0'
        struct_buf.extend(raw_name + bytes(-len(raw_name) % 4))
        for k, v in props:
            struct_buf.extend(struct.pack('>III', 3, len(v), str_off(k)))
            struct_buf.extend(v + bytes(-len(v) % 4))
        for child in children:
            emit(child)
        struct_buf.extend(struct.pack('>I', 2))

    emit(nodes_spec)
    struct_buf.extend(struct.pack('>I', 9))

    rsv_buf = bytearray()
    for a, n in mem_reserves:
        rsv_buf.extend(struct.pack('>QQ', a, n))
    rsv_buf.extend(struct.pack('>QQ', 0, 0))

    off_rsv = 40
    off_struct = off_rsv + len(rsv_buf)
    off_strings = off_struct + len(struct_buf)
    totalsize = off_strings + len(strings)
    hdr = struct.pack('>10I', magic, totalsize, off_struct, off_strings, off_rsv,
                      17, 16, 0, len(strings), len(struct_buf))
    return bytes(hdr + rsv_buf + struct_buf + strings)


def u32(v):
    return struct.pack('>I', v)


def reg_pairs(*pairs):
    return b''.join(struct.pack('>QQ', a, n) for a, n in pairs)


def make_adt_node(props, children=()):
    out = [struct.pack('<II', len(props), len(children))]
    for k, v in props:
        out.append(struct.pack('<32sI', k.encode('ascii'), len(v)))
        out.append(v)
        out.append(bytes(-len(v) % 4))
    for ch in children:
        out.append(ch)
    return b''.join(out)


def parse_adt_chosen(blob):
    def walk(off, depth):
        nprops, nchild = struct.unpack_from('<II', blob, off)
        off += 8
        props = {}
        for _ in range(nprops):
            name, length = struct.unpack_from('<32sI', blob, off)
            val = blob[off + 36:off + 36 + length]
            props[name.rstrip(b'\0').decode('ascii')] = val
            off += 36 + ((length + 3) & ~3)
        found = props if depth == 1 and props.get('name') == b'chosen\0' else None
        for _ in range(nchild):
            sub, off = walk(off, depth + 1)
            if sub is not None:
                found = sub
        return found, off

    chosen, end = walk(0, 0)
    assert end == len(blob), f'ADT length mismatch: {end} != {len(blob)}'
    return chosen


class MemoryProbe(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.root = Path(cls.tmp.name)
        (cls.root / 'ErhaiBoardReserved.h').write_text(MEMORY['render_board_reserved_header']())
        cls.bin = cls.root / 'test_dynamic_memory'
        subprocess.run([
            'cc', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
            '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
            '-DDARWIN_IDENTITY_HOST_TEST',
            '-I', str(REPO / 'boot/darwin'), '-I', str(cls.root),
            str(REPO / 'boot/darwin/ErhaiMemoryFdt.c'),
            str(REPO / 'boot/darwin/DarwinBundle.c'),
            str(REPO / 'tests/boot/test_dynamic_memory.c'),
            '-o', str(cls.bin),
        ], check=True)
        cls.base_text = cls.base_table()
        cls.base_rows = parse_base_regions(cls.base_text)
        cls.base_file = cls.root / 'base.txt'
        cls.base_file.write_text(''.join(f'{a:x} {b:x} {k} {i}\n' for a, b, k, i, _, _ in cls.base_rows))

    @classmethod
    def base_table(cls):
        return board_table_text()

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def test_diagnostic_memory(self):
        probe = self.root / 'test_ram_console'
        subprocess.run([
            'cc', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
            '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
            '-I', REPO / 'boot/darwin', '-I', self.root,
            '-I', REPO / 'firmware/diagnostic', '-I', REPO / 'firmware/erhai',
            REPO / 'boot/darwin/ErhaiMemoryFdt.c', REPO / 'tests/boot/test_ram_console.c',
            '-o', probe,
        ], check=True)
        subprocess.run([probe], check=True)

    def run_parse(self, dtb_path):
        out = subprocess.check_output([str(self.bin), 'parse', str(dtb_path), str(self.base_file)], text=True)
        return json.loads(out)


    def assert_matches_python_oracle(self, dtb_path):
        extracted = MEMORY['extract'](dtb_path)
        py_layout = MEMORY['physical_layout'](extracted['banks'], extracted['granted'], extracted['reserved'])
        py_fd_text, py_eligible = ORACLE['fd_map'](py_layout, self.base_text)
        py_fd_rows = sorted(
            (int(m[2], 16), int(m[2], 16) + int(m[3], 16))
            for line in py_fd_text.splitlines()
            if (m := ROW_RE.fullmatch(line))
        )

        c = self.run_parse(dtb_path)
        self.assertTrue(c['ok'])
        self.assertTrue(c['plan_ok'])
        self.assertEqual(c['banks'], py_layout['banks'])
        self.assertEqual(c['main'], py_layout['main'])
        self.assertEqual(c['excluded'], py_layout['excluded'])
        self.assertEqual(c['outside'], py_layout['outside'])
        self.assertEqual(c['outside_eligible'], py_eligible)
        self.assertEqual(c['dram_base'], py_layout['banks'][0][0])
        self.assertEqual(c['dram_size'], sum(b - a for a, b in py_layout['banks']))
        self.assertEqual(c['main_base'], py_layout['main'][0][0])
        self.assertEqual(c['main_span'], py_layout['main'][-1][1] - py_layout['main'][0][0])
        self.assertEqual(c['main_usable'], sum(b - a for a, b in py_layout['main']))

        c_fd_rows = sorted((row[0], row[1]) for row in c['fd_rows'])
        self.assertEqual(c_fd_rows, py_fd_rows)

        # Verify no DDR overlaps (SEC ValidateMemoryMap invariant).
        ddr_rows = sorted((s, e) for s, e in c_fd_rows if s >= 0x80000000)
        for (a, b), (x, y) in zip(ddr_rows, ddr_rows[1:]):
            self.assertLessEqual(b, x, f'DDR overlap {a:#x}..{b:#x} vs {x:#x}..{y:#x}')
        return c


class IvyMemoryTest(MemoryProbe):
    board = REPO / 'boards/opd2515'

    @classmethod
    def setUpClass(cls):
        with patch.dict(os.environ, BOARD_DIR=str(cls.board)):
            super().setUpClass()

    def setUp(self):
        env = patch.dict(os.environ, BOARD_DIR=str(self.board))
        env.start()
        self.addCleanup(env.stop)

    @classmethod
    def base_table(cls):
        package = cls.root / 'Platforms/OnePlus/erhaiPkg'
        memory = 'Library/MemoryMapLib/MemoryMapLib.c'
        (package / memory).parent.mkdir(parents=True)
        for file in (memory, 'erhai.dsc'):
            (package / file).write_text(board_table_text(file))
        subprocess.run(['patch', '-s', '-p1', '-f', '-F', '0'], cwd=cls.root,
                       input=(cls.board / 'uefi.patch').read_bytes(), check=True)
        return (package / memory).read_text()

    def test_inline_console_has_no_physical_reservation(self):
        cfg = runpy.run_path(str(REPO / 'tools/board.py'))['CONFIG']
        fw = cfg['boot']['firmware']
        header = MEMORY['render_board_reserved_header']
        for offset in ({'console_offset': 0}, {'ramoops_base': 0}):
            with self.subTest(offset=offset), patch.dict(fw, offset), self.assertRaises(ValueError):
                header(cfg)
        for value in (None, False, 0, -4096, 0x8000, 0x40001, 0x1001000):
            with self.subTest(size=value), patch.dict(fw), self.assertRaises(ValueError):
                if value is None:
                    fw.pop('console_size', None)
                else:
                    fw['console_size'] = value
                header(cfg)
        self.assertIn('#define ERHAI_INLINE_CONSOLE_SIZE 0x40000U\n', header())
        self.assertEqual(MEMORY['board_reserved_regions']()[:2], (0, 0))
        with patch.dict(fw, console_size=0x10000):
            self.assertIn('#define ERHAI_INLINE_CONSOLE_SIZE 0x10000U\n', header(cfg))

    def test_ram_log_is_an_ordered_excerpt(self):
        begin = b'UEFI SHIM armed\nFD enter\nSEC enter\n'
        middle = b'DarwinBoot enter\nDarwinBoot KC loaded\nDarwinBoot ADT ready\n'
        end = b'DarwinBoot before ExitBootServices\nDarwinBoot XNU entry\n'
        raw, tree, out = (self.root / s for s in ('log.bin', 'input.adt', 'out.adt'))
        key = 'erhai-ram-log'
        child = make_adt_node([('name', b'marker\0'), ('field', b'abc')])
        props = [('name', b'chosen\0'), ('darwinboot-memory-outside', bytes(128 * 16))]
        cmd = [self.bin, 'ram-trace', tree, raw, out]

        def prepare(extra=()):
            chosen = make_adt_node(props + list(extra), [child])
            tree.write_bytes(make_adt_node([('name', b'device-tree\0')], [chosen, make_adt_node([('name', b'soc\0')])]))

        def run(payload, magic=0x43474244, d1=0, d2=0):
            raw.write_bytes(struct.pack('<III', magic, len(payload) + d1, len(payload) + d2) + payload)
            subprocess.run(cmd, check=True)
            return parse_adt_chosen(out.read_bytes())

        prepare()
        capacity = 0x40000 - 12
        room = capacity - len(begin + middle + end)
        for extra in (b'', b'Menu installed\nprivate value\n', b'Z' * (room - 1) + b'\n'):
            chosen = run(begin + extra + middle + end)
            self.assertEqual(chosen[key], begin + middle + end)
            self.assertEqual(len(out.read_bytes()) - len(tree.read_bytes()), 188)
            self.assertEqual(chosen['darwinboot-memory-outside'][:16], struct.pack('<QQ', 0xa8000000, 4096))
        good = begin + middle + end
        for bad in (good + b'x', good[:-1], b'x\n' + good, begin + b'x' + middle + end,
                    begin + end + middle + end, begin + middle * 2 + end, begin + middle + end * 2,
                    begin + b'Z' * room + b'\n' + middle + end):
            self.assertNotIn(key, run(bad))
        for kwargs in ({'magic': 1}, {'d1': -1}, {'d2': 1}):
            self.assertNotIn(key, run(good, **kwargs))
        for extra in ([(key, b'')], [(key, good)], [(key, good), (key, b'')]):
            prepare(extra)
            self.assertEqual(subprocess.run(cmd).returncode, 3)

    def test_ivy_base_map_and_gic(self):
        def device_info_exposed(rows):
            return any(a < 0xa7f08000 and 0xa7f00000 < b and 'BsData' in attrs
                       for a, b, *_, attrs in rows)

        self.assertTrue(device_info_exposed(parse_base_regions(board_table_text())))
        self.assertFalse(device_info_exposed(self.base_rows))
        spans = sorted((a, b) for a, b, *_ in self.base_rows)
        for a, b in spans:
            self.assertLess(a, b)
        for (_, b), (c, _) in zip(spans, spans[1:]):
            self.assertLessEqual(b, c)
        table = {name: (a, b) for a, b, _, _, name, _ in self.base_rows}
        self.assertEqual(len(table), len(self.base_rows))
        self.assertEqual(table['PIL_Reserved'], (0x8aa00000, 0xa4e00000))
        self.assertEqual(table['DXE_Heap'], (0xbbd40000, 0xd63d0000))
        self.assertEqual(table['UEFI_RESV'], (0xa7ed9000, 0xa7f00000))
        self.assertEqual(table['Device_Info'], (0xa7f00000, 0xa7f08000))
        self.assertEqual(table['UEFI_RESV_Tail'], (0xa7f08000, 0xa8000000))
        self.assertNotIn('Global_SYNC', table)
        self.assertEqual(table['IMEM_Cookie_Base'], (0x14680000, 0x14681000))
        self.assertEqual(table['IPC_ROUTER_TOP'], (0x01100000, 0x01500000))
        self.assertEqual(table['QUP1'], (0x01900000, 0x01b00000))
        self.assertEqual(table['APSS_HM'], (0x17000000, 0x1f000000))
        dsc = (self.root / 'Platforms/OnePlus/erhaiPkg/erhai.dsc').read_text()
        cfg = runpy.run_path(str(REPO / 'tools/board.py'))['CONFIG']
        panel = cfg['display']
        width, height, depth = [int(re.search(rf'\.PcdFrameBuffer{prop}\|(\d+)', dsc)[1])
                                for prop in ('Width', 'Height', 'ColorDepth')]
        self.assertEqual([width, height], panel['panel']['active'])
        scale = cfg['adt']['chosen']['u32']['display-scale']
        self.assertEqual([width, height], [v * scale for v in panel['hidpi']['logical_sizes'][0]])
        self.assertEqual(depth, 32)
        self.assertEqual(width * 4, panel['survey']['stride'])
        start, end = table['Display_Reserved']
        self.assertLessEqual(width * height * 4, end - start)
        for name, first, size in [('Distributor', 0x17000000, 0x10000), ('Redistributors', 0x17080000, 0x200000)]:
            pcd = re.findall(rf'\.PcdGic{name}Base\|(0x\w+)', dsc)
            self.assertEqual([int(value, 16) for value in pcd], [first])
            self.assertLessEqual(table['APSS_HM'][0], first)
            self.assertLessEqual(first + size, table['APSS_HM'][1])

    def test_omitted_and_short_live_reservations(self):
        zero, size, fixed = MEMORY['board_reserved_regions']()
        self.assertEqual((zero, size), (0, 0))
        self.assertIn((0x80000000, 0x81a60000), fixed)
        self.assertIn((0xb8000000, 0xbbd40000), fixed)
        self.assertEqual(list(map(list, fixed)), MEMORY['merge'](list(map(list, fixed))))
        for hole in ((0x99500000, 0x9959c000), (0x99f00000, 0xa3c00000), (0xa4080000, 0xa4a40000),
                     (0xa7f00000, 0xa7f08000), (0xd4e23000, 0xd5100000), (0x880000000, 0x886000000)):
            self.assertIn(hole, fixed)
        banks = [(0x80000000, 0x80000000), (0x880000000, 0x280000000)]
        props = [('#address-cells', u32(2)), ('#size-cells', u32(2))]
        path = self.root / 'ivy.dtb'
        for live in ([], [(0x9f100000, 0x1000), (0x900000000, 0x240000)]):
            path.write_bytes(build_fdt(('', props, [
                ('ddr-regions', [(f'region{i}', reg_pairs(row)) for i, row in enumerate(banks)], []),
                ('memory', [('device_type', b'memory\0'), ('reg', reg_pairs(*banks))], []),
                ('reserved-memory', props, [(f'held@{a:x}', [('reg', reg_pairs((a, n)))], []) for a, n in live]),
            ])))
            c = self.assert_matches_python_oracle(path)
            for start, end, source, *_ in c['fd_rows']:
                self.assertGreater(start, 0)
                self.assertNotEqual(source, 6)  # EM_FD_RAMOOPS
                if live:
                    self.assertTrue(end <= 0x900000000 or start >= 0x900240000)
            for start, end in c['outside_eligible']:
                self.assertTrue(end <= 0xa7f00000 or start >= 0xa7f08000)
            self.assertEqual(c['outside'][0], [0x81a60000, 0x81c00000])
            self.assertIn([0xbbd40000, 0xd4e23000], c['outside'])
            layout = MEMORY['extract'](path)
            self.assertEqual(c['outside'] + c['main'], MEMORY['subtract'](layout['granted'], layout['reserved']))
            self.assertEqual(c['main'][0][0], 0x886000000)
            self.assertEqual(c['excluded'], [[0x900000000, 0x900240000]] if live else [])
            for lo, hi in c['outside'] + c['main']:
                self.assertFalse(any(lo < end and hi > start for start, end in fixed))
            self.assertIn([0x9959c000, 0x99f00000], c['outside'])
        for grant in ([], [('ddr-regions', [('region0', reg_pairs(banks[0]))], [])],
                      [('memory', [('device_type', b'memory\0'), ('reg', reg_pairs(*banks))], [])]):
            path.write_bytes(build_fdt(('', props, [('reserved-memory', props, []), *grant])))
            self.assertFalse(self.run_parse(path)['ok'])

    def test_reject_inconsistent_console_layout(self):
        temp = self.root / 'board'
        shutil.copytree(self.board, temp)
        dts = temp / 'opd2515.dts'
        source = dts.read_text()
        with patch.dict(os.environ, BOARD_DIR=str(temp)):
            for old, new in [('ramoops-region', 'ignored'), ('size = <0 0x240000>', 'size = <0 0>'),
                             ('size = <0 0x240000>', 'size = <0>'), ('alloc-ranges', 'no-range'),
                             ('ramoops-region {', 'ramoops-region { reg = <1 0 0 0x1000>;'),
                             ('ramoops-region {', 'ramoops@1000 { reg = <0 0x1000 0 0x1000>; }; ramoops-region {')]:
                self.assertIn(old, source)
                dts.write_text(source.replace(old, new))
                with self.subTest(new=new), self.assertRaises(ValueError):
                    MEMORY['board_reserved_regions']()
            dts.write_text(source)
            cfg = runpy.run_path(str(REPO / 'tools/board.py'))['CONFIG']
            cfg['boot']['firmware']['ramoops_base'] = 0x9fff00000
            with self.assertRaises(ValueError):
                MEMORY['board_reserved_regions'](cfg)


class DynamicMemoryTest(MemoryProbe):
    def run_find_i2c(self, dtb_path, compatible='oplus,bq27z561-battery'):
        out = subprocess.check_output([str(self.bin), 'find-i2c', str(dtb_path), compatible], text=True)
        return out.strip()

    def test_i2c_device_found_when_enabled(self):
        # The live tree ABL hands on: the boot DTB's __symbols__ point every label a stock overlay targets, here the
        # gauge-id 2 overlays' (erhai_GDPR, erhai-O_EU) qupv3_hub_i2c1, at the disabled /erhai-abl/overlay-sink.
        def tree(node_status=b'okay\0', compatible=b'oplus,bq27z561-battery\0', reg=0x55):
            node = [('status', node_status), ('compatible', compatible), ('reg', u32(reg))]
            return build_fdt(('', [('#address-cells', u32(2)), ('#size-cells', u32(2))], [
                ('erhai-abl', [('status', b'disabled\0')], [
                    ('overlay-sink', [('status', b'ok\0'), ('#address-cells', u32(1)), ('#size-cells', u32(0))], [
                        ('bq27541-battery@55', node, []),
                    ]),
                ]),
            ]))
        path = self.root / 'gauge.dtb'
        cases = {
            'enabled': (tree(), '85'),
            'later_in_compatible_list': (tree(compatible=b'ti,bq27z561\0oplus,bq27z561-battery\0'), '85'),
            'node_disabled': (tree(node_status=b'disabled\0'), 'none'),
            'other_device': (tree(compatible=b'oplus-maxim\0'), 'none'),
            'prefix_only': (tree(compatible=b'oplus,bq27z561\0'), 'none'),
            'longer_name': (tree(compatible=b'oplus,bq27z561-battery2\0'), 'none'),
            'not_an_i2c_address': (tree(reg=0x80), 'none'),
            'general_call': (tree(reg=0), 'none'),
        }
        for name, (blob, want) in cases.items():
            with self.subTest(name):
                path.write_bytes(blob)
                self.assertEqual(self.run_find_i2c(path), want)
        path.write_bytes(tree()[:-24])
        self.assertEqual(self.run_find_i2c(path), 'none')

    def test_gunyah_queues_found_under_hypervisor(self):
        reg, interrupts = bytes(range(16)), bytes(range(16, 40))

        def tree(parent='hypervisor', name=b'gunyah-resource-manager\0qcom,resource-manager\0', reg=reg, extra=()):
            node = [('reg', reg), ('compatible', name), *extra]
            return build_fdt(('', [], [(parent, [], [('other@0', [('reg', bytes(16))], []), ('rm@1', node, [])])]))
        path = self.root / 'gunyah.dtb'
        irq = [('interrupts', interrupts)]
        cases = {
            'found': (tree(extra=irq), (reg + interrupts).hex()),
            'elsewhere': (tree(parent='soc', extra=irq), 'none'),
            'other_node': (tree(name=b'gunyah-message-queue\0', extra=irq), 'none'),
            'polled_queues': (tree(), 'none'),
            'short_reg': (tree(reg=bytes(8), extra=irq), 'none'),
        }
        for name, (blob, want) in cases.items():
            with self.subTest(name):
                path.write_bytes(blob)
                out = subprocess.check_output([str(self.bin), 'find-gunyah', str(path)], text=True)
                self.assertEqual(out.strip(), want)

    def test_real_16gb_live_fdt_matches_python_bit_for_bit(self):
        self.assert_matches_python_oracle(LIVE_16G)

    def test_live_adsp_reservation_cannot_shrink_the_firmware_window(self):
        cells = [('#address-cells', u32(2)), ('#size-cells', u32(2))]
        low = (0x80000000, 0x80000000)
        high = (0x880000000, 0x280000000)
        path = self.root / 'adsp.dtb'
        # Android vendor_boot can report 76.5 MiB. Erhai Linux reserves 80.5 MiB.
        for size, end in ((0x4c80000, 0xa3e80000), (0x5100000, 0xa3f00000)):
            with self.subTest(size=hex(size)):
                path.write_bytes(build_fdt(('', cells, [
                    ('ddr-regions', [('region0', reg_pairs(low)), ('region1', reg_pairs(high))], []),
                    ('memory', [('device_type', b'memory\0'), ('reg', reg_pairs(low, high))], []),
                    ('reserved-memory', cells, [
                        ('adspslpi@9ee00000', [('reg', reg_pairs((0x9ee00000, size)))], []),
                    ]),
                ])))
                self.assert_matches_python_oracle(path)
                layout = self.run_parse(path)
                for key in ('outside', 'outside_eligible'):
                    runs = layout[key]
                    self.assertFalse(any(a < end and b > 0x9ee00000 for a, b in runs), key)
                    self.assertIn(end, [a for a, _ in runs], key)

    def test_synthetic_12gb_8gb_and_multihole_fdts_match_python(self):
        # 12 GB SKU: 2 GiB low + 10 GiB high with ramoops hole near top.
        fdt_12g = build_fdt(('', [('#address-cells', u32(2)), ('#size-cells', u32(2))], [
            ('ddr-regions', [
                ('region0', reg_pairs((0x80000000, 0x80000000)) + b'\x00' * 16),
                ('region1', reg_pairs((0x880000000, 0x280000000)) + b'\x00' * 16),
                ('other-prop', b'ignored\0'),
            ], []),
            # Deliberately put reg BEFORE device_type and status to test arbitrary property order.
            ('memory@80000000', [
                ('reg', reg_pairs((0x80000000, 0x80000000), (0x880000000, 0x280000000))),
                ('device_type', b'memory\0'),
                ('status', b'okay\0'),
            ], []),
            ('memory@disabled', [
                ('device_type', b'memory\0'),
                ('status', b'disabled\0'),
                ('reg', reg_pairs((0x1000000000, 0x40000000))),
            ], []),
            ('reserved-memory', [('#address-cells', u32(2)), ('#size-cells', u32(2))], [
                ('pil@8ba00000', [('reg', reg_pairs((0x8ba00000, 0x18480000)))], [
                    ('nested-child', [('reg', reg_pairs((0x880000000, 0x1000000)))], []),
                ]),
                ('disabled-resv@900000000', [
                    ('reg', reg_pairs((0x900000000, 0x10000000))),
                    ('status', b'disabled\0'),
                ], []),
            ]),
        ]), mem_reserves=[(0x81a00000, 0x40000)])
        p12 = self.root / 'fdt_12g.dtb'
        p12.write_bytes(fdt_12g)
        self.assert_matches_python_oracle(p12)

        # 8 GB SKU with zero high excluded holes (contiguous main span).
        fdt_8g = build_fdt(('', [('#address-cells', u32(2)), ('#size-cells', u32(2))], [
            ('ddr-regions', [
                ('region0', reg_pairs((0x80000000, 0x80000000))),
                ('region1', reg_pairs((0x880000000, 0x180000000))),
            ], []),
            ('memory', [
                ('device_type', b'memory\0'),
                ('reg', reg_pairs((0x80000000, 0x80000000), (0x880000000, 0x180000000))),
            ], []),
            ('reserved-memory', [('#address-cells', u32(2)), ('#size-cells', u32(2))], [
                ('unaligned@90000123', [('reg', reg_pairs((0x90000123, 0x1234)))], []),
            ]),
        ]))
        p8 = self.root / 'fdt_8g.dtb'
        p8.write_bytes(fdt_8g)
        self.assert_matches_python_oracle(p8)
        self.assertEqual(self.run_parse(p8)['excluded'], [])

        # Multi-hole high DDR with two holes + overlapping reservations.
        fdt_holes = build_fdt(('', [('#address-cells', u32(2)), ('#size-cells', u32(2))], [
            ('ddr-regions', [
                ('region0', reg_pairs((0x80000000, 0x80000000))),
                ('region1', reg_pairs((0x880000000, 0x380000000))),
            ], []),
            ('memory', [
                ('device_type', b'memory\0'),
                ('status', b'ok\0'),
                ('reg', reg_pairs((0x80000000, 0x80000000), (0x880000000, 0x380000000))),
            ], []),
            ('reserved-memory', [('#address-cells', u32(2)), ('#size-cells', u32(2))], [
                ('hole1@900000000', [('reg', reg_pairs((0x900000000, 0x200000)))], []),
                ('hole1b@900100000', [('reg', reg_pairs((0x900100000, 0x300000)))], []),
                ('hole2@a00000000', [('reg', reg_pairs((0xa00000000, 0x10000)))], []),
            ]),
        ]))
        ph = self.root / 'fdt_holes.dtb'
        ph.write_bytes(fdt_holes)
        self.assert_matches_python_oracle(ph)
        self.assertGreaterEqual(len(self.run_parse(ph)['excluded']), 2)

    def test_malformed_and_adversarial_fdts_rejected_cleanly(self):
        cases = {
            'bad_magic': build_fdt(('', [], []), magic=0xdeadbeef),
            'truncated': b'\xd0\x0d\xfe\xed\x00\x00\x00\x40' + b'\x00' * 12,
            'missing_reserved_memory': build_fdt(('', [('#address-cells', u32(2)), ('#size-cells', u32(2))], [
                ('ddr-regions', [('region0', reg_pairs((0x80000000, 0x80000000)))], []),
                ('memory', [('device_type', b'memory\0'), ('reg', reg_pairs((0x80000000, 0x80000000)))], []),
            ])),
            'wrong_addr_cells': build_fdt(('', [('#address-cells', u32(1)), ('#size-cells', u32(2))], [
                ('ddr-regions', [('region0', reg_pairs((0x80000000, 0x80000000)))], []),
                ('reserved-memory', [('#address-cells', u32(2)), ('#size-cells', u32(2))], []),
            ])),
            'overlapping_banks': build_fdt(('', [('#address-cells', u32(2)), ('#size-cells', u32(2))], [
                ('ddr-regions', [
                    ('region0', reg_pairs((0x80000000, 0x90000000))),
                    ('region1', reg_pairs((0x100000000, 0x200000000))),
                ], []),
                ('memory', [('device_type', b'memory\0'), ('reg', reg_pairs((0x80000000, 0x80000000)))], []),
                ('reserved-memory', [('#address-cells', u32(2)), ('#size-cells', u32(2))], []),
            ])),
            'hlos_outside_banks': build_fdt(('', [('#address-cells', u32(2)), ('#size-cells', u32(2))], [
                ('ddr-regions', [('region0', reg_pairs((0x80000000, 0x80000000)))], []),
                ('memory', [('device_type', b'memory\0'), ('reg', reg_pairs((0x880000000, 0x100000000)))], []),
                ('reserved-memory', [('#address-cells', u32(2)), ('#size-cells', u32(2))], []),
            ])),
            'straddles_4gib': build_fdt(('', [('#address-cells', u32(2)), ('#size-cells', u32(2))], [
                ('ddr-regions', [('region0', reg_pairs((0x80000000, 0x180000000)))], []),
                ('memory', [('device_type', b'memory\0'), ('reg', reg_pairs((0x80000000, 0x180000000)))], []),
                ('reserved-memory', [('#address-cells', u32(2)), ('#size-cells', u32(2))], []),
            ])),
            'unaligned_main_base': build_fdt(('', [('#address-cells', u32(2)), ('#size-cells', u32(2))], [
                ('ddr-regions', [
                    ('region0', reg_pairs((0x80000000, 0x80000000))),
                    ('region1', reg_pairs((0x880001000, 0x100000000))),
                ], []),
                ('memory', [('device_type', b'memory\0'),
                            ('reg', reg_pairs((0x80000000, 0x80000000), (0x880001000, 0x100000000)))], []),
                ('reserved-memory', [('#address-cells', u32(2)), ('#size-cells', u32(2))], []),
            ])),
            'u64_overflow': build_fdt(('', [('#address-cells', u32(2)), ('#size-cells', u32(2))], [
                ('ddr-regions', [('region0', reg_pairs((0xfffffffffffff000, 0x2000)))], []),
                ('memory', [('device_type', b'memory\0'), ('reg', reg_pairs((0x80000000, 0x80000000)))], []),
                ('reserved-memory', [('#address-cells', u32(2)), ('#size-cells', u32(2))], []),
            ])),
        }
        for name, blob in cases.items():
            with self.subTest(case=name):
                p = self.root / f'bad_{name}.dtb'
                p.write_bytes(blob)
                self.assertFalse(self.run_parse(p)['ok'], f'expected rejection for {name}')

    def test_darwin_adt_set_chosen_property_matches_python_update_adt(self):
        # Construct a realistic ADT with sibling before/after /chosen and children under /chosen.
        placeholder_adt = make_adt_node(
            [('name', b'device-tree\0'), ('model', b'Erhai\0')],
            [
                make_adt_node([('name', b'other\0'), ('foo', b'bar\0')]),
                make_adt_node(
                    [('name', b'chosen\0'), ('dram-base', struct.pack('<Q', 0x80000000)),
                     ('dram-size', struct.pack('<Q', 0x80000000)), ('keep-me', b'preserved\0')],
                    [make_adt_node([('name', b'memory-map\0'), ('TrustCache', b'\x00' * 16)])],
                ),
                make_adt_node([('name', b'cpus\0')]),
            ],
        )
        adt_in = self.root / 'in.adt'
        adt_out = self.root / 'out.adt'
        adt_in.write_bytes(placeholder_adt)
        subprocess.run([str(self.bin), 'patch-adt', str(LIVE_16G), str(adt_in), str(adt_out)], check=True)

        extracted = MEMORY['extract'](LIVE_16G)
        py_layout = MEMORY['physical_layout'](extracted['banks'], extracted['granted'], extracted['reserved'])
        py_adt = ORACLE['update_adt'](placeholder_adt, py_layout)

        c_chosen = parse_adt_chosen(adt_out.read_bytes())
        py_chosen = parse_adt_chosen(py_adt)
        self.assertEqual(c_chosen, py_chosen)

    def test_deep_ignored_subtrees_parse_cleanly(self):
        # Verify an FDT with a 20-level unrelated subtree (> EM_MAX_DEPTH=16) parses identically.
        deep = ('leaf', [('prop', u32(1))], [])
        for i in range(20):
            deep = (f'sub-{i}', [('level', u32(i))], [deep])
        fdt = build_fdt(('', [('#address-cells', u32(2)), ('#size-cells', u32(2))], [
            ('ddr-regions', [
                ('region0', reg_pairs((0x80000000, 0x80000000))),
                ('region1', reg_pairs((0x880000000, 0x200000000))),
            ], []),
            ('memory', [('device_type', b'memory\0'),
                        ('reg', reg_pairs((0x80000000, 0x80000000), (0x880000000, 0x200000000)))], []),
            ('reserved-memory', [('#address-cells', u32(2)), ('#size-cells', u32(2))], []),
            deep,
        ]))
        p = self.root / 'deep.dtb'
        p.write_bytes(fdt)
        self.assert_matches_python_oracle(p)


if __name__ == '__main__':
    unittest.main()
