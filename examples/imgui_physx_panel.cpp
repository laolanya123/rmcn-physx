// Optional ImGui control panel for 失控进化 PhysX.
// Author: 老懒鸭 (laolanya)

#include "rmcn_physx/imgui_physx_panel.h"

#include "rmcn_physx/unity_physx_bridge.h"

#include <imgui.h>

namespace rmcn_physx_example
{

void DrawPhysXPanel(PhysXPanelState& state)
{
    if (ImGui::Checkbox("启用 PhysX 桥接", &state.bridgeEnabled))
        unity_physx::SetEnabled(state.bridgeEnabled);

    ImGui::Checkbox("开启可见性检测", &state.visibilityEnabled);
    ImGui::Checkbox("显示准心命中模型", &state.drawCrosshairModel);
    ImGui::SliderFloat(
        "可见性构建半径", &state.visibilityRadius,
        50.0f, 1500.0f, "%.0f m");
    ImGui::SliderFloat(
        "准心射线距离", &state.crosshairRayDistance,
        20.0f, 250.0f, "%.0f m");

    const unity_physx::Stats stats = unity_physx::GetStats();
    ImGui::Separator();
    ImGui::Text("状态：%s", unity_physx::StateText(stats.state));
    ImGui::Text("错误：%s", unity_physx::ErrorText(stats.error));
    ImGui::Text(
        "Actor %u | Shape %u | Triangle %u",
        stats.actorCount, stats.shapeCount, stats.triangleCount);
    ImGui::Text(
        "构建耗时：%llu ms",
        static_cast<unsigned long long>(stats.buildMilliseconds));

    if (ImGui::Button("重新构建"))
        unity_physx::ForceRebuild();
    ImGui::SameLine();
    if (ImGui::Button("清空日志"))
        unity_physx::ClearLog();

    ImGui::Separator();
    ImGui::TextUnformatted("作者：老懒鸭（laolanya）");
    ImGui::TextUnformatted("成品使用：TG @qihuaicj");
}

} // namespace rmcn_physx_example
