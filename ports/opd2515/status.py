#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build an optional single-read diagnostic. Only the synthetic test is executed."""
import argparse
from pathlib import Path
import shutil
import tempfile
import tomllib

from build import DEVICE, PINS, PORT, PROVIDER, REPO, pinned, require, run

STATUS = PINS['status']['commit']


def compile_reader(provider, app, output):
    pinned(provider, PROVIDER)
    pinned(app, STATUS)
    pin = tomllib.loads((REPO / 'pins/erhaistatus.lock.toml').read_text())
    require(pin['erhaistatus']['version'] == '1.2.1', 'review the new ErhaiStatus data model')
    require(not any(output.is_relative_to(p) for p in (provider, app, REPO)), 'choose a separate output')
    require(not output.exists(), 'output must be a new file')
    flags = ['xcrun', 'clang++', '-std=c++17', '-fobjc-arc', '-Wall', '-Wextra', '-Werror',
             '-I', PORT, '-I', provider / DEVICE / 'package', '-I', app / 'src', '-framework', 'Foundation']
    with tempfile.TemporaryDirectory() as d:
        test, tool = Path(d) / 'test-status', Path(d) / 'mini-snapshot'
        run(*flags, '-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
            PORT / 'tests/status.mm', '-o', test)
        run(test)
        run(*flags, '-arch', 'arm64', '-O2', PORT / 'snapshot.mm', '-o', tool)
        with tool.open('rb') as src, output.open('xb') as dst:
            shutil.copyfileobj(src, dst)
    output.chmod(0o700)


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('provider', type=Path)
    cli.add_argument('erhaistatus', type=Path)
    cli.add_argument('output', type=Path)
    opts = cli.parse_args()
    compile_reader(opts.provider.resolve(), opts.erhaistatus.resolve(), opts.output.resolve())
