#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compare host-built Mini artifacts. The two arguments are directories, never devices."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import tomllib

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from build import COMMON, DEVICE, PORT, PROFILE, PROVIDER, REPO, UNIXNU, clean_revision, git, pinned, require, run


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def normalized_adt(path):
    data = path.read_bytes()
    seed = b'random-seed'.ljust(32, b'\0') + struct.pack('<I', 256)
    require(data.count(seed) == 1, 'ambiguous random seed')
    start = data.index(seed) + len(seed)
    require(start + 256 <= len(data), 'short ADT')
    return data[:start] + data[start + 256:]


def symbols(work, kernel):
    report = json.loads((work / 'kernel/kernel.json').read_bytes())
    require(report['mapping_complete'] and report['candidate_written'] and report['page_size'] == 4096
            and not (report['allow_missing'] or report['missing'] or report['stubbed'])
            and report['candidate_sha256'] == sha(kernel), 'incomplete or stale XnuPrelink report')
    folder = work / 'tree/build/native-legacy-display'
    driver = json.loads((folder / 'build-report.json').read_bytes())
    require(driver['original_instructions_modified'] is False, 'unexpected instructions changed')
    archive = folder / 'libNativeLegacyDisplay.late.a'
    users = subprocess.check_output(['nm', '-A', '-arch', 'arm64e', '-u', archive], text=True)
    for output in ('dpu', 'dpout'):
        for call in ('flip', 'flushed'):
            require(f':NativeLegacyDisplay.late.o: _opd2515_{output}_{call}\n' in users,
                    f'missing native display caller for {output} {call}')
    platform = work / 'tree/build/armdt-platform/libArmDTPlatform.a'
    linked = subprocess.check_output(['nm', '-A', '-arch', 'arm64e', '-gU', archive, platform], text=True)
    functions = {(line.rsplit(':', 2)[-2], line.split()[-1]) for line in linked.splitlines() if ' T ' in line}
    exports = set(subprocess.check_output(['nm', '-arch', 'arm64e', '-gjU', kernel], text=True).splitlines())
    public = {name for name in exports if name.startswith(('_opd2515_', '_sm8845_'))}
    manifest = tomllib.loads((PORT / 'modules.toml').read_text())
    native = manifest['native']
    upstream = set(tomllib.loads((REPO / 'boards/erhai/modules.toml').read_text())['modules'])
    require(native and native.keys() <= upstream, 'stale upstream module in Mini link checks')
    print('No Mini mapping for', ', '.join(sorted(upstream - native.keys())) or 'none')
    for member, name in [*native.values(), *manifest['additional'].items()]:
        require(name in exports and (member, name) in functions, f'missing {member} or {name}')
    print(len(native), 'upstream mappings,', len(manifest['additional']), 'other Mini checks,',
          len(public), 'platform symbols')
    return public


def check_identity(identity, meta, revision, adapted):
    require(all(identity[k] == meta[k] for k in ('git_sha', 'release', 'build_id', 'dirty')),
            'driver and image identities differ')
    prefix = revision[:8] + '-'
    require(identity['git_sha'] == revision[:8] and identity['dirty'] is adapted
            and identity['build_id'].startswith(prefix), 'build does not match the source revision')
    if adapted:
        require(identity['release'] == 'mini-' + (REPO / 'VERSION').read_text().strip()
                and len(identity['build_id']) == len(prefix) + 8, 'missing board or staged driver fingerprint')
    else:
        require(identity['build_id'] == prefix + 'clean', 'expected a stock provider baseline')


