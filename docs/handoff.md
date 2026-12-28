# 交接文档：mayfly iOS 26.6.2 移植（截至 2026-12-28 16:00）

> 给下一个接手的 AI。先读本文，再读 `docs/build.md`（从零构建步骤）和 `docs/development.md`（第 1–13 节是背景与历史，第 14 节是本轮进展）。
> 一句话状态：**内核已构建、`boot.img` 已打包并通过全部主机侧校验；真机 `fastboot boot` 尚未执行（当时没有设备连接）。**

## 1. 目标与硬约束

- 最终目标：小米 12S（`mayfly`，SM8475）**持久化**运行 iOS 26.6.2（23G90）。
- 当前阶段：RAM-only 临时启动到 `launchd` / SpringBoard。
- **只允许 `fastboot boot`**。禁止 `fastboot flash`、禁止写任何分区、禁止改活动 boot 槽。`fastboot boot` 只进 RAM，重启回 Android。
- 仓库要能独立复现移植：`kernel/` 是完整内核树（含 mayfly 改动、设备包、UEFI 输入），`firmware/mayfly/uefi/` 和 `arch/arm64/boot/dts/mayfly/` 已从 `.gitignore` 放行并入库。**不要**把 `work/`、`build/`、`loader.efi`、`identity.h`、Apple SDK/IPSW 提交进仓库。
- 本地 IPSW：`D:\Download\iPhone17,1_26.6.2_23G90_Restore.ipsw`（iPhone17,1，10.6 GiB，仅本地使用）。

## 2. 关键路径

