# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Bind common policy to Mini's existing workers in the private build tree."""
from pathlib import Path
import re
import shutil

PORT = Path(__file__).resolve().parent


def literal(path, name):
    value, = re.findall(r'^\s*(?:constexpr uint32_t )?' + name +
                        r'\s*=\s*(0x[0-9a-fA-F]+|[0-9]+)u?\s*[,;]', path.read_text(), re.M)
    return int(value, 0)


def policy(kit, repo, change):
    soc = repo / 'drivers/soc'
    gpu = soc / 'gpu/Sm8750Gpu/adreno830'
    shared = kit / 'shared'
    shared.mkdir()
    for src in (soc / 'thermal/Governor.h', soc / 'thermal/Scmi.h', gpu / 'A830Governor.h'):
        shutil.copyfile(src, shared / src.name)
    for name in ('MiniPolicy.h', 'MiniFrame.h'):
        shutil.copyfile(PORT / name, kit / name)
    # Governor.h also declares unused SCMI algorithms. Supply the Mini type
    # extent without importing an Erhai base address or any transport.
    size = literal(kit / 'Opd2515PowerProto.h', 'kPdpShmemSize')
    if size != 128:
        raise ValueError('unexpected Mini SCMI mailbox')
    (shared / 'ErhaiThermalBoard.h').write_text(
        '#pragma once\nnamespace sm8750thermal::scmi {\n'
        f'constexpr uint32_t kShmemBytes = {size}u;\n}}\n')
    votes = gpu / 'platform/sm8750/Sm8750BandwidthVotes.h'
    rise, hold = (literal(votes, key) for key in ('WindowMs', 'HoldMs'))
    if not 0 < rise < hold <= 128:
        raise ValueError('DDR timing outside Mini sampling window')
    (shared / 'MiniDelays.h').write_text(
        '#pragma once\nnamespace opd2515_coord {\n'
        f'constexpr unsigned kRiseMs = {rise}u, kHoldMs = {hold}u;\n}}\n')

    path = kit / 'Opd2515Coord.h'
    source = path.read_text()

    def section(start, end):
        return source[source.index(start):source.index(end)]

    change(path, [
        (section('// Optional OPD2515', '// Sample each core separately'),
         '#pragma once\n#include "MiniPolicy.h"\n\nnamespace opd2515_coord {\n\n'),
        (section('// Single GPU worker.', '// Each rise has to last'), ''),
        ('core.wall >= 900u', 'core.wall >= gov::kBoostPermille'),
        ('/ (800u * 1024u)', '/ (gov::kTargetPermille * 1024u)'),
        ('core.work) * 5u / 4u', 'core.work) * 1000u / gov::kTargetPermille'),
        ('ms - since[i] >= 8u', 'ms - since[i] >= kRiseMs'),
        ('ms - lowerSince < 64u', 'ms - lowerSince < kHoldMs'),
    ])
    change(kit / 'Opd2515GpuProbe.cpp', [
        ('extern "C" uint64_t opd2515_coord_session(void);', '''#include "MiniFrame.h"
static opd2515_coord::Frames gFrames = {};
static uint64_t frameTimeNs() {
    uint64_t now = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &now);
    return now;
}
extern "C" void opd2515_coord_frame(uint64_t session) {
    gFrames.observe(session, frameTimeNs());
}'''),
        ('gCoordWork.tick(session, gGpuMhz[prevOpp], busyNs, spanNs);',
         'gCoordWork.tick(session, gGpuMhz[prevOpp], busyNs, spanNs, nowNs,\n'
         '        session ? gFrames.newest() : 0, frameTimeNs);'),
        ('capTable, bwGxCapOpp, gMinMhz, demand);', 'capTable, bwGxCapOpp, gMinMhz, gCoordWork.requiredMhz());'),
    ])


def outputs(kit, change):
    path = kit / 'Opd2515DpuProbe.cpp'
    power = '#include "Opd2515PowerProto.h"'
    change(path, [(power, power + '''
#include "MiniFrame.h"
static opd2515_coord::Pending gInternal = {}, gExternal = {};''')])
    for output, pending, write, live in [
        ('dpu', 'gInternal', 'mmioWr32(gDir.mdss, kCtl0FlushOff, kFlushMask);',
         '!__atomic_load_n(&gUlpsActive, __ATOMIC_ACQUIRE) && !__atomic_load_n(&gFlipHold, __ATOMIC_ACQUIRE)'),
        ('dpout', 'gExternal', 'opd2515_dpwide::showPicture(io, mixers, part, iova, stride);',
         '__atomic_load_n(&gDpo.hwOn, __ATOMIC_ACQUIRE) != 0u'),
    ]:
        text = path.read_text()
        start = text.index(f'bool opd2515_{output}_flip(')
        middle = text.index(f'bool opd2515_{output}_flushed(', start)
        flip = text[start:middle]
        flush = text[middle:text.index('\n}', middle)]
        check, = [line for line in flush.splitlines() if line.startswith('    return (mmioRd32(')]
        if flip.count(write) != 1 or flush.count('return true;') != (2 if output == 'dpu' else 1):
            raise ValueError(f'unexpected {output} flip path')
        # Sample ownership before submission. Only arm after the actual write.
        submit = f'const auto owner = opd2515_coord_session();\n    {write}\n    {pending}.arm(owner);'
        complete = check.replace('return ', 'const bool done = ') + (
            f'\n    {pending}.complete(done, {live});\n    return done;')
        change(path, [
            (flip, flip.replace('{\n', '{\n    ' + pending + '.arm();\n', 1).replace(write, submit)),
            (flush, flush.replace(') return true;', ') { return true; }')
             .replace('return true;', pending + '.arm(); return true;').replace(check, complete)),
        ])

    # The first frame or a format change can block in describeToGuest.
    # Count matched output before either exchange with the guest.
    describe = 'if (!s->describedToGuest) s->describedToGuest = describeToGuest(s, fullRangeFormat(f->view.format));'
    change(kit / 'qcom_iris/kernel/VtHost.cpp', [
        ('#include "VtWire.h"', '#include "VtWire.h"\n#include "../../MiniFrame.h"'),
        (describe, 'opd2515_coord::encoded(avccSize);\n        ' + describe),
    ])
    # The provider also links VtHost alone to its fake kernel for decoder tests.
    change(kit.parents[2] / 'tests/host_shims/vt_host/VtHostKernel.h', [
        ('#include <stdint.h>', '''#include <stdint.h>
extern "C" inline uint64_t opd2515_coord_session(void) { return 0; }
extern "C" inline void opd2515_coord_frame(uint64_t) { __builtin_trap(); }'''),
    ])
