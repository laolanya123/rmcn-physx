// libunity.so base validation helpers for 失控进化 PhysX.
// Author: 老懒鸭 (laolanya)

#pragma once

#include "rmcn_physx/unity_physx_bridge.h"

#include <cstdint>

namespace unity_physx
{

struct UnityBaseCandidates
{
    std::uintptr_t rvaMapping = 0;
    std::uintptr_t driverModule = 0;
    std::uintptr_t procMaps = 0;
};

// Validates a candidate load bias against NpPhysics::mInstance and its vtable.
bool IsUsableUnityPhysXBase(
    MemoryReadFn reader, std::uintptr_t loadBias);

// Selects the first validated candidate. If PhysX has not initialized yet,
// falls back to the first non-zero candidate so the worker can retry later.
std::uintptr_t ResolveUnityPhysXBase(
    MemoryReadFn reader, const UnityBaseCandidates& candidates);

} // namespace unity_physx