| 用途 | 路径 |
| --- | --- |
| 本仓库（**代码 + 文档都在这里**） | `D:\Project\hakios-mayfly-ios26` |
| 内核树（入库，含 mayfly 改动） | `D:\Project\hakios-mayfly-ios26\kernel`（基线 `oosexgang/hakios-xnu-kernel@af2c2899`） |
| mayfly 设备包（入库） | `kernel\arch\arm64\boot\dts\mayfly\{board.dts,soc.dtsi,README.md}` |
| mayfly UEFI 输入（入库） | `kernel\firmware\mayfly\uefi\{SILICIUM_UEFI.fd,BootShim.bin,device-tree.dtb,BootShim.S}` |
| 本地构建环境（不入库） | `D:\Project\hakios-mayfly-ios26\work\`：`apt-root`、`sdks`、`xnu-12377-hakios`、`xnu-12377-hakios-deps`、`mayfly-build`、`kbuild.out`、参考仓库 |
| 组装后的 XNU 树 | `work\xnu-12377-hakios`（由 `kernel/build.sh` 生成） |
| 内核构建依赖/日志 | `work\xnu-12377-hakios-deps`（`build.log`、`exporthdrs.log`） |
| 内核产物 | `work\xnu-12377-hakios\BUILD\obj\DEVELOPMENT_ARM64_BCM2837\mach.development.bcm2837` |
| 离线工具链（apt 解包） | `work\apt-root`（autoconf/automake 在 `usr/bin`，LLVM 20 在 `usr/lib/llvm-20/bin`） |
| iPhoneOS SDK | `work\sdks\iPhoneOS16.5.sdk` |
| Mu-Silicium 构建树（UEFI 来源） | `D:\Project\UniXNU_mayfly\out\research\Mu-Silicium` |
| 参考 UniXNU 镜像（可启动的 mayfly 镜像） | `D:\Project\UniXNU_mayfly\out\mayfly-archive-stage56\boot-stage56-pe-parse-boot-arg-str.img` 等 |
| 最终镜像 | `kernel\build\images\mayfly\{boot.img,mayfly.payload,manifest.json,README.md}` |

WSL 是 `Ubuntu-24.04`，用户 `admin`，无免密 sudo。Windows 盘挂在 `/mnt/d`。**WSL 的 `/tmp` 不持久**，临时文件放 `/mnt/d/Project/hakios-mayfly-ios26/work/...`。

## 3. 本轮完成的工作

### 3.1 内核构建（从上次中断处增量续跑成功）

上次停在“缺 autoreconf/automake”。本轮把离线工具链加入环境后跑通：

```sh
cd /mnt/d/Project/hakios-mayfly-ios26/work/hakios-xnu-kernel
export PATH=/mnt/d/Project/hakios-mayfly-ios26/work/apt-root/usr/bin:$PATH
export XNU_CLANG_DIR=/mnt/d/Project/hakios-mayfly-ios26/work/apt-root/usr/lib/llvm-20/bin
export XNU_SRC=/mnt/d/Project/hakios-mayfly-ios26/work/xnu-12377-hakios
export XNUDEPS=/mnt/d/Project/hakios-mayfly-ios26/work/xnu-12377-hakios-deps
export TOOLCHAIN=llvm
export DARWIN_SDK=/mnt/d/Project/hakios-mayfly-ios26/work/sdks/iPhoneOS16.5.sdk
export THEOS=/mnt/d/Project/hakios-mayfly-ios26/work/theos   # 不存在，仅占位
bash kernel/build.sh -j20 2>&1 | tee /mnt/d/Project/hakios-mayfly-ios26/work/kbuild.out
```

- 产物 `mach.development.bcm2837`：18,492,552 字节，Mach-O 64-bit arm64，`__TEXT` 起始 `0xfffffff007004000`，入口 `0xfffffff0075824a8`，sha256 `e638945c…`。
- 链接器是 LLVM 的 `ld64.lld` + `kernel/host/llvm/place-kernel.py`（`place-kernel: at 0xfffffff007004000, 109413 pointers moved`）。
- **风险**：`Documentation/building.md` 明确说 LLVM 链接只用于编译/链接检查，团队真机内核用 theos 的 cctools `ld64` 链接（`-image_base`、`-segment_order`、`-static` 的布局不同）。本机没有 theos，所以这是当前唯一可用的内核。若真机不启动，**优先怀疑链接布局**，其次才是设备包/loader。
- 构建脚本每次会重新生成 `bsd/dev/board/board_table.h` 和 `kconfig.h`（来自 `tools/gen_headers.py`），3 个 board：`mayfly`、`qemu-virt`、`redmi-note-10-je`。

### 3.2 打包链三处修复（都会导致真机启动失败）

首次 `tools/image.py build` 打出的 `boot.img` 结构不对，已修复：

1. **loader 的 payload 基址**：`arch/arm64/boot/loader.efi` 之前按默认 `PAYLOAD_BASE=0xF0000000` 编译，而 mayfly 的 payload 在 `0xB0000000`（`0xF0000000` 在 waipio TZ apps carve-out 内，写它会复位）。重建命令：
   ```sh
   cd /mnt/d/Project/hakios-mayfly-ios26/work/hakios-xnu-kernel
   export PATH=/mnt/d/Project/hakios-mayfly-ios26/work/apt-root/usr/lib/llvm-20/bin:$PATH
   LOADER_CFLAGS="-DPAYLOAD_BASE=0xB0000000ULL" bash arch/arm64/boot/build.sh
   ```
   产物 111,104 字节，sha256 `12a31c29…`，`identity: apple`（内置 IPSW identity，t8140 / 1206×2622 / iPhone17,1）。
2. **BootShim 不搬运 payload**：`firmware/mayfly/uefi/BootShim.bin` 之前是不带 `-DPAYLOAD_BASE` 的 112 字节版本，只搬 FD。已从 Mu-Silicium 树的 `BootShim/BootShim.S` 复制到 `mayfly-build/BootShim.S`，补上“FD 已在目标地址时从 `FD_BASE+FD_SIZE` 继续找 payload”的分支（参考 UniXNU `mayfly/uefi/patches/0001-mayfly-bootshim-payload-mailbox.patch`），然后：
   ```sh
   cd /mnt/d/Project/hakios-mayfly-ios26/work/mayfly-build
   export PATH=/mnt/d/Project/hakios-mayfly-ios26/work/apt-root/usr/lib/llvm-20/bin:$PATH
   clang --target=aarch64-linux-gnu -c BootShim.S -o BootShim.elf \
     -DREQUIRES_KERNEL_HEADER=1 -DFD_BASE=0xa7100000 -DFD_SIZE=0x300000 -DPAYLOAD_BASE=0xB0000000
   llvm-objcopy -O binary BootShim.elf BootShim.bin
   cp BootShim.bin /mnt/d/Project/hakios-mayfly-ios26/work/hakios-xnu-kernel/firmware/mayfly/uefi/BootShim.bin
   ```
   产物 192 字节，sha256 `6464fa20…`。反汇编确认：`_CopyLoop` 后检查 `XNUP` 魔数，把 payload 拷到 `0xB0000000`；`text_offset=0xa7100000`、`ARMd` 在偏移 56。
3. **shim 头的 `image_size` 与 v4 签名页**（`arch/arm64/boot/mkboot.py`）：
   - 设备包 `uefi { image-size-covers-payload; }` 为真时，把 shim ARM64 头的 `image_size`（偏移 16）写成覆盖整个 blob 的值并向上取整 4 KiB。参考 UniXNU 的 `mkxnuimg.py`：mayfly 的 ABL 会把“kernel 比 image_size 大”的 boot image 当坏镜像，回 OKAY 却启动 Android。
   - v4 头写 `signature_size = 4096`，并在 ramdisk 后补一页全零签名页（与 Android `mkbootimg.py` 一致；之前写 0 且没有签名页）。
   - `tools/boards.py` 的 `uefi` schema 增加 `image_size_covers_payload`；`arch/arm64/boot/dts/_template/board.dts` 增加注释（`boards_test` 要求模板解释每个键）；`workbench/mkboot_test.py` 增加断言。

### 3.3 产物（`phone_first`）

`hakios-xnu-kernel\build\images\mayfly\`：

| 文件 | 大小 | sha256 | 说明 |
| --- | --- | --- | --- |
| `boot.img` | 8,007,680 | `e34067c5…` | `ANDROID!`，header v4，`header_size=1584`，`signature_size=4096`，`os_version=0`，4 KiB 页 |
| `mayfly.payload` | 18,603,912 | `4d3c83dc…` | XNUP：`loader.efi` + `kernel` + `cmdline` |
| `manifest.json` | 1,067 | — | 记录各文件哈希、cmdline、loader identity=apple |
| `README.md` | 1,077 | — | `fastboot boot boot.img` 说明 |

`boot.img` 结构（已用脚本核对）：

- gzip 解压后 21,749,840 字节 = shim 192 + UEFI `0x300000` + payload 18,603,920；gzip 流后跟 480,692 字节 DTB（`d00dfeed`）。
- shim：`text_offset=0xa7100000`、`image_size=0x14bf000`（= 向上取整 4 KiB 的 blob 长度）、`ARMd` 在 56。
- payload 以 `XNUP` 开头；`loader.efi` 111,104 字节（sha256 `12a31c29…`）；`kernel` 18,492,552 字节（sha256 `e638945c…`）。
- cmdline：`-v systrace=1 cpus=1 gpu=0 metal=0 wifi=0 cpufreq=0 ddr=0 adsp=0 sound=0 cam=0 haptic=0 sensors=0 backlight=0 touchscreen=0 buttons=0 battery=0`。
- 签名页：ramdisk 后 4096 字节全零。

`firmware/mayfly/uefi/`：

| 文件 | 大小 | sha256 |
| --- | --- | --- |
| `SILICIUM_UEFI.fd` | 3,145,728 | `de0b3a24…` |
| `BootShim.bin` | 192 | `6464fa20…` |
| `device-tree.dtb` | 480,692 | `943d8f31…` |

**关于 UEFI FD 的重要事实**：`SILICIUM_UEFI.fd` 是 UniXNU 的 Mu-Silicium 构建（解压后的 FV 含 `XNULOADER LOG v1`），不是 HakiOS 原版 `XnuLoader`。已反汇编核实它从 `0xB0000000` 读 payload：`movz w8,#0xb000,lsl16` 后 `ldr w8,[x23]` 与 `XNUP` 魔数（`movz w9,#0x4e58` / `movk w9,#0x5055,lsl16`）比较，再 `LoadImage` 其中的 `loader.efi`。它的内存映射把 `0xA8000000..0xB8000000` 标为 `Kernel`（Reserv），payload 在 `0xB0000000` 落在其中，loader 选内核窗口时会避开 `PAYLOAD_BASE..+0x4000000`。**不要**把它换成 `D:\Project\UniXNU_mayfly\out\mayfly-menu\SILICIUM_UEFI.fd`（那是带菜单的旧构建）。

