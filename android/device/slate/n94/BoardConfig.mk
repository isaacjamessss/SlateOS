# iPad 2 Wi-Fi (K93AP): Apple A5 (S5L8940X), two Cortex-A9 with NEON.
TARGET_ARCH := arm
TARGET_ARCH_VARIANT := armv7-a-neon
TARGET_CPU_VARIANT := cortex-a9
TARGET_CPU_ABI := armeabi-v7a
TARGET_CPU_ABI2 := armeabi
TARGET_CPU_SMP := true

TARGET_BOARD_PLATFORM := s5l8940x
TARGET_BOOTLOADER_BOARD_NAME := n94

# Mainline 6.12: binder speaks only the 64-bit protocol.
TARGET_USES_64_BIT_BINDER := true

# The kernel is Cascadia's and is not built or packaged here; the iPad boots
# it through kDFU with its own initramfs, which then starts Android's init.
TARGET_NO_BOOTLOADER := true
TARGET_NO_KERNEL := true
TARGET_NO_RECOVERY := true
TARGET_NO_RADIOIMAGE := true

# /system as SquashFS, lz4: mounted read-only from a file, read on demand,
# decompressed cheaply on an A9.  /data is an ext4 image made outside the
# build (android/scripts).
TARGET_USERIMAGES_USE_EXT4 := true
BOARD_SYSTEMIMAGE_FILE_SYSTEM_TYPE := squashfs
BOARD_SYSTEMIMAGE_SQUASHFS_COMPRESSOR := lz4
BOARD_SYSTEMIMAGE_SQUASHFS_COMPRESSOR_OPT := -Xhc
# 16 KiB, not 128: a page fault under memory pressure reads and decompresses
# one block; at 128 KiB that was up to 32x the 4 KiB asked for (2026-12-04)
BOARD_SYSTEMIMAGE_SQUASHFS_BLOCK_SIZE := 16384
BOARD_SYSTEMIMAGE_PARTITION_SIZE := 1610612736
BOARD_USERDATAIMAGE_PARTITION_SIZE := 1073741824
BOARD_FLASH_BLOCK_SIZE := 4096

# Not a Treble device: no vendor partition (/system/vendor), HALs loaded
# in-process when the manifest does not name them.
PRODUCT_FULL_TREBLE_OVERRIDE := false
DEVICE_MANIFEST_FILE := device/slate/n94/manifest.xml

# Graphics: the HWC1 path (no TARGET_USES_HWC2), composed on the CPU by
# hwcomposer.n94; the framebuffer HAL is what is left without it.  Nothing
# here makes fences: SurfaceFlinger keeps its vsync model on the composer's
# clock instead of on present fences that never come.
TARGET_RUNNING_WITHOUT_SYNC_FRAMEWORK := true
USE_OPENGL_RENDERER := true
SF_START_GRAPHICS_ALLOCATOR_SERVICE := true
TARGET_USE_PAN_DISPLAY := true
NUM_FRAMEBUFFER_SURFACE_BUFFERS := 2

# Memory
MALLOC_SVELTE := true
WITH_DEXPREOPT := true
DONT_DEXPREOPT_PREBUILTS := false

# Wi-Fi: Broadcom FullMAC (BCM4329) under mainline's brcmfmac.  The driver
# is built in and loads Apple's firmware itself, so there is no module or
# firmware path for the HAL to manage.
BOARD_WLAN_DEVICE := bcmdhd
WPA_SUPPLICANT_VERSION := VER_0_8_X
BOARD_WPA_SUPPLICANT_DRIVER := NL80211
BOARD_WPA_SUPPLICANT_PRIVATE_LIB := lib_driver_cmd_bcmdhd
BOARD_HOSTAPD_DRIVER := NL80211
BOARD_HOSTAPD_PRIVATE_LIB := lib_driver_cmd_bcmdhd

BOARD_HAVE_BLUETOOTH := false
BOARD_USES_GENERIC_AUDIO := true
USE_CAMERA_STUB := true
USE_XML_AUDIO_POLICY_CONF := 1

BOARD_SEPOLICY_DIRS += device/slate/n94/sepolicy
# one rule for the platform's part of the policy (the vendor part cannot
# carry an fs_use statement on 8.1): sepolicy-plat/fs_use says why
BOARD_PLAT_PRIVATE_SEPOLICY_DIR := device/slate/n94/sepolicy-plat
