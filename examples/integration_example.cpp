// Minimal integration outline for 失控进化 PhysX.
// Replace the host-specific declarations with your own process reader,
// libunity load-bias resolver, camera matrix and ImGui frame data.

#include "rmcn_physx/unity_physx_bridge.h"
#include "rmcn_physx/imgui_model_renderer.h"

#include <cstddef>
#include <cstdint>

struct ImDrawList;

namespace host
{

bool ReadRemoteMemory(
    std::uintptr_t address, void* output, std::size_t size);
std::uintptr_t ResolveLibUnityLoadBias();
const float* CurrentViewProjection();
unity_physx::Vec3 CurrentCameraPosition();
float ScreenWidth();
float ScreenHeight();

} // namespace host

namespace
{

rmcn_physx_example::CrosshairModelRenderer g_modelRenderer;

bool PhysXMemoryReader(
    std::uintptr_t address, void* output, std::size_t size)
{
    return host::ReadRemoteMemory(address, output, size);
}

} // namespace

void InitializePhysXBridge()
{
    unity_physx::SetLogPath("/sdcard/physx_bridge.log");
    unity_physx::SetMemoryReader(&PhysXMemoryReader);
    unity_physx::SetLibUnity(host::ResolveLibUnityLoadBias());
    unity_physx::Init();
    unity_physx::SetEnabled(true);
}

void DrawPhysXFrame(ImDrawList* backgroundDrawList)
{
    const unity_physx::Vec3 camera = host::CurrentCameraPosition();

    // The visibility snapshot is radius-limited. The crosshair model catalog
    // independently traverses the complete NpScene::mRigidActors array.
    unity_physx::SetCameraFocus(camera, 350.0f);

    rmcn_physx_example::RenderConfig config;
    config.viewProjection = host::CurrentViewProjection();
    config.screenWidth = host::ScreenWidth();
    config.screenHeight = host::ScreenHeight();
    config.fallbackCamera = camera;
    config.rayDistance = 250.0f;
    g_modelRenderer.Draw(backgroundDrawList, config);
}

bool HasLineOfSight(
    const unity_physx::Vec3& camera,
    const unity_physx::Vec3& target)
{
    // The API fails open while the visibility BVH is not ready.
    return unity_physx::IsVisible(camera, target);
}
