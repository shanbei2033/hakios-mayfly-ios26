# mayfly iOS 26.6.2 移植开发文档

> 目标：在小米 12S（`mayfly`，SM8475）上持久化运行 iOS 26.6.2（`23G90`）。
> 开发验证阶段只使用 `fastboot boot` 临时启动，不写分区；持久化在临时启动与外设验证通过后单独设计和执行。
>
> 本文基于对三个参考仓库的实际代码阅读与工具实测（2026-12-27），不是计划书式的复述。
> 文中“已验证”指本次实际运行过命令或读到源码；“推断”指从代码/文档推出但未在真机验证。

## 1. 结论摘要

- **路线可行，但不是“改个设备包”就能跑。** `oosexgang/hakios-xnu-kernel@common` 已经能在一台骁龙 780G 设备上把 Darwin 26.6.2 跑到主屏幕，但它的驱动框架里**没有** mayfly 的 Adreno 730、ST FTS 触控、QCA6490 Wi‑Fi/蓝牙、AudioReach/TDM 音频；这些只在 `cotunjr/hakios-xnu-kernel@mayfly-port`（iOS 16.5 / xnu‑8796）里实现过。
- **最省力的路线是“common 内核 + 移植 mayfly 驱动 + mayfly 的 UEFI/loader 参数”**，而不是把 `mayfly-port` 整体升级到 Darwin 26，也不是从零写驱动。
- **持久化在 common 里已经有比 `mayfly-port` 更完整的实现**：`fs/apfs/apfs_rw.c` 是可读写的 APFS，`drivers/board/ufs.c` 提供 `/dev/ufs_darwin_var`，`tools/apfs/mkvarapfs.py` 生成空 Data 卷模板。`mayfly-port` 的 `var_store` 归档方案是 iOS 16.5 时代的权宜之计，不必照搬。
- **当前最大的三个硬缺口**：
  1. `common` 的 loader 没有 mayfly 平台，也没有 mayfly 的 UFS 接管（ABL 把 SID 0xE0 从 apps SMMU 移除，不接管会约 20 秒后重启）。
  2. `common` 的 OpenCore/OpenDuet 默认 payload 地址 `0xF0000000`、boot image header 会被降级为 v1，而 mayfly 的 ABL 只接受 header v4 且 `0xF0000000` 落在 TZ apps carve‑out 内。
  3. `mayfly-port` 的 `tools/darwin-write.py` 硬编码了 redwood 的分区几何（`sda34`、LBA 25374720..30617594），mayfly 的 `userdata` 是 `sda36`，不能直接使用。

## 2. 参考仓库

| 仓库 | 分支 / 提交 | 内核 | 定位 | 本次用途 |
| --- | --- | --- | --- | --- |
| `cotunjr/hakios-mayfly` | `main` / `de73cdbe` | — | mayfly 的 iOS 16.5 设备仓库：UEFI、驱动、实测记录 | 硬件事实、驱动源码、UEFI 参数、固件清单 |
| `cotunjr/hakios-xnu-kernel` | `mayfly-port` / `9d3c291a` | xnu‑8796.121.2（Darwin 16.5） | mayfly 的完整 iOS 16.5 内核树 | 驱动实现、loader 的 mayfly 平台、持久化工具与实测数据 |
| `oosexgang/hakios-xnu-kernel` | `common` / `af2c2899`（2026‑12‑19） | xnu‑12377.121.6（Darwin 26/27） | 新版公共内核、loader、Darwin 26 用户态工具链 | 目标基线、设备包框架、持久化框架 |

补充事实（已验证）：

- `oosexgang/hakios-xnu-kernel` 远端只有 `common`、`darwin`、`gpu-redwood`、`gsi`、`legacy-hackios`、`main`、`mtk`、`opencore` 分支，**没有 `devices` 分支**；`tools/device.py available` 会直接报错，`--from origin/common` 返回 0 个包。
- `common` 自带的设备包只有 `arch/arm64/boot/dts/redmi-note-10-je`（sm4350）和 `_template`、`qemu-virt`；`device/` 下只有 `xiaomi/redwood` 的声明式清单。
- `mayfly-port` 的 `devices/manifest.conf` 已经把 `mayfly` 指向 `cotunjr/hakios-mayfly@de73cdbe`；把该仓库放进 `devices/mayfly` 后 `tools/hakios-device.py check mayfly` 通过。

## 3. 现状盘点

### 3.1 common 已具备（可直接用）

| 能力 | 位置 | 说明 |
| --- | --- | --- |
| Darwin 26/27 内核 | `kernel/`、`kernel/patches/0001..0007` | xnu‑12377.121.6，已在 780G 设备上到主屏幕（软件渲染） |
| 设备包框架 | `arch/arm64/boot/dts/`、`tools/boards.py`、`tools/device.py` | `board.dts` + `soc.dtsi` 声明式描述，构建时生成内核/loader/用户态三张表 |
| 设备包脚手架 | `tools/boards.py new --dts` | 本次实测能从 mayfly live DTS 生成骨架（见 3.4） |
| 通用驱动 | `drivers/board/` | cpufreq‑epss、ddr‑rpmh、buttons‑pmic、rtc、thermal、backlight、display‑scan、ufs、adsp、speaker‑aw88261、haptic‑aw86927、torch‑pm8350c、camera‑sm7325、wifi‑wcn6750、mic‑wcd938x、bt‑wcn‑uart、bt‑wcn6750、imu、touch‑goodix/ft3658u/ft5x06 |
| 可写 APFS | `fs/apfs/apfs_rw.c`、`apfs_w.c`、`apfs_fsw.c` | 完整事务、页缓存、fsync/同步、崩溃回滚；挂载选项 `,rw` |
| 原位写 APFS | `fs/apfs/apfs_write.c`、`apfs_store.c` | 固定长度槽文件原位覆盖，两槽 + FNV 校验 |
| UFS 写窗口 | `drivers/board/ufs.c` | `ufs_write=1` 时给出 `/dev/ufs_darwin_var`、`/dev/rufs_darwin_var`，从 `UFS_VAR_FIRST=3145728` 到分区尾 |
| 持久化镜像工具 | `tools/apfs/mkvarapfs.py`、`mkstore.py`、`write-tests.py` | 空 Data 卷模板、HakiosStore 槽卷、81 项写入测试 |
| Darwin 26 用户态 | `darwin/tools/unpack.sh`、`mkimage26.py`、`fips26.py`、`userland/inj26.sh`、`root26-darwin.sh` | 从 IPSW 解包、生成系统/根/闪存启动镜像、注入库 |
| 镜像打包 | `tools/image.py`、`arch/arm64/boot/mkboot.py`、`mkpayload.py` | XNUP 容器、Android boot image、发布校验 |
| OpenCore/OpenDuet | `boot/opencore/`、`tools/opencore.sh` | 免每机型 UEFI 的通用启动器（但默认参数与 mayfly 冲突，见 3.5） |
| 主机测试 | `make check`、`workbench/` | 驱动在主机模型上跑，不需要手机 |

