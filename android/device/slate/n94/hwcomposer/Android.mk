LOCAL_PATH := $(call my-dir)

# hwcomposer.n94: composition on the CPU, straight onto the framebuffer
# (see hwcomposer.cpp).  ARM code, not Thumb: the inner loops are NEON.
include $(CLEAR_VARS)
LOCAL_MODULE := hwcomposer.n94
LOCAL_MODULE_RELATIVE_PATH := hw
LOCAL_PROPRIETARY_MODULE := true
LOCAL_SRC_FILES := hwcomposer.cpp
LOCAL_ARM_MODE := arm
LOCAL_CFLAGS := -O2 -Wall -Werror -Wno-unused-parameter
LOCAL_SHARED_LIBRARIES := liblog libcutils libsync
LOCAL_HEADER_LIBRARIES := libhardware_headers
LOCAL_C_INCLUDES += hardware/libhardware/modules/gralloc
include $(BUILD_SHARED_LIBRARY)
