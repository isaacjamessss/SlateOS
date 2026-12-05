# The primary audio HAL for the iPad 2: tinyalsa on ALSA card "iPad2".
LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)
LOCAL_MODULE := audio.primary.n94
LOCAL_MODULE_RELATIVE_PATH := hw
LOCAL_PROPRIETARY_MODULE := true
LOCAL_SRC_FILES := audio_hw.c
LOCAL_SHARED_LIBRARIES := liblog libcutils libtinyalsa
LOCAL_HEADER_LIBRARIES := libhardware_headers
LOCAL_CFLAGS := -Wno-unused-parameter -Wno-unused-variable
LOCAL_C_INCLUDES += \
        external/tinyalsa/include \
        system/media/audio_utils/include \
        system/media/audio_effects/include
include $(BUILD_SHARED_LIBRARY)
