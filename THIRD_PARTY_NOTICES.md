# 第三方依赖说明

## Dear ImGui

- 项目：https://github.com/ocornut/imgui
- 固定版本：`v1.92.8`
- 上游提交：`8936b58fe26e8c3da834b8f60b06511d537b4c63`
- 许可证：MIT
- 本地目录：`third_party/imgui`
- 收录范围：核心源码及 Android、OpenGL 3、Vulkan 后端

Dear ImGui 的原始许可证保存在
[`third_party/imgui/LICENSE.txt`](third_party/imgui/LICENSE.txt)。

## Android C++ Runtime

核心库使用 C++17 标准库、线程和原子操作。Android NDK 会根据
`Application.mk` 的 `APP_STL := c++_static` 自动链接 `libc++_static`。
该工具链运行库由 Android NDK 提供，不复制到本仓库或发布包中。

## NVIDIA PhysX / Unity

本项目不链接、复制或重新分发 NVIDIA PhysX SDK、Unity 引擎文件或
游戏二进制文件。桥接代码仅通过宿主提供的内存读取回调解析目标
`libunity.so` 的已验证原生布局。
