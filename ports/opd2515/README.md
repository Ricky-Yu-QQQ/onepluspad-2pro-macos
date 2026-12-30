<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# OPPO Pad Mini 适配层

[English](README.en.md)

这个分支把 OPD2515 接入一加工程的板级加载器和公共调度代码。目标是为已有 OPPO Pad Mini macOS 环境编译一份 **GBL 临时启动候选镜像**。目前只做过主机验证。镜像没有经过实机启动、发热、续航或唤醒验收。

## 代码边界

- [build.py](build.py) 在新的 APFS 目录中取出 [固定版本](../../pins/opd2515.lock.toml) 的 Mini 源码。它把 [板级参数](board.toml) 和 [驱动清单](modules.toml) 放入该副本，用上游 `tools/build` 的 `board_files` 和 `driver_groups` 加载板级目录。两套代码使用同一份 Mini DTS。公共触控生成器提供 1680 × 2520 的坐标边界。Mini 保留 GT9966 协议、五指报告和 HID 物理标定。
- SM8845 的中断、TLMM、内存、UFS、显示、A829、无线、传感器和电源驱动由 [Mini 工程](https://github.com/Ricky-Yu-QQQ/OPPO-Pad-Mini-macOS-Release/tree/c13ecf5416836881c29d683a1c25670e3d1e8982) 提供。它们在 UniXNU 的 arm64e 晚链接静态库中注册。`modules = []` 表示不加载一加的内核集合模块。`native` 列出需要在静态库和成品内核中同时找到的驱动函数。
- 入口为本目录的 `build.py`。一加的安装器、UEFI、SM8750 寄存器表和整套内核集合不适用于这个目标。构建不碰设备、分区、Stable、Next 或 Data，不生成 OTA，不重新打包伴随应用。
- [coord.py](coord.py) 在临时副本中按唯一匹配点接入公共代码。板级版本、几何参数或接口不匹配会报错。新增平台文件只出现在副本内。原有两个源码目录不共享构建输出。

一加 v1.1.0 的 33 个模块中，`native` 为 32 项列出了 Mini 对应路径的函数，`additional` 再检查 10 个 Mini 入口。未适配一加实体键盘盖 `ErhaiKeyboard`。板级时钟在 ArmDT 静态库核对，其余入口在 Mini 晚链接库核对。有些功能共用一个驱动，例如音频输入和输出。启动保护只对应相近用途，两边的启动协议仍然不同。函数存在只能证明链接成功。核验时会列出上游新增且未映射的模块。

## 先跑源码测试

在仓库根目录使用 Python 3.11 或更高版本及支持 ASan 和 UBSan 的 C++17 编译器。`MINI` 指向锁文件指定提交的干净 Mini 源码。源码测试不需要设备、私有固件或系统镜像。

```sh
python3 ports/opd2515/tests/source.py "$MINI" -v
python3 tools/pr-check --base upstream/main
```

本分支的检查器按锁文件拉取测试源码，也可以传入本地 Git 对象库 `OPD2515_SOURCE` 和 `OPD2515_STATUS`。只有 macOS 主机能编译状态工具。测试覆盖真实 HID 编码、公共路由、两个显示输出的提交与完成路径、频率选择、会话切换和热限制。模拟硬件只用于测试。

## 在 Mac 构建

使用已按 [Mini 构建指南](https://github.com/Ricky-Yu-QQQ/OPPO-Pad-Mini-macOS-Release/blob/c13ecf5416836881c29d683a1c25670e3d1e8982/docs/BUILD_FROM_SOURCE.md) 准备好的独立工作区，按本分支锁定的版本取源码。需要 macOS 27.3 26C5035r 配置、已初始化子模块的 [UniXNU](https://github.com/GuangYiDing/UniXNU/tree/0fa722002fcb040bffda0ca516e6ceb0a513e1fe)、本机工具链、自己的输入固件、IPSW 与 feeds、已验证根卷构建目录和 runtime 三个负载。`work/UniXNU/unixnu.local.toml` 必须指向该工作区的 Mini 板级目录和 runtime。不要把任何本地输入放进本仓库。

两个源码仓库和 UniXNU 的已跟踪文件都应保持干净。板级和 runtime 路径请使用相对路径，让复制后的配置仍指向副本。构建脚本固定使用副本的 `out`，忽略继承的 `UNIXNU_*` 设置，拒绝本地配置中额外的输出、内核、启动参数和设备树覆盖项。请在普通终端运行，清掉指向其他工作区的 Git 环境变量。

本机验证用 Apple Silicon、Xcode 26.3、Swift 6.2.4、LLVM 23.1.5、JDK 17、dtc 1.7.2 与 mtools 4.0.50。Swift 6.2.4 需要在临时副本的 QuickType 代码中把截取的 `Substring` 显式转换为 `String`。原版键盘测试照常运行。下列两个编译参数沿用该 Mini 工具链的配置，分别为调度器文件设置架构宏、移除该版本 Clang 不识别的禁用警告参数。

```sh
export SDKROOT="$(xcrun --sdk macosx --show-sdk-path)"
export MAKEFLAGS='sched_clutch.o_CFLAGS_ADD=-D__ARM_ARCH_8_2__=1'
export CCC_OVERRIDE_OPTIONS='#x-Wno-unnecessary-virtual-specifier'
python3 ports/opd2515/build.py "$MINI" "$NEW_BUILD"
python3 ports/opd2515/tests/verify.py "$BASELINE" "$NEW_BUILD"
```

`NEW_BUILD` 必须是源码目录外尚不存在的路径。UniXNU 可能下载并核验缺失的公开头文件。产物在 `out/opd2515-stage6b.img`。`BASELINE` 为相同 Mini 提交用同一组输入、未接入适配层的完整构建目录。核验脚本从镜像中取出内核和负载，检查预链接结果、驱动符号、编译依赖、启动参数、触控描述符和设备树。脚本还会列出 FAT 卷全部文件，核对 UniXNU.efi 和 DarwinBoot.efi。对比启动头时只排除随镜像内容变化的摘要，对比 Apple 设备树时只排除随机种子。预链接器把实机验证保留为待定。

在构建时的同一提交运行核验，保留两个构建目录及其中的 Git 信息。脚本检查 Mini 和 UniXNU 的固定版本，将本分支提交前八位与驱动构建记录、镜像元数据和内核里的构建标记对应起来。副本上 `dirty=true` 表示包含适配改动，原版基线必须为干净构建。

## 调度和休眠

联动调度沿用 Mini 的临时开关，默认关闭。CPU 沿用 Mini 分核采样，使用上游的衰减函数、80% 目标和 90% 突增阈值。GPU 使用一加的 `A830Governor` 六窗口算法、Mini 实际 A829 档位和原有投票通道。内屏或外屏完成硬件刷新、编码器产生非空匹配画面，才记作近期画面活动。没有逐帧截止时间预测。DDR 采用公共的 8 ms 上升和 64 ms 回落窗口，保留 Mini 的存储下限和写入失败恢复。

主机回放从 403 MHz 开始，忙碌度 44%，经过两个 16 ms 窗口。原版联动在两种负载下都选 301 MHz。接入后，近期有画面时选 301 MHz，超过 70 ms 没有画面时选 403 MHz。这个结果只表示选档。没有改变休眠入口、唤醒源或 SS3 深度，不据此推算待机功耗。

## 可选的单次状态读取

`STATUS` 是固定提交的 [ErhaiStatus](https://github.com/yzddmr6/ErhaiStatus/tree/79b82ac4b22aec2ba0040de53908d1d63ff064f6) 源码目录。`NEW_TOOL` 是位于三个源码目录外的新文件路径。

```sh
python3 ports/opd2515/status.py "$MINI" "$STATUS" "$NEW_TOOL"
```

构建时只运行模拟测试。独立 ARM64 程序需要显式传入 `--read` 才会读取 Mini 的遥测和睡眠状态各一次。电池功率正值表示电流流入电池，负值表示流出。USB 标志与功率分开显示。此接口无法得出充电器总功率。`stage=2` 表示睡眠服务就绪，`depth` 是请求深度，`deep` 是本次尝试中固件接受的等待次数。它们不能证明 SS3 驻留时长。没有安装菜单栏程序或后台服务。

## 跟进上游

保留 `main` 跟随 yzddmr6。下面假设 `upstream` 指向 `https://github.com/yzddmr6/onepluspad-2pro-macos.git`。仓库检查要求线性历史。先在临时分支上把适配提交变基到新版上游，再跑源码测试、构建和回读。保留原开发分支，避免覆盖已发布的历史。涉及公共驱动、板级加载器或锁文件变化时，要复核硬件接口及测量单位。适配代码集中在本目录，外部只新增锁文件、测试输入和测试登记。

```sh
git fetch upstream main
git switch -c check/opd2515-sync dev/opd2515
git rebase upstream/main
python3 tools/pr-check --base upstream/main
```

仅在必要时更新 Mini 和 UniXNU 两个固定提交。先建立新基线，核对 `coord.py` 的连接点、板级清单与固件要求，再复测。发布前仍需单独进行实机验证。
