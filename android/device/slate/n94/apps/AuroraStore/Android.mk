# Aurora Store 4.8.5 (com.aurora.store, versionCode 77), from F-Droid, checked
# against its signed index (SHA-256 925f1ab3...6c1d).  Presigned.  Its one
# native library is stored uncompressed with extractNativeLibs=false, so
# Android loads it from the APK; the line below extracts nothing.
LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
LOCAL_MODULE := AuroraStore
LOCAL_MODULE_CLASS := APPS
LOCAL_MODULE_TAGS := optional
LOCAL_MODULE_SUFFIX := $(COMMON_ANDROID_PACKAGE_SUFFIX)
LOCAL_SRC_FILES := AuroraStore.apk
LOCAL_CERTIFICATE := PRESIGNED
LOCAL_DEX_PREOPT := false
LOCAL_PREBUILT_JNI_LIBS := @lib/armeabi-v7a/libandroidx.graphics.path.so
include $(BUILD_PREBUILT)