def unpack(root, dest, revision, adapted):
    image = root / 'out/opd2515-stage6b.img'
    require(image.is_file(), 'expected regular host image')
    meta = json.loads(image.with_suffix('.img.meta.json').read_bytes())
    work = root / 'work/UniXNU' / PROFILE
    identity = json.loads((work / 'tree/build/opd2515-drivers/build-identity.json').read_bytes())
    check_identity(identity, meta, revision, adapted)
    require(sha(image) == meta['bootimg_sha256'] and image.stat().st_size == meta['bootimg_size'], 'wrong image')
    payload = json.loads((work / 'payload/payload.json').read_bytes())
    with image.open('rb') as fp:
        header = fp.read(48)
    magic, size, _, length, _, second, _, _, page, version = struct.unpack_from('<8s9I', header)
    require(magic == b'ANDROID!' and page == 4096 and not second and version == 0, 'not the GBL v0 image')
    offset = page + (size + page - 1) // page * page
    require(offset + length == image.stat().st_size and length == payload['payload_bytes'], 'payload extent')
    # scripts/pack_bootimg.py writes UniXNU.efi and a FAT volume. Only
    # the payload-dependent digest in the v0 header should change here.
    with image.open('rb') as fp:
        prefix = fp.read(offset)
    id_start = struct.calcsize('<8s10I16s512s')
    loader = prefix[:id_start] + prefix[id_start + hashlib.sha1().digest_size:]
    dest.mkdir()
    volume = f'{image}@@{offset}'
    checked = []

    def extract(name):
        target = dest / Path(name).name
        path = '::/EFI/UniXNU/' + name
        run('mcopy', '-i', volume, path, target)
        checked.append(path)
        return target

    cfg = extract('unixnu.toml')
    boot = tomllib.loads(cfg.read_text())
    entry, = [entry for entry in boot['entry'] if entry['id'] == boot['boot']['default']]
    require(entry['path'] == 'Payloads/kernel.macho' and entry['id'] == 'xnu', 'unexpected default')
    args = set(entry['args'].split())
    require({'data-persist=2', 'opd-stage7=2'} <= args and
            not any(arg.startswith(('data-reset', 'opd-autoreset', 'init-data')) for arg in args), 'boot arguments')
    kernel = extract(entry['path'])
    require(sha(kernel) == sha(work / 'kernel/kernel.macho') == meta['kernel_macho_sha256']
            == payload['payload_kernel_sha256'], 'embedded kernel differs')
    k = kernel.read_bytes()
    for signature in (meta['build_id'].encode(), b'freq coord status', b'[slph] begin', b'platform-sleep=1'):
        require(signature in k, f'kernel lacks {signature!r}')
    # Check the actual absolute mouse and five-finger report descriptors.
    for axis, limit, physical in ((0x30, 1679, 1210), (0x31, 2519, 1820)):
        finger = struct.pack('<BBBH BH', 9, axis, 0x26, limit, 0x46, physical)
        mouse = struct.pack('<BBBBBH', 9, axis, 0x15, 0, 0x26, limit)
        require(k.count(finger) >= 5 and mouse in k, 'HID logical or physical range changed')
    adt = extract('Payloads/kernel.macho.adt')
    require(sha(adt) == payload['adt_sha256'], 'wrong embedded ADT')
    dtb = dest / 'recompiled.dtb'
    run('dtc', '-q', '-i', root / 'board/sm8845/dts', '-I', 'dts', '-O', 'dtb', '-o', dtb,
        root / DEVICE / 'dts/opd2515.dts')
    require(sha(dtb) == sha(work / 'device-tree/hardware.dtb'), 'wrong source for DTB')
    files = {name: sha(extract('Payloads/' + name)) for name in
             ('kernel.macho.gpuaddon', 'kernel.macho.trustcache', 'scratch-data.img', 'kernel.macho.vroot')}
    files['boot header and UniXNU.efi'] = hashlib.sha256(loader).hexdigest()
    files['DarwinBoot.efi'] = sha(extract('Drivers/DarwinBoot.efi'))
    paths = subprocess.check_output(['mdir', '-a', '-b', '-s', '-i', volume, '::/'], text=True).splitlines()
    require(sorted(p for p in paths if not p.endswith('/')) == sorted(checked), 'unexpected FAT file inventory')
    print(meta['build_id'], 'kernel', sha(kernel), 'image', meta['bootimg_sha256'])
    return cfg.read_bytes(), files, normalized_adt(adt), sha(dtb), symbols(work, kernel)


