#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Each build key covers the headers its sources include: a header left out leaves a stale product after it changes."""
from functools import partial
import os
from pathlib import Path
import re
import runpy
import sys
import unittest
from unittest.mock import patch

REPO = Path(__file__).resolve().parents[2]
SUPPORT = REPO / 'tools/build-support'
INCLUDE = re.compile(r'^\s*#\s*(?:include|import)\s+["<]([^">]+)[">]', re.M)
CODE = ('.c', '.cc', '.cpp', '.m', '.mm', '.h', '.hpp', '.inc', '.tbl')

opened = set()
sys.addaudithook(lambda event, args: opened.add(str(args[0])) if event == 'open' else None)


def keys():
    """{what is built: the function that makes its key}"""
    build = runpy.run_path(str(REPO / 'tools/build'))
    board = build['board']()
    shared = build['SHARED_DRIVERS']
    drivers = {f'drivers/{group}': shared[group][0] if group in shared else partial(build['board_driver_version'], group)
               for group in build['driver_groups']()}
    products = {**drivers, 'graphics': build['graphics_version'], 'stage0': build['stage0_version'],
                'RAM firmware': partial(build['firmware_version'], False)}
    if 'installer' in board:
        products['ESP firmware'] = partial(build['firmware_version'], True)
        products['boot parts'] = build['boot_parts_version']
    if 'wifi' in board:
        products['Wi-Fi services'] = runpy.run_path(str(SUPPORT / 'wifi.py'))['artifacts_version']
    return products


class BuildKeys(unittest.TestCase):
    def test_each_profile_keeps_its_firmware_keys(self):
        extras = {'ESP firmware', 'boot parts', 'Wi-Fi services'}
        for name, expected in [('erhai', extras), ('opd2515', set())]:
            with self.subTest(name), patch.dict(os.environ, BOARD_DIR=str(REPO / 'boards' / name)):
                products = keys()
                self.assertIn('RAM firmware', products)
                self.assertEqual(extras.intersection(products), expected)

    def test_a_key_covers_every_header_its_sources_include(self):
        for board in ('erhai', 'opd2515'):
            with self.subTest(board), patch.dict(os.environ, BOARD_DIR=str(REPO / 'boards' / board)):
                self.check_headers()

    def check_headers(self):
        sources = runpy.run_path(str(SUPPORT / 'product_cache.py'))['sources']
        repository = [p for d in ('boards', 'boot', 'drivers', 'firmware', 'tools', 'userland') for p in sources(REPO / d)
                      if p.suffix in CODE and 'tests' not in p.parts]

        def included(source, name):
            beside = (source.parent / name).resolve()
            return {beside} if beside in repository else {p for p in repository if p.as_posix().endswith('/' + name)}

        for product, key in keys().items():
            with self.subTest(product):
                opened.clear()
                key()
                covered = {p for p in repository if str(p) in opened}
                self.assertTrue(covered)
                missing = {f'{name} of {source.relative_to(REPO)}'
                           for source in covered for name in INCLUDE.findall(source.read_text())
                           if (found := included(source, name)) and not found & covered}
                self.assertEqual(missing, set())


if __name__ == '__main__':
    unittest.main()
