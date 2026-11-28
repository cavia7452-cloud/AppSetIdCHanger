LOCAL_PATH := $(call my-dir)

# Prebuilt Dobby (inline hook engine), static, per-abi.
include $(CLEAR_VARS)
LOCAL_MODULE := dobby
LOCAL_SRC_FILES := third_party/dobby/libs/$(TARGET_ARCH_ABI)/libdobby.a
include $(PREBUILT_STATIC_LIBRARY)

include $(CLEAR_VARS)
LOCAL_MODULE    := easyspoof
LOCAL_SRC_FILES := module.cpp config.cpp rng.cpp elf_img.cpp java_hooks.cpp
LOCAL_C_INCLUDES := $(LOCAL_PATH)/third_party/dobby/include $(LOCAL_PATH)/third_party/lsplant
LOCAL_STATIC_LIBRARIES := dobby
LOCAL_LDLIBS    := -llog -ldl
include $(BUILD_SHARED_LIBRARY)