def trace(root, assembled, name):
    kit = DEVICE / 'package'
    run('c++', '-std=c++17', '-O1', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
        '-fno-sanitize-recover=all', '-I', root / kit, '-I', assembled / kit, '-I', COMMON,
        HERE / 'panel.cpp', '-o', name)
    return subprocess.check_output([name])


def coordination(work):
    drivers = work / 'build/opd2515-drivers'
    shared = work / 'kits/opd2515/shared'
    soc = REPO / 'drivers/soc'
    for src in (soc / 'thermal/Governor.h', soc / 'thermal/Scmi.h',
                soc / 'gpu/Sm8750Gpu/adreno830/A830Governor.h'):
        require(sha(shared / src.name) == sha(src), f'outdated {src.name}')
    for name in ('Opd2515GpuProbe', 'Opd2515DpuProbe', 'Opd2515ThermalPower', 'iris_VtHost'):
        obj = drivers / (name + '.o')
        dep = obj.with_suffix('.o.d').read_text()
        if name in ('Opd2515GpuProbe', 'Opd2515ThermalPower'):
            for h in ('MiniPolicy', 'shared/Governor', 'shared/A830Governor', 'shared/MiniDelays'):
                require('/' + h + '.h' in dep, f'{name} missed {h}')
        if name != 'Opd2515ThermalPower':
            require('/MiniFrame.h' in dep, f'{name} missed completion hook')
            table = subprocess.check_output(['nm', '-arch', 'arm64e', obj], text=True)
            kind = 'T' if name == 'Opd2515GpuProbe' else 'U'
            require(f' {kind} _opd2515_coord_frame\n' in table, f'missing frame hook in {name}')


def compare(baseline, assembled):
    revision = clean_revision(REPO)
    pinned(baseline, PROVIDER)
    require(git(assembled, 'rev-parse', 'HEAD') == PROVIDER, 'wrong staged Mini revision')
    require(sha(assembled / DEVICE / 'modules.toml') == sha(PORT / 'modules.toml'), 'stale link manifest')
    for root in (baseline, assembled):
        pinned(root / 'work/UniXNU', UNIXNU)
    work = assembled / 'work/UniXNU' / PROFILE / 'tree'
    require((work / 'kits/opd2515').samefile(assembled / DEVICE / 'package'), 'stale driver kit')
    coordination(work)
    for source in ('Sleep.cpp', 'SleepPlan.h', 'SleepHistory.h', 'SleepVotes.h', 'SleepGuard.h'):
        path = DEVICE / 'package' / ('Opd2515' + source)
        require(sha(baseline / path) == sha(assembled / path), f'changed sleep path: {source}')
    for name in ('opd2515-hid/Opd2515TouchHid', 'opd2515-drivers/Opd2515DpuProbe',
                 'native-legacy-display/NativeLegacyDisplay'):
        dep = work / 'build' / (name + '.o.d')
        require('/TouchBoard.h' in dep.read_text(), f'{name} missed the generated board')
    with tempfile.TemporaryDirectory() as folder:
        tmp = Path(folder)
        before = trace(baseline, assembled, tmp / 'before')
        after = trace(assembled, assembled, tmp / 'after')
        require(before == after, 'Mini HID bytes changed')
        print('Equivalent touch traces, bytes', len(before))
        first = unpack(baseline, tmp / 'stock', PROVIDER, False)
        second = unpack(assembled, tmp / 'port', revision, True)
        require(len(first) == len(second) == 5 and first[4], 'missing comparison data')
        require(second[4] == first[4] | {'_opd2515_coord_frame'} and '_opd2515_coord_frame' not in first[4],
                'unexpected platform export changes')
        for label, a, b in zip(('configuration', 'loaders and runtime payloads', 'ADT outside random-seed', 'DTB'), first, second):
            require(a == b, label + ' changed')
            print('Unchanged', label)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('baseline', type=Path)
    parser.add_argument('assembled', type=Path)
    args = parser.parse_args()
    compare(args.baseline.resolve(), args.assembled.resolve())