### 3.2 mayfly 已有（iOS 16.5 实测）

硬件事实（来自 `cotunjr/hakios-mayfly/docs/FINDINGS.md`，真机测得）：

| 部件 | 事实 |
| --- | --- |
| SoC | SM8475（cape，waipio 家族），Linux 视作 sm8450 |
| CPU | 8 核：0‑3 A510，4‑6 A710，7 X2；MPIDR aff1；PSCI 1.1；16K 页可用 |
| GIC | GICv3 @ `0x17100000`，redistributor stride 为 GICv4 尺寸（`0x40000`），Gunyah 会中止访问其他 CPU 的 GICR 帧 |
| 内存 | 低 DDR + RAM High `0x840000000`，约 9 GB 可用 |
| 显示 | 1080×2400 面板 `l3s`，DSC command mode；ABL 留下活动 framebuffer @ `0xB8000000`，stride 4320，`Display Reserved` `0xB8000000/0x2B00000` |
| 触控 | ST FingerTip FTS（FTM5，SALIXP），SPI 在 QUP SE4；TZ 关闭了 GENI FIFO，只能 gpio16‑19 bit‑bang；reset gpio20，irq gpio21；16 位超分辨率坐标 10800×24000 |
| GPU | Adreno 730 v3，chip id `0x07030002`（Mesa FD725），a7xx |
| Wi‑Fi/蓝牙 | QCA6490：Wi‑Fi 走 PCIe（`17cb:1103`），蓝牙走 UART QUP SE20 |
| 扬声器 | 2× AW88261，I2C SE15（gpio56/57），地址 `0x34`（上）/`0x35`（下） |
| 振动 | PM8350B `qcom,hv-haptics@f000`（SPMI），f0 = 173 Hz |
| UFS | 控制器 `0x1D84000` |

启动链事实（真机测得）：

- ABL 只接受 **header v4**，且 `os_version`/`os_patch_level` 必须非 0（为 0 时回 OKAY 却启动 Android）。
- payload 必须放在低地址 **`0xB0000000`**；`0xF0000000` 在 waipio 的 TZ apps carve‑out（`0xEA000000–0xF1400000`）内，写它会重启。
- UEFI FD 基址 `0xA7100000`，大小 `0x300000`。
- 必须用 blob‑free UEFI（无厂商 DXE）：厂商 `ClockDxe` 会让面板停止扫描，`PmicDxe` 会在 SPMI 上同步外部中止。
- `fastboot boot` 只进 RAM；loader 无法返回 ABL，需长按电源+音量下。

`mayfly-port` 里已实现的 mayfly 专属驱动（源码在 `devices/mayfly/drivers/`，部分公共驱动用 `#ifdef HAKIOS_ADRENO7` 分支）：

| 驱动 | 文件 | 规模 | 说明 |
| --- | --- | --- | --- |
| Adreno 730 | `drivers/gpu/hakios.adreno7.c` | 171 KB | 18 步 bring‑up：CX、GMU、SMMU、TZ zap、HFI、CP、出安全模式；`adreno7=N` 分步 |
| ST FTS 触控 | `drivers/input/hakios.stfts.c` | 39 KB | bit‑bang SPI、RPMh 供电、GENI 时钟、轮询 |
| QCA6490 Wi‑Fi | `drivers/wifi/hakios.qca6490.c` | 24 KB | WLFW/QMI/QRTR over MHI；PCIe/MHI 部分暂在 `adreno7.c` 里 |
| QCA6490 蓝牙 | `drivers/bluetooth/hakios.qca6490bt.c` + `qcabt_h4.c` + `qcabt_shim.c` | 109 KB | SE20 轮询 UART、rampatch/NVM、H4 传输、Broadcom 兼容 shim |
| 音频/电池 | 公共 `drivers/audio/hakios.{adsp,sound,speaker}.c` 的 `HAKIOS_ADRENO7` 分支 | — | AudioReach/GPR、TDM sink、AW88261、ADSP battmgr |
| 按键 | 公共 `drivers/input/hakios.buttons.c` 的 `HAKIOS_ADRENO7` 分支 | — | PMIC arbiter v7 |
| 电池属性 | 公共 `drivers/power/hakios.battery.cpp` | — | 序列号 `HAKIOS0MAYFLY0BATTERY` |

`mayfly-port` 的 loader（`xnuloader/loader.c`）里与 mayfly 相关的部分：

- `platform_mayfly`：io `0x00400000/0x3FC00000`，GIC `0x17100000/0x17180000` size `0x200000`，8 核，core‑shift 8，small‑cores `0x0f`。
- `mayfly_ufs_probe`：接管 ABL 留下的 UFS 控制器（SMMU SMR + 最后 context bank bypass、自己的 UTL 列表、`START STOP UNIT` 唤醒），**只读**，`mfu_part_write` 返回 `WRITE_PROTECTED`。
- `mayfly_cpus_fast`：loader 直接写 EPSS 三域（`0x17d91000/0x17d92000/0x17d93000`）的 `0x320` 选最高非 boost 档。
- `mayfly_usb_probe` + 自带 DWC3 外设（`MFD_MEM 0xA9100000`）：loader 自己的 fastboot 通道，用于 `oem run/log`。
- 通过 framebuffer 基址 `0xB8000000` + 1080×2400 识别平台。

### 3.3 缺口（common 没有、必须补）

| 缺口 | 影响 | 来源 |
| --- | --- | --- |
| mayfly 设备包（`board.dts`/`soc.dtsi`） | 内核不认识板子，所有驱动不启动 | 需新建，脚手架可生成骨架 |
| mayfly loader 平台 + UFS 接管 | 无存储服务，内核读不到根卷 | 从 `mayfly-port` 的 `loader.c` 移植 |
| Adreno 730 驱动 | 无 GPU，只能软件渲染 | 从 `mayfly-port` 移植到 common 的驱动接口 |
| ST FTS 触控驱动 | 无触控 | 同上 |
| QCA6490 Wi‑Fi（PCIe/MHI/WLFW + ath11k `LX_CHIP=qca6490`） | 无 Wi‑Fi | 同上；common 的 `kernel/lx/src/lx_bus.c` 写死 `ATH11K_HW_WCN6750_HW10` + `ATH11K_BUS_AHB`，**没有** qca6490 分支，需从 `mayfly-port` 的 `LX_CHIP=qca6490` 移植 |
| QCA6490 蓝牙（SE20 轮询 UART + H4 + shim） | 无蓝牙 | 同上 |
| AudioReach/TDM 音频 | 无声音 | 公共 `adsp/sound/speaker` 的 `HAKIOS_ADRENO7` 分支需移植 |
| PMIC arbiter v7 按键 | 无按键 | common 的 `buttons.c` 已支持 v7（文档称未在真机验证） |
| 持久化工具适配 mayfly 分区几何 | `darwin-write.py` 等不可用 | 需参数化或按 mayfly GPT 重写 |
| 持久化引导（boot 槽） | 只能 `fastboot boot` | 需设计并验证 |

