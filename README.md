# 失控进化 PhysX

面向《失控进化》当前 Unity 2022.3 / PhysX 4.1.2 构建的原生
PhysX 场景读取、射线检测和碰撞模型线框绘制实现。

本项目通过目标 `libunity.so` 的原生内存布局工作，不是 NVIDIA PhysX
SDK 或 Unity 的官方接口。仅应在你拥有分析和测试授权的程序中使用。

- 作者：**老懒鸭（laolanya）**
- 使用或二次发布时，请保留作者署名和 MIT License
- 成品使用与交流：**Telegram [@qihuaicj](https://t.me/qihuaicj)**
- 语言标准：C++17
- 目标架构：Android arm64-v8a

## 效果图

![铁塔碰撞模型](docs/images/effect-tower.png)

![岩石碰撞模型](docs/images/effect-rock.png)

## 功能

- 从 `libunity.so` 读取 `NpPhysics`、`NpScene` 和完整
  `NpScene::mRigidActors`。
- 遍历同一场景中的全部 `NpRigidStatic`、`NpRigidDynamic`、Actor 和
  Shape。
- 支持 PhysX 4.1 的球体、平面、胶囊体、盒体、凸包、三角网格和
  高度场几何。
- 构建线程安全场景快照和内置 BVH，不依赖 Embree。
- 提供单射线与批量可见性检测。
- 建立独立完整模型目录，准心指向哪个 Actor，就复制并绘制该 Actor
  的全部碰撞 Shape。
- 高度场参与遮挡检测，但不抢占准心模型选择。
- 写入 `/sdcard/physx_bridge.log` 诊断日志。

## 版本与偏移

该实现针对项目验证过的特定 `libunity.so`，不是通用 Unity API：

```text
NpPhysics::mInstance RVA  0x1B15690
NpPhysics Scene 数组      +0x08
NpScene::mRigidActors     +0x23B8
Actor ShapeManager        +0x28
Shape LocalPose           +0x70
Shape Flags               +0x90
Shape Geometry            +0x98
```

游戏或 Unity 更新后必须重新验证这些 RVA 和结构偏移。

## 目录

```text
include/rmcn_physx/unity_physx_bridge.h  公共 API
include/rmcn_physx/libunity_resolver.h   libunity 基址验证 API
include/rmcn_physx/full.h                完整静态库统一入口
include/rmcn_physx/imgui_*.h             ImGui 绘制与控制面板 API
src/unity_physx_bridge.cpp              完整桥接、解析、BVH 与日志实现
src/libunity_resolver.cpp               NpPhysics 基址候选验证
examples/imgui_model_renderer.cpp       准心命中模型的 ImGui 线框绘制
examples/imgui_physx_panel.cpp           可选 ImGui PhysX 控制面板
examples/integration_example.cpp        最小接入流程
third_party/imgui/                      ImGui 核心及 Android 图形后端源码
Android.mk / Application.mk             ndk-build 配置
CMakeLists.txt                          CMake 静态库配置
docs/images/                            实机效果图
```

## 接入

宿主项目需要提供一个可读取目标进程虚拟地址的回调，以及
`libunity.so` 的 ELF load bias：

```cpp
#include "rmcn_physx/libunity_resolver.h"
#include "rmcn_physx/unity_physx_bridge.h"

bool ReadRemote(
    std::uintptr_t address, void* output, std::size_t size)
{
    return YourReader(address, output, size);
}

void Initialize(std::uintptr_t libUnityLoadBias)
{
    unity_physx::SetLogPath("/sdcard/physx_bridge.log");
    unity_physx::SetMemoryReader(&ReadRemote);
    unity_physx::SetLibUnity(libUnityLoadBias);
    unity_physx::Init();
    unity_physx::SetEnabled(true);
}
```

如果宿主能从 RVA 映射、驱动模块查询和 `/proc/<pid>/maps` 得到多个
候选基址，可以先验证：

```cpp
unity_physx::UnityBaseCandidates candidates;
candidates.rvaMapping = rvaBase;
candidates.driverModule = driverBase;
candidates.procMaps = mapsBase;

std::uintptr_t libUnityLoadBias =
    unity_physx::ResolveUnityPhysXBase(&ReadRemote, candidates);
```

每帧更新摄像机位置。这里的半径只控制可见性 BVH，完整模型目录会独立
遍历整个 `mRigidActors`：

```cpp
unity_physx::Vec3 camera{x, y, z};
unity_physx::SetCameraFocus(camera, 350.0f);
```

可见性检测：

```cpp
bool visible = unity_physx::IsVisible(camera, target);
```

准心模型查询与完整三角形复制：

```cpp
unity_physx::HitModelInfo hit;
if (unity_physx::QueryHitModel(rayOrigin, rayTarget, hit))
{
    std::vector<unity_physx::DebugTriangle> triangles(hit.triangleCount);
    triangles.resize(unity_physx::CopyHitModelTriangles(
        hit, triangles.data(), triangles.size()));
}
```

完整 ImGui 绘制接法见
[`examples/imgui_model_renderer.cpp`](examples/imgui_model_renderer.cpp)。

## 预编译静态库

在 [v1.1.0 Release](https://github.com/laolanya123/rmcn-physx/releases/tag/v1.1.0)
中提供 Android `arm64-v8a` 成品：

- `librmcn_physx.a`：纯核心桥接库，适合已有 ImGui 的宿主。
- `librmcn_physx_full.a`：桥接、准心绘制、控制面板和 Dear ImGui 核心的
  完整静态库。
- `rmcn-physx-v1.1.0-android-arm64-v8a.zip`：上述静态库、全部公共头文件、
  ImGui 头文件、许可证和接入说明。

完整库统一包含：

```cpp
#include "rmcn_physx/full.h"
```

静态库已经可以直接链接和调用；宿主仍需提供目标进程内存读取回调、
`libunity.so` load bias、相机矩阵以及自己的 Android 图形后端。

## 编译

### CMake

```bash
cmake -S . -B build
cmake --build build --config Release
```

默认同时构建核心库和包含 ImGui 的完整库。只构建核心库：

```bash
cmake -S . -B build \
  -DRMCN_PHYSX_BUILD_FULL=OFF
```

### Android ndk-build

将本仓库作为子目录引入，也可以直接执行：

```bash
ndk-build \
  NDK_PROJECT_PATH=. \
  APP_BUILD_SCRIPT=Android.mk \
  NDK_APPLICATION_MK=Application.mk
```

生成：

```text
obj/local/arm64-v8a/librmcn_physx.a
obj/local/arm64-v8a/librmcn_physx_full.a
```

## 依赖

仓库已经包含唯一的可分发第三方源码依赖：

- Dear ImGui `v1.92.8`：`third_party/imgui`

核心库只使用 C++17 标准库和线程库。以下内容由宿主或工具链提供，不应
作为项目依赖二进制上传：

- 游戏本体或任何游戏资源
- NVIDIA PhysX SDK 二进制文件
- 进程内存读取驱动
- Android NDK 的 `libc++_static`

完整依赖许可证见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

## 诊断

重点日志项：

- `actor_array_done kind=model_rigid_all`：完整 Actor 遍历数量
- `model_catalog_summary`：模型、Shape 和三角形统计
- `model_catalog_publish ... complete=1`：完整模型目录发布成功
- `model_hit`：当前准心命中 Actor
- `model_copy_incomplete`：模型三角形复制不完整

## 许可证

[MIT License](LICENSE)  
Copyright © 2026 老懒鸭（laolanya）

使用、修改或二次发布时，请保留原作者署名。
