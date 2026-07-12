#pragma once

// 失控进化 PhysX bridge
// Author: 老懒鸭 (laolanya)
// Please retain the author attribution when using or redistributing this code.

#include <cstddef>
#include <cstdint>

namespace unity_physx
{

using MemoryReadFn = bool (*)(
    std::uintptr_t address, void* buffer, std::size_t size);

struct Vec3
{
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct DebugTriangle
{
    Vec3 a{};
    Vec3 b{};
    Vec3 c{};
};

struct HitModelInfo
{
    std::uintptr_t actor = 0;
    std::uintptr_t shape = 0;
    std::uint32_t geometryType = 0;
    std::uint32_t triangleCount = 0;
    float distance = 0.0f;
    std::uint64_t generation = 0;
};

enum class State : std::uint32_t
{
    Disabled = 0,
    WaitingForFocus,
    Building,
    Ready,
    Error
};

enum class Error : std::uint32_t
{
    None = 0,
    MissingReaderOrModule,
    PhysicsSingletonUnavailable,
    SceneUnavailable,
    ActorArrayInvalid,
    NoSupportedGeometry,
    MemoryLimitReached,
    BuildFailed
};

struct Stats
{
    State state = State::Disabled;
    Error error = Error::None;
    std::uintptr_t physics = 0;
    std::uintptr_t scene = 0;
    std::uint32_t actorCount = 0;
    std::uint32_t shapeCount = 0;
    std::uint32_t triangleCount = 0;
    std::uint32_t meshCount = 0;
    std::uint32_t heightFieldCount = 0;
    std::uint32_t skippedCount = 0;
    std::uint64_t buildMilliseconds = 0;
    std::uint64_t generation = 0;
};

// All RVAs and native layouts in this bridge target the game's current
// Unity 2022.3 / customized PhysX 4.1.2 libunity.so build.
void SetMemoryReader(MemoryReadFn reader);
void SetLibUnity(std::uintptr_t loadBias);
void SetEnabled(bool enabled);
void SetIncludeDynamic(bool enabled);
void SetCameraFocus(const Vec3& position, float buildRadiusMeters);
void SetLogPath(const char* path);
void LogModuleResolution(
    int pid, std::uintptr_t bss, std::uintptr_t rvaBase,
    std::uintptr_t bssBase, std::uintptr_t driverBase,
    std::uintptr_t mapsBase, std::uintptr_t selectedBase);
bool ClearLog();
bool IsLogWritable();

void Init();
void ForceRebuild();

bool IsReady();
bool IsModelReady();

// The bridge deliberately fails open while no valid acceleration structure
// exists, so enabling it cannot remove every aim target during initialization.
bool IsVisible(const Vec3& origin, const Vec3& target);
void IsVisibleBatch(
    const Vec3& origin, const Vec3* targets, bool* results,
    std::size_t count);

// Finds the nearest collision model under the supplied world-space ray.
// Geometry types use PxGeometryType::Enum (sphere=0 ... heightfield=6).
bool QueryHitModel(
    const Vec3& origin, const Vec3& target, HitModelInfo& hit);

// Copies every retained collision shape belonging to the queried actor, so
// compound trees, rocks and buildings are emitted as one complete model.
std::size_t CopyHitModelTriangles(
    const HitModelInfo& hit, DebugTriangle* output,
    std::size_t capacity);

// Copies a deterministic, evenly sampled subset of collision triangles
// around center. Intended only for overlay diagnostics, not ray queries.
std::size_t CopyDebugTriangles(
    const Vec3& center, float radiusMeters, DebugTriangle* output,
    std::size_t capacity, std::uint64_t* generation = nullptr);

Stats GetStats();
const char* StateText(State state);
const char* ErrorText(Error error);

} // namespace unity_physx
