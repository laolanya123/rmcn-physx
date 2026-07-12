LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)

LOCAL_MODULE := rmcn_physx
LOCAL_SRC_FILES := \
    src/libunity_resolver.cpp \
    src/unity_physx_bridge.cpp
LOCAL_C_INCLUDES := $(LOCAL_PATH)/include
LOCAL_CPPFLAGS := -std=c++17 -fexceptions -fvisibility=hidden

include $(BUILD_STATIC_LIBRARY)
