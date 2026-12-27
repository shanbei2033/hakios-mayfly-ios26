# hakios-mayfly-ios26

小米 12S（mayfly，SM8475）运行 iOS 26.6.2（23G90）的 HakiOS 移植开发仓库。

本仓库只记录开发计划、设备输入和移植记录，不包含 Apple 固件、IPSW、系统镜像或设备私有数据。开发与验证阶段的真机测试只使用 `fastboot boot` 临时启动，不写入分区；最终目标是让 iOS 26.6.2 持久化运行在 mayfly 上，持久化部署需在临时启动验证通过后单独设计和确认。

## 本地输入

- iOS 26.6.2（23G90）恢复镜像：`D:\Download\iPhone17,1_26.6.2_23G90_Restore.ipsw`（iPhone17,1，约 10.6 GiB）。
- 该 IPSW 是 iPhone17,1 的恢复镜像，不是 mayfly 的官方固件；在本项目中作为 iOS 26.6.2 系统组件的本地来源，不能直接刷入 mayfly，也不纳入仓库。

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

## 当前状态

- 已完成：确认 HakiOS common 支持 Darwin 26（23G90），确认 mayfly 有 iOS 16.5 实机先例，确认 HakiOS common 尚无 mayfly 设备包，已准备本地 iPhone17,1 iOS 26.6.2（23G90）恢复镜像。
- 未验证：mayfly 在 HakiOS Darwin 26 上的启动、UFS、显示、触控、GPU、Wi-Fi、音频。
- 还没开始：mayfly 设备包、UEFI 接线、loader 适配、内核启动验证。

## 开发步骤

### 1. 准备 HakiOS common 工作树

```bash
git clone https://github.com/oosexgang/hakios-xnu-kernel.git
cd hakios-xnu-kernel
git checkout common
git worktree add ../hakios-devices devices
```

如果 `devices` 分支不存在，按 `Documentation/porting.md` 的说明从已有设备包复制模板。

### 2. 建立 mayfly 设备包

按 `Documentation/porting.md` 和 `Documentation/porting-checklist.md`：

```bash
tools/boards.py new mayfly --soc sm8475 --dts mayfly.dts --description "Xiaomi 12S"
```

需要提供：

- mayfly 的 live FDT（`/sys/firmware/fdt`）或已保存的 `mayfly-live.dtb`。
- mayfly 的 `board.dts` 和 `soc.dtsi`。
- mayfly 的 UEFI 文件（`SILICIUM_UEFI.fd`、`BootShim.bin`、`device-tree.dtb`）和加载地址。
- mayfly 的 panel 名称、触控、PMIC、UFS、GPU、Wi-Fi、音频等硬件参数。

### 3. 先做单核 RAM-only 启动

目标：`phone_first` 配置，单核、软件 framebuffer、关闭 GPU/Wi-Fi/音频，启动到 `launchd` / SpringBoard。

验收日志应包含：

- `board: mayfly (Xiaomi 12S, sm8475): no features listed`
- `MiniIOMobileFramebuffer: display ...`
- `launchd` 启动
- `SpringBoard` 启动

### 4. 逐项启用外设

按以下顺序逐项打开并记录实机日志：

1. UFS 根卷（先只读，确认 GPT、LUN、SMMU stream）
2. 显示（面板、亮度、刷新率）
3. 触控（ST FTS，注意 SE4 GENI FIFO 被 TrustZone 关闭时的 GPIO 模拟 SPI）
4. GPU（Adreno 730，先软件渲染，再 Metal）
5. Wi-Fi（QCA6490 / ath11k）
6. 蓝牙（QCA6490 UART）
7. 音频（AudioReach / TDM / AW88261）
8. 电量与充电

### 5. 记录与验收

每个阶段记录：

- 使用的 HakiOS common 提交、设备包提交、内核构建参数。
- 启动日志、屏幕截图、失败时的寄存器或 panic 信息。
- 已完成、未验证、还没开始三项分开写。

### 6. 持久化部署（最终阶段）

在 RAM-only 启动和外设验证通过后，再设计持久化方案，包括 mayfly 的分区布局、引导链、UFS 写入、根卷与恢复机制。持久化会写入设备存储，必须在方案和恢复路径确认后单独执行；开发阶段的 `fastboot boot` 测试不写入分区。

## 已知风险

- HakiOS common 的 Darwin 26 实机记录来自 Snapdragon 780G（无 PAC）设备；mayfly 是 arm64e/PAC 设备，PAC 路径需要单独验证。
- HakiOS common 当前 SoC 列表没有 `sm8475`，mayfly 设备包需要新增 SoC 描述和必要的驱动适配。
- mayfly 的 UFS、显示、触控、GPU、Wi-Fi、音频在 HakiOS iOS 16.5 上已有实机结果，但迁移到 Darwin 26 后需要重新验证接口和驱动。
- 目标 IPSW 是 iPhone17,1 的恢复镜像，不是 mayfly 固件；系统组件与 mayfly 硬件/分区布局的适配，以及持久化引导链，都是额外风险。
- 本仓库不包含 Apple 文件；构建时使用本地合法 IPSW（见“本地输入”），不将其提交到仓库。

## 目录规划

```text
docs/                 开发文档和移植记录
device/mayfly/        mayfly 设备包（后续加入）
logs/                 脱敏后的实机日志（后续加入）
tools/                辅助脚本（后续加入）
```

## 相关文档

- HakiOS 移植指南：`oosexgang/hakios-xnu-kernel` 的 `Documentation/porting.md`
- HakiOS 移植清单：`Documentation/porting-checklist.md`
- HakiOS Darwin 26 启动记录：`Documentation/darwin26-boot.md`
- mayfly iOS 16.5 设备仓库：`cotunjr/hakios-mayfly`