## 4. 如何复现/重新打包

完整步骤见 `docs/build.md`。仓库内构建时，`kernel/` 是源码树，`work/` 是本地构建环境（工具链、SDK、组装后的 XNU 树）：

```sh
cd /mnt/d/Project/hakios-mayfly-ios26/kernel
# 1) 内核（若已构建会跳过）
export PATH=/mnt/d/Project/hakios-mayfly-ios26/work/apt-root/usr/bin:$PATH
export XNU_CLANG_DIR=/mnt/d/Project/hakios-mayfly-ios26/work/apt-root/usr/lib/llvm-20/bin
export XNU_SRC=/mnt/d/Project/hakios-mayfly-ios26/work/xnu-12377-hakios
export XNUDEPS=/mnt/d/Project/hakios-mayfly-ios26/work/xnu-12377-hakios-deps
export TOOLCHAIN=llvm DARWIN_SDK=/mnt/d/Project/hakios-mayfly-ios26/work/sdks/iPhoneOS16.5.sdk
bash kernel/build.sh -j20
# 2) loader（必须带 PAYLOAD_BASE）
export PATH=/mnt/d/Project/hakios-mayfly-ios26/work/apt-root/usr/lib/llvm-20/bin:$PATH
LOADER_CFLAGS="-DPAYLOAD_BASE=0xB0000000ULL" bash arch/arm64/boot/build.sh
# 3) 打包（默认取 ../xnu-12377-hakios 的内核、arch/arm64/boot/loader.efi、firmware/mayfly/uefi/）
python3 tools/image.py build --board mayfly --defconfig phone_first
```

