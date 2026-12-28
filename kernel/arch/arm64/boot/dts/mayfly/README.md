# Xiaomi 12S (`mayfly`)

| | |
| --- | --- |
| Device | Xiaomi 12S |
| SoC | SM8475 (`sm8475`); `soc.dtsi` |
| State | Kernel built and `boot.img` packed host-side; not yet booted on the phone. |

Nothing in this procedure writes to the phone's storage. It is started with `fastboot boot` and runs
from RAM; a reboot brings Android back. It needs an unlocked bootloader.

## State

The device package, the direct loader path and the `phone_first` boot image are present and pass the
host-side checks. No boot, UFS takeover, USB channel, display, touch, GPU, Wi-Fi, Bluetooth or audio
result has been observed on this phone with the Darwin 26 kernel yet.

| What | Feature / boot argument | State |
| --- | --- | --- |
| Boot to the home screen | — | Not yet tested on the phone |
| Direct UFS / block service | `ufs=1`, `ufs=2` | Implemented host-side; not yet tested on the phone |
| Direct USB fastboot channel | `direct-usb` | Implemented host-side; not yet tested on the phone |
| CPU frequency | `cpufreq-epss` / `cpufreq=1` | `direct-cpu` implemented host-side; feature not listed |
| Buttons | `buttons-pmic` / `buttons=1` | Board data present; feature not listed |
| Brightness | `backlight { }` / `backlight=` | Software backlight only; DCS clock offsets missing |
| Touch, GPU, Wi-Fi, Bluetooth, audio, camera, haptics | — | Not ported or not enabled |

`features = <>;` is intentional: no driver is listed until it has been seen to work on this board.

## What is still missing

- The `phone_first` image has not been booted on the phone yet: `fastboot boot build/images/mayfly/boot.img`
  is the next step (RAM only, nothing written to a partition).
- `soc.dtsi` still lacks the display clock offsets `gcc-disp-ahb-cbcr`, `dispcc-mdss-gdscr` and
  `dispcc-mdss-ahb-cbcr`; until they are filled in, the backlight stays `type = "soft"`.
- The loader must be built with the real iPhone identity from the local IPSW; a placeholder identity
  starts the open kernel but not Darwin.

## Building the image

```sh
# the loader must look for the payload where mayfly's shim leaves it (0xB0000000, not the default 0xF0000000)
LOADER_CFLAGS="-DPAYLOAD_BASE=0xB0000000ULL" arch/arm64/boot/build.sh
kernel/build.sh
python3 tools/image.py build --board mayfly --defconfig phone_first
```

`firmware/mayfly/uefi/` holds the port's build: `SILICIUM_UEFI.fd` (3 MiB, XnuLoader wired to read the
payload at `0xB0000000`), `BootShim.bin` (built with `-DPAYLOAD_BASE=0xB0000000`, so it copies the payload
after the FD) and `device-tree.dtb`. `uefi { image-size-covers-payload; }` makes `mkboot.py` write the
shim's ARM64 `image_size` over the whole blob, which mayfly's ABL requires.

## Where the values come from

The board and SoC values were started from `mayfly-live.dts` and the mayfly reference notes. The
direct loader addresses come from the controller state and memory map recorded for mayfly; they are
board-specific and must be checked against the phone before they are relied on. The device tree
itself is never committed.

## Notes

Only `fastboot boot` is allowed during bring-up. Do not flash a partition, write `userdata` or change
the active boot slot from this package. The direct UFS path is read-only and its write entry point
returns `EFI_WRITE_PROTECTED`.
