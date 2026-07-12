// libunity.so base validation helpers for 失控进化 PhysX.
// Author: 老懒鸭 (laolanya)

#include "rmcn_physx/libunity_resolver.h"

#include <array>

namespace unity_physx
{
namespace
{

constexpr std::uintptr_t kNpPhysicsInstanceRva = 0x1B15690ULL;
constexpr std::uintptr_t kUnityDataStartRva = 0x19C3000ULL;
constexpr std::uintptr_t kUnityDataEndRva = 0x1A36000ULL;
constexpr std::uintptr_t kMaximumRemotePointer = 0x10000000000ULL;

bool IsLikelyPointer(std::uintptr_t value)
{
    return value >= 0x10000ULL && value < kMaximumRemotePointer;
}

} // namespace

bool IsUsableUnityPhysXBase(
    MemoryReadFn reader, std::uintptr_t loadBias)
{
    if (reader == nullptr || loadBias < 0x10000ULL)
        return false;

    std::uintptr_t physics = 0;
    if (!reader(
            loadBias + kNpPhysicsInstanceRva,
            &physics, sizeof(physics))
        || !IsLikelyPointer(physics))
        return false;

    std::uintptr_t vtable = 0;
    if (!reader(physics, &vtable, sizeof(vtable)))
        return false;

    return vtable >= loadBias + kUnityDataStartRva
        && vtable < loadBias + kUnityDataEndRva;
}

std::uintptr_t ResolveUnityPhysXBase(
    MemoryReadFn reader, const UnityBaseCandidates& candidates)
{
    const std::array<std::uintptr_t, 3> values{
        candidates.rvaMapping,
        candidates.driverModule,
        candidates.procMaps};
    for (std::uintptr_t candidate : values)
    {
        if (IsUsableUnityPhysXBase(reader, candidate))
            return candidate;
    }

    // NpPhysics may still be null while the game is loading.
    for (std::uintptr_t candidate : values)
    {
        if (candidate != 0)
            return candidate;
    }
    return 0;
}

} // namespace unity_physx
