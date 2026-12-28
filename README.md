# hakios-mayfly-ios26

小米 12S（mayfly，SM8475）运行 iOS 26.6.2（23G90）的 HakiOS 移植仓库。

本仓库包含完整可构建的移植内容：HakiOS common 内核树（含 mayfly 改动）、mayfly 设备包、UEFI 输入和构建文档。拿到本仓库、自备 iPhoneOS 16.5 SDK 和本地 IPSW，按 [docs/build.md](docs/build.md) 即可构建内核、loader 并打出 `boot.img`。

开发与验证阶段的真机测试只使用 `fastboot boot` 临时启动，不写入分区；最终目标是让 iOS 26.6.2 持久化运行在 mayfly 上，持久化部署需在临时启动验证通过后单独设计和确认。

## 仓库结构

```text
kernel/                       HakiOS common 内核树（基线 oosexgang/hakios-xnu-kernel@af2c2899 + mayfly 改动）
  arch/arm64/boot/dts/mayfly/ mayfly 设备包（board.dts、soc.dtsi、README.md）
  firmware/mayfly/uefi/       mayfly UEFI 输入（SILICIUM_UEFI.fd、BootShim.bin、device-tree.dtb、BootShim.S）
  arch/arm64/boot/            loader 源码与构建脚本（loader.efi 由 build.sh 生成，不入库）
  kernel/ tools/ workbench/   内核构建脚本、打包工具、主机侧测试
docs/
  build.md                    从零构建到 fastboot boot 的完整步骤
  development.md              移植背景、历史与阶段记录
  handoff.md                  交接文档（当前状态、下一步、踩坑）
```

`work/` 是本地构建环境（工具链、SDK、XNU 组装树、构建产物），被 `.gitignore` 忽略，不入库。

## 当前状态

- 已完成：内核已构建（LLVM `ld64.lld` 链接）、loader 已按 `PAYLOAD_BASE=0xB0000000` 重建、`boot.img` 已打包并通过全部主机侧校验。
- 未验证：真机 `fastboot boot` 尚未执行（当时没有设备连接）。
- 还没开始：UFS、显示、触控、GPU、Wi-Fi、蓝牙、音频等外设启用。

## 本地输入

- iOS 26.6.2（23G90）恢复镜像：`D:\Download\iPhone17,1_26.6.2_23G90_Restore.ipsw`（iPhone17,1，约 10.6 GiB）。
- 该 IPSW 是 iPhone17,1 的恢复镜像，不是 mayfly 的官方固件；在本项目中作为 iOS 26.6.2 系统组件的本地来源，不能直接刷入 mayfly，也不纳入仓库。
- iPhoneOS 16.5 SDK 不随仓库分发，获取方式见 [docs/build.md](docs/build.md)。

## 目标

最终目标：在小米 12S（mayfly）上持久化运行 iOS 26.6.2（23G90）。

分阶段推进：

1. 在 HakiOS 新版 Darwin 26 内核（xnu-12377.121.6）上新增 mayfly 设备包，先完成 RAM-only 启动到 `launchd` / SpringBoard。
2. 逐项启用 UFS 根卷、显示、触控、GPU、Wi-Fi、蓝牙和音频。
3. 在临时启动和外设验证稳定后，设计并验证持久化部署方案，使系统可从 mayfly 存储启动并持久运行。

## 为什么走 HakiOS 路线

- `cotunjr/hakios-mayfly` 已证明同型号 mayfly 能运行 HakiOS iOS 16.5 到桌面，屏幕、触控、Adreno 730、UFS、Wi-Fi、蓝牙音频、扬声器和电量都有实机结果。
- `oosexgang/hakios-xnu-kernel` 的 `common` 分支已支持 xnu-12377.121.6 / Darwin 26 和 27，并记录 Darwin 26.6.2（23G90）在 Snapdragon 780G 设备上从 RAM 启动到主屏幕。
- HakiOS 使用自己的 loader、驱动和 Apple 闭源部分的替代实现，不依赖 UniXNU 的 XnuPrelink 原厂 kext 映射，因此绕开了当前预链接符号和 ABI 对齐的长期卡点。

## 参考仓库

| 仓库 | 分支/提交 | 用途 |
| --- | --- | --- |
| `cotunjr/hakios-mayfly` | `main`，`de73cdbe` | mayfly iOS 16.5 设备包、UEFI、驱动、硬件实测记录 |
| `cotunjr/hakios-xnu-kernel` | `mayfly-port`，`9d3c291a` | mayfly 的 loader、UFS、DWC3、EPSS、AudioReach/TDM 等 iOS 16 实现 |
| `oosexgang/hakios-xnu-kernel` | `common`，`af2c2899` | Darwin 26/27 内核、loader、驱动框架、移植清单 |
| `oosexgang/hakios-xnu-kernel` | `devices` 分支（如存在） | 各机型设备包，`tools/device.py` 可列出和导入 |

## 已知风险

- HakiOS common 的 Darwin 26 实机记录来自 Snapdragon 780G（无 PAC）设备；mayfly 是 arm64e/PAC 设备，PAC 路径需要单独验证。
- 内核由 LLVM `ld64.lld` 链接，而 HakiOS 团队真机内核用 theos cctools `ld64` 链接；若真机不启动，优先怀疑链接布局。
- 目标 IPSW 是 iPhone17,1 的恢复镜像，不是 mayfly 固件；系统组件与 mayfly 硬件/分区布局的适配，以及持久化引导链，都是额外风险。
- 本仓库不包含 Apple 文件（IPSW、SDK、系统镜像）；构建时使用本地合法 IPSW，不将其提交到仓库。

## 相关文档

- 构建与启动：[docs/build.md](docs/build.md)
- 交接文档：[docs/handoff.md](docs/handoff.md)
- 移植记录：[docs/development.md](docs/development.md)
- HakiOS 移植指南：`kernel/Documentation/porting.md`
- HakiOS 移植清单：`kernel/Documentation/porting-checklist.md`
- HakiOS Darwin 26 启动记录：`kernel/Documentation/darwin26-boot.md`
- mayfly iOS 16.5 设备仓库：`cotunjr/hakios-mayfly`