### 3.4 设备包脚手架实测

在 `common` 的临时克隆里执行（已验证）：

```sh
python3 tools/boards.py new mayfly --soc sm8475 \
    --dts <hakios-mayfly>/reference/android/mayfly-live.dts \
    --panel qcom,mdss_dsi_l3s_42_02_0a_dsc_cmd \
    --description "Xiaomi 12S"
```

结果：

- 生成 `arch/arm64/boot/dts/mayfly/{board.dts,soc.dtsi,README.md}`。
- 自动识别：GIC `0x17100000/0x17180000`、UFS `0x1d84000`、8 核、core‑shift 8、small‑cores `0xf`、TLMM `0x3440000`、SPMI v7 双总线（选 bus 0，`cnfg 0xc42d000`）、RPMh（`cmd-db 0x80860000`、`rsc 0x17a20000`、`tcs-offset 0xd00`）、IPC（aoss/ipcc/smem/smem-lock）、SMMU apps `0x15000000`、TSENS `0xc263000/0xc265000`、EPSS 三域、面板 DCS 背光（min 1 / max 4095 / restore 307 / 2 字节 / msb‑first）、按键 PON `0x013` + volume‑up `0x18d`、RTC `0x061`、torch `0x2ee/0x20a`、mic codec‑reset 43。
- **已知问题 1（工具 bug）**：`cpufreq` 的 `domains` 把 `pdmem-domain0..2` 的 3 个地址也算进去，生成 6 个地址，`boards.py check` 报 `domains gives each group's block: 3 addresses, none 0 (it has 6)` 和 `epss-domain-size 0x4 is smaller than ... 0x324`。需修 `tools/devicetree.py` 的 `cpufreq_block()`：只取 `freq-domainN` 对应的 reg，`epss_domain_size` 取该组 size（`0x1000`）。
- **已知问题 2**：不传 `--panel` 时会选到第一个面板 `qcom,mdss_dsi_sharp_qhd_plus_dsc_cmd`，背光退化为 `soft`；必须显式指定 `qcom,mdss_dsi_l3s_42_02_0a_dsc_cmd`。
- **已知问题 3**：GPU 的 `gmu/pdc/qfprom` 未找到，`adreno { }` 被整段省略；common 的 `gpu-a660` 本来也不适用于 Adreno 730，需要新 feature。
- **已知问题 4**：`gcc-disp-ahb-cbcr`、`dispcc-mdss-gdscr`、`dispcc-mdss-ahb-cbcr` 三个时钟偏移不在设备树里，需从 Linux `gcc-cape.c`/`dispcc-cape.c` 查；在填好前 DCS 背光会被 `check` 拒绝，只能先用 `soft`。
- **已知问题 5**：`platform { io-base; io-size; }` 需手填（`0x00400000` / `0x3FC00000`，与 mayfly loader 一致）。

### 3.5 OpenCore/OpenDuet 与 mayfly 的冲突（已验证）

| 项 | common 默认 | mayfly 要求 | 结论 |
| --- | --- | --- | --- |
| payload 基址 | `OcDuetLib.PAYLOAD_BASE = 0xF0000000`，`OcConfigurationLib.PAYLOAD_BASE = 0xF0000000` | `0xB0000000` | 必须改配置/代码，且 loader 用 `-DPAYLOAD_BASE=0xB0000000` 重编 |
| boot image header | `OpenCoreBuild.header_version()` 把 >2 降为 1 | 只接受 v4 | 必须改 `header_version()` 保留 4 |
| os_version | 默认 0（v4 会报错） | 必须非 0 | 需从 mayfly stock boot.img 取 |
| payload 空闲检查 | `OcProfileLib` 检查 `0xF0000000..0xF4000000` 是否被 reserved | 该区间在 TZ apps 内 | 需改为检查 `0xB0000000` 区间 |
| UFS 接管 | OpenDuet 自己接管 UFS（`ufs_start`），但**没有** mayfly 的 SMMU SID 0xE0 修复 | ABL 移除了 SID 0xE0，不修复会 DMA fault 重启 | OpenDuet 的 `ufs_start` 需加 mayfly SMMU 修复，或改用 mayfly 的 Mu‑Silicium UEFI |
| 设备识别 | 按 framebuffer 基址匹配 `platforms[]` | `0xB8000000` | 设备包 `loader { fb-base = <0xB8000000>; }` 即可 |

> 推断：OpenDuet 的 `ufs_start` 直接操作控制器，但没有处理 apps SMMU 的 SID 0xE0 移除；mayfly 上很可能在第一次 UFS DMA 时 fault。要么给 OpenDuet 打补丁，要么先用 `mayfly-port` 验证过的 Mu‑Silicium UEFI（`mayflyPkg`，FD `0xA7100000`）走 `mkboot.py` 路径。
>
> 另一个关键差异：common 的 `arch/arm64/boot/src/ufs_service.c` 依赖 UEFI 提供 Block I/O（厂商 UFSDxe 或 OpenDuet 自带的 UFS 驱动）。mayfly 的 blob‑free Mu‑Silicium UEFI **没有** UFS 驱动，所以走 Mu‑Silicium 路线时，loader 必须像 `mayfly-port` 的 `mfu_*` 那样自己接管控制器；走 OpenDuet 路线时则要补 SMMU 修复。

## 4. 可复用资产矩阵

### 4.1 直接复用（不改或只改路径）

| 资产 | 来源 | 用法 |
| --- | --- | --- |
| mayfly 硬件事实与寄存器 | `hakios-mayfly/docs/FINDINGS.md`、`reference/android/*` | 填 `board.dts`/`soc.dtsi`、写驱动时对照 |
| mayfly live DTS | `hakios-mayfly/reference/android/mayfly-live.dts` | `boards.py new --dts` 输入 |
| mayfly 分区表/命令行 | `reference/android/partitions.txt`、`cmdline.txt` | 分区几何、面板名、启动参数 |
| mayfly 固件清单 | `hakios-mayfly/docs/FIRMWARE.md` | 从本机 Android/ROM 提取 `fw-gpu/fw-wifi/fw-audio/fw-bt` |
| mayfly boot 参数 | `hakios-mayfly/docs/BOOT-ARGS.md` | 逐项启用外设时的参数表 |
| mayfly 驱动源码 | `mayfly-port/devices/mayfly/drivers/` | 移植到 common 的驱动接口 |
| mayfly loader 平台/UFS/CPU/USB | `mayfly-port/xnuloader/loader.c` | 移植到 common 的 `arch/arm64/boot/` |
| mayfly ABL 参数 | `mayfly-port/mkxnuimg.py` 的 `DEVICES['mayfly']` | header v4、payload `0xB0000000`、FD `0xA7100000` |
| Darwin 26 用户态工具链 | `common/darwin/` | 解包 IPSW、生成镜像、注入库 |
| 持久化框架 | `common/fs/apfs/apfs_rw.c`、`drivers/board/ufs.c`、`tools/apfs/mkvarapfs.py` | 根卷只读 + Data 卷可写 |
| 持久化实测数据 | `mayfly-port/docs/ru/notes.md` | 根在闪存、var 持久化、APFS 写入的实测数字与陷阱 |
| 安装安全模型 | `mayfly-port/docs/install.md`、`install-safe.md` | 备份、门禁、回滚规则 |

