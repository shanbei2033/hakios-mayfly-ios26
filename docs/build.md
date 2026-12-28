# 构建与启动

从 clone 本仓库到 `fastboot boot` 的完整步骤。所有命令在 WSL（Ubuntu 24.04）里执行，Windows 盘挂在 `/mnt/d`。

## 0. 需要自备的东西

仓库不包含、也不能包含：

| 东西 | 说明 |
| --- | --- |
| iPhoneOS 16.5 SDK | Apple 专有。从 theos 的 `sdks/iPhoneOS16.5.sdk` 或 Xcode 取，放到任意目录，用 `DARWIN_SDK` 指过去。 |
| iOS 26.6.2（23G90）IPSW | 本地合法来源，例如 `D:\Download\iPhone17,1_26.6.2_23G90_Restore.ipsw`。只用于生成 `identity.h`（`darwin/tools/unpack.sh` 解出 `DeviceTree.bin`）。 |
| LLVM 20（含 `ld64.lld`） | 内核需要 clang 19+。系统 clang 是 18 的话，装 LLVM 20 并把 `XNU_CLANG_DIR` 指到它的 `bin/`。 |
| autoconf / automake / gawk | `kernel/build.sh` 的 stage1 需要。 |

下面用 `$W` 表示本仓库的绝对路径（WSL 路径），例如 `/mnt/d/Project/hakios-mayfly-ios26`。

## 1. 内核

```sh
cd $W/kernel
export XNU_CLANG_DIR=/path/to/llvm-20/bin
export DARWIN_SDK=/path/to/iPhoneOS16.5.sdk
export TOOLCHAIN=llvm
export THEOS=/nonexistent            # 仅占位；有 theos 就指过去
bash kernel/build.sh -j20 2>&1 | tee ../kbuild.out
```

- 首次运行会调 `kernel/assemble.sh` 把 Apple 的 xnu-12377.121.6 源码和本仓库的 overlay/patches 组装到 `$W/xnu-12377-hakios`，并在 `$W/xnu-12377-hakios-deps` 构建 host 工具（`mig`、`tcsh`、`unifdef` 等）。两者都在仓库外，可重建。
- 产物：`$W/xnu-12377-hakios/BUILD/obj/DEVELOPMENT_ARM64_BCM2837/mach.development.bcm2837`。
- `kernel/build.sh` 每次都会用 `tools/gen_headers.py` 重新生成 board 表（`mayfly`、`qemu-virt`、`redmi-note-10-je`）；改了 `board.dts` 必须重跑。
- 本仓库的 `kernel/` 是 HakiOS common 基线 `af2c2899` 加上 mayfly 改动（`Documentation/porting.md`、`arch/arm64/boot/{README.md,efi.h,loader.c,mkboot.py}`、`arch/arm64/boot/src/{commands.c,platform.h,run.c,usb.c,direct.c}`、`arch/arm64/boot/dts/_template/board.dts`、`tools/{boards.py,devicetree.py,image.py}`、`workbench/{boards_test.py,mkboot_test.py}`）。

## 2. loader

`PAYLOAD_BASE` 是编译期常量，mayfly 的 payload 在 `0xB0000000`，必须显式指定：

```sh
cd $W/kernel
export PATH=/path/to/llvm-20/bin:$PATH
LOADER_CFLAGS="-DPAYLOAD_BASE=0xB0000000ULL" bash arch/arm64/boot/build.sh
```

- 产物：`arch/arm64/boot/loader.efi`（约 111 KB）。
- 不带 `-DPAYLOAD_BASE` 会按默认 `0xF0000000` 编译，loader 会打印 `no payload at f0000000`。
- 没有 `identity.h` 时脚本会生成占位 identity，Darwin 不会启动；要带真实 identity，用 `IDENTITY=/path/to/DeviceTree.bin`（由 IPSW 解出）。

## 3. 打包 `boot.img`

```sh
cd $W/kernel
python3 tools/image.py build --board mayfly --defconfig phone_first
```

- 默认取 `$W/xnu-12377-hakios` 的内核、`arch/arm64/boot/loader.efi`、`firmware/mayfly/uefi/`。
- 产物在 `build/images/mayfly/`：`boot.img`、`mayfly.payload`、`manifest.json`、`README.md`。
- 打包前会检查 kernel 与 loader 里都含 `\0mayfly\0`（board 表），否则拒绝打包。
- 校验：`python3 tools/image.py show build/images/mayfly/boot.img`，应输出 `a boot image with a payload` 和 `manifest.json: the same`。

## 4. 真机启动

只允许 `fastboot boot`，不要 `fastboot flash`、不要写任何分区：

```powershell
adb reboot bootloader
fastboot devices
fastboot boot D:\Project\hakios-mayfly-ios26\kernel\build\images\mayfly\boot.img
```

`fastboot boot` 只进 RAM，重启回 Android；loader 无法返回 ABL，退出需长按电源+音量下。

预期日志（屏幕）：

- `display 1080x2400 at 0xB8000000`
- `board: mayfly (Xiaomi 12S, sm8475): no features listed`
- `MiniIOMobileFramebuffer: display ...`
- `launchd`、`SpringBoard`

若屏幕无输出：先确认 ABL 是否接受镜像（是否回 OKAY 后启动 Android），再怀疑 LLVM 链接布局（见 `docs/handoff.md` 第 6 节排查顺序）。

## 5. 主机侧检查

```sh
cd $W/kernel
python3 tools/boards.py check
python3 workbench/mkboot_test.py
python3 workbench/boards_test.py
```

`tools/boards.py doctor mayfly` 会列出设备包还缺什么（当前只剩 `soc.dtsi` 三处显示时钟偏移）。

## 6. 设备包与 UEFI 输入

- `kernel/arch/arm64/boot/dts/mayfly/{board.dts,soc.dtsi,README.md}`：mayfly 设备包。`kernel/.gitignore` 原本忽略 `arch/arm64/boot/dts/*/`，已为 mayfly 加了例外。
- `kernel/firmware/mayfly/uefi/`：
  - `SILICIUM_UEFI.fd`（3,145,728 字节，sha256 `de0b3a24…`）：UniXNU 的 Mu-Silicium 构建，含 `XNULOADER LOG v1`，从 `0xB0000000` 读 `XNUP` payload。不要换成 `mayfly-menu` 的旧 FD。
  - `BootShim.bin`（192 字节，sha256 `6464fa20…`）：带 `-DPAYLOAD_BASE=0xB0000000` 编译，源码 `BootShim.S` 同目录。重建命令：
    ```sh
    clang --target=aarch64-linux-gnu -c BootShim.S -o BootShim.elf \
      -DREQUIRES_KERNEL_HEADER=1 -DFD_BASE=0xa7100000 -DFD_SIZE=0x300000 -DPAYLOAD_BASE=0xB0000000
    llvm-objcopy -O binary BootShim.elf BootShim.bin
    ```
  - `device-tree.dtb`（480,692 字节，sha256 `943d8f31…`）：mayfly 设备树。
