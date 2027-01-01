#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Generate the sensor driver configuration from the board description."""
import json
import sys
import tomllib
from pathlib import Path


def axis_map(matrix):
    # iio-sensor-proxy and SensorsOrient use opposite vertical screen axes.
    # sfx_accel_ios already negates all three accelerometer components.
    axes = []
    for row, sign in zip(matrix, (1, -1, 1), strict=True):
        if sorted(abs(x) for x in row) != [0, 0, 1]:
            raise ValueError("Expected a signed axis permutation")
        column = next(i for i, x in enumerate(row) if x)
        axes.append(("+" if row[column] * sign > 0 else "-") + "xyz"[column])
    if len({axis[1] for axis in axes}) != 3:
        raise ValueError("Each accelerometer axis must occur once")
    return "a" + "".join(axes)


def inputs(spec):
    """The board facts shared by the native driver and the rotation agent."""
    soc = spec.get("project", {}).get("soc", "sm8750")
    sensors = spec["sensors"]
    smmu, size = spec["audio"]["smmu"], spec["audio"]["smmu_size"]
    bank = sensors["context_bank"]
    if type(bank) is not int or not 0 <= bank <= 0xff:
        raise ValueError("Expected an 8-bit FastRPC context bank")
    if soc == "sm8845":
        # Only the coherent LPASS compute-cb@3 owner on Ivy A.32.
        if (bank, sensors["stream_groups"], smmu, size) != (5, [[0x1005, 0x80], [0x1045, 0x20]], 0x15000000, 0x100000):
            raise ValueError("Invalid Alor LPASS sensor streams or Apps SMMU")
        reserved = {}
        for label, base, count in sensors["reserved"]:
            if label in reserved or base < 0 or count <= 0 or base + count >= 1 << 64:
                raise ValueError("Invalid Alor sensor reservation")
            reserved[label] = (base, count)
        if (reserved.get("cvp") != (0x9d000000, 0x700000) or reserved.get("cdsp") != (0x9d700000, 0x1900000)
                or reserved.get("lcp-dare") != (0x880000000, 0x6000000)):
            raise ValueError("Missing Alor sensor reservation")
    elif soc != "sm8750":
        raise ValueError(f"Unsupported sensor SoC {soc}")
    return soc, sensors, smmu, size


def main(board, output):
    soc, sensors, smmu, size = inputs(tomllib.loads(board.read_text()))
    ranges = sensors["reserved"]
    cdsp = next(row for row in ranges if row[0] == "cdsp")
    entries = [f"    {{0x{base:x}ull, 0x{size:x}ull, {json.dumps(name)}}}"
               for name, base, size in ranges]
    bank = sensors["context_bank"]
    (sid_a, mask_a), (sid_b, mask_b) = sensors["stream_groups"]
    light = sensors.get("light", "ambient_light")
    output.write_text("\n".join([
        "// SPDX-License-Identifier: BSD-2-Clause-Patent", "#pragma once",
        *(['#define PS_ALOR 1'] if soc == "sm8845" else []),
        f'#define PS_ACCEL_AXES {json.dumps(axis_map(sensors["mount_matrix"]))}',
        f'#define PS_TYPE_LIGHT {json.dumps(light)}', f'#define PS_LIGHT_RGB {int(light in ("rgb", "wise_rgb"))}',
        f'#define SL_PARTITION {json.dumps(sensors["esp_label"])}',
        f'#define SL_PATH {json.dumps(sensors["esp_path"])}',
        f'#define PS_CONTEXT_BANK {bank}u',
        f'#define PS_STREAM_A 0x{sid_a:x}u', f'#define PS_STREAM_A_MASK 0x{mask_a:x}u',
        f'#define PS_STREAM_B 0x{sid_b:x}u', f'#define PS_STREAM_B_MASK 0x{mask_b:x}u',
        f'#define PS_SMMU_BASE 0x{smmu:x}ull',
        f'#define PS_SMMU_BYTES 0x{size:x}ull',
        f'#define PS_CDSP_BASE 0x{cdsp[1]:x}ull', f'#define PS_CDSP_BYTES 0x{cdsp[2]:x}ull',
        "#define PS_RESERVED_RANGES " + ", ".join(entries), ""]))


if __name__ == "__main__":
    main(*map(Path, sys.argv[1:]))