`tools/image.py build` 会检查 kernel 与 loader 里都含 `\0mayfly\0`（board 表），否则拒绝打包。`build/images/mayfly/` 被 `.gitignore` 忽略。

## 5. 验证结果（全部通过）

| 命令 | 结果 |
| --- | --- |
| `python3 workbench/boards_test.py` | 100 tests OK |
| `python3 workbench/mkboot_test.py` | 14 tests OK |
| `python3 workbench/image_test.py` | 30 tests OK |
| `python3 tools/boards.py check` | `3 boards, 3 SoCs: ok` |
| `python3 tools/boards.py doctor mayfly` | 通过（仅剩 `soc.dtsi` 三处显示时钟偏移待填） |
| `git diff --check`（两个仓库） | 通过 |
| `python3 tools/image.py show build/images/mayfly/boot.img` | `a boot image with a payload`，`manifest.json: the same` |

`kernel/` 已入库的 mayfly 改动：`Documentation/porting.md`、`arch/arm64/boot/{README.md,efi.h,loader.c,mkboot.py}`、`arch/arm64/boot/src/{commands.c,platform.h,run.c,usb.c}`、`arch/arm64/boot/src/direct.c`（新）、`arch/arm64/boot/dts/_template/board.dts`、`tools/{boards.py,devicetree.py,image.py}`、`workbench/{boards_test.py,mkboot_test.py}`，以及设备包 `arch/arm64/boot/dts/mayfly/` 和 UEFI 输入 `firmware/mayfly/uefi/`。