### 4.2 需要适配后复用

| 资产 | 适配点 |
| --- | --- |
| `mayfly-port` 的 `hakios.adreno7.c` | common 的驱动接口/头文件、`hakios_board()` 数据、`HakiosGPU` 服务对接；common 的 `BoardGPU.cpp` 是 msm 形状的 GEM/submit，需确认 ABI 兼容 |
| `hakios.stfts.c` | common 的 `/dev/hakios-touch` 接口（`sys/hakios.input.h`）与 `hakios_touch_post` |
| `hakios.qca6490.c` + `hakios.lx.c` 的 `HAKIOS_QCA6490` 分支 | common 的 `kernel/lx/src/lx_bus.c` 只有 WCN6750（AHB）；需移植 `mayfly-port` 的 `LX_CHIP=qca6490`（PCIe/WCN6855 hw2.1）分支与 `tools/mk-ath11k.sh` 的 `LX_CHIP` 开关 |
| `hakios.qca6490bt.c` + `qcabt_h4.c` + `qcabt_shim.c` | common 的蓝牙框架（`bt_host.c`/`BoardBluetooth.cpp`）与 H4 传输接口 |
| `adsp/sound/speaker` 的 `HAKIOS_ADRENO7` 分支 | common 的 `adsp.c` 是 7 系列地址；需把 mayfly 的 AudioReach/GPR/TDM 分支并入 |
| `buttons.c` 的 `HAKIOS_ADRENO7` 分支 | common 已支持 SPMI v7，只需 board 的 `buttons { }` 数据 |
| `tools/darwin-write.py` | 硬编码 redwood 几何；需参数化或按 mayfly GPT 重写 |
| `tools/userdata-carve.py` | 假设 `userdata` 是最后一个分区、`sda33` 注释；mayfly 是 `sda36`，需核对 GPT 后使用 |
| `tools/backup-partitions.py` | 通用性较好，但分区名列表需按 mayfly 核对 |
| `userland/src/var_store.c` | 若走 common 的 `apfs_rw` 路线则不需要；若走归档路线需改 `STORE_AT`/槽大小 |
| `docs/ru/notes.md` 的持久化章节 | 是 iOS 16.5 的实测；Darwin 26 需重测 |

### 4.3 不能直接复用

| 资产 | 原因 |
| --- | --- |
| `mayfly-port` 的 `xnu/hakios.patch`、`xnu/files/` | 针对 xnu‑8796；common 是 xnu‑12377，补丁结构不同 |
| `mayfly-port` 的 `prebuilt/hakios-kernel`、`loader.efi` | iOS 16.5 构建产物 |
| `mayfly-port` 的 `userland/`（Darwin 16.5 用户态） | common 用 `darwin/` 的 Darwin 26 工具链 |
| `mayfly-port` 的 `configs/*` | 旧 Kconfig 体系；common 用 `drivers/board/Kconfig` + `arch/arm64/configs` |
| `mayfly-port` 的 `xnuloader/loader.c` 整体 | 旧 loader 与 common 的 `arch/arm64/boot/` 结构不同，只能移植 mayfly 相关函数 |
| `mayfly-port` 的 `tools/darwin-write.py` 常量 | redwood 几何 |
| `mayfly-port` 的 `docs/dual-boot.md` 的 U‑Boot 方案 | redwood 专用；mayfly 的 ABL 槽位/校验行为未验证 |

## 5. 目标架构

### 5.1 启动链（临时启动阶段）

```
ABL (fastboot boot, header v4, os_version 非 0)
  └─ Mu-Silicium mayflyPkg (FD @ 0xA7100000, 0x300000) 或 OpenDuet（需改 payload 基址/header）
      └─ xnuloader (PAYLOAD_BASE=0xB0000000)
          ├─ 识别平台：framebuffer 0xB8000000 + 1080x2400
          ├─ 接管 UFS（SMMU SID 0xE0 修复 + 自己的 UTL 列表）
          ├─ 提供块服务（ufs=2）与 USB 日志通道
          └─ XNU (xnu-12377) + Darwin 26.6.2 根卷
              └─ launchd → SpringBoard
```

### 5.2 持久化目标形态

```
GPT (LUN 0)
  ├─ boot_a / boot_b         ← 最终放 HakiOS 引导镜像（未验证）
  ├─ userdata (sda36)        ← 现有 Android 数据
  └─ darwin (新分区)         ← 从 userdata 尾部划出
       ├─ 0 .. write_first-1  Darwin 系统卷 + OS cryptex + App cryptex（只读）
       └─ write_first .. end  Data 卷（APFS 可写，/private/var）
```

与 `mayfly-port` 的差异：`mayfly-port` 用 `var_store` 归档 + HFS+ 数据卷；common 已有 `apfs_rw`，可直接把 Data 卷做成可写 APFS，省掉归档的 6–9 秒保存和 175 MB 写入。

## 6. 分阶段开发计划

### Phase 0：准备与基线（1–2 天）

1. 克隆 `common` 到工作目录，确认 `make check` 通过。
2. 用 `tools/boards.py new` 生成 mayfly 设备包，修 `devicetree.py` 的 cpufreq 解析，填 `platform { io-base/io-size }`、`loader { fb-base = <0xB8000000>; }`、`storage { }`（待 GPT 确定）。
3. 从本机 Android/ROM 提取 mayfly 固件到 `fw-gpu/fw-wifi/fw-audio/fw-bt`（不入库）。
4. 用 `darwin/tools/unpack.sh` 解包 `iPhone17,1_26.6.2_23G90_Restore.ipsw`，确认 `rootfs/`、`cryptex/os`、`cryptex/app`、`dyld`、`var.skel`、`DeviceTree.bin` 生成。

验收：`tools/boards.py check` 通过；`tools/boards.py doctor mayfly` 只剩三处时钟偏移、UEFI、loader/io 窗口；IPSW 解包成功。

### Phase 1：内核能启动到 launchd（3–5 天）

