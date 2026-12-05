# Slate OS, Android edition, for the iPad 2 Wi-Fi (K93AP): AOSP 8.1 with the
# Go (512 MB) defaults.  ANDROID_DEVELOPMENT.md at the Cascadia repository's
# top holds the reasons.

# core_base and not core/full_base: the app list is chosen in device.mk, one
# by one.  No telephony apps beyond what system_server will not start
# without, no printing, no text-to-speech engine, no assistant of any kind.
# core_base (over core_minimal) is what brings the software codecs and the
# package manager's container service; the rest of this block is what
# AOSP's generic tablet product inherits beside its app list: fonts, key
# maps, hyphenation, the WebView.
$(call inherit-product-if-exists, frameworks/base/data/fonts/fonts.mk)
$(call inherit-product-if-exists, external/noto-fonts/fonts.mk)
$(call inherit-product-if-exists, external/roboto-fonts/fonts.mk)
$(call inherit-product-if-exists, external/hyphenation-patterns/patterns.mk)
$(call inherit-product-if-exists, frameworks/base/data/keyboards/keyboards.mk)
$(call inherit-product-if-exists, frameworks/webview/chromium/chromium.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/core_base.mk)
$(call inherit-product, build/target/product/go_defaults_512.mk)
$(call inherit-product, device/slate/n94/device.mk)

PRODUCT_NAME := slate_n94
PRODUCT_DEVICE := n94
PRODUCT_BRAND := Slate
PRODUCT_MODEL := Slate OS on iPhone 4S
PRODUCT_MANUFACTURER := Cascadia

# iPhone 4S: 640x960 at 3.5 inches is 326 dpi; xhdpi (320) lays it out as a
# 320x480 dp phone -- the same 2x scale iOS uses on this screen.
PRODUCT_AAPT_CONFIG := normal hdpi xhdpi
PRODUCT_AAPT_PREF_CONFIG := xhdpi
PRODUCT_LOCALES := en_GB en_US
