// 失控进化 PhysX ImGui model renderer
// Author: 老懒鸭 (laolanya)

#pragma once

#include "rmcn_physx/unity_physx_bridge.h"

#include <cstdint>
#include <vector>

struct ImDrawList;

namespace rmcn_physx_example
{

struct RenderConfig
{
    // Column-major 4x4 world-to-clip matrix used by the original overlay.
    const float* viewProjection = nullptr;
    float screenWidth = 0.0f;
    float screenHeight = 0.0f;
    unity_physx::Vec3 fallbackCamera{};
    float rayDistance = 250.0f;
    std::uint32_t wireColor = 0xD278F078U;
    float lineThickness = 1.0f;
    float screenPadding = 200.0f;
};

class CrosshairModelRenderer
{
public:
    // Returns true when the crosshair hit a retained PhysX model.
    bool Draw(ImDrawList* drawList, const RenderConfig& config);
    void Clear();

    const unity_physx::HitModelInfo& LastHit() const
    {
        return lastHit_;
    }

private:
    std::vector<unity_physx::DebugTriangle> triangles_;
    unity_physx::HitModelInfo lastHit_{};
    std::uintptr_t modelKey_ = 0;
};

} // namespace rmcn_physx_example