1. 把 mayfly 的 loader 平台/UFS 接管移植到 common 的 `arch/arm64/boot/`（或先用 `mayfly-port` 的 Mu‑Silicium UEFI + `mkboot.py`）。
2. 构建 `phone_first` 等价配置：单核、软件 framebuffer、关闭 GPU/Wi‑Fi/音频。
3. `fastboot boot` 临时启动，抓 loader 日志。

验收日志：

- `platform mayfly`
- `board: mayfly (Xiaomi 12S, sm8475): no features listed`
- `MiniIOMobileFramebuffer: display ...`
- `launchd` 启动
- `SpringBoard` 启动

风险：PAC（mayfly 是 arm64e/PAC，common 的 780G 记录来自无 PAC 设备）；UFS SMMU 接管；payload 基址。

### Phase 2：显示与输入（3–5 天）

1. 填 DCS 背光三个时钟偏移，启用 `backlight=2`。
2. 移植 `hakios.stfts.c`，启用 `touchscreen=1`。
3. 启用 `buttons-pmic`（SPMI v7）。
4. 启用 `cpufreq-epss`、`thermal`、`ddr-rpmh`。

验收：屏幕亮度可调、触控坐标正确、按键可用、频率/温度读数合理。

### Phase 3：GPU（5–10 天）

1. 把 `hakios.adreno7.c` 移植到 common 的驱动接口，新增 feature（如 `gpu-a730`）。
2. 先 `adreno7=N` 分步验证 18 步，再 `gpu=1`。
3. 对接 `BoardGPU.cpp` / Mesa freedreno 或 Arcturus Engine。

验收：`gpu=1` 下 GPU 写内存成功、CoreAnimation 用 GPU 渲染、无挂死。

风险：common 的 `BoardGPU.cpp` 是 msm 形状，Adreno 730 的 GMU/HFI 寄存器序列与 A660 不同；`adreno7.c` 的 171 KB 里有大量 mayfly 专属地址。

### Phase 4：存储与持久化（5–10 天）

1. 在 mayfly 上只读验证 UFS：`ufs=2`、`apfs_check=6` 遍历根卷。
2. 设计 `darwin` 分区布局（大小、`write_first`、cryptex 位置）。
3. 用 `tools/apfs/mkvarapfs.py` 生成 Data 卷模板；用 `apfs_rw` 挂载 `,rw`。
4. 适配 `darwin-write.py` 到 mayfly 几何（或重写）。
5. 先 `fastboot boot` + `root_apfs=ufs_darwin` 从闪存启动根卷（仍不写 boot 分区）。
6. 最后设计 boot 槽持久化（未验证）。

验收：冷启动后 `/private/var` 数据保留；`/` 来自 `darwin` 分区；Android 仍可启动。

### Phase 5：网络与音频（5–10 天）

1. QCA6490 Wi‑Fi：`LX_CHIP=qca6490` 构建 ath11k，移植 `hakios.qca6490.c`，`wifi_pcie=12 wifi_lx=2 wifi_station=1`。
2. QCA6490 蓝牙：移植 `qcabt` 三件套，`qcabt=6`，`BT=1` 用户态。
3. AudioReach/TDM：移植 `adsp/sound/speaker` 的 `HAKIOS_ADRENO7` 分支，`adsp=1 sound=4`。

验收：Wi‑Fi 扫描/连接/DHCP；蓝牙配对/A2DP；扬声器出声。

### Phase 6：收尾与持久化部署

1. 电量/充电、热管理、稳定性。
2. 备份、恢复路径、boot 槽切换验证。
3. 文档与日志脱敏归档。

## 7. 持久化方案详解

### 7.1 分区

- `mayfly-port` 在 redwood 上把 `userdata` 尾部划出 20 GiB 的 `darwin`（APFS container 类型），LUN 0，`sda34`。
- mayfly 的 `userdata` 是 `sda36`（`reference/android/partitions.txt`），`super` 是 `sda28`，`persist` 是 `sda21`。**不能**直接套用 redwood 的 LBA/分区号。
- `tools/userdata-carve.py` 会检查 `userdata` 是最后一个分区且到 `last_usable`，mayfly 需先确认 GPT 布局。

### 7.2 根卷

- `mayfly-port` 的 `root_apfs=ufs_darwin` 让 `init` 把 `darwin` 里的 Darwin 系统卷挂到 `/flash`，再 `switch_root`，boot 卷移到 `/private/preboot`，cryptex 从 `darwin` 的 container 1/2 挂载。
- common 的 `apfs_vfsops.c` 支持 `DEVICE[,c=N][,v=M][,rw]`，`apfs_rw_mount` 只在 `,rw` 且非 `MNT_RDONLY` 时启用。
- common 的 `drivers/board/ufs.c` 用 `UFS_VAR_FIRST=3145728` 作为 Data 卷起点，`UFS_WRITE_FIRST` 来自 board 的 `storage.write_first`。

### 7.3 Data 卷

- 方案 A（推荐）：`apfs_rw` 直接挂载 Data 卷 `,rw`，`/private/var` 就是可写 APFS。需要 `ufs_write=1` 且 board `storage { }` 正确。
- 方案 B（`mayfly-port` 现状）：`/private/var` 是 ramfs，`var_store` 在运行结束/定时把整棵树打包写入 `darwin` 的两个 2 GiB 槽；下次启动解包。实测保存 6–9 秒、写入 120–180 MB，5 次冷启动数据保留。
- 方案 C（common 的 `apfs_store`）：固定长度槽文件原位覆盖，两槽 + FNV 校验，`apfs_check=8` 在 QEMU 验证过；`var_store` 尚未切到它。

### 7.4 引导持久化

- `mayfly-port` 的 `docs/install-safe.md` 明确：阶段 5（把 boot image 写入非活动槽并 `set_active`）**未做、未试**；`docs/install.md` 说 `vbmeta` 对修改过的 boot image 的态度未知。
- `docs/dual-boot.md` 的 U‑Boot 菜单方案是 redwood 专用，mayfly 的 ABL 槽位/校验行为未验证。
- 因此：**先做“根卷在闪存、仍用 `fastboot boot` 启动”**，这是 `install-safe.md` 的 stage 4，也是风险最低的持久化里程碑；boot 槽持久化留到最后单独验证。

## 8. 风险与未验证项

| 风险 | 说明 | 缓解 |
| --- | --- | --- |
| PAC / arm64e | mayfly 是 PAC 设备；common 的 Darwin 26 记录来自无 PAC 的 780G | 先跑 `phone_first`，看是否在 PAC 路径挂；必要时对照 `mayfly-port` 的 PAC 处理 |
| UFS SMMU | ABL 移除 SID 0xE0；不接管会 DMA fault 重启 | 移植 `mayfly_ufs_probe` 的 SMR/context bank 修复 |
| payload 基址/header | `0xF0000000` 在 TZ apps 内；header 必须 v4 且 os_version 非 0 | 改 OpenDuet/OpenCore 配置或走 Mu‑Silicium |
| 驱动接口差异 | `mayfly-port` 驱动用旧内核 API | 逐个移植，先 `adreno7=N`/`touchscreen=-1` 只读级别 |
| 固件缺失 | GPU/Wi‑Fi/音频固件不在仓库 | 从本机 Android/ROM 提取，不入库 |
| 分区几何 | `darwin-write.py` 硬编码 redwood | 参数化/重写，先 `plan` 不写 |
| 热/电 | mayfly iOS 16.5 在 86–94 °C 会重启；充电控制未做 | 短时测试、`thermal` 限频、`battery_stop` |
| 法律 | 不包含 Apple 文件；IPSW 仅本地使用 | 不入库、不分发 |