## 6. 下一步（按顺序）

1. **真机 `fastboot boot`（唯一阻塞项）**：本轮结束时 `adb devices` 与 `fastboot devices` 都是空的，没有设备。连接 mayfly 后：
   ```powershell
   adb reboot bootloader
   fastboot devices
   fastboot boot D:\Project\hakios-mayfly-ios26\kernel\build\images\mayfly\boot.img
   ```
   **只做 `fastboot boot`**。`fastboot boot` 只进 RAM；loader 无法返回 ABL，退出需长按电源+音量下。
2. **抓证据**：
   - 屏幕：UEFI 阶段应看到 HakiOS banner / 日志；loader 会打印 `display 1080x2400 at 0xB8000000`、`board: mayfly (Xiaomi 12S, sm8475): no features listed`、`MiniIOMobileFramebuffer: display ...`、`launchd`、`SpringBoard` 等。
   - 若 loader 起来了：它自带 DWC3 USB fastboot 通道（`direct-usb`），可试 `fastboot oem run` / `fastboot oem log`（见 `arch/arm64/boot/src/commands.c`、`Documentation/`）。
   - 若屏幕无输出：先确认 ABL 是否接受镜像（是否回 OKAY 后启动 Android），再怀疑 LLVM 链接布局。
3. **若真机不启动，排查顺序**：
   - 内核是 LLVM `ld64.lld` 链接的（见 3.1 风险）。有 theos cctools 的话用 `TOOLCHAIN=cctools` 重链内核再打包。
   - `identity.h` 是 iPhone17,1（t8140，1206×2622），而 mayfly 是 1080×2400；mayfly 的 iOS 16.5 先例用 D22（1125×2436）并缩放。若卡在 Darwin 用户态显示，考虑换 identity（`IDENTITY=...` 或 `--identity`）。
   - `os_version=0` 与参考 UniXNU 可启动镜像一致（`mayfly-archive-stage56` 等实测 `osver 0x0`、`hver 4`、`sig 4096`），**不要**按 `mkxnuimg.py` 的注释改成非 0。
4. **之后**：填 `soc.dtsi` 三个显示时钟偏移（`gcc-disp-ahb-cbcr`、`dispcc-mdss-gdscr`、`dispcc-mdss-ahb-cbcr`，在 Linux `gcc-cape.c`/`dispcc-cape.c` 查）→ 启用 `backlight=2`；再按 `docs/development.md` 第 6 节 Phase 2–5 逐项启用外设（`features = <>;` 目前为空是故意的）。

## 7. 本轮踩坑（补充 `docs/development.md` 第 12 节）

