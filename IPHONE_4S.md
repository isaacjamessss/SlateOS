# Slate OS on the iPhone 4S (N94)

The Android edition of Slate OS, ported from the iPad 2 to the **iPhone 4S**
(iPhone4,1, N94AP, Apple A5, 512 MB). It runs **from the phone's own flash**,
next to iOS: a Linux NAND driver reads and writes iOS's flash translation
layer, so Android's system and `/data` live on an 8 GiB partition carved out
of iOS's storage, and iOS keeps working.

> **Status: experimental, one phone.** Developed on one iPhone 4S (16 GB),
> iOS 6.1.3 (10B329), jailbroken untethered with p0sixspwn, after an OTA
> downgrade from 9.3.6. The NAND writer changes iOS's flash; read the
> [risks](#risks) first.

## What works

| | |
|---|---|
| Boot | kloader from iOS -> kDFU -> iBEC -> Linux 6.12 (the PC sends the kernel over USB) |
| Android | AOSP 8.1 Go, `slate_n94-userdebug`: launcher, Settings, Via, Aurora Store, F-Droid apps |
| Storage | system and `/data` **from the iPhone's flash**, read-write (no PC needed once booted) |
| Display / GPU | 640x960 MIPI-DSI, SGX543MP2 (open `apple-sgx` driver + Mesa) |
| Touch | N1F56 (Zephyr2 bootloader, iOS 6 defaults) |
| Wi-Fi | BCM4330 on EHCI HSIC (Murata NVRAM) |
| Audio | CS42L63: speaker and headphones (sequences captured from iOS on this phone) |
| Buttons, backlight, PMU | D1881 PMU (GPIOs, LDOs, WLED) |

Not yet: booting without the PC (patched iBEC loading the kernel from the
flash), DMA for the flash (it runs by PIO, which costs CPU), earpiece,
microphone, vibrator, Bluetooth, cellular, suspend. `reboot` hangs: turn the
phone off with Power+Home.

## Where the NAND driver is

The flash is Apple's **PPN** NAND; on it iOS runs its **Swiss FTL** (SFTL)
under the **LwVM** volume manager. The driver is the one Project Cascadia
wrote for the iPad mini 1 (credit there: crystal-lized, the PPN/SFTL format
and first write path), ported to the 4S and to iOS 6's layout.

### Kernel driver: `devices/a5/patches/files/drivers/mtd/nand/apple/`

Copied into the kernel at `drivers/mtd/nand/apple/` by the build. Enabled
for the 4S by `devices/a5/config/n94ap.config`
(`CONFIG_APPLE_PPN`, `CONFIG_APPLE_SFTL`, `CONFIG_APPLE_SFTL_WRITE`,
`CONFIG_APPLE_PPN_N94`, which defines `SFTL_N94`).

| file | what it is |
|---|---|
| `apple_ppn.c`, `apple_ppn.h` | The **controller**: FMI/FMC registers, PPN commands, page read / program / erase by PIO, bring-up (ID, parameters, firmware check). N94: 3-byte row addresses (PPN 1.0.3), CAU at row bit 20, SLC at bit 21, 8224-byte pages, iBoot's bus timing kept. |
| `sftl.h` | Geometry and on-media constants. The `#ifdef SFTL_N94` block is the 4S: 2064 blocks a CAU, 2 LBAs (4 KiB) per 8 KiB page, 2048 LBAs a superblock, 2048 superblocks, VFL in blocks 2060/2061, `UNMAPPED` 0x3fffff, context layout (tree at VBA 18, 16 LBAs). |
| `sftl_mount.c` | **Reading the FTL**: VFL (SLC log, bank tables), superblock scan, context load (sections by flag, `ctx_section_lba()`), tree, replay of newer writes. |
| `sftl_map.c` | The LBA -> VBA map (two-level table). |
| `sftl_write.c` | **The writer**: frontier, batches, BTOCs, commits (new context), garbage collection, failure handling; the FTL-signature guard (exact image per device). |
| `sftl_format.c` | Building on-media images: context sections (`SFTL_CTX_SEC*`), tree serialisation, BTOCs. |
| `sftl_lwvm.c` | LwVM partition-table parsing. |
| `apple_ftl_main.c` | The **block devices**: `ftl0` (whole disk) and `ftl0pN` (one per LwVM volume). Read-only unless `apple_ftl.enable_write` and the volume is in `apple_ftl.write_volume` (a comma list); System, Data and effaceable volumes are always refused. `auto_mount=0` mounts on demand (`echo 1 > /sys/module/apple_ftl/parameters/mount`). |
| `Kconfig`, `Kbuild` | `APPLE_PPN_N94` -> `-DSFTL_N94`. |

The 4S device tree, `devices/a5/dts/n94ap.dts`, adds the controller node
(`apple,s5l8940x-ppn` at FMI0/FMI1) and the boot arguments:
`apple_ppn.allow_write=1 apple_ftl.enable_write=1 apple_ftl.auto_mount=0 apple_ftl.write_volume=Linux`.

### Userspace tools: `android/nand/`

| path | what it is |
|---|---|
| `n94write/` | **LwVM writer** for the phone's Linux: the kernel's `apple_ppn.c` hardware layer built in userspace (`kshim.h`), the SFTL core and `devices/a5/tools/nand-volume/lwvmw.c`. Writes a planned partition table through the FTL (backup copy, primary, neighbours checked, context committed, remounted). Dry run by default; `--write` to write. Unbind the kernel driver first. |
| `k93nand.c`, `k93scan.c`, `k93recover.c` | Read-only readers (iPad 2 and, built with `-DNAND_BLOCKS=2064 -DNAND_T_USER=1 -DNAND_LBA_OFF=8 -DNAND_SECTOR_4K`, the 4S): `build.sh` makes both sets. |
| `n94/` | Flash dump into the offline-harness layout, context scan/decode. |

### Offline harness: `devices/a5/tools/nand-offline/`

`make -f Makefile.n94 n94probe`: the SFTL core on a raw dump of the 4S's
flash. `n94probe DUMP` mounts; `n94probe DUMP MAP` compares every LBA with an
independent map; `n94probe DUMP ctxcheck` rebuilds iOS's last context and
compares it byte for byte.

### How it was checked

- Read-only mount of the dump: every LBA equals an independent reader's map
  (where they differed, the FTL held the newer page).
- iOS's System partition mounted in Linux off the flash: the 245 MB dyld
  shared cache matches Apple's code signature, 59,495 of 59,495 pages.
- A context rebuilt from iOS's own: every record identical; the tree decodes
  to the identical map.
- Two partition-table writes from Linux; iOS 6 booted on both, mounted System
  and Data and showed the new partition.

## The 4S's flash (iOS 6.1.3)

- PPN 1.0.3, firmware `010900P_R010000`; 2 buses x 2 CAUs x 2064 blocks x
  256 pages x 8224 bytes. Each page holds **two** 4 KiB LBAs, each with its
  own 16-byte record (`[1024 data][16 record][3072 data]` twice).
- Records: type 1 = user, 48-bit sequence at +2, LBA at +8.
- Contexts: base section `[num_sb, sb...]` (iOS 6 owns two superblocks a
  save), sections 1/2/3/5/6/4 of 2/2/4/8/2/16 LBAs.
- LwVM: one table, copies at LBA 0 and 4095.

## Partitions

| volume | size | what |
|---|---|---|
| System | 1.26 GiB | iOS (read-only to Linux) |
| Data | 5.51 GiB | iOS, encrypted (never written by Linux) |
| **Linux** | **8 GiB** | HFS+ "Slate": `system.sfs`, `ramdisk.img`, `gpu/`, `data.img` (Android's `/data`, ext4) |

Made by: iOS shrinking Data's HFS (`HFSIOC_RESIZE_VOLUME`), then
`android/nand/n94write` writing the new LwVM table. iOS formatted the
volume and can mount it (`slate mount`).

## Booting

From the PC, phone on the iOS home screen, on Wi-Fi, cable in:

```
android/ios/n94/boot-4s-flash.sh
```

When the screen goes dark: wait 3-5 s, press Home once. The PC sends the
kernel; the launcher (`android/target/slate-android`) finds no PC store,
mounts the FTL and the `Linux` volume, and starts Android from it. The cable
can come out afterwards. `adb connect 10.55.0.2:5555` over the cable.

On iOS, `android/ios/n94/slate` (installed as `/usr/bin/slate`): `slate`
(unmount the volume, start kloader), `slate mount` / `umount`,
`slate grow [GB]` (grow the volume and `data.img`).

The board itself: `devices/a5/cascadia` (board `n94`), `devices/a5/dts/n94ap.dts`,
`android/device/slate/n94/`.

## Risks

- The writer changes the flash iOS boots from. iOS is also how Linux is
  started (kloader). If iOS stopped booting, the way back is a restore:
  Apple still signs iOS 6.1.3 for the 4S (OTA), and p0sixspwn re-jailbreaks it.
- Only the `Linux` volume is ever written in normal use; System and Data are
  refused by the driver.
- A power cut is meant to be survived (the FTL replays from its last
  context), but that has not been tested much yet.
