LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)
LOCAL_MODULE := rmcn_physx_prebuilt
LOCAL_SRC_FILES := lib/arm64-v8a/librmcn_physx.a
LOCAL_EXPORT_C_INCLUDES := $(LOCAL_PATH)/include
include $(PREBUILT_STATIC_LIBRARY)

include $(CLEAR_VARS)
LOCAL_MODULE := rmcn_physx_full_prebuilt
LOCAL_SRC_FILES := lib/arm64-v8a/librmcn_physx_full.a
LOCAL_EXPORT_C_INCLUDES := \
    $(LOCAL_PATH)/include \
    $(LOCAL_PATH)/include/imgui
include $(PREBUILT_STATIC_LIBRARY)
