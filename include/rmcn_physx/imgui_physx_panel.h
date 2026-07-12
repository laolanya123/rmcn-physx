// Optional ImGui control panel for 失控进化 PhysX.
// Author: 老懒鸭 (laolanya)

#pragma once

namespace rmcn_physx_example
{

struct PhysXPanelState
{
    bool bridgeEnabled = true;
    bool visibilityEnabled = true;
    bool drawCrosshairModel = true;
    float visibilityRadius = 350.0f;
    float crosshairRayDistance = 250.0f;
};

// Call between ImGui::Begin/End or from an existing settings page.
void DrawPhysXPanel(PhysXPanelState& state);

} // namespace rmcn_physx_example
