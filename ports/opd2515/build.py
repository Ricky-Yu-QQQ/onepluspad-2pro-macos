#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build the OPD2515 external board on macOS in a fresh directory."""
import argparse
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tomllib

import coord

PORT = Path(__file__).resolve().parent
REPO = PORT.parents[1]
COMMON = REPO / 'drivers/common/touch'
PINS = tomllib.loads((REPO / 'pins/opd2515.lock.toml').read_text())
PROVIDER = PINS['provider']['commit']
UNIXNU = PINS['unixnu']['commit']
DEVICE = Path('board/opd2515')
PROFILE = Path('out/opd2515/macos-27.3-26C5035r/opd2515_macos')


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def run(*command, **kwargs):
    subprocess.run(command, check=True, **kwargs)


def git(root, *args):
    # A hook can export GIT_DIR or GIT_INDEX_FILE. They override git -C,
    # even for init and checkout into a new build directory.
    require(not any(os.environ.get(k) for k in ('GIT_DIR', 'GIT_WORK_TREE', 'GIT_COMMON_DIR', 'GIT_INDEX_FILE')),
            'unset Git worktree overrides')
    return subprocess.check_output(['git', '-C', root, *args], text=True).strip()


def clean_revision(root):
    require(not git(root, 'status', '--porcelain', '--untracked-files=no', '--ignore-submodules=untracked'),
            f'modified sources in {root}')
    return git(root, 'rev-parse', 'HEAD')


def pinned(root, revision):
    require(clean_revision(root) == revision, f'expected {revision} in {root}')


def checkout(store, revision, target):
    # Also supports a shallow object store containing FETCH_HEAD but no branch.
    target.mkdir(mode=0o700)
    git(target, 'init', '-q')
    git(target, 'fetch', '-q', '--no-tags', '--depth=1', store.as_uri(), revision)
    git(target, 'checkout', '-q', '--detach', revision)
    pinned(target, revision)


def change(path, replacements):
    source = path.read_text()
    for old, new in replacements:
        require(source.count(old) == 1, f'expected one {old!r} in {path.name}')
        source = source.replace(old, new)
    path.write_text(source)


def panel(board):
    kit = board['DRIVERS']
    require(kit == board['DIR'] / 'package' and not board['MODULES'] and not board['GROUPS'],
            'the OPD2515 archive and a native kext list cannot be combined')
    cfg = board['CONFIG']
    require(not {'touch', 'installer', 'keyboard', 'variants'}.intersection(cfg)
            and cfg['tlmm']['reserved_ranges'] == [], 'unexpected Erhai hardware')
    run(sys.executable, COMMON / 'board-header.py', board['TOML'], kit / 'TouchBoard.h')
    # Preserve original dimensions as independent compile-time bounds. A port
    # sync must never rescale the 44-byte GT9966 reports to Erhai's HID range.
    for consumer, width, height, x, y in (
        ('Display', 'kPanelWidthPx', 'kPanelHeightPx', '1680u', '2520u'),
        ('Touch', 'kPanelMaxX', 'kPanelMaxY', '1679', '2519'),
    ):
        path = kit / f'Opd2515{consumer}Proto.h'
        edits = [('#pragma once', '#pragma once\n#include "TouchBoard.h"')]
        for name, original, axis in ((width, x, 'width'), (height, y, 'height')):
            line, = [s for s in path.read_text().splitlines() if f' {name} ' in s and s.startswith('constexpr ')]
            value = f'sm8750touchboard::panel_{axis}' + (' - 1' if consumer == 'Touch' else '')
            require(line.endswith('= ' + original + ';'), f'unexpected {name} declaration')
            edits.append((line, line.split('=')[0] + f'= {value};\nstatic_assert({name} == {original});'))
        change(path, edits)
    with (kit / 'Opd2515DisplayProto.h').open('a') as header:
        for dim in ('width', 'height'):
            header.write(f'\nstatic_assert(sm8750touchboard::panel_{dim}_tenths_mm == '
                         f'10 * opd2515_disp::kPanel{dim.title()}Mm);\n')


def prepare(source, output):
    pinned(source, PROVIDER)
    for root in (source, REPO):
        require(not output.is_relative_to(root), f'build output must be outside {root}')
    checkout(source, PROVIDER, output)
    device = output / DEVICE
    with (device / 'board.toml').open('a') as config:
        config.write('\n' + (PORT / 'board.toml').read_text())
    shutil.copyfile(PORT / 'modules.toml', device / 'modules.toml')
    # UniXNU follows [device_tree].source. Both loaders see that very file.
    (device / 'opd2515.dts').symlink_to('dts/opd2515.dts')
    previous = os.environ.get('BOARD_DIR')
    try:
        os.environ['BOARD_DIR'] = str(device)
        build_tools = runpy.run_path(str(REPO / 'tools/build'))
        board = build_tools['board_files']()
        require(not build_tools['driver_groups'](), 'unexpected kernel collection driver')
    finally:
        if previous is not None:
            os.environ['BOARD_DIR'] = previous
        else:
            os.environ.pop('BOARD_DIR', None)
    cfg = board['CONFIG']
    require(board['DIR'] == device and cfg['board']['name'] == 'opd2515' and cfg['board']['soc'] == 'SM8845'
            and cfg['device_tree']['source'] == 'device:dts/opd2515.dts'
            and board['DTS'].samefile(device / 'dts/opd2515.dts'), 'wrong OPD2515 board or device tree')
    panel(board)
    coord.policy(board['DRIVERS'], REPO, change)
    coord.outputs(board['DRIVERS'], change)
    # Swift 6.2.4 cannot infer String + Substring + String in the keyboard
    # built by the provider's host UI gate. Materialize only the sliced text.
    change(output / 'tools/tablet/OPDTouchControl/Keyboard/OPDQuickTypeEngine.swift', [
        ('first.text + reading.dropFirst(first.consumed) + suffix',
         'first.text + String(reading.dropFirst(first.consumed)) + suffix'),
    ])
    return board


