LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)

LOCAL_MODULE := rmcn_physx
LOCAL_SRC_FILES := \
    src/libunity_resolver.cpp \
    src/unity_physx_bridge.cpp
LOCAL_C_INCLUDES := $(LOCAL_PATH)/include
LOCAL_CPPFLAGS := -std=c++17 -fexceptions -fvisibility=hidden

include $(BUILD_STATIC_LIBRARY)

include $(CLEAR_VARS)

# Ready-to-link bundle: PhysX bridge + ImGui adapters + Dear ImGui core.
LOCAL_MODULE := rmcn_physx_full
LOCAL_SRC_FILES := \
    src/libunity_resolver.cpp \
    src/unity_physx_bridge.cpp \
    examples/imgui_model_renderer.cpp \
    examples/imgui_physx_panel.cpp \
    third_party/imgui/imgui.cpp \
    third_party/imgui/imgui_draw.cpp \
    third_party/imgui/imgui_tables.cpp \
    third_party/imgui/imgui_widgets.cpp
LOCAL_C_INCLUDES := \
    $(LOCAL_PATH)/include \
    $(LOCAL_PATH)/third_party/imgui
LOCAL_CPPFLAGS := -std=c++17 -fexceptions -fvisibility=hidden

include $(BUILD_STATIC_LIBRARY)
