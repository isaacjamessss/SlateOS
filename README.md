# Slate OS

**Android 8.1 and a touch-first Linux shell for the iPad 2 and the iPhone 4S,
started from iOS and leaving iOS in place.**

> **iPhone 4S branch:** Android runs from the iPhone 4S's own flash, through a
> Linux driver for iOS's NAND translation layer (read and write). See
> **[IPHONE_4S.md](IPHONE_4S.md)**, which also maps where the NAND driver is in
> the code (`devices/a5/patches/files/drivers/mtd/nand/apple/`).

Slate OS runs on the 2011 iPad 2 Wi-Fi (Apple A5, 512 MB). It is built on
[Project Cascadia](https://github.com/rzxvx/Project-Cascadia), the
mainline-Linux port for Apple's A5, and comes in two editions:

| edition | what it is | where |
|---|---|---|
| **Android edition** (experimental) | AOSP 8.1 "Go" in a container on Cascadia's Linux kernel: real Android applications, F-Droid, video, the GPU | [`android/`](android/), the documents at the top of this repository |
| **Linux edition** | Slate OS's own shell for the Linux framebuffer (LVGL, C): Start screen, Settings, Store, applications | [`ui/`](ui/README.md) |

> **Status: pre-release.** Everything here was developed and tested on
> **one** iPad 2 Wi-Fi (iPad2,1, K93AP) with iOS 9.3.5. The Android
> edition is at [Alpha 0.1](ALPHA_0.1.md). It is a research project: expect
> rough edges, read [RECOVERY.md](RECOVERY.md) before you start, and do
> not use it for accounts or data that matter.

## Screenshots

Android edition, on the iPad (read from the tablet, 2026-12-03):

| | |
|---|---|
| ![All apps](gallery/android-alpha-0.1/01-all-apps.png) | ![Settings](gallery/android-alpha-0.1/02-settings.png) |
| ![F-Droid](gallery/android-alpha-0.1/03-fdroid.png) | ![Shattered Pixel Dungeon, drawn by the GPU](gallery/android-alpha-0.1/04-shattered-pixel-dungeon-gpu.png) |

Linux edition:

| | |
|---|---|
| ![Slate Store](gallery/ipad2-slate-os-v0.3/11-store.png) | ![Settings](gallery/ipad2-slate-os-v0.3/03-settings.png) |
| ![All apps](gallery/ipad2-slate-os-v0.3/02-apps.png) | ![Doom (Freedoom) from the Slate Store](gallery/ipad2-slate-os-v0.4/doom-freedoom.png) |

More in [gallery/](gallery/README.md).

## Supported hardware

**iPhone 4S (iPhone4,1, N94AP), iOS 6.1.3:** the Android edition, from the
phone's flash: [IPHONE_4S.md](IPHONE_4S.md).


| device | state |
|---|---|
| **iPad 2 Wi-Fi** (iPad2,1 / A1395 / K93AP), iOS 9.3.5 (13G36) | the only device this was built and tested on |
| iPad mini 1 Wi-Fi (iPad2,5) | Cascadia's reference device; Slate OS is **untested** there |
| other A5 devices, the iPad 2's 3G models, other iOS versions | untested |

What works on the iPad 2 under the Android edition, in short
([HARDWARE_SUPPORT.md](HARDWARE_SUPPORT.md) has every row, and says for each
whether it was verified on the tablet, seen only in the emulator, or only
built):

| | |
|---|---|
| display, touch, buttons, backlight, battery | work |
| Wi-Fi (BCM4329, WPA2) | works |
| audio playback (speaker, headphones) | works |
| GPU (PowerVR SGX543MP2) | OpenGL ES 2.0 / 1.1 for applications, through Mesa with Cascadia's driver |
| video | decoded on the CPU; the hardware decoder has no driver |
| Bluetooth, cameras, sensors, rotation | the kernel drives them; Android does not use them yet |
| flash storage | read-only from Slate OS |

## Demonstrated on the iPad

All measured on the tablet; the development log
([ANDROID_DEVELOPMENT.md](ANDROID_DEVELOPMENT.md)) has the dates and the
detail.

- **Android boots to the launcher** 45 to 55 s after the kernel starts.
- **Starts without a computer**: the system image is read from the iPad's
  own flash, from files that iOS itself put there; Android is up 55 to 59
  seconds after the kernel starts.
- **Real Android applications**, installed from their own sources: F-Droid,
  NewPipe, VLC, Aurora Store, Shattered Pixel Dungeon
  ([APP_COMPATIBILITY.md](APP_COMPATIBILITY.md)).
- **YouTube in NewPipe** at 360p for 30 minutes at 30 frames a second with
  no audio gap; 480p at 30 frames a second too. 720p60 is not usable.
- **On the battery**: about 9 hours of 480p video from a full charge,
  by the gauge over half an hour; sleep and wake with the Power button.
- **H.264 in software**: 480p at 30 frames a second with none dropped;
  720p at about half its frame rate; 1080p not usable
  ([VIDEO_ACCELERATION.md](VIDEO_ACCELERATION.md)).
- **Games on the GPU**: Shattered Pixel Dungeon at 30 frames a second.
- **Wi-Fi that recovers**: a bus fault that used to hang the chip is
  detected and repaired by the driver; injected for good, the chip is
  restarted and back on the network without anyone touching the tablet.
- **iOS stays**: nothing is written to the flash from Slate OS, nothing is
  repartitioned, and a restart returns to iOS.

## Known limitations

- **No storage that survives without the computer.** Started on its own,
  Android keeps what it writes in memory, and it is gone at power-off. A
  flash driver that writes does not exist
  ([STORAGE_ARCHITECTURE.md](STORAGE_ARCHITECTURE.md)).
- **Needs a jailbroken iOS, and a tap at every start.** The jailbreak used
  is semi-untethered: after each restart of iOS it has to be applied again
  by hand, and its exploit does not always succeed first time.
- **A start can fail.** The loader that hands over from iOS crashed iOS
  twice in about 18 runs; iOS restarts by itself and the start has to be
  made again ten minutes later. Four of the release's five test starts
  with the cable out worked. Once it refused to hand over at all until
  iOS was restarted ([ALPHA_0.1.md](ALPHA_0.1.md) section 4a).
- **Nothing is drawn while it starts.** After the Home press the screen
  stays black for roughly half a minute, until Android's boot animation.
  That is normal; a boot splash is planned for Alpha 0.2.
- **Security**: Android 8.1 at the December 2017 patch level with a 2017
  WebView, SELinux permissive, no verified boot, no encryption.
- **No Google applications or services**, no Widevine, not a certified
  Android device. Applications that need them do not work, and nothing
  here tries to make them.
- **Video is decoded on the CPU**: 480p is the practical ceiling.
- **Graphics**: applications' ordinary windows are drawn on the CPU; no
  OpenGL ES 3, no Vulkan.
- **No suspend**: sleep turns the backlight off and stops drawing, and
  saves little: asleep, a full battery lasts about 16 hours.
- **468 MB of RAM**: one large application at a time.
- **No camera, Bluetooth, sensors or rotation** in Android yet.

[RELEASE_PREPARATION.md](RELEASE_PREPARATION.md) section 6 has a longer list, as it stood on 2026-12-03.

## Getting the source

This repository holds Slate OS's own files and the Project Cascadia files
it changed. The rest of Cascadia (the kernel port, the boot chain's
tooling, the GPU driver) is fetched at a pinned commit:

```bash
git clone https://github.com/bradysam121-art/SlateOS.git
cd SlateOS
./fetch-upstream.sh
```

`fetch-upstream.sh` adds Cascadia's files beside Slate OS's without
overwriting any, and keeps them out of `git status` (it names the odd one
it cannot hide). The commit is named in [`UPSTREAM`](UPSTREAM). If it should ever disappear from Cascadia's
repository, the tree cannot be completed from here: open an issue.

## Building, installing, recovering

| | |
|---|---|
| [ALPHA_0.1.md](ALPHA_0.1.md) | the release: what was verified for it, and what was not |
| [BUILD_INSTRUCTIONS.md](BUILD_INSTRUCTIONS.md) | the AOSP image, the kernel and boot bundle, the GPU driver, the store; the emulator |
| [INSTALL.md](INSTALL.md) | running it on the cable, and installing it to start on its own |
| [RECOVERY.md](RECOVERY.md) | the way back from every step, up to restoring iOS |
| [IOS_MODIFICATIONS.md](IOS_MODIFICATIONS.md) | every change made to the test iPad's iOS, with its way back |

A build needs a Linux computer with docker and about 250 GB for the AOSP
tree.

**Nothing of Apple's is in this repository.** The firmware the hardware
needs (boot loaders, Wi-Fi, touch, the GPU's) is made on your computer from
your own device's firmware by Cascadia's tools, and stays there
([RELEASE_PREPARATION.md](RELEASE_PREPARATION.md) section 3).

## Hardware research

Written as the work went, including what did not work:

| | |
|---|---|
| [ANDROID_DEVELOPMENT.md](ANDROID_DEVELOPMENT.md) | the development log |
| [STORAGE_ARCHITECTURE.md](STORAGE_ARCHITECTURE.md) | the flash: what can be read, why nothing is written, what a driver would need |
| [VIDEO_ACCELERATION.md](VIDEO_ACCELERATION.md) | the hardware video decoder: what it is, why it is unused, software benchmarks |
| [STANDALONE_INSTALL_PROPOSAL.md](STANDALONE_INSTALL_PROPOSAL.md) | starting without a computer: what was done, and what was left alone |
| [`android/nand/`](android/nand/README.md), [`android/storage/`](android/storage/README.md) | read-only flash tools; power-cut tests of the file-backed store |
| [`android/experimental/`](android/experimental/) | experiments kept apart from the release |
| [`devices/a5/docs/k93-ios935-notes.md`](devices/a5/docs/k93-ios935-notes.md) | this iPad and iOS version under Cascadia |

The documents name evidence under `/mnt/development/SlateAndroid/ipad-runs/`:
those are the developer's local test records and are not published.

## Roadmap and contributing

[ROADMAP.md](ROADMAP.md) has what is next and what is blocked.
[CONTRIBUTING.md](CONTRIBUTING.md) has how to help, and what must never be
put in an issue or a pull request. [SECURITY.md](SECURITY.md) has the
security state and how to report a problem.

## Licence and credits

Slate OS is free software under the **GNU General Public License, version
2** ([LICENSE](LICENSE)). Parts carry their own licences (Apache-2.0 for
the files derived from the Android Open Source Project, MIT for the Mesa
patches): [NOTICE.md](NOTICE.md) lists them.

Slate OS stands on [Project Cascadia](https://github.com/rzxvx/Project-Cascadia)
by rzxvx and its contributors, and through it on the work credited there:
checkm8 (axi0mX), kloader (winocm), Legacy iOS Kit (LukeZGD), Project
Sandcastle, crystal-lized's NAND findings and others. It also stands on the
Android Open Source Project, Mesa, SwiftShader, LVGL, Alpine Linux, and the
applications that were its tests: F-Droid, NewPipe, VLC, Aurora Store and
Shattered Pixel Dungeon.

Slate OS is an independent project. It is not affiliated with, endorsed by
or supported by Apple, Google or Imagination Technologies. iPad and iOS are
trademarks of Apple Inc.; Android is a trademark of Google LLC.