## 9. 立即可执行的下一步

1. 在 `common` 克隆里修 `tools/devicetree.py` 的 cpufreq 解析，重新生成 mayfly 设备包并让 `boards.py check` 通过。
2. 从 `mayfly-port` 的 `xnuloader/loader.c` 提取 `platform_mayfly`、`mayfly_ufs_probe`、`mayfly_cpus_fast`，对照 common 的 `arch/arm64/boot/src/` 结构做移植评估。
3. 用 `darwin/tools/unpack.sh` 解包本地 IPSW，确认 `DeviceTree.bin` 与 `firmware/` 可用。
4. 在 `common` 里跑 `make check`，确认主机测试基线。
5. 决定 Phase 1 的 UEFI 路径：优先 Mu‑Silicium `mayflyPkg`（`mayfly-port` 验证过），还是给 OpenDuet 打 mayfly 补丁。

## 10. 参考文件索引

### common（`oosexgang/hakios-xnu-kernel@af2c2899`）

- `Documentation/porting.md`、`porting-checklist.md`、`architecture.md`、`features.md`、`drivers.md`、`chipsets.md`、`images.md`、`building.md`、`darwin26-boot.md`、`metal-glass.md`
- `tools/boards.py`、`tools/devicetree.py`、`tools/device.py`、`tools/image.py`、`tools/opencore.sh`
- `boot/opencore/Platform/OpenDuet/OpenDuet.c`、`boot/opencore/Library/OcDuetLib.py`、`OcConfigurationLib.py`、`OcProfileLib.py`、`OcSocLib.py`、`Platform/OpenCore/OpenCoreBuild.py`
- `arch/arm64/boot/src/{platform.h,own_partition.c,ufs_service.c,block_page.h}`、`arch/arm64/boot/mkboot.py`
- `drivers/board/{board.h,board.c,drivers.c,ufs.c,Kconfig}`、`fs/apfs/{apfs_rw.c,apfs_w.c,apfs_fsw.c,apfs_store.c,apfs_write.c}`
- `darwin/tools/{unpack.sh,mkimage26.py,fips26.py,darwin-write.py}`、`darwin/userland/{inj26.sh,root26-darwin.sh}`
- `tools/apfs/{mkvarapfs.py,mkstore.py,write-tests.py,mkapfs.py}`

### mayfly（`cotunjr/hakios-mayfly@de73cdbe`）

- `README.md`、`docs/{FINDINGS,OPEN-ISSUES,FIRMWARE,BOOT-ARGS,HISTORY}.md`、`AGENTS.md`
- `device.conf`、`configs/{mayfly_defconfig,mayfly.config}`、`soc/soc.conf`、`soc/configs/sm8450.config`、`soc.args`
- `drivers/gpu/hakios.adreno7.c`、`drivers/input/hakios.stfts.c`、`drivers/wifi/hakios.qca6490.c`、`drivers/bluetooth/hakios.qca6490bt.c`
- `reference/android/{mayfly-live.dts,partitions.txt,cmdline.txt,iomem.txt,dmesg.txt,getprop.txt}`
- `uefi/files/Platforms/Xiaomi/mayflyPkg/`、`uefi/patches/`

### mayfly-port（`cotunjr/hakios-xnu-kernel@mayfly-port@9d3c291a`）

- `xnuloader/loader.c`（`platform_mayfly`、`mayfly_ufs_probe`、`mayfly_cpus_fast`、`mayfly_usb_probe`、`mfu_*`、`mfd_*`）
- `mkxnuimg.py`（`DEVICES['mayfly']`）
- `drivers/{audio,power,input,wifi,core}/` 中的 `HAKIOS_ADRENO7` 分支
- `tools/{darwin-write.py,userdata-carve.py,backup-partitions.py,mkdatavol.py,sparse-split.py,provenance.allow}`
- `docs/{install.md,install-safe.md,dual-boot.md,u-boot.md,uefi-boot.md,devices/mayfly.md,porting/index.md,porting/repositories.md,porting/drivers.md,driver-review/README.md,concepts/architecture.md,getting-started/building.md,getting-started/phone.md}`
- `docs/ru/notes.md`（根在闪存、`var_store` 五次启动、APFS 写入、`apfs_store`、`apfs_check=7/8`）
- `userland/src/{init.c,var_store.c}`、`userland/build.sh`、`configs/persist.config`

### 本地输入

- `D:\Download\iPhone17,1_26.6.2_23G90_Restore.ipsw`（约 10.6 GiB，iPhone17,1 恢复镜像，不入库）

## 11. 本次开发进展

本次已在 `D:\Project\hakios-mayfly-ios26\kernel`（`common`，基线 `af2c2899`；本地构建环境在 `work/`）完成以下主机侧开发，未执行任何 `fastboot flash`、分区写入或真机刷入：

- 修复 `tools/devicetree.py` 对 vendor `qcom,cpufreq-hw-epss` 的解析：存在 `reg-names` 时只取 `freq-domainN`，不再把 `pdmem-domainN` 误算成频点域；已加 mayfly 布局回归测试。
- 生成并校验 mayfly 设备包：`arch/arm64/boot/dts/mayfly/{board.dts,soc.dtsi,README.md}`。`board.dts` 已包含 `loader { }` 的直连 UFS/USB/EPSS 地址和 `uefi { }` 的 `fd-base = 0xA7100000`、`fd-size = 0x300000`、`header-version = 4`。
- 实现 Android boot image v3/v4 支持：`arch/arm64/boot/mkboot.py` 支持 v0–v4，v3/v4 使用 4096 字节页，v4 写入 `signature_size = 0`；`tools/image.py` 可读取并重写 v3/v4，并保留原 `os_version`。
- 实现 loader 直连路径：新增 `arch/arm64/boot/src/direct.c`，支持 ABL 遗留 UFS 控制器接管（只读、SMMU stream、GPT CRC 校验、块服务）、DWC3 USB 外设 fastboot 通道、EPSS 三域提频；`run.c`、`usb.c`、`commands.c`、`platform.h`、`loader.c` 已接入。
- 增加直连配置校验：`tools/boards.py` 校验 `direct-ufs`/`direct-usb`/`direct-cpu` 所需地址、15 位 stream ID、页对齐和寄存器偏移；`workbench/boards_test.py` 覆盖合法生成与拒绝路径。
- 使用本地 IPSW 的 `Firmware/all_flash/DeviceTree.d93ap.im4p` 生成真实 `arch/arm64/boot/identity.h`（`IDENTITY_PLATFORM_NAME = "t8140"`，1206×2622），重新构建 `arch/arm64/boot/loader.efi`（112128 字节），不再使用 placeholder identity。
- 文档已补充：`arch/arm64/boot/README.md` 的 `src/direct.c` 与 direct loader 配置说明、`Documentation/porting.md` 的直连配置小节、`arch/arm64/boot/dts/mayfly/README.md` 的当前状态。

