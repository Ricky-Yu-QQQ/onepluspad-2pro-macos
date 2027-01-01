# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The board a build is for: boards/erhai, or the directory tools/build --board-dir names. All other code takes the
paths of the board's files, its parameters and its driver modules from here.

A board directory holds board.toml, gop.toml (omitted for [display.survey]), one device tree source (.dts),
status-profile.json5 for the status app and modules.toml, which says where the board's drivers, vendor firmware
and pins are and which drivers it has. A uefi.patch there is applied over firmware/erhai/uefi-erhai.patch."""
import os
import re
from pathlib import Path
import tomllib

REPO = Path(__file__).resolve().parents[1]
DEFAULT = REPO / 'boards/erhai'
DIR = Path(os.environ.get('BOARD_DIR', DEFAULT))   # tools/build --board-dir sets it for the steps it runs
TOML, GOP = DIR / 'board.toml', DIR / 'gop.toml'
DTS, = DIR.glob('*.dts')
UEFI_PATCHES = [REPO / 'firmware/erhai/uefi-erhai.patch', *DIR.glob('uefi.patch')]
CONFIG = tomllib.loads(TOML.read_text())
# Firmware needs the volume labels even on a board with no installer geometry.
ESP_NAME = 'macos_esp'
LINUX_ROOTFS_NAME = 'linux_rootfs'
_manifest = tomllib.loads((DIR / 'modules.toml').read_text())
DRIVERS, FIRMWARE, PINS = (Path(os.path.normpath(DIR / _manifest[name])) for name in ('drivers', 'firmware', 'pins'))
SECPART = Path(os.path.normpath(DIR / _manifest['secpart'])) if 'secpart' in _manifest else FIRMWARE / 'SecParti.cfg'
MODULES = tuple(_manifest['modules'])   # what the kernel collection links, in this order
GROUPS = _manifest['group']             # {directory of DRIVERS: what its compile.py builds and what it includes}

SOC = CONFIG.get('project', {}).get('soc', 'sm8750')
# The host borrows DWC3. Include its codeless stack in validation before driver filtering.
_usb_host = {'Sm8750UsbHost', 'Sm8750UsbHostStackA2', 'Sm8750XhciHost'}
USB_HOST = not _usb_host.isdisjoint(MODULES)
if USB_HOST:
    if not (_usb_host | {'Sm8750Dwc3'}).issubset(MODULES):
        raise ValueError('USB host requires DWC3 and the complete host stack')
    if SOC == 'sm8845':
        raise ValueError('SM8845 supports only the DWC3 survey')


# Build containers see this repository at /project, and a board from outside it at /board.
PATHS = tuple(dict.fromkeys((DIR, DRIVERS, FIRMWARE, PINS)))
_OUTSIDE = not DIR.is_relative_to(REPO)
_ROOT = Path(os.path.commonpath(PATHS)) if _OUTSIDE else REPO


def boot_spmi(config):
    """Menu inputs use the same SPMI fields as tools/boot-hook.py, independent of a torch."""
    alor = config.get('project', {}).get('soc') == 'sm8845'
    if alor:
        boot = config['boot']
        if any(value for section, prefix in (('stage0', 'sdam_'), ('menu', 'reboot_'))
               for name, value in boot.get(section, {}).items() if name.startswith(prefix)):
            raise ValueError('SM8845 has no assigned boot SDAM or reboot channel')
    if not alor and 'spmi' not in config:
        return {**config['adt']['chosen']['erhai-torch']['u64'], 'spmi-major': 7}
    bus = config['spmi']
    # The legacy cnfg field is where the boot clients read APID owners.
    # On v8 this is bus 0 chnl_owner, not cnfg (spmi-pmic-arb.c:1559-1574,1918-1922).
    if alor and bus['spmi_cnfg'] != 0x0c42a000:
        raise ValueError('SM8845 requires the bus 0 chnl_owner window')
    return {'spmi-major': 8 if alor else 7, 'spmi-core': bus['spmi_core'], 'spmi-config': bus['spmi_cnfg'],
            'spmi-observer': bus['spmi_obsv'], 'spmi-channels': bus['spmi_chnl']}


def gpu_target():
    """KGSL chip ID for Metal and the corresponding generation in the two stock firmware tables."""
    # Erhai GpuInputs.h, alorMesaProfile and each board's gpu/StockFirmware.h.
    if SOC == 'sm8750':
        return 0x44050001, 'gen80000'
    if SOC == 'sm8845':
        return 0x44030a20, 'gen80900'
    raise ValueError(f'No GPU target for {SOC}')


def gpu_firmware():
    """Read the four positional entries consumed by Sm8750GpuBoard."""
    source = DRIVERS / 'gpu/StockFirmware.h'
    table = re.search(r'\bkFiles\s*\[\s*\]\s*=\s*\{(.*?)\}\s*;', source.read_text(), re.S)
    if not table:
        raise ValueError(f'Missing GPU firmware table in {source}')
    row = re.compile(r'\s*\{\s*"([a-zA-Z0-9_]+\.[a-zA-Z0-9]+)"\s*,\s*(\d+)\s*,\s*\{([^{}]+)\}\s*\}\s*(,?)')
    entries = {}
    _, prefix = gpu_target()
    rest = table[1]
    for slot in ('gmu.bin', 'sqe.fw', 'aqe.fw', 'zap.mbn'):
        match = row.match(rest)
        if not match:
            raise ValueError(f'Missing or invalid GPU firmware slot {slot} in {source}')
        name, length, values, comma = match.groups()
        if not comma and slot != 'zap.mbn':
            raise ValueError(f'Expected separator after GPU firmware slot {slot} in {source}')
        stem, _, suffix = name.rpartition('_')
        if stem != prefix or suffix != slot:
            raise ValueError(f'Expected GPU firmware slot {prefix}_{slot} for {SOC} in {source}')
        digest = bytes(int(x.strip(), 0) for x in values.rstrip().removesuffix(',').split(','))
        if not 0 < int(length) <= 0xffffffff or len(digest) != 32:
            raise ValueError(f'Invalid GPU length or digest for {name} in {source}')
        entries[name] = (int(length), digest)
        rest = rest[match.end():]
    if rest.strip():
        raise ValueError(f'Unexpected GPU firmware entries in {source}')
    return entries


def kernel_flags():
    """Board inputs to XNU and to the driver compile recipes it emits."""
    if SOC not in ('sm8750', 'sm8845'):
        raise ValueError(f'Unsupported project.soc {SOC!r}')
    offset = CONFIG.get('sleep', {}).get('sdam_poll_offset', 0)   # zero disables the record
    if offset and not 0x40 <= offset <= 0x78:
        raise ValueError(f'sleep.sdam_poll_offset {offset:#x} outside SDAM2 nvmem window 0x40..0x78')
    return (f'-DXNU_SOC_{SOC.upper()}=1', f'-DSM8750_SLEEP_SDAM_OFFSET={offset:#x}')


def container_path(path):
    return Path('/board' if _OUTSIDE else '/project') / path.relative_to(_ROOT)


def docker_args():
    """What a container run with this repository at /project needs to find the board."""
    if DIR == DEFAULT:
        return []
    if not _OUTSIDE:
        return ['-e', f'BOARD_DIR={container_path(DIR)}']
    mounts = [arg for path in PATHS for arg in ('-v', f'{path}:{container_path(path)}:ro')]
    return [*mounts, '-e', f'BOARD_DIR={container_path(DIR)}']
