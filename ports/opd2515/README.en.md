<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# OPPO Pad Mini board port

[中文](README.md)

This branch connects OPD2515 to the OnePlus board loader and shared scheduling code. It builds a **GBL temporary boot candidate** for an existing OPPO Pad Mini macOS installation. Validation so far is on the host. Boot, temperature, battery life and wake on the device remain unverified.

## Integration boundaries

- [build.py](build.py) checks out the [pinned revisions](../../pins/opd2515.lock.toml) in a fresh APFS directory. It adds the [board fields](board.toml) and [module manifest](modules.toml) to a private Mini checkout. Upstream `board_files` and `driver_groups` in `tools/build` load that directory. Both projects see the same Mini DTS. The common touch generator supplies the 1680 × 2520 bounds. The Mini retains its GT9966 protocol, five-contact reports and HID physical calibration.
- The [Mini provider](https://github.com/Ricky-Yu-QQQ/OPPO-Pad-Mini-macOS-Release/tree/c13ecf5416836881c29d683a1c25670e3d1e8982) supplies SM8845 interrupts, TLMM, memory, UFS, display, A829, wireless, sensors and power. UniXNU includes those drivers through an arm64e archive at late link. The empty `modules = []` keeps OnePlus kernel collection modules out. The `native` entries identify functions that must be present in both the archive and the resulting kernel.
- Use `build.py` in this directory. The OnePlus installer, UEFI, SM8750 register tables and entire kernel collection are incompatible with this target. Building leaves devices, partitions, Stable, Next and Data alone. It produces no OTA and does not repackage companion applications.
- [coord.py](coord.py) integrates shared code at unique anchors in the temporary copy. Unexpected revisions, panel geometry or interfaces cause errors. Generated files stay in that copy. Neither original source tree shares the build output.

Of the 33 modules in Erhai v1.1.0, 32 have a Mini link check in `native`. The `additional` table checks ten more Mini entry points. The Erhai physical keyboard cover (`ErhaiKeyboard`) is unsupported. The clock registration function comes from the ArmDT archive and the rest from the late archive. Some paths share a driver, including audio input and output. BootGuard serves a related purpose but the boot protocols differ. A link check establishes code presence only. Verification lists upstream modules without a mapping after a sync.

## Source tests

Run at the repository root with Python 3.11 or newer and a C++17 compiler with ASan and UBSan. Set `MINI` to a clean checkout of the Mini provider at its locked revision. These tests need no tablet, private firmware or system image.

```sh
python3 ports/opd2515/tests/source.py "$MINI" -v
python3 tools/pr-check --base upstream/main
```

This branch's checker fetches the pinned test sources or accepts existing Git object stores in `OPD2515_SOURCE` and `OPD2515_STATUS`. Compiling the status reader requires macOS. Tests cover the real HID encoder, common routing, both display submission and completion paths, OPP selection, session changes and thermal caps. Only the tests use simulated hardware.

## Building on a Mac

Prepare an independent provider workspace using the [Mini build guide](https://github.com/Ricky-Yu-QQQ/OPPO-Pad-Mini-macOS-Release/blob/c13ecf5416836881c29d683a1c25670e3d1e8982/docs/BUILD_FROM_SOURCE.md) and this branch's source revisions. You need the macOS 27.3 26C5035r configuration, [UniXNU](https://github.com/GuangYiDing/UniXNU/tree/0fa722002fcb040bffda0ca516e6ceb0a513e1fe) with initialized submodules, a local toolchain, your own firmware inputs, IPSW and feeds, the verified root build directory and three runtime payloads. Point `work/UniXNU/unixnu.local.toml` at this workspace's board and runtime. Keep all local inputs outside this repository.

The test host used Apple Silicon, Xcode 26.3, Swift 6.2.4, LLVM 23.1.5, JDK 17, dtc 1.7.2 and mtools 4.0.50. Swift 6.2.4 needs an explicit conversion from `Substring` to `String` in the temporary QuickType copy. The original keyboard tests run unchanged. The following toolchain settings supply the architecture macro for the scheduler object and remove a warning suppression this Clang version does not recognize.

```sh
export SDKROOT="$(xcrun --sdk macosx --show-sdk-path)"
export MAKEFLAGS='sched_clutch.o_CFLAGS_ADD=-D__ARM_ARCH_8_2__=1'
export CCC_OVERRIDE_OPTIONS='#x-Wno-unnecessary-virtual-specifier'
python3 ports/opd2515/build.py "$MINI" "$NEW_BUILD"
python3 ports/opd2515/tests/verify.py "$BASELINE" "$NEW_BUILD"
```

`NEW_BUILD` must be a new path outside the source trees. UniXNU may fetch and verify missing public headers. The result is `out/opd2515-stage6b.img`. Use an unadapted full build of the same provider with matching inputs as `BASELINE`. Verification extracts the kernel and payloads from the image and checks prelink results, driver symbols, compile dependencies, boot arguments, touch descriptors and device trees. It also enumerates the FAT files and compares UniXNU.efi and DarwinBoot.efi. The boot header comparison excludes only the image digest and the Apple device tree comparison excludes only the random seed. The prelinker leaves runtime qualification pending.

Keep tracked files clean in both source repositories and UniXNU. Use relative board and runtime paths that also resolve inside the copy. The build uses the copy's `out`, ignores inherited `UNIXNU_*` settings and rejects local output, kernel, boot argument and device tree overrides. Run from a regular shell without Git variables pointing to another checkout.

Run verification at the exact commit you built. Retain Git metadata in both build directories. The verifier checks both provider pins and matches the first eight digits of the fork commit to the driver record, image metadata and build ID in the kernel. The staged drivers have `dirty=true` because they include the port. The reference build must be clean.

## Scheduling and sleep

Coordination uses the existing temporary Mini control and defaults off. The CPU keeps Mini's per-core sampling and uses upstream decay routines, the 80% target and the 90% boost threshold. The GPU uses the six-window `A830Governor` with the actual A829 clock table and Mini voting path. A completed internal or external hardware flush or a nonempty matched encoded picture counts as recent output activity. Per-frame deadline prediction is unavailable. DDR uses the common 8 ms rise and 64 ms hold with Mini storage floors and write-failure recovery.

A host replay starts at 403 MHz with 44% duty over two 16 ms windows. The original coordination selects 301 MHz in both cases. This port selects 301 MHz with recent output and 403 MHz after more than 70 ms without output. This tests clock selection only. Sleep entry, wake sources and SS3 depth remain unchanged. The replay cannot predict standby power.

## Optional single-read status

Set `STATUS` to the pinned [ErhaiStatus](https://github.com/yzddmr6/ErhaiStatus/tree/79b82ac4b22aec2ba0040de53908d1d63ff064f6) checkout. Set `NEW_TOOL` to a new file path outside all three source trees.

```sh
python3 ports/opd2515/status.py "$MINI" "$STATUS" "$NEW_TOOL"
```

The build executes only synthetic tests. The standalone ARM64 reader requires explicit `--read` to read the Mini telemetry and sleep status once each. Positive battery power means current into the battery and negative means out. USB flags are shown separately. This interface cannot measure total charger power. A reported `stage=2` indicates readiness, `depth` is requested and `deep` counts accepted waits in that attempt. They cannot establish SS3 residency. No menu bar app or service is installed.

## Following upstream

Keep `main` tracking yzddmr6. These commands assume `upstream` points at `https://github.com/yzddmr6/onepluspad-2pro-macos.git`. The checker expects linear history. Rebase the port commits on a temporary branch, run source tests, build and verify the extracted image. Preserve the published development branch. Recheck hardware interfaces and units when shared drivers, the board loader or pins change. The only changes outside this directory are a source lock and test input and job registrations.

```sh
git fetch upstream main
git switch -c check/opd2515-sync dev/opd2515
git rebase upstream/main
python3 tools/pr-check --base upstream/main
```

Update the Mini and UniXNU pins deliberately. Establish a new baseline, review the `coord.py` anchors, board manifest and firmware requirements, then rerun the tests. A release still requires device qualification.