主机验证结果：

- `python3 workbench/boards_test.py`：100 tests OK
- `python3 workbench/mkboot_test.py`：13 tests OK
- `python3 workbench/image_test.py`：30 tests OK
- `tools/boards.py check`：`3 boards, 3 SoCs: ok`
- `arch/arm64/boot/build.sh`：成功
- `git diff --check`：通过

当前阻塞（进入真机测试前必须解决）：

1. `firmware/mayfly/uefi/` 仍缺 `SILICIUM_UEFI.fd`、`BootShim.bin`、`device-tree.dtb`，无法生成 `fastboot boot` 用的 `boot.img`。本机 `D:\Project\UniXNU_mayfly\out\mayfly-menu\SILICIUM_UEFI.fd` 是 UniXNU 菜单固件，不含 HakiOS 的 `XnuLoader`/`XNUP` 接线，不能直接用于 HakiOS。
2. `https://github.com/oosexgang/hakios-uefi.git` 当前不可访问（`Repository not found`），本机也未找到 HakiOS mayfly UEFI 的完整源码或三件套产物。
3. 内核构建已推进到依赖阶段，但 WSL 缺少 `autoreconf`/`automake`，且当前用户无免密 sudo，无法继续生成 `mach.development.bcm2837`。
4. `soc.dtsi` 仍缺显示时钟偏移 `gcc-disp-ahb-cbcr`、`dispcc-mdss-gdscr`、`dispcc-mdss-ahb-cbcr`；当前背光只能保持 `type = "soft"`。
5. `features = <>;` 仍为空，尚未在真机验证任何驱动；首次测试应只使用 `fastboot boot`，不得写入分区。

下一步：提供 HakiOS mayfly 的 UEFI 三件套（或可构建的 `hakios-uefi` 源码）后，放入 `firmware/mayfly/uefi/`，重新运行 `arch/arm64/boot/build.sh` 与 `tools/boards.py doctor mayfly`，再打包 `boot.img` 进行临时启动测试。

## 12. 踩坑记录

以下问题在本次开发中实际发生过，记录下来避免重复浪费时间：

1. **工具调用参数写错，导致重复失败。** 在 PowerShell 环境里把 `shell` 设成 `bash`，命令里又调用 `wsl`，结果每次都返回 `wsl: command not found`。正确做法是：在 Windows 上直接执行 PowerShell 命令，或用 `shell: "wsl"` 并只写 Linux 命令；不要混用。
2. **WSL 的 `/tmp` 不持久。** 在 `/tmp/edk2venv` 建好的 Python 虚拟环境会在后续调用中消失，导致 `No such file or directory`。EDK2 构建用的 venv 应放在持久目录，例如 `D:\Project\hakios-mayfly-ios26\work\edk2venv`（WSL 路径 `/mnt/d/Project/hakios-mayfly-ios26/work/edk2venv`）。
3. **Windows 挂载导致补丁行尾不一致。** `hakios-mayfly/uefi/patches/mu-silicium-worktree.diff` 用 `patch -p1` 检查时因 CRLF 报 “different line endings”；改用 `git apply --ignore-whitespace` 可以正常应用。不要把行尾差异误判成内容冲突。
4. **旧 mayfly 补丁与当前 Mu-Silicium 不完全匹配。** `mu-silicium-worktree.diff` 在 `SiliciumPkg.dsc.inc` 上有一处 hunk 冲突；`hakios-unicorn/uefi-unicorn/unicorn.patch` 可以干净应用，且包含 `XnuLoader`、`BootShim` payload 搬运和 `BootManagerLib` 接线，可作为当前构建基线。
5. **Mu-Silicium 的 NuGet 依赖需要 Mono。** 直接运行 `stuart_update` 会因缺少 Mono 无法下载 `mu_nasm`。绕过方法是按 `hakios-unicorn/base/uefi/README.md` 的说明，用系统 `nasm`/`ndisasm` 建立 `Mu_Basecore/BaseTools/Bin/mu_nasm_extdep/Linux-x86-64/` 并写入 `extdep_state.yaml`。
6. **blob-free 构建不能引用 `Binaries/mayfly`。** `mayfly.fdf` 里的 `!include Include/RAW.inc` 会要求 `Binaries/mayfly/RawFiles/SecParti.cfg`，而 blob-free 构建没有这些厂商 RAW 文件。应移除该 include，而不是去伪造厂商文件。
7. **Mu-Silicium 子模块不完整会继续阻塞构建。** 当前构建已进入 EDK2 编译阶段，但 `Mu_Basecore/MdePkg/Library/BaseFdtLib/BaseFdtLib.inf` 需要 `libfdt/libfdt/fdt.c`，本机树缺少该子模块内容。需要先补齐 Mu-Silicium 的 `libfdt` 子模块，再继续生成 `SILICIUM_UEFI.fd`。
8. **不要把 UniXNU 菜单固件当成 HakiOS UEFI。** `D:\Project\UniXNU_mayfly\out\mayfly-menu\SILICIUM_UEFI.fd` 是 UniXNU 菜单固件，不含 HakiOS 的 `XnuLoader`/`XNUP` 接线，不能直接用于 HakiOS 的 `fastboot boot` 镜像。
9. **`hakios-uefi` 原地址已失效。** `https://github.com/oosexgang/hakios-uefi.git` 返回 `Repository not found`；当前可用的公开参考是 `zhouzhoublm/hakios-unicorn` 的 `uefi-unicorn/` 和 `cotunjr/hakios-mayfly` 的 `uefi/files/`。
10. **内核构建依赖缺失不是代码错误。** `kernel/build.sh` 已推进到依赖阶段，但 WSL 缺少 `autoreconf`/`automake`，且当前用户没有免密 sudo，无法继续生成 `mach.development.bcm2837`。这属于本机构建环境问题，不应通过修改内核源码绕过。

## 13. 最新进展（UEFI 产物已就绪）

本节更新第 11 节中“UEFI 三件套缺失”的旧状态。`firmware/mayfly/uefi/` 现已存在 `SILICIUM_UEFI.fd`（3,145,728 字节）、`BootShim.bin`（112 字节）和 `device-tree.dtb`（480,692 字节）；`SILICIUM_UEFI.fd` 与 Mu-Silicium 构建树产物哈希一致，构建树包含 `XnuLoader`/`XNUP` 接线。`BootShim.bin` 在偏移 `0x38` 含 `ARMd`，`text_offset = 0xA7100000`、`image_size = 0x300000`；`device-tree.dtb` 魔数为 `d00dfeed`。

