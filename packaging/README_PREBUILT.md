# Android arm64-v8a 预编译库接入

## 产物

- `librmcn_physx.a`：PhysX 场景解析、BVH、可见性和模型查询核心。
- `librmcn_physx_full.a`：核心 + ImGui 准心绘制 + PhysX 面板 +
  Dear ImGui v1.92.8 核心。

两者均使用 Android NDK r29、API 22、C++17、`c++_static` 编译。
同一个最终程序只链接其中一个。

## ndk-build

将本包目录放到项目中，并在主 `Android.mk` 中：

```make
include path/to/rmcn-physx/Android.prebuilt.mk

# 已有自己的 ImGui 核心时：
LOCAL_STATIC_LIBRARIES += rmcn_physx_prebuilt

# 或需要内置 ImGui 核心和 PhysX 绘制适配器时：
LOCAL_STATIC_LIBRARIES += rmcn_physx_full_prebuilt
```

`Application.mk`：

```make
APP_ABI := arm64-v8a
APP_PLATFORM := android-22
APP_STL := c++_static
```

完整库入口：

```cpp
#include "rmcn_physx/full.h"
```

核心库入口：

```cpp
#include "rmcn_physx/unity_physx_bridge.h"
```

## CMake

```cmake
include(path/to/rmcn-physx/rmcn-physx-prebuilt.cmake)

# 二选一：
target_link_libraries(your_target PRIVATE rmcn::physx_prebuilt)
target_link_libraries(your_target PRIVATE rmcn::physx_full_prebuilt)
```

## 必须由宿主提供

静态库可以直接调用，但不会也不应内置以下宿主能力：

1. 目标进程虚拟内存读取回调。
2. 目标 `libunity.so` 的 ELF load bias。
3. 相机位置、4×4 矩阵和屏幕尺寸。
4. Android ImGui 平台/渲染后端及绘制循环。

完整库已经包含 Dear ImGui 核心，不要再重复编译 `imgui.cpp`、
`imgui_draw.cpp`、`imgui_tables.cpp` 和 `imgui_widgets.cpp`。平台后端
（OpenGL/Vulkan）仍由宿主按自身渲染方式选择。
