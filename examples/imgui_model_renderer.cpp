// 失控进化 PhysX ImGui model renderer
// Author: 老懒鸭 (laolanya)

#include "rmcn_physx/imgui_model_renderer.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace rmcn_physx_example
{
namespace
{

using unity_physx::Vec3;

Vec3 Cross(const Vec3& a, const Vec3& b)
{
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x};
}

float Dot(const Vec3& a, const Vec3& b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

bool IsFinite(const Vec3& value)
{
    return std::isfinite(value.x)
        && std::isfinite(value.y)
        && std::isfinite(value.z);
}

bool ComputeCrosshairRay(
    const RenderConfig& config, Vec3& origin, Vec3& target)
{
    const float* matrix = config.viewProjection;
    if (matrix == nullptr)
        return false;

    const Vec3 right{matrix[0], matrix[4], matrix[8]};
    const Vec3 up{matrix[1], matrix[5], matrix[9]};
    const Vec3 depth{matrix[3], matrix[7], matrix[11]};
    Vec3 forward = Cross(right, up);
    const float lengthSquared = Dot(forward, forward);
    if (!std::isfinite(lengthSquared) || lengthSquared < 0.00000001f)
        return false;

    const float inverseLength = 1.0f / std::sqrt(lengthSquared);
    forward.x *= inverseLength;
    forward.y *= inverseLength;
    forward.z *= inverseLength;
    if (Dot(forward, depth) < 0.0f)
    {
        forward.x = -forward.x;
        forward.y = -forward.y;
        forward.z = -forward.z;
    }

    origin = config.fallbackCamera;
    const Vec3 upCrossDepth = Cross(up, depth);
    const float determinant = Dot(right, upCrossDepth);
    if (std::isfinite(determinant)
        && std::fabs(determinant) > 0.0000001f)
    {
        const Vec3 depthCrossRight = Cross(depth, right);
        const Vec3 rightCrossUp = Cross(right, up);
        const float b0 = -matrix[12];
        const float b1 = -matrix[13];
        const float b2 = -matrix[15];
        const float inverseDeterminant = 1.0f / determinant;
        const Vec3 matrixCamera{
            (upCrossDepth.x * b0 + depthCrossRight.x * b1
             + rightCrossUp.x * b2) * inverseDeterminant,
            (upCrossDepth.y * b0 + depthCrossRight.y * b1
             + rightCrossUp.y * b2) * inverseDeterminant,
            (upCrossDepth.z * b0 + depthCrossRight.z * b1
             + rightCrossUp.z * b2) * inverseDeterminant};
        const float dx = matrixCamera.x - config.fallbackCamera.x;
        const float dy = matrixCamera.y - config.fallbackCamera.y;
        const float dz = matrixCamera.z - config.fallbackCamera.z;
        if (IsFinite(matrixCamera)
            && dx * dx + dy * dy + dz * dz < 10000.0f)
            origin = matrixCamera;
    }

    const float distance = std::clamp(config.rayDistance, 20.0f, 250.0f);
    target = {
        origin.x + forward.x * distance,
        origin.y + forward.y * distance,
        origin.z + forward.z * distance};
    return IsFinite(origin) && IsFinite(target);
}

bool Project(
    const RenderConfig& config, const Vec3& world, ImVec2& screen)
{
    const float* matrix = config.viewProjection;
    const float halfWidth = config.screenWidth * 0.5f;
    const float halfHeight = config.screenHeight * 0.5f;
    const float depth = matrix[3] * world.x + matrix[7] * world.y
        + matrix[11] * world.z + matrix[15];
    if (!std::isfinite(depth) || depth <= 0.03f)
        return false;

    screen.x = halfWidth
        + (matrix[0] * world.x + matrix[4] * world.y
           + matrix[8] * world.z + matrix[12])
            / depth * halfWidth;
    screen.y = halfHeight
        - (matrix[1] * world.x + matrix[5] * world.y
           + matrix[9] * world.z + matrix[13])
            / depth * halfHeight;
    return std::isfinite(screen.x) && std::isfinite(screen.y)
        && std::fabs(screen.x) < config.screenWidth * 8.0f
        && std::fabs(screen.y) < config.screenHeight * 8.0f;
}

} // namespace

bool CrosshairModelRenderer::Draw(
    ImDrawList* drawList, const RenderConfig& config)
{
    if (drawList == nullptr || config.viewProjection == nullptr
        || config.screenWidth <= 0.0f || config.screenHeight <= 0.0f
        || !unity_physx::IsModelReady())
    {
        Clear();
        return false;
    }

    Vec3 origin{};
    Vec3 target{};
    unity_physx::HitModelInfo hit{};
    if (!ComputeCrosshairRay(config, origin, target)
        || !unity_physx::QueryHitModel(origin, target, hit))
    {
        Clear();
        return false;
    }

    const std::uintptr_t key = hit.actor != 0 ? hit.actor : hit.shape;
    const bool refresh =
        lastHit_.generation != hit.generation
        || modelKey_ != key
        || lastHit_.geometryType != hit.geometryType
        || lastHit_.triangleCount != hit.triangleCount;
    if (refresh)
    {
        std::vector<unity_physx::DebugTriangle> next(hit.triangleCount);
        const std::size_t copied = unity_physx::CopyHitModelTriangles(
            hit, next.data(), next.size());
        if (copied != next.size())
        {
            Clear();
            return false;
        }
        triangles_.swap(next);
        lastHit_ = hit;
        modelKey_ = key;
    }

    const ImU32 color = static_cast<ImU32>(config.wireColor);
    for (const unity_physx::DebugTriangle& triangle : triangles_)
    {
        ImVec2 points[3];
        const bool projected[3] = {
            Project(config, triangle.a, points[0]),
            Project(config, triangle.b, points[1]),
            Project(config, triangle.c, points[2])};
        if (!projected[0] && !projected[1] && !projected[2])
            continue;

        auto outside = [&](const ImVec2& point) {
            return point.x < -config.screenPadding
                || point.x > config.screenWidth + config.screenPadding
                || point.y < -config.screenPadding
                || point.y > config.screenHeight + config.screenPadding;
        };
        const bool outsideScreen[3] = {
            !projected[0] || outside(points[0]),
            !projected[1] || outside(points[1]),
            !projected[2] || outside(points[2])};
        if (outsideScreen[0] && outsideScreen[1] && outsideScreen[2])
            continue;

        if (projected[0] && projected[1])
            drawList->AddLine(
                points[0], points[1], color, config.lineThickness);
        if (projected[1] && projected[2])
            drawList->AddLine(
                points[1], points[2], color, config.lineThickness);
        if (projected[2] && projected[0])
            drawList->AddLine(
                points[2], points[0], color, config.lineThickness);
    }
    return true;
}

void CrosshairModelRenderer::Clear()
{
    triangles_.clear();
    lastHit_ = {};
    modelKey_ = 0;
}

} // namespace rmcn_physx_example