`python3 tools/boards.py doctor mayfly` 已通过（仅剩 `soc.dtsi` 显示时钟偏移待填），`python3 tools/boards.py check` 输出 `3 boards, 3 SoCs: ok`；两个仓库的 `git diff --check` 均通过。当前仓库树中尚未见 `mach.development.*` 或 `boot.img`，内核构建与 `boot.img` 打包仍待完成/验证。

## 14. 最新进展（内核已构建，`boot.img` 已打包）

本节更新第 13 节中“内核构建与 `boot.img` 打包仍待完成”的状态。以下均为主机侧操作，未执行任何 `fastboot flash`、分区写入或真机刷入。

### 14.1 内核构建

WSL（Ubuntu 24.04）中把 `apt-root/usr/bin`（autoconf 2.71 / automake 1.16.5）与 `apt-root/usr/lib/llvm-20/bin`（clang 20.1.2、ld64.lld）加入 `PATH` / `XNU_CLANG_DIR` 后，`kernel/build.sh -j20` 从上次中断处增量续跑并成功链接：

- 产物：`xnu-12377-hakios/BUILD/obj/DEVELOPMENT_ARM64_BCM2837/mach.development.bcm2837`，18,492,552 字节，Mach-O 64-bit arm64，`__TEXT` 起始 `0xfffffff007004000`，入口 `0xfffffff0075824a8`。
- 链接器为 LLVM 的 `ld64.lld` + `kernel/host/llvm/place-kernel.py`（`place-kernel: at 0xfffffff007004000, 109413 pointers moved`）。按 `Documentation/building.md`，该链接方式用于编译/链接检查，团队真机内核用 theos 的 cctools `ld64` 链接；本机没有 theos，因此这是当前可用的内核产物，真机行为仍需验证。
- 构建日志：`D:\Project\hakios-mayfly-ios26\work\kbuild.out`。

### 14.2 打包链修复

首次 `tools/image.py build --board mayfly --defconfig phone_first` 打出的 `boot.img` 有三处会让真机启动失败，已修复：

1. **loader 的 payload 基址**：`arch/arm64/boot/loader.efi` 之前按默认 `PAYLOAD_BASE=0xF0000000` 编译，而 mayfly 的 payload 在 `0xB0000000`。已用 `LOADER_CFLAGS="-DPAYLOAD_BASE=0xB0000000ULL" arch/arm64/boot/build.sh` 重建（111,104 字节，sha256 `12a31c29…`）。
2. **BootShim 不搬运 payload**：`firmware/mayfly/uefi/BootShim.bin` 之前是不带 `-DPAYLOAD_BASE` 的 112 字节版本，只搬 FD。已用 `-DREQUIRES_KERNEL_HEADER=1 -DFD_BASE=0xa7100000 -DFD_SIZE=0x300000 -DPAYLOAD_BASE=0xB0000000` 重建为 192 字节（sha256 `6464fa20…`），并补上“FD 已在目标地址时从 `FD_BASE+FD_SIZE` 继续找 payload”的分支（参考 UniXNU 的 `0001-mayfly-bootshim-payload-mailbox.patch`）。
3. **shim 头的 `image_size` 与 v4 签名页**：`mkboot.py` 现在在设备包声明 `uefi { image-size-covers-payload; }` 时把 shim 的 ARM64 `image_size` 写成覆盖整个 blob 的值（向上取整 4 KiB），并在 v4 头写 `signature_size = 4096`、在 ramdisk 后补一页全零签名页，与 Android `mkbootimg.py` 一致。`tools/boards.py` 的 `uefi` schema 与 `_template/board.dts` 已同步；`workbench/mkboot_test.py` 增加对应断言。

### 14.3 产物

`build/images/mayfly/`（`phone_first`）：

- `boot.img`：8,007,680 字节，`ANDROID!`，header v4，`header_size = 1584`，`signature_size = 4096`，`os_version = 0`，4 KiB 页；gzip 解压后 21,749,840 字节 = shim 192 + UEFI 0x300000 + payload 18,603,920，尾部 480,692 字节 DTB（`d00dfeed`）；shim `text_offset = 0xa7100000`、`image_size = 0x14bf000`、`ARMd` 在偏移 56；payload 以 `XNUP` 开头。
- `mayfly.payload`：18,603,912 字节，含 `loader.efi`（111,104 字节，内置 Apple identity）、`kernel`（18,492,552 字节）、`cmdline`（`-v systrace=1 cpus=1 gpu=0 metal=0 wifi=0 cpufreq=0 ddr=0 adsp=0 sound=0 cam=0 haptic=0 sensors=0 backlight=0 touchscreen=0 buttons=0 battery=0`）。
- `manifest.json`、`README.md`。

`firmware/mayfly/uefi/SILICIUM_UEFI.fd`（3,145,728 字节）已核实：解压后的 FV 含 `XnuLoader` 的 XNUP 魔数校验（`movz w9,#0x4e58` / `movk w9,#0x5055,lsl16`）与 `0xB0000000` 基址（`movz w8,#0xb000,lsl16`），即它从 `0xB0000000` 读取 payload 并 `LoadImage` 其中的 `loader.efi`。该 FD 是 UniXNU 的 Mu-Silicium 构建（含 `XNULOADER LOG v1`），不是 HakiOS 原版 `XnuLoader`，但接线地址与 HakiOS loader 约定一致。

### 14.4 主机验证

- `python3 workbench/boards_test.py`：100 tests OK
- `python3 workbench/mkboot_test.py`：14 tests OK
- `python3 workbench/image_test.py`：30 tests OK
- `python3 tools/boards.py check`：`3 boards, 3 SoCs: ok`
- `python3 tools/boards.py doctor mayfly`：通过（仅剩 `soc.dtsi` 三处显示时钟偏移待填）
- `git diff --check`：通过

### 14.5 尚未完成

- **真机 `fastboot boot` 未执行**：本机 `adb devices` 与 `fastboot devices` 均为空，没有检测到已连接的 mayfly。连接后应只执行 `fastboot boot build/images/mayfly/boot.img`（临时启动，不写分区），并抓取屏幕/日志。
- 内核由 LLVM `ld64.lld` 链接，团队真机内核用 theos cctools `ld64`；若真机不启动，优先怀疑链接布局而非设备包。
- `soc.dtsi` 仍缺 `gcc-disp-ahb-cbcr`、`dispcc-mdss-gdscr`、`dispcc-mdss-ahb-cbcr`，背光仍为 `soft`。
- `features = <>;` 仍为空，尚未在真机验证任何驱动。