def check_config(unix):
    config = tomllib.loads((unix / 'unixnu.local.toml').read_text())['build']
    local = {'clang_bin', 'kernel_sdk', 'kernel_tools', 'unique_chip_id', 'jobs',
             'device', 'data_ramdisk', 'gpu_addon', 'owner_trust_cache'}
    extra = config.keys() - local
    require(not extra, f'unsupported UniXNU overrides: {sorted(extra)}')
    require((unix / config['device']).resolve() == unix.parents[1] / DEVICE, 'unexpected UniXNU device')
    for key in ('data_ramdisk', 'gpu_addon', 'owner_trust_cache'):
        require((unix / config[key]).resolve().parent == unix / PROFILE / 'runtime', f'unexpected {key}')


def copy_inputs(source, output):
    """Clone only the prepared inputs. Never reuse a kernel, active build, or output symlink."""
    unix = Path('work/UniXNU')
    original = source / unix
    pinned(original, UNIXNU)
    require((original / '.git').is_dir() and not (original / '.git').is_symlink()
            and all(line.startswith(' ') for line in subprocess.check_output(
                ['git', '-C', original, 'submodule', 'status'], text=True).splitlines()),
            'use an independent UniXNU checkout with initialized submodules')
    check_config(original)
    tree = unix / PROFILE / 'tree'
    inputs = [Path('inputs'), Path('work/toolchain'), unix / 'out/ipsw', unix / 'out/feeds',
              unix / PROFILE / 'runtime', tree / 'build/verified-root-26C5035r']
    inputs += [unix / p.name for p in original.iterdir() if p.name not in {'out', 'build', '.cache'}]
    inputs += [tree / '.cache' / p for p in ('sources', 'IONetworkingFamily-188', 'fakeroot')
               if (source / tree / '.cache' / p).is_dir()]
    for rel in inputs:
        target = output / rel
        require((source / rel).resolve() == source / rel, f'use local inputs, found link at {rel}')
        target.parent.mkdir(parents=True, exist_ok=True)
        run('cp', '-cR', source / rel, target)
        if target.is_dir():
            for parent, dirs, files in os.walk(target):
                for item in dirs + files:
                    path = Path(parent) / item
                    if path.is_symlink():
                        require(path.resolve().is_relative_to(output), f'external link {path}')
    pinned(output / unix, UNIXNU)
    check_config(output / unix)  # absolute paths back into the source are unsafe


def build_env(unix, board, revision):
    # Even defconfig writes state.json. An inherited UNIXNU_OUT must never
    # point those writes at an existing checkout. Use only staged board data.
    env = {k: v for k, v in os.environ.items() if not k.startswith('UNIXNU_')}
    env.update(UNIXNU_OUT=str(unix / 'out'), UNIXNU_DEVICE=str(board), BOARD_DIR=str(board))
    env.pop('target', None)  # mig reads this as a clang input.
    for key in ('OPD_BUILD_LOCK_WRAPPED', 'OPD_BUILD_LOCK_BYPASS'):
        env.pop(key, None)
    # Identify the actual checkout even with a stale PROJECT_REVISION. Keep
    # the provider's separate fingerprint of all the staged driver changes.
    env.pop('OPD_BUILD_ID', None)
    env.update(OPD_BUILD_SHA=revision[:8],
               OPD_BUILD_RELEASE='mini-' + (REPO / 'VERSION').read_text().strip())
    return env


def build(source, output):
    revision = clean_revision(REPO)
    board = prepare(source, output)
    copy_inputs(source, output)
    unix = output / 'work/UniXNU'
    env = build_env(unix, board['DIR'], revision)
    run(sys.executable, 'scripts/prepare_runtime_inputs.py', 'check', cwd=output, env=env)
    run('./unixnu', 'defconfig', 'opd2515_macos_defconfig', cwd=unix, env=env)
    run('bash', 'scripts/build_and_audit.sh', '--skip-companion-sync', cwd=output, env=env)
    print('OPD2515 host candidate', output / 'out/opd2515-stage6b.img')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('provider', type=Path, help='prepared, pinned OPPO checkout')
    parser.add_argument('output', type=Path, help='new, separate directory on an APFS volume')
    args = parser.parse_args()
    build(args.provider.resolve(), args.output.resolve())