11. **`apt-root` 里的工具要显式加 PATH**：`autoreconf`/`automake` 在 `apt-root/usr/bin`，LLVM 20 在 `apt-root/usr/lib/llvm-20/bin`；系统 `/usr/bin/clang` 是 18（内核需要 19+）。`kernel/build.sh` 的 `XNU_CLANG_DIR` 与 `PATH` 都要设。
12. **`kernel/build.sh` 会重新生成 board 表**：`bsd/dev/board/board_table.h`、`kconfig.h` 每次构建由 `tools/gen_headers.py` 重写，改了 `board.dts` 必须重跑 `kernel/build.sh` 才会进内核。
13. **`loader.efi` 的 `PAYLOAD_BASE` 是编译期常量**：`arch/arm64/boot/src/conventions.h` 默认 `0xF0000000`，必须 `LOADER_CFLAGS="-DPAYLOAD_BASE=0xB0000000ULL"` 重建；否则 loader 会打印 `no payload at f0000000`。
14. **`BootShim.bin` 也必须带 `-DPAYLOAD_BASE`**：否则只搬 FD，payload 留在 ABL 放 boot.img 的位置，UEFI 在 `0xB0000000` 读不到 `XNUP`。Mu-Silicium 树的 `BootShim.S` 已有 `#ifdef PAYLOAD_BASE` 块，但 `BootShim.bin` 是之前不带该宏编的 112 字节版本。
15. **shim 的 `image_size` 要覆盖整个 blob**：mayfly ABL 拒绝 kernel 大于 `image_size` 的镜像；`mkboot.py` 现在按 `uefi { image-size-covers-payload; }` 写 `(len(blob)+0xfff)&~0xfff`。
16. **v4 头 `signature_size` 应为 4096 并带一页零签名**：参考 `Resources/Scripts/mkbootimg.py` 的 `BOOT_IMAGE_V4_SIGNATURE_SIZE = 4096`；写 0 且缺页与参考镜像不一致。
17. **`SILICIUM_UEFI.fd` 是 UniXNU 的 Mu-Silicium 构建**：含 `XNULOADER LOG v1`，不是 HakiOS 原版 `XnuLoader`；但 payload 基址与 `loader.efi` 加载约定一致，可用。不要用 `mayfly-menu` 的旧 FD。
18. **`firmware/mayfly/`、`arch/arm64/boot/dts/mayfly/` 已从 `.gitignore` 放行并入库**；`build/`、`loader.efi`、`identity.h` 仍被忽略（构建产物/Apple 数据），不要提交。
19. **`boards_test` 会检查模板注释**：给 `BOARD_SCHEMA` 加新键必须在 `arch/arm64/boot/dts/_template/board.dts` 写注释，否则 100 项测试里挂 1 项。
20. **`image_test.py` 跑得慢**（约 65 秒，30 项），不要以为卡死。

## 8. 参考索引

- 本仓库：`README.md`、`docs/development.md`（第 1–10 节背景、11–13 节历史、14 节本轮）。
- HakiOS common：`Documentation/{porting.md,building.md,images.md,darwin26-boot.md}`、`arch/arm64/boot/README.md`、`arch/arm64/boot/dts/mayfly/README.md`。
- mayfly 硬件事实：`D:\Project\hakios-mayfly-ios26\work\hakios-mayfly\docs\{FINDINGS.md,HISTORY.md,BOOT-ARGS.md,FIRMWARE.md,OPEN-ISSUES.md}`。
- UniXNU 参考实现：`D:\Project\UniXNU_mayfly\mayfly\uefi\patches\0001-mayfly-bootshim-payload-mailbox.patch`、`D:\Project\UniXNU_mayfly\out\research\Mu-Silicium\Platforms\Xiaomi\mayflyPkg\`、`D:\Project\hakios-mayfly-ios26\work\hakios-mayfly-port\mkxnuimg.py`（`DEVICES['mayfly']`）。
- 可启动参考镜像：`D:\Project\UniXNU_mayfly\out\mayfly-archive-stage56\boot-stage56-pe-parse-boot-arg-str.img`（header v4、os_version 0、sig 4096、shim `text_offset=0xa7d00000`、payload 在 `0xB0000000`）。

## 9. 给下一个 AI 的教训（务必遵守）

- **先想再干**：动手前先判断这一步值不值得做、有没有更短路径；不要闷头苦干。
- **不要反复自我怀疑、反复 check**：一次验证足够，不要循环确认同一件事。
- **移动/重命名目录**：先查硬编码路径和符号链接，用脚本一次性批量处理，不要逐个命令试。
- **用户说"先别动代码别跑命令"就只回答**，不执行任何工具调用。
- **交付前想清楚用户真正要什么**：仓库要能独立复现移植，不是只放文档。
- **剔除没必要的步骤**：不过度设计、不过度验证（如重编 UEFI、跑慢测试）。
- **命令要短、批量**：避免用两百条命令干一件事。
