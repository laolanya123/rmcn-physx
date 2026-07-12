// 失控进化 PhysX bridge
// Author: 老懒鸭 (laolanya)
// Finished-product contact: TG @qihuaicj

#include "rmcn_physx/unity_physx_bridge.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <limits>
#include <memory>
#include <mutex>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

namespace unity_physx
{
namespace
{

constexpr std::uintptr_t kNpPhysicsInstanceRva = 0x1B15690;
constexpr std::size_t kSceneArrayOffset = 0x08;
// NpScene::mRigidActors is one PxArray containing both NpRigidStatic and
// NpRigidDynamic objects in PhysX 4.1.
constexpr std::size_t kRigidActorsOffset = 0x23B8;
constexpr std::size_t kActorShapeManagerOffset = 0x28;
constexpr std::size_t kShapeLocalPoseOffset = 0x70;
constexpr std::size_t kShapeFlagsOffset = 0x90;
constexpr std::size_t kShapeGeometryOffset = 0x98;
constexpr std::size_t kShapeBufferControlOffset = 0x38;
constexpr std::size_t kShapeBufferStreamOffset = 0x40;

constexpr std::uint32_t kMaxScenes = 16;
constexpr std::uint32_t kMaxActorsPerArray = 100000;
constexpr std::uint32_t kMaxShapesPerActor = 256;
constexpr std::uint32_t kMaxVerticesPerMesh = 2000000;
constexpr std::uint32_t kMaxTrianglesPerMesh = 2000000;
constexpr std::uint32_t kMaxHeightFieldSamples = 4000000;
constexpr std::size_t kMaxOutputTriangles = 500000;
constexpr std::size_t kMaxModelTriangles =
    static_cast<std::size_t>(
        std::numeric_limits<std::uint32_t>::max()) - 1;
constexpr std::size_t kReadChunkSize = 256 * 1024;
constexpr float kPi = 3.14159265358979323846f;

struct Quat
{
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;
};

struct Transform
{
    Vec3 p{};
    Quat q{};
};

struct Aabb
{
    Vec3 minimum{
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::infinity()};
    Vec3 maximum{
        -std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity()};
};

struct Triangle
{
    Vec3 a{};
    Vec3 b{};
    Vec3 c{};
    Vec3 centroid{};
    Aabb bounds{};
    std::uint32_t modelIndex =
        std::numeric_limits<std::uint32_t>::max();
};

struct CollisionModel
{
    std::uintptr_t actor = 0;
    std::uintptr_t shape = 0;
    std::uint32_t geometryType = 0;
    std::uint32_t firstTriangle = 0;
    std::uint32_t triangleCount = 0;
    Aabb bounds{};
};

struct BvhNode
{
    Aabb bounds{};
    std::uint32_t left = 0;
    std::uint32_t right = 0;
    std::uint32_t first = 0;
    std::uint32_t count = 0;
};

struct Snapshot
{
    std::vector<Triangle> triangles;
    std::vector<CollisionModel> models;
    std::vector<std::uint32_t> indices;
    std::vector<BvhNode> nodes;
    Vec3 focus{};
    float radius = 0.0f;
    std::uint64_t generation = 0;
};

struct BuildCounters
{
    std::uintptr_t physics = 0;
    std::uintptr_t scene = 0;
    std::uint32_t actors = 0;
    std::uint32_t shapes = 0;
    std::uint32_t meshes = 0;
    std::uint32_t heightFields = 0;
    std::uint32_t skipped = 0;
    std::array<std::uint32_t, 8> geometryTypes{};
    std::array<std::uint32_t, 7> geometryAdded{};
    std::array<std::uint32_t, 7> geometryFailed{};
    std::uint32_t actorPoseFailures = 0;
    std::uint32_t shapeTableFailures = 0;
    std::uint32_t shapeReadFailures = 0;
    std::uint32_t queryFilteredShapes = 0;
    std::uint32_t geometryFailures = 0;
    std::uint32_t unsupportedGeometry = 0;
    std::uint32_t actorArrayFailures = 0;
    bool memoryLimit = false;
};

std::atomic<MemoryReadFn> g_reader{nullptr};
std::atomic<std::uintptr_t> g_libUnity{0};
std::atomic<bool> g_enabled{false};
std::atomic<bool> g_includeDynamic{false};
std::atomic<bool> g_focusValid{false};
std::atomic<float> g_focusX{0.0f};
std::atomic<float> g_focusY{0.0f};
std::atomic<float> g_focusZ{0.0f};
std::atomic<float> g_buildRadius{350.0f};
std::atomic<std::uint64_t> g_forceGeneration{1};
std::atomic<std::uint64_t> g_snapshotGeneration{0};
std::once_flag g_workerOnce;
std::shared_ptr<const Snapshot> g_snapshot;
std::shared_ptr<const Snapshot> g_modelSnapshot;
std::mutex g_statsMutex;
Stats g_stats{};
std::mutex g_logMutex;
std::string g_logPath{"/sdcard/physx_bridge.log"};
std::atomic<bool> g_logWritable{false};
std::atomic<std::uintptr_t> g_lastLoggedModelShape{0};
std::atomic<std::uint64_t> g_lastLoggedModelGeneration{0};

void WriteLog(const char* format, ...)
{
    if (format == nullptr)
        return;

    char message[2048] = {};
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(message, sizeof(message), format, arguments);
    va_end(arguments);

    std::lock_guard<std::mutex> lock(g_logMutex);
    FILE* file = std::fopen(g_logPath.c_str(), "ab");
    if (file == nullptr)
    {
        g_logWritable.store(false, std::memory_order_release);
        return;
    }

    const std::time_t now = std::time(nullptr);
    std::tm localTime{};
#if defined(_WIN32)
    localtime_s(&localTime, &now);
#else
    localtime_r(&now, &localTime);
#endif
    std::fprintf(
        file, "[%04d-%02d-%02d %02d:%02d:%02d] %s\n",
        localTime.tm_year + 1900, localTime.tm_mon + 1,
        localTime.tm_mday, localTime.tm_hour,
        localTime.tm_min, localTime.tm_sec, message);
    std::fflush(file);
    std::fclose(file);
    g_logWritable.store(true, std::memory_order_release);
}

template <typename T>
T Load(const void* data, std::size_t offset)
{
    T value{};
    std::memcpy(
        &value, static_cast<const std::uint8_t*>(data) + offset,
        sizeof(T));
    return value;
}

bool IsFinite(const Vec3& value)
{
    return std::isfinite(value.x) && std::isfinite(value.y)
        && std::isfinite(value.z);
}

bool IsLikelyPointer(std::uintptr_t address)
{
    return address >= 0x10000ULL && address < 0x100000000000ULL;
}

bool ReadBytes(std::uintptr_t address, void* output, std::size_t size)
{
    if (!IsLikelyPointer(address) || output == nullptr || size == 0)
        return false;

    MemoryReadFn reader = g_reader.load(std::memory_order_acquire);
    if (reader == nullptr)
        return false;

    auto* destination = static_cast<std::uint8_t*>(output);
    std::size_t completed = 0;
    while (completed < size)
    {
        const std::size_t chunk =
            std::min(kReadChunkSize, size - completed);
        if (!reader(address + completed, destination + completed, chunk))
            return false;
        completed += chunk;
    }
    return true;
}

template <typename T>
bool ReadValue(std::uintptr_t address, T& output)
{
    return ReadBytes(address, &output, sizeof(T));
}

template <typename T>
bool CheckedVectorSize(
    std::size_t count, std::size_t maximumCount, std::size_t& byteSize)
{
    if (count == 0 || count > maximumCount
        || count > std::numeric_limits<std::size_t>::max() / sizeof(T))
        return false;
    byteSize = count * sizeof(T);
    return true;
}

Vec3 Add(const Vec3& a, const Vec3& b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

Vec3 Subtract(const Vec3& a, const Vec3& b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

Vec3 Multiply(const Vec3& value, float scalar)
{
    return {value.x * scalar, value.y * scalar, value.z * scalar};
}

Vec3 MultiplyComponents(const Vec3& a, const Vec3& b)
{
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}

float Dot(const Vec3& a, const Vec3& b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vec3 Cross(const Vec3& a, const Vec3& b)
{
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x};
}

float LengthSquared(const Vec3& value)
{
    return Dot(value, value);
}

Quat Normalize(const Quat& value)
{
    const float lengthSquared = value.x * value.x + value.y * value.y
        + value.z * value.z + value.w * value.w;
    if (!std::isfinite(lengthSquared) || lengthSquared < 0.000001f)
        return {};
    const float inverseLength = 1.0f / std::sqrt(lengthSquared);
    return {
        value.x * inverseLength, value.y * inverseLength,
        value.z * inverseLength, value.w * inverseLength};
}

Quat Multiply(const Quat& a, const Quat& b)
{
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Vec3 Rotate(const Quat& rawRotation, const Vec3& value)
{
    const Quat rotation = Normalize(rawRotation);
    const Vec3 q{rotation.x, rotation.y, rotation.z};
    const Vec3 twiceCross = Multiply(Cross(q, value), 2.0f);
    return Add(value, Add(
        Multiply(twiceCross, rotation.w), Cross(q, twiceCross)));
}

Vec3 TransformPoint(const Transform& transform, const Vec3& point)
{
    return Add(transform.p, Rotate(transform.q, point));
}

Transform Combine(const Transform& parent, const Transform& child)
{
    return {
        TransformPoint(parent, child.p),
        Normalize(Multiply(parent.q, child.q))};
}

Transform LoadTransform(const void* data, std::size_t offset)
{
    Transform transform;
    // PxTransform is laid out as PxQuat q followed by PxVec3 p.
    transform.q = Normalize(Load<Quat>(data, offset));
    transform.p = Load<Vec3>(data, offset + 16);
    return transform;
}

float Axis(const Vec3& value, int axis)
{
    return axis == 0 ? value.x : (axis == 1 ? value.y : value.z);
}

void Expand(Aabb& bounds, const Vec3& point)
{
    bounds.minimum.x = std::min(bounds.minimum.x, point.x);
    bounds.minimum.y = std::min(bounds.minimum.y, point.y);
    bounds.minimum.z = std::min(bounds.minimum.z, point.z);
    bounds.maximum.x = std::max(bounds.maximum.x, point.x);
    bounds.maximum.y = std::max(bounds.maximum.y, point.y);
    bounds.maximum.z = std::max(bounds.maximum.z, point.z);
}

void Expand(Aabb& destination, const Aabb& source)
{
    Expand(destination, source.minimum);
    Expand(destination, source.maximum);
}

float DistanceSquared(const Aabb& bounds, const Vec3& point)
{
    float result = 0.0f;
    for (int axis = 0; axis < 3; ++axis)
    {
        const float coordinate = Axis(point, axis);
        const float minimum = Axis(bounds.minimum, axis);
        const float maximum = Axis(bounds.maximum, axis);
        float delta = 0.0f;
        if (coordinate < minimum)
            delta = minimum - coordinate;
        else if (coordinate > maximum)
            delta = coordinate - maximum;
        result += delta * delta;
    }
    return result;
}

class SnapshotBuilder
{
public:
    SnapshotBuilder(
        const Vec3& focus, float radius,
        std::size_t maximumTriangles = kMaxOutputTriangles,
        bool filterByRadius = true)
        : focus_(focus), radius_(radius),
          radiusSquared_(radius > 0.0f ? radius * radius : 0.0f),
          maximumTriangles_(std::max<std::size_t>(
              1, maximumTriangles)),
          filterByRadius_(filterByRadius)
    {
        triangles_.reserve(std::min<std::size_t>(
            maximumTriangles_, 65536));
        models_.reserve(4096);
    }

    void BeginModel(
        std::uintptr_t actor, std::uintptr_t shape,
        std::uint32_t geometryType)
    {
        if (modelOpen_)
            EndModel();
        CollisionModel model;
        model.actor = actor;
        model.shape = shape;
        model.geometryType = geometryType;
        model.firstTriangle =
            static_cast<std::uint32_t>(triangles_.size());
        models_.push_back(model);
        currentModel_ =
            static_cast<std::uint32_t>(models_.size() - 1);
        modelTruncated_ = false;
        modelOpen_ = true;
    }

    bool EndModel()
    {
        if (!modelOpen_ || currentModel_ >= models_.size())
            return false;
        CollisionModel& model = models_[currentModel_];
        if (modelTruncated_)
        {
            triangles_.resize(model.firstTriangle);
            models_.pop_back();
            modelOpen_ = false;
            modelTruncated_ = false;
            currentModel_ = std::numeric_limits<std::uint32_t>::max();
            return false;
        }
        model.triangleCount = static_cast<std::uint32_t>(
            triangles_.size() - model.firstTriangle);
        const bool retained = model.triangleCount != 0;
        if (!retained)
            models_.pop_back();
        modelOpen_ = false;
        modelTruncated_ = false;
        currentModel_ = std::numeric_limits<std::uint32_t>::max();
        return retained;
    }

    bool AddTriangle(const Vec3& a, const Vec3& b, const Vec3& c)
    {
        if (!IsFinite(a) || !IsFinite(b) || !IsFinite(c))
            return false;
        if (std::fabs(a.x) > 10000000.0f
            || std::fabs(a.y) > 10000000.0f
            || std::fabs(a.z) > 10000000.0f
            || std::fabs(b.x) > 10000000.0f
            || std::fabs(b.y) > 10000000.0f
            || std::fabs(b.z) > 10000000.0f
            || std::fabs(c.x) > 10000000.0f
            || std::fabs(c.y) > 10000000.0f
            || std::fabs(c.z) > 10000000.0f)
            return false;

        const Vec3 edgeA = Subtract(b, a);
        const Vec3 edgeB = Subtract(c, a);
        if (LengthSquared(Cross(edgeA, edgeB)) < 0.0000000001f)
            return false;

        Triangle triangle;
        triangle.a = a;
        triangle.b = b;
        triangle.c = c;
        triangle.centroid = Multiply(Add(Add(a, b), c), 1.0f / 3.0f);
        Expand(triangle.bounds, a);
        Expand(triangle.bounds, b);
        Expand(triangle.bounds, c);
        if (filterByRadius_ && radiusSquared_ > 0.0f
            && DistanceSquared(triangle.bounds, focus_) > radiusSquared_)
            return false;
        if (triangles_.size() >= maximumTriangles_)
        {
            memoryLimit_ = true;
            modelTruncated_ = modelOpen_;
            return false;
        }
        if (modelOpen_ && currentModel_ < models_.size())
        {
            triangle.modelIndex = currentModel_;
            Expand(models_[currentModel_].bounds, triangle.bounds);
        }
        triangles_.push_back(triangle);
        return true;
    }

    bool IsFull()
    {
        if (triangles_.size() < maximumTriangles_)
            return false;
        memoryLimit_ = true;
        modelTruncated_ = modelOpen_;
        return true;
    }

    bool MemoryLimitReached() const
    {
        return memoryLimit_;
    }

    std::shared_ptr<Snapshot> Finish(std::uint64_t generation)
    {
        if (modelOpen_)
            EndModel();
        if (triangles_.empty())
            return {};

        auto snapshot = std::make_shared<Snapshot>();
        snapshot->triangles = std::move(triangles_);
        snapshot->models = std::move(models_);
        snapshot->focus = focus_;
        snapshot->radius = radius_;
        snapshot->generation = generation;
        snapshot->indices.resize(snapshot->triangles.size());
        std::iota(
            snapshot->indices.begin(), snapshot->indices.end(),
            static_cast<std::uint32_t>(0));
        // Leaves hold up to eight triangles, so a balanced binary BVH needs
        // roughly one node per four triangles. Avoid a 2x over-reservation
        // that can otherwise consume hundreds of megabytes for the full map.
        snapshot->nodes.reserve(
            snapshot->triangles.size() / 4 + 16);
        BuildNode(
            *snapshot, 0,
            static_cast<std::uint32_t>(snapshot->indices.size()), 0);
        return snapshot;
    }

private:
    static std::uint32_t BuildNode(
        Snapshot& snapshot, std::uint32_t first, std::uint32_t count,
        std::uint32_t depth)
    {
        const std::uint32_t nodeIndex =
            static_cast<std::uint32_t>(snapshot.nodes.size());
        snapshot.nodes.emplace_back();

        Aabb bounds;
        Aabb centroidBounds;
        for (std::uint32_t index = first; index < first + count; ++index)
        {
            const Triangle& triangle =
                snapshot.triangles[snapshot.indices[index]];
            Expand(bounds, triangle.bounds);
            Expand(centroidBounds, triangle.centroid);
        }
        snapshot.nodes[nodeIndex].bounds = bounds;

        if (count <= 8 || depth >= 48)
        {
            snapshot.nodes[nodeIndex].first = first;
            snapshot.nodes[nodeIndex].count = count;
            return nodeIndex;
        }

        const Vec3 extent = Subtract(
            centroidBounds.maximum, centroidBounds.minimum);
        int splitAxis = 0;
        if (extent.y > extent.x)
            splitAxis = 1;
        if (extent.z > Axis(extent, splitAxis))
            splitAxis = 2;
        if (Axis(extent, splitAxis) < 0.00001f)
        {
            snapshot.nodes[nodeIndex].first = first;
            snapshot.nodes[nodeIndex].count = count;
            return nodeIndex;
        }

        const std::uint32_t leftCount = count / 2;
        auto begin = snapshot.indices.begin() + first;
        auto middle = begin + leftCount;
        auto end = begin + count;
        std::nth_element(
            begin, middle, end,
            [&snapshot, splitAxis](
                std::uint32_t left, std::uint32_t right) {
                return Axis(
                           snapshot.triangles[left].centroid, splitAxis)
                    < Axis(
                           snapshot.triangles[right].centroid, splitAxis);
            });

        const std::uint32_t left =
            BuildNode(snapshot, first, leftCount, depth + 1);
        const std::uint32_t right = BuildNode(
            snapshot, first + leftCount, count - leftCount, depth + 1);
        snapshot.nodes[nodeIndex].left = left;
        snapshot.nodes[nodeIndex].right = right;
        return nodeIndex;
    }

    Vec3 focus_{};
    float radius_ = 0.0f;
    float radiusSquared_ = 0.0f;
    std::size_t maximumTriangles_ = kMaxOutputTriangles;
    bool filterByRadius_ = true;
    bool memoryLimit_ = false;
    bool modelOpen_ = false;
    bool modelTruncated_ = false;
    std::uint32_t currentModel_ =
        std::numeric_limits<std::uint32_t>::max();
    std::vector<Triangle> triangles_;
    std::vector<CollisionModel> models_;
};

Vec3 ApplyMeshScale(
    const Vec3& vertex, const Vec3& scale, const Quat& rotation)
{
    // PxMeshScale applies scaling in its rotated scale-axis frame:
    // rotation^-1 * (scale * (rotation * vertex)).
    const Quat normalized = Normalize(rotation);
    const Quat inverse{
        -normalized.x, -normalized.y, -normalized.z, normalized.w};
    return Rotate(
        inverse,
        MultiplyComponents(Rotate(normalized, vertex), scale));
}

void AddBox(
    SnapshotBuilder& builder, const Transform& pose,
    const Vec3& halfExtents)
{
    if (!IsFinite(halfExtents) || halfExtents.x <= 0.0f
        || halfExtents.y <= 0.0f || halfExtents.z <= 0.0f)
        return;

    std::array<Vec3, 8> vertices{{
        {-halfExtents.x, -halfExtents.y, -halfExtents.z},
        {halfExtents.x, -halfExtents.y, -halfExtents.z},
        {halfExtents.x, halfExtents.y, -halfExtents.z},
        {-halfExtents.x, halfExtents.y, -halfExtents.z},
        {-halfExtents.x, -halfExtents.y, halfExtents.z},
        {halfExtents.x, -halfExtents.y, halfExtents.z},
        {halfExtents.x, halfExtents.y, halfExtents.z},
        {-halfExtents.x, halfExtents.y, halfExtents.z},
    }};
    for (Vec3& vertex : vertices)
        vertex = TransformPoint(pose, vertex);
    constexpr std::uint8_t indices[][3] = {
        {0, 2, 1}, {0, 3, 2}, {4, 5, 6}, {4, 6, 7},
        {0, 1, 5}, {0, 5, 4}, {1, 2, 6}, {1, 6, 5},
        {2, 3, 7}, {2, 7, 6}, {3, 0, 4}, {3, 4, 7}};
    for (const auto& triangle : indices)
        builder.AddTriangle(
            vertices[triangle[0]], vertices[triangle[1]],
            vertices[triangle[2]]);
}

void AddSphere(
    SnapshotBuilder& builder, const Transform& pose, float radius)
{
    if (!std::isfinite(radius) || radius <= 0.0f || radius > 100000.0f)
        return;
    constexpr int longitudeCount = 12;
    constexpr int latitudeCount = 8;
    std::array<Vec3, (longitudeCount + 1) * (latitudeCount + 1)>
        vertices{};
    for (int latitude = 0; latitude <= latitudeCount; ++latitude)
    {
        const float verticalAngle =
            -kPi * 0.5f + kPi * latitude / latitudeCount;
        const float ringRadius = std::cos(verticalAngle) * radius;
        const float y = std::sin(verticalAngle) * radius;
        for (int longitude = 0; longitude <= longitudeCount; ++longitude)
        {
            const float horizontalAngle =
                2.0f * kPi * longitude / longitudeCount;
            const Vec3 local{
                ringRadius * std::cos(horizontalAngle), y,
                ringRadius * std::sin(horizontalAngle)};
            vertices[latitude * (longitudeCount + 1) + longitude] =
                TransformPoint(pose, local);
        }
    }
    for (int latitude = 0; latitude < latitudeCount; ++latitude)
    {
        for (int longitude = 0; longitude < longitudeCount; ++longitude)
        {
            const int row = latitude * (longitudeCount + 1);
            const int nextRow = row + longitudeCount + 1;
            builder.AddTriangle(
                vertices[row + longitude],
                vertices[nextRow + longitude],
                vertices[nextRow + longitude + 1]);
            builder.AddTriangle(
                vertices[row + longitude],
                vertices[nextRow + longitude + 1],
                vertices[row + longitude + 1]);
        }
    }
}

void AddCapsule(
    SnapshotBuilder& builder, const Transform& pose, float radius,
    float halfHeight)
{
    if (!std::isfinite(radius) || !std::isfinite(halfHeight)
        || radius <= 0.0f || halfHeight < 0.0f
        || radius > 100000.0f || halfHeight > 100000.0f)
        return;

    // PhysX capsules extend along local X. Build six latitude rings around
    // each hemisphere plus the cylinder seam.
    constexpr int segments = 12;
    constexpr int hemisphereRings = 4;
    constexpr int ringCount = hemisphereRings * 2 + 2;
    std::array<Vec3, (segments + 1) * ringCount> vertices{};
    for (int ring = 0; ring < ringCount; ++ring)
    {
        float x = 0.0f;
        float ringRadius = radius;
        if (ring <= hemisphereRings)
        {
            const float angle =
                -kPi * 0.5f + (kPi * 0.5f) * ring / hemisphereRings;
            x = -halfHeight + std::sin(angle) * radius;
            ringRadius = std::cos(angle) * radius;
        }
        else
        {
            const int upperRing = ring - hemisphereRings - 1;
            const float angle =
                (kPi * 0.5f) * upperRing / hemisphereRings;
            x = halfHeight + std::sin(angle) * radius;
            ringRadius = std::cos(angle) * radius;
        }
        for (int segment = 0; segment <= segments; ++segment)
        {
            const float angle = 2.0f * kPi * segment / segments;
            const Vec3 local{
                x, ringRadius * std::cos(angle),
                ringRadius * std::sin(angle)};
            vertices[ring * (segments + 1) + segment] =
                TransformPoint(pose, local);
        }
    }
    for (int ring = 0; ring < ringCount - 1; ++ring)
    {
        const int nextRing = ring + 1;
        for (int segment = 0; segment < segments; ++segment)
        {
            const Vec3& a = vertices[ring * (segments + 1) + segment];
            const Vec3& b =
                vertices[nextRing * (segments + 1) + segment];
            const Vec3& c =
                vertices[nextRing * (segments + 1) + segment + 1];
            const Vec3& d =
                vertices[ring * (segments + 1) + segment + 1];
            builder.AddTriangle(a, b, c);
            builder.AddTriangle(a, c, d);
        }
    }
}

void AddPlane(
    SnapshotBuilder& builder, const Transform& pose, float radius)
{
    const float extent = std::max(100.0f, radius * 1.5f);
    const Vec3 a = TransformPoint(pose, {0.0f, -extent, -extent});
    const Vec3 b = TransformPoint(pose, {0.0f, extent, -extent});
    const Vec3 c = TransformPoint(pose, {0.0f, extent, extent});
    const Vec3 d = TransformPoint(pose, {0.0f, -extent, extent});
    builder.AddTriangle(a, b, c);
    builder.AddTriangle(a, c, d);
}

bool AddTriangleMesh(
    SnapshotBuilder& builder, std::uintptr_t mesh,
    const Transform& pose, const Vec3& scale,
    const Quat& scaleRotation)
{
    std::array<std::uint8_t, 112> data{};
    if (!IsLikelyPointer(mesh) || !ReadBytes(mesh, data.data(), data.size()))
        return false;

    const std::uint32_t vertexCount =
        Load<std::uint32_t>(data.data(), 0x1C);
    const std::uint32_t triangleCount =
        Load<std::uint32_t>(data.data(), 0x20);
    const std::uintptr_t verticesAddress =
        Load<std::uintptr_t>(data.data(), 0x28);
    const std::uintptr_t trianglesAddress =
        Load<std::uintptr_t>(data.data(), 0x30);
    const std::uint8_t meshFlags = Load<std::uint8_t>(data.data(), 0x5C);
    if (!IsLikelyPointer(verticesAddress)
        || !IsLikelyPointer(trianglesAddress)
        || vertexCount < 3 || vertexCount > kMaxVerticesPerMesh
        || triangleCount == 0 || triangleCount > kMaxTrianglesPerMesh)
        return false;

    std::size_t vertexBytes = 0;
    if (!CheckedVectorSize<Vec3>(
            vertexCount, kMaxVerticesPerMesh, vertexBytes))
        return false;
    std::vector<Vec3> vertices(vertexCount);
    if (!ReadBytes(verticesAddress, vertices.data(), vertexBytes))
        return false;

    const bool indices16Bit = (meshFlags & 0x2U) != 0;
    const std::size_t indexCount =
        static_cast<std::size_t>(triangleCount) * 3;
    if (indexCount / 3 != triangleCount)
        return false;

    std::vector<std::uint16_t> indices16;
    std::vector<std::uint32_t> indices32;
    if (indices16Bit)
    {
        std::size_t indexBytes = 0;
        if (!CheckedVectorSize<std::uint16_t>(
                indexCount,
                static_cast<std::size_t>(kMaxTrianglesPerMesh) * 3,
                indexBytes))
            return false;
        indices16.resize(indexCount);
        if (!ReadBytes(
                trianglesAddress, indices16.data(), indexBytes))
            return false;
    }
    else
    {
        std::size_t indexBytes = 0;
        if (!CheckedVectorSize<std::uint32_t>(
                indexCount,
                static_cast<std::size_t>(kMaxTrianglesPerMesh) * 3,
                indexBytes))
            return false;
        indices32.resize(indexCount);
        if (!ReadBytes(
                trianglesAddress, indices32.data(), indexBytes))
            return false;
    }

    bool added = false;
    for (std::uint32_t triangle = 0;
         triangle < triangleCount && !builder.IsFull(); ++triangle)
    {
        const std::size_t index = static_cast<std::size_t>(triangle) * 3;
        const std::uint32_t ia =
            indices16Bit ? indices16[index] : indices32[index];
        const std::uint32_t ib =
            indices16Bit ? indices16[index + 1] : indices32[index + 1];
        const std::uint32_t ic =
            indices16Bit ? indices16[index + 2] : indices32[index + 2];
        if (ia >= vertexCount || ib >= vertexCount || ic >= vertexCount)
            continue;
        const Vec3 a = TransformPoint(
            pose, ApplyMeshScale(vertices[ia], scale, scaleRotation));
        const Vec3 b = TransformPoint(
            pose, ApplyMeshScale(vertices[ib], scale, scaleRotation));
        const Vec3 c = TransformPoint(
            pose, ApplyMeshScale(vertices[ic], scale, scaleRotation));
        added = builder.AddTriangle(a, b, c) || added;
    }
    return added;
}

bool AddConvexMesh(
    SnapshotBuilder& builder, std::uintptr_t mesh,
    const Transform& pose, const Vec3& scale,
    const Quat& scaleRotation)
{
    std::array<std::uint8_t, 136> data{};
    if (!IsLikelyPointer(mesh) || !ReadBytes(mesh, data.data(), data.size()))
        return false;

    const std::uint16_t edgeWord =
        Load<std::uint16_t>(data.data(), 0x44);
    const std::uint8_t vertexCount =
        Load<std::uint8_t>(data.data(), 0x46);
    const std::uint8_t polygonCount =
        Load<std::uint8_t>(data.data(), 0x47);
    const std::uintptr_t polygonsAddress =
        Load<std::uintptr_t>(data.data(), 0x48);
    if (!IsLikelyPointer(polygonsAddress) || vertexCount < 3
        || polygonCount == 0)
        return false;

    constexpr std::size_t polygonSize = 20;
    std::vector<std::uint8_t> polygonData(
        static_cast<std::size_t>(polygonCount) * polygonSize);
    if (!ReadBytes(
            polygonsAddress, polygonData.data(), polygonData.size()))
        return false;

    const std::uintptr_t verticesAddress =
        polygonsAddress + polygonData.size();
    std::vector<Vec3> vertices(vertexCount);
    if (!ReadBytes(
            verticesAddress, vertices.data(),
            vertices.size() * sizeof(Vec3)))
        return false;

    const std::uint32_t edgeCount = edgeWord & 0x7FFFU;
    const std::uintptr_t indexAddress =
        verticesAddress + static_cast<std::uintptr_t>(vertexCount) * 12
        + static_cast<std::uintptr_t>(edgeCount) * 2
        + static_cast<std::uintptr_t>(vertexCount) * 3
        + ((edgeWord & 0x8000U) != 0
               ? static_cast<std::uintptr_t>(edgeCount) * 4
               : 0);

    std::size_t maximumIndex = 0;
    for (std::uint32_t polygon = 0; polygon < polygonCount; ++polygon)
    {
        const std::size_t offset =
            static_cast<std::size_t>(polygon) * polygonSize;
        const std::uint16_t first =
            Load<std::uint16_t>(polygonData.data(), offset + 16);
        const std::uint8_t count =
            Load<std::uint8_t>(polygonData.data(), offset + 18);
        maximumIndex = std::max(
            maximumIndex, static_cast<std::size_t>(first) + count);
    }
    if (maximumIndex == 0 || maximumIndex > 65536)
        return false;
    std::vector<std::uint8_t> indices(maximumIndex);
    if (!ReadBytes(indexAddress, indices.data(), indices.size()))
        return false;

    bool added = false;
    for (std::uint32_t polygon = 0;
         polygon < polygonCount && !builder.IsFull(); ++polygon)
    {
        const std::size_t offset =
            static_cast<std::size_t>(polygon) * polygonSize;
        const std::uint16_t first =
            Load<std::uint16_t>(polygonData.data(), offset + 16);
        const std::uint8_t count =
            Load<std::uint8_t>(polygonData.data(), offset + 18);
        if (count < 3
            || static_cast<std::size_t>(first) + count > indices.size())
            continue;
        const std::uint8_t root = indices[first];
        if (root >= vertexCount)
            continue;
        for (std::uint8_t vertex = 1; vertex + 1 < count; ++vertex)
        {
            const std::uint8_t ib = indices[first + vertex];
            const std::uint8_t ic = indices[first + vertex + 1];
            if (ib >= vertexCount || ic >= vertexCount)
                continue;
            const Vec3 a = TransformPoint(
                pose,
                ApplyMeshScale(vertices[root], scale, scaleRotation));
            const Vec3 b = TransformPoint(
                pose,
                ApplyMeshScale(vertices[ib], scale, scaleRotation));
            const Vec3 c = TransformPoint(
                pose,
                ApplyMeshScale(vertices[ic], scale, scaleRotation));
            added = builder.AddTriangle(a, b, c) || added;
        }
    }
    return added;
}

bool AddHeightField(
    SnapshotBuilder& builder, std::uintptr_t heightField,
    const Transform& pose, float heightScale, float rowScale,
    float columnScale)
{
    std::array<std::uint8_t, 136> data{};
    if (!IsLikelyPointer(heightField)
        || !ReadBytes(heightField, data.data(), data.size()))
        return false;

    const std::uint32_t rows = Load<std::uint32_t>(data.data(), 0x38);
    const std::uint32_t columns =
        Load<std::uint32_t>(data.data(), 0x3C);
    const std::uintptr_t samplesAddress =
        Load<std::uintptr_t>(data.data(), 0x50);
    const std::uint32_t sampleStride =
        Load<std::uint32_t>(data.data(), 0x68);
    const std::uint32_t storedSampleCount =
        Load<std::uint32_t>(data.data(), 0x6C);
    if (rows < 2 || columns < 2 || rows > 65535 || columns > 65535
        || !IsLikelyPointer(samplesAddress) || sampleStride < 4
        || sampleStride > 64 || !std::isfinite(heightScale)
        || !std::isfinite(rowScale) || !std::isfinite(columnScale)
        || heightScale == 0.0f || rowScale == 0.0f
        || columnScale == 0.0f)
        return false;

    const std::size_t sampleCount =
        static_cast<std::size_t>(rows) * columns;
    if (sampleCount / rows != columns
        || sampleCount > kMaxHeightFieldSamples
        || storedSampleCount < sampleCount
        || sampleCount
            > std::numeric_limits<std::size_t>::max() / sampleStride)
        return false;

    std::vector<std::uint8_t> samples(sampleCount * sampleStride);
    if (!ReadBytes(
            samplesAddress, samples.data(), samples.size()))
        return false;

    auto sampleVertex = [&](std::uint32_t row, std::uint32_t column) {
        const std::size_t index =
            static_cast<std::size_t>(row) * columns + column;
        const std::int16_t height =
            Load<std::int16_t>(samples.data(), index * sampleStride);
        return TransformPoint(
            pose,
            {row * rowScale, height * heightScale,
             column * columnScale});
    };

    bool added = false;
    for (std::uint32_t row = 0;
         row + 1 < rows && !builder.IsFull(); ++row)
    {
        for (std::uint32_t column = 0;
             column + 1 < columns && !builder.IsFull(); ++column)
        {
            const std::size_t sampleIndex =
                (static_cast<std::size_t>(row) * columns + column)
                * sampleStride;
            const std::uint8_t material0 = samples[sampleIndex + 2];
            const std::uint8_t material1 = samples[sampleIndex + 3];
            const bool tessellated = (material0 & 0x80U) != 0;
            const bool firstHole = (material0 & 0x7FU) == 0x7FU;
            const bool secondHole = (material1 & 0x7FU) == 0x7FU;
            const Vec3 v00 = sampleVertex(row, column);
            const Vec3 v10 = sampleVertex(row + 1, column);
            const Vec3 v01 = sampleVertex(row, column + 1);
            const Vec3 v11 = sampleVertex(row + 1, column + 1);
            if (tessellated)
            {
                if (!firstHole)
                    added = builder.AddTriangle(v00, v10, v11) || added;
                if (!secondHole)
                    added = builder.AddTriangle(v00, v11, v01) || added;
            }
            else
            {
                if (!firstHole)
                    added = builder.AddTriangle(v00, v10, v01) || added;
                if (!secondHole)
                    added = builder.AddTriangle(v10, v11, v01) || added;
            }
        }
    }
    return added;
}

bool ReadShapePointers(
    std::uintptr_t actor, std::vector<std::uintptr_t>& shapes)
{
    std::array<std::uint8_t, 16> table{};
    if (!ReadBytes(
            actor + kActorShapeManagerOffset,
            table.data(), table.size()))
        return false;
    const std::uintptr_t pointer =
        Load<std::uintptr_t>(table.data(), 0);
    const std::uint16_t count = Load<std::uint16_t>(table.data(), 8);
    if (count == 0)
        return true;
    if (count > kMaxShapesPerActor || !IsLikelyPointer(pointer))
        return false;
    if (count == 1)
    {
        shapes.assign(1, pointer);
        return true;
    }
    shapes.resize(count);
    return ReadBytes(
        pointer, shapes.data(),
        static_cast<std::size_t>(count) * sizeof(std::uintptr_t));
}

bool ReadActorPose(std::uintptr_t actor, Transform& pose)
{
    // NpRigidStatic/NpRigidDynamic::getGlobalPose in this libunity build:
    // direct BodyCore pose at +0x90, buffered pose at stream(+0x70)+0xB0.
    std::array<std::uint8_t, 0xAC> actorData{};
    if (!ReadBytes(actor, actorData.data(), actorData.size()))
        return false;
    const std::uint32_t control =
        Load<std::uint32_t>(actorData.data(), 0x68);
    if ((control & 0x40U) != 0)
    {
        const std::uintptr_t stream =
            Load<std::uintptr_t>(actorData.data(), 0x70);
        std::array<std::uint8_t, 28> bufferedPose{};
        if (!IsLikelyPointer(stream)
            || !ReadBytes(
                stream + 0xB0, bufferedPose.data(),
                bufferedPose.size()))
            return false;
        pose = LoadTransform(bufferedPose.data(), 0);
    }
    else
    {
        pose = LoadTransform(actorData.data(), 0x90);
    }
    return IsFinite(pose.p);
}

bool AddShape(
    SnapshotBuilder& builder, std::uintptr_t actor,
    std::uintptr_t shape,
    const Transform& actorPose, float buildRadius,
    BuildCounters& counters, bool requireSceneQuery = true,
    bool includeHeightField = true)
{
    std::array<std::uint8_t, 0xC8> shapeData{};
    if (!IsLikelyPointer(shape)
        || !ReadBytes(shape, shapeData.data(), shapeData.size()))
    {
        counters.shapeReadFailures++;
        return false;
    }

    const std::uint32_t control = Load<std::uint32_t>(
        shapeData.data(), kShapeBufferControlOffset);
    const std::uintptr_t stream = Load<std::uintptr_t>(
        shapeData.data(), kShapeBufferStreamOffset);

    Transform localPose =
        LoadTransform(shapeData.data(), kShapeLocalPoseOffset);
    if ((control & 0x4U) != 0)
    {
        std::array<std::uint8_t, 32> bufferedPose{};
        if (!IsLikelyPointer(stream)
            || !ReadBytes(
                stream, bufferedPose.data(), bufferedPose.size()))
        {
            counters.shapeReadFailures++;
            return false;
        }
        localPose = LoadTransform(bufferedPose.data(), 0);
    }

    std::uint8_t shapeFlags =
        Load<std::uint8_t>(shapeData.data(), kShapeFlagsOffset);
    if ((control & 0x40U) != 0)
    {
        if (!IsLikelyPointer(stream)
            || !ReadValue(stream + 0x34, shapeFlags))
        {
            counters.shapeReadFailures++;
            return false;
        }
    }
    // Match PhysX scene-query behavior: triggers and simulation-only shapes
    // do not block visibility rays.
    if (requireSceneQuery
        && ((shapeFlags & 0x2U) == 0 || (shapeFlags & 0x4U) != 0))
    {
        counters.queryFilteredShapes++;
        return false;
    }

    std::array<std::uint8_t, 48> geometry{};
    if ((control & 0x1U) != 0)
    {
        if (!IsLikelyPointer(stream)
            || !ReadBytes(
                stream + 0x40, geometry.data(), geometry.size()))
        {
            counters.shapeReadFailures++;
            return false;
        }
    }
    else
    {
        std::memcpy(
            geometry.data(),
            shapeData.data() + kShapeGeometryOffset,
            geometry.size());
    }

    const std::uint32_t type =
        Load<std::uint32_t>(geometry.data(), 0);
    if (type < counters.geometryTypes.size())
        counters.geometryTypes[type]++;
    if (type >= 7)
    {
        counters.unsupportedGeometry++;
        counters.geometryFailures++;
        return false;
    }
    if (type == 6 && !includeHeightField)
        return false;

    const Transform pose = Combine(actorPose, localPose);
    builder.BeginModel(actor, shape, type);
    bool parsed = false;
    switch (type)
    {
    case 0: // PxSphereGeometry
        AddSphere(builder, pose, Load<float>(geometry.data(), 4));
        parsed = true;
        break;
    case 1: // PxPlaneGeometry
        AddPlane(builder, pose, buildRadius);
        parsed = true;
        break;
    case 2: // PxCapsuleGeometry
        AddCapsule(
            builder, pose, Load<float>(geometry.data(), 4),
            Load<float>(geometry.data(), 8));
        parsed = true;
        break;
    case 3: // PxBoxGeometry
        AddBox(builder, pose, Load<Vec3>(geometry.data(), 4));
        parsed = true;
        break;
    case 4: // PxConvexMeshGeometry
    {
        const std::uintptr_t mesh =
            Load<std::uintptr_t>(geometry.data(), 32);
        const Vec3 scale = Load<Vec3>(geometry.data(), 4);
        const Quat scaleRotation =
            Normalize(Load<Quat>(geometry.data(), 16));
        parsed = AddConvexMesh(
            builder, mesh, pose, scale, scaleRotation);
        break;
    }
    case 5: // PxTriangleMeshGeometry
    {
        const std::uintptr_t mesh =
            Load<std::uintptr_t>(geometry.data(), 40);
        const Vec3 scale = Load<Vec3>(geometry.data(), 4);
        const Quat scaleRotation =
            Normalize(Load<Quat>(geometry.data(), 16));
        parsed = AddTriangleMesh(
            builder, mesh, pose, scale, scaleRotation);
        break;
    }
    case 6: // PxHeightFieldGeometry
    {
        const std::uintptr_t heightField =
            Load<std::uintptr_t>(geometry.data(), 8);
        parsed = AddHeightField(
            builder, heightField, pose,
            Load<float>(geometry.data(), 16),
            Load<float>(geometry.data(), 20),
            Load<float>(geometry.data(), 24));
        break;
    }
    default:
        break;
    }
    const bool added = builder.EndModel();
    if (added)
    {
        counters.geometryAdded[type]++;
        if (type == 4 || type == 5)
            counters.meshes++;
        else if (type == 6)
            counters.heightFields++;
    }
    else
    {
        counters.geometryFailed[type]++;
    }
    if (!parsed || !added)
        counters.geometryFailures++;
    return added;
}

bool AddActor(
    SnapshotBuilder& builder, std::uintptr_t actor, float buildRadius,
    BuildCounters& counters, bool requireSceneQuery = true,
    bool includeHeightField = true)
{
    if (!IsLikelyPointer(actor))
    {
        counters.actorPoseFailures++;
        return false;
    }
    Transform actorPose;
    if (!ReadActorPose(actor, actorPose))
    {
        counters.actorPoseFailures++;
        return false;
    }

    std::vector<std::uintptr_t> shapes;
    if (!ReadShapePointers(actor, shapes))
    {
        counters.shapeTableFailures++;
        return false;
    }

    bool added = false;
    for (std::uintptr_t shape : shapes)
    {
        if (builder.IsFull())
            break;
        counters.shapes++;
        if (AddShape(
                builder, actor, shape, actorPose, buildRadius, counters,
                requireSceneQuery, includeHeightField))
            added = true;
        else
            counters.skipped++;
    }
    return added;
}

bool AddActorArray(
    SnapshotBuilder& builder, std::uintptr_t scene,
    const char* kind, std::size_t arrayOffset, float buildRadius,
    BuildCounters& counters, bool requireSceneQuery = true,
    bool includeHeightField = true)
{
    const char* actorKind = kind != nullptr ? kind : "unknown";
    std::array<std::uint8_t, 16> array{};
    if (!ReadBytes(
            scene + arrayOffset, array.data(), array.size()))
    {
        counters.actorArrayFailures++;
        WriteLog(
            "actor_array read_failed scene=0x%llx kind=%s offset=0x%zx "
            "address=0x%llx",
            static_cast<unsigned long long>(scene), actorKind, arrayOffset,
            static_cast<unsigned long long>(scene + arrayOffset));
        return false;
    }
    const std::uintptr_t actorsAddress =
        Load<std::uintptr_t>(array.data(), 0);
    const std::uint32_t actorCount =
        Load<std::uint32_t>(array.data(), 8);
    WriteLog(
        "actor_array scene=0x%llx kind=%s offset=0x%zx "
        "data=0x%llx count=%u",
        static_cast<unsigned long long>(scene),
        actorKind, arrayOffset,
        static_cast<unsigned long long>(actorsAddress), actorCount);
    if (actorCount == 0)
    {
        WriteLog(
            "actor_array_done kind=%s raw=0 valid_ptr=0 "
            "added=0 invalid_ptr=0 skipped=0",
            actorKind);
        return true;
    }
    if (!IsLikelyPointer(actorsAddress)
        || actorCount > kMaxActorsPerArray)
    {
        counters.actorArrayFailures++;
        WriteLog(
            "actor_array invalid data=0x%llx count=%u max=%u",
            static_cast<unsigned long long>(actorsAddress), actorCount,
            kMaxActorsPerArray);
        return false;
    }

    std::vector<std::uintptr_t> actors(actorCount);
    if (!ReadBytes(
            actorsAddress, actors.data(),
            actors.size() * sizeof(std::uintptr_t)))
    {
        counters.actorArrayFailures++;
        WriteLog(
            "actor_array bulk_read_failed data=0x%llx bytes=%zu",
            static_cast<unsigned long long>(actorsAddress),
            actors.size() * sizeof(std::uintptr_t));
        return false;
    }

    std::uintptr_t sampleActor = 0;
    std::uintptr_t sampleVtable = 0;
    const std::size_t sampleLimit =
        std::min<std::size_t>(actors.size(), 8);
    for (std::size_t index = 0; index < sampleLimit; ++index)
    {
        std::uintptr_t vtable = 0;
        if (IsLikelyPointer(actors[index])
            && ReadValue(actors[index], vtable)
            && IsLikelyPointer(vtable))
        {
            sampleActor = actors[index];
            sampleVtable = vtable;
            break;
        }
    }
    if (sampleActor == 0)
    {
        counters.actorArrayFailures++;
        WriteLog(
            "actor_array invalid_sample kind=%s data=0x%llx "
            "count=%u sampled=%zu",
            actorKind,
            static_cast<unsigned long long>(actorsAddress),
            actorCount, sampleLimit);
        return false;
    }
    WriteLog(
        "actor_array_sample kind=%s actor=0x%llx vtable=0x%llx "
        "sampled=%zu",
        actorKind,
        static_cast<unsigned long long>(sampleActor),
        static_cast<unsigned long long>(sampleVtable),
        sampleLimit);

    std::uint32_t validPointers = 0;
    std::uint32_t invalidPointers = 0;
    std::uint32_t addedActors = 0;
    const std::uint32_t skippedBefore = counters.skipped;
    for (std::uintptr_t actor : actors)
    {
        if (builder.IsFull())
            break;
        if (!IsLikelyPointer(actor))
        {
            invalidPointers++;
            counters.skipped++;
            continue;
        }
        validPointers++;
        counters.actors++;
        if (AddActor(
                builder, actor, buildRadius, counters,
                requireSceneQuery, includeHeightField))
            addedActors++;
        else
            counters.skipped++;
    }
    WriteLog(
        "actor_array_done kind=%s raw=%u valid_ptr=%u added=%u "
        "invalid_ptr=%u skipped=%u",
        actorKind, actorCount, validPointers, addedActors,
        invalidPointers, counters.skipped - skippedBefore);
    return validPointers != 0;
}

std::shared_ptr<Snapshot> BuildSnapshot(
    const Vec3& focus, float buildRadius, std::uint64_t generation,
    BuildCounters& counters, Error& error,
    std::vector<std::uintptr_t>* resolvedScenes = nullptr)
{
    const std::uintptr_t libUnity =
        g_libUnity.load(std::memory_order_acquire);
    const bool readerAvailable =
        g_reader.load(std::memory_order_acquire) != nullptr;
    WriteLog(
        "snapshot_probe generation=%llu libunity=0x%llx "
        "physics_global=0x%llx reader=%d focus=(%.3f,%.3f,%.3f) "
        "radius=%.1f",
        static_cast<unsigned long long>(generation),
        static_cast<unsigned long long>(libUnity),
        static_cast<unsigned long long>(
            libUnity + kNpPhysicsInstanceRva),
        readerAvailable ? 1 : 0,
        focus.x, focus.y, focus.z, buildRadius);
    if (!IsLikelyPointer(libUnity)
        || !readerAvailable)
    {
        error = Error::MissingReaderOrModule;
        WriteLog(
            "snapshot_error missing_reader_or_module libunity=0x%llx "
            "reader=%d",
            static_cast<unsigned long long>(libUnity),
            readerAvailable ? 1 : 0);
        return {};
    }

    const bool physicsRead = ReadValue(
        libUnity + kNpPhysicsInstanceRva, counters.physics);
    WriteLog(
        "physics_singleton read=%d address=0x%llx value=0x%llx",
        physicsRead ? 1 : 0,
        static_cast<unsigned long long>(
            libUnity + kNpPhysicsInstanceRva),
        static_cast<unsigned long long>(counters.physics));
    if (!physicsRead || !IsLikelyPointer(counters.physics))
    {
        error = Error::PhysicsSingletonUnavailable;
        WriteLog(
            "snapshot_error physics_singleton_unavailable read=%d "
            "value=0x%llx",
            physicsRead ? 1 : 0,
            static_cast<unsigned long long>(counters.physics));
        return {};
    }

    std::array<std::uint8_t, 16> sceneArray{};
    if (!ReadBytes(
            counters.physics + kSceneArrayOffset,
            sceneArray.data(), sceneArray.size()))
    {
        error = Error::SceneUnavailable;
        WriteLog(
            "snapshot_error scene_array_read_failed physics=0x%llx "
            "address=0x%llx offset=0x%zx",
            static_cast<unsigned long long>(counters.physics),
            static_cast<unsigned long long>(
                counters.physics + kSceneArrayOffset),
            kSceneArrayOffset);
        return {};
    }
    const std::uintptr_t scenesAddress =
        Load<std::uintptr_t>(sceneArray.data(), 0);
    const std::uint32_t sceneCount =
        Load<std::uint32_t>(sceneArray.data(), 8);
    WriteLog(
        "scene_array data=0x%llx count=%u offset=0x%zx",
        static_cast<unsigned long long>(scenesAddress), sceneCount,
        kSceneArrayOffset);
    if (!IsLikelyPointer(scenesAddress) || sceneCount == 0
        || sceneCount > kMaxScenes)
    {
        error = Error::SceneUnavailable;
        WriteLog(
            "snapshot_error scene_array_invalid data=0x%llx "
            "count=%u max=%u",
            static_cast<unsigned long long>(scenesAddress),
            sceneCount, kMaxScenes);
        return {};
    }

    std::vector<std::uintptr_t> scenes(sceneCount);
    if (!ReadBytes(
            scenesAddress, scenes.data(),
            scenes.size() * sizeof(std::uintptr_t)))
    {
        error = Error::SceneUnavailable;
        WriteLog(
            "snapshot_error scene_pointer_read_failed data=0x%llx "
            "bytes=%zu",
            static_cast<unsigned long long>(scenesAddress),
            scenes.size() * sizeof(std::uintptr_t));
        return {};
    }
    counters.scene = scenes.front();
    for (std::size_t index = 0; index < scenes.size(); ++index)
    {
        WriteLog(
            "scene[%zu]=0x%llx", index,
            static_cast<unsigned long long>(scenes[index]));
    }
    if (resolvedScenes != nullptr)
        *resolvedScenes = scenes;

    SnapshotBuilder builder(focus, buildRadius);
    bool actorArraysValid = false;
    for (std::uintptr_t scene : scenes)
    {
        if (!IsLikelyPointer(scene) || builder.IsFull())
            continue;
        const bool staticValid = AddActorArray(
            builder, scene, "rigid_all", kRigidActorsOffset,
            buildRadius, counters);
        actorArraysValid = actorArraysValid || staticValid;
    }
    if (!actorArraysValid)
    {
        error = Error::ActorArrayInvalid;
        WriteLog(
            "snapshot_error actor_arrays_invalid scenes=%u "
            "array_failures=%u",
            sceneCount, counters.actorArrayFailures);
        return {};
    }

    counters.memoryLimit = builder.MemoryLimitReached();
    std::shared_ptr<Snapshot> snapshot = builder.Finish(generation);
    if (!snapshot)
    {
        error = Error::NoSupportedGeometry;
        WriteLog(
            "snapshot_error no_supported_geometry actors=%u shapes=%u "
            "skipped=%u filtered=%u shape_read_fail=%u "
            "actor_pose_fail=%u shape_table_fail=%u geometry_fail=%u",
            counters.actors, counters.shapes, counters.skipped,
            counters.queryFilteredShapes, counters.shapeReadFailures,
            counters.actorPoseFailures, counters.shapeTableFailures,
            counters.geometryFailures);
        return {};
    }
    error = counters.memoryLimit ? Error::MemoryLimitReached : Error::None;
    return snapshot;
}

std::shared_ptr<Snapshot> BuildCompleteModelSnapshot(
    const std::vector<std::uintptr_t>& scenes,
    const Vec3& focus, float buildRadius, std::uint64_t generation,
    BuildCounters& counters, Error& error)
{
    if (scenes.empty())
    {
        error = Error::SceneUnavailable;
        return {};
    }

    SnapshotBuilder builder(
        focus, 0.0f, kMaxModelTriangles, false);
    bool actorArraysValid = false;
    for (std::uintptr_t scene : scenes)
    {
        if (!IsLikelyPointer(scene) || builder.IsFull())
            continue;
        if (counters.scene == 0)
            counters.scene = scene;
        const bool valid = AddActorArray(
            builder, scene, "model_rigid_all", kRigidActorsOffset,
            buildRadius, counters, false, false);
        actorArraysValid = actorArraysValid || valid;
    }
    if (!actorArraysValid)
    {
        error = Error::ActorArrayInvalid;
        WriteLog(
            "model_catalog_error actor_arrays_invalid scenes=%zu "
            "array_failures=%u",
            scenes.size(), counters.actorArrayFailures);
        return {};
    }

    counters.memoryLimit = builder.MemoryLimitReached();
    std::shared_ptr<Snapshot> snapshot = builder.Finish(generation);
    if (!snapshot)
    {
        error = Error::NoSupportedGeometry;
        WriteLog(
            "model_catalog_error no_geometry actors=%u shapes=%u "
            "read_fail=%u geometry_fail=%u",
            counters.actors, counters.shapes,
            counters.shapeReadFailures, counters.geometryFailures);
        return {};
    }
    error = counters.memoryLimit ? Error::MemoryLimitReached : Error::None;
    return snapshot;
}

void UpdateState(State state, Error error)
{
    std::lock_guard<std::mutex> lock(g_statsMutex);
    g_stats.state = state;
    g_stats.error = error;
}

void PublishBuildStats(
    const BuildCounters& counters, Error error,
    std::size_t triangleCount, std::uint64_t milliseconds,
    std::uint64_t generation, State state)
{
    std::lock_guard<std::mutex> lock(g_statsMutex);
    g_stats.state = state;
    g_stats.error = error;
    g_stats.physics = counters.physics;
    g_stats.scene = counters.scene;
    g_stats.actorCount = counters.actors;
    g_stats.shapeCount = counters.shapes;
    g_stats.triangleCount =
        static_cast<std::uint32_t>(std::min<std::size_t>(
            triangleCount,
            std::numeric_limits<std::uint32_t>::max()));
    g_stats.meshCount = counters.meshes;
    g_stats.heightFieldCount = counters.heightFields;
    g_stats.skippedCount = counters.skipped;
    g_stats.buildMilliseconds = milliseconds;
    g_stats.generation = generation;
}

void WorkerMain()
{
    std::uint64_t observedForce = 0;
    Vec3 lastFocus{};
    float lastRadius = 0.0f;
    auto lastBuild = std::chrono::steady_clock::time_point{};
    auto lastModelBuild = std::chrono::steady_clock::time_point{};

    for (;;)
    {
        if (!g_enabled.load(std::memory_order_acquire))
        {
            UpdateState(State::Disabled, Error::None);
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            continue;
        }
        if (!g_focusValid.load(std::memory_order_acquire))
        {
            UpdateState(State::WaitingForFocus, Error::None);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }

        const Vec3 focus{
            g_focusX.load(std::memory_order_relaxed),
            g_focusY.load(std::memory_order_relaxed),
            g_focusZ.load(std::memory_order_relaxed)};
        const float radius = std::clamp(
            g_buildRadius.load(std::memory_order_relaxed),
            50.0f, 1500.0f);
        const std::uint64_t forced =
            g_forceGeneration.load(std::memory_order_acquire);
        const auto now = std::chrono::steady_clock::now();
        const std::shared_ptr<const Snapshot> current =
            std::atomic_load_explicit(
                &g_snapshot, std::memory_order_acquire);
        const std::shared_ptr<const Snapshot> currentModels =
            std::atomic_load_explicit(
                &g_modelSnapshot, std::memory_order_acquire);
        const float movementThreshold =
            std::max(20.0f, radius * 0.15f);
        const bool moved =
            LengthSquared(Subtract(focus, lastFocus))
            >= movementThreshold * movementThreshold;
        const bool radiusChanged =
            lastRadius <= 0.0f
            || std::fabs(radius - lastRadius)
                > std::max(20.0f, lastRadius * 0.2f);
        const bool expired =
            lastBuild == std::chrono::steady_clock::time_point{}
            || std::chrono::duration_cast<std::chrono::seconds>(
                   now - lastBuild).count() >= 8;
        const bool modelExpired =
            lastModelBuild == std::chrono::steady_clock::time_point{}
            || std::chrono::duration_cast<std::chrono::seconds>(
                   now - lastModelBuild).count() >= 30;
        const bool rebuildModelCatalog =
            !currentModels || forced != observedForce || modelExpired;
        if (current && forced == observedForce && !moved
            && !radiusChanged && !expired)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            continue;
        }

        UpdateState(State::Building, Error::None);
        const std::uint64_t buildGeneration =
            g_snapshotGeneration.fetch_add(
                1, std::memory_order_acq_rel) + 1;
        WriteLog(
            "build_begin generation=%llu force=%llu rigid_actors=all "
            "focus=(%.3f,%.3f,%.3f) radius=%.1f",
            static_cast<unsigned long long>(buildGeneration),
            static_cast<unsigned long long>(forced),
            focus.x, focus.y, focus.z, radius);
        const auto buildStart = std::chrono::steady_clock::now();
        BuildCounters counters;
        BuildCounters modelCounters;
        Error error = Error::BuildFailed;
        Error modelError = Error::BuildFailed;
        std::shared_ptr<Snapshot> next;
        std::shared_ptr<Snapshot> modelNext;
        std::vector<std::uintptr_t> scenes;
        try
        {
            next = BuildSnapshot(
                focus, radius, buildGeneration, counters, error, &scenes);
            if (rebuildModelCatalog && !scenes.empty())
            {
                modelCounters.physics = counters.physics;
                modelNext = BuildCompleteModelSnapshot(
                    scenes, focus, radius, buildGeneration,
                    modelCounters, modelError);
            }
        }
        catch (...)
        {
            error = Error::BuildFailed;
            modelError = Error::BuildFailed;
            next.reset();
            modelNext.reset();
            WriteLog("build_exception generation=%llu",
                static_cast<unsigned long long>(buildGeneration));
        }
        const auto buildEnd = std::chrono::steady_clock::now();
        const std::uint64_t milliseconds =
            static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    buildEnd - buildStart).count());
        const std::size_t builtTriangles =
            next ? next->triangles.size() : 0;
        WriteLog(
            "build_summary generation=%llu success=%d error=%u "
            "elapsed_ms=%llu physics=0x%llx scene=0x%llx "
            "actors=%u shapes=%u triangles=%zu models=%zu meshes=%u hf=%u "
            "skipped=%u array_fail=%u actor_pose_fail=%u "
            "shape_table_fail=%u shape_read_fail=%u filtered=%u "
            "geometry_fail=%u unsupported=%u "
            "types[sphere=%u plane=%u capsule=%u box=%u convex=%u "
            "triangle=%u heightfield=%u] "
            "added[%u,%u,%u,%u,%u,%u,%u] "
            "failed[%u,%u,%u,%u,%u,%u,%u]",
            static_cast<unsigned long long>(buildGeneration),
            next ? 1 : 0, static_cast<unsigned int>(error),
            static_cast<unsigned long long>(milliseconds),
            static_cast<unsigned long long>(counters.physics),
            static_cast<unsigned long long>(counters.scene),
            counters.actors, counters.shapes, builtTriangles,
            next ? next->models.size() : 0,
            counters.meshes, counters.heightFields, counters.skipped,
            counters.actorArrayFailures, counters.actorPoseFailures,
            counters.shapeTableFailures, counters.shapeReadFailures,
            counters.queryFilteredShapes, counters.geometryFailures,
            counters.unsupportedGeometry,
            counters.geometryTypes[0], counters.geometryTypes[1],
            counters.geometryTypes[2], counters.geometryTypes[3],
            counters.geometryTypes[4], counters.geometryTypes[5],
            counters.geometryTypes[6],
            counters.geometryAdded[0], counters.geometryAdded[1],
            counters.geometryAdded[2], counters.geometryAdded[3],
            counters.geometryAdded[4], counters.geometryAdded[5],
            counters.geometryAdded[6],
            counters.geometryFailed[0], counters.geometryFailed[1],
            counters.geometryFailed[2], counters.geometryFailed[3],
            counters.geometryFailed[4], counters.geometryFailed[5],
            counters.geometryFailed[6]);
        if (rebuildModelCatalog)
        {
            WriteLog(
                "model_catalog_summary generation=%llu success=%d "
                "error=%u terrain=excluded actors=%u shapes=%u "
                "triangles=%zu models=%zu "
                "meshes=%u skipped=%u filtered=%u geometry_fail=%u "
                "types[%u,%u,%u,%u,%u,%u,%u] "
                "added[%u,%u,%u,%u,%u,%u,%u]",
                static_cast<unsigned long long>(buildGeneration),
                modelNext ? 1 : 0,
                static_cast<unsigned int>(modelError),
                modelCounters.actors, modelCounters.shapes,
                modelNext ? modelNext->triangles.size() : 0,
                modelNext ? modelNext->models.size() : 0,
                modelCounters.meshes, modelCounters.skipped,
                modelCounters.queryFilteredShapes,
                modelCounters.geometryFailures,
                modelCounters.geometryTypes[0],
                modelCounters.geometryTypes[1],
                modelCounters.geometryTypes[2],
                modelCounters.geometryTypes[3],
                modelCounters.geometryTypes[4],
                modelCounters.geometryTypes[5],
                modelCounters.geometryTypes[6],
                modelCounters.geometryAdded[0],
                modelCounters.geometryAdded[1],
                modelCounters.geometryAdded[2],
                modelCounters.geometryAdded[3],
                modelCounters.geometryAdded[4],
                modelCounters.geometryAdded[5],
                modelCounters.geometryAdded[6]);
        }
        if (modelNext)
        {
            std::atomic_store_explicit(
                &g_modelSnapshot,
                std::static_pointer_cast<const Snapshot>(modelNext),
                std::memory_order_release);
            WriteLog(
                "model_catalog_publish generation=%llu triangles=%zu "
                "models=%zu nodes=%zu complete=%d",
                static_cast<unsigned long long>(buildGeneration),
                modelNext->triangles.size(), modelNext->models.size(),
                modelNext->nodes.size(),
                modelError == Error::None ? 1 : 0);
            lastModelBuild = buildEnd;
        }
        if (next)
        {
            std::atomic_store_explicit(
                &g_snapshot,
                std::static_pointer_cast<const Snapshot>(next),
                std::memory_order_release);
            PublishBuildStats(
                counters, error, builtTriangles, milliseconds,
                buildGeneration, State::Ready);
            lastFocus = focus;
            lastRadius = radius;
            lastBuild = buildEnd;
            observedForce = forced;
            WriteLog(
                "build_publish generation=%llu triangles=%zu models=%zu "
                "nodes=%zu",
                static_cast<unsigned long long>(buildGeneration),
                builtTriangles, next->models.size(), next->nodes.size());
        }
        else
        {
            PublishBuildStats(
                counters, error, 0, milliseconds,
                buildGeneration, State::Error);
            // Retry transient singleton/scene failures quickly; avoid a hot
            // loop while Unity is loading or changing scenes.
            std::this_thread::sleep_for(std::chrono::milliseconds(750));
        }
    }
}

bool IntersectBounds(
    const Aabb& bounds, const Vec3& origin, const Vec3& direction,
    float maximumDistance)
{
    float minimumT = 0.02f;
    float maximumT = maximumDistance;
    for (int axis = 0; axis < 3; ++axis)
    {
        const float originValue = Axis(origin, axis);
        const float directionValue = Axis(direction, axis);
        const float minimum = Axis(bounds.minimum, axis);
        const float maximum = Axis(bounds.maximum, axis);
        if (std::fabs(directionValue) < 0.0000001f)
        {
            if (originValue < minimum || originValue > maximum)
                return false;
            continue;
        }
        const float inverse = 1.0f / directionValue;
        float first = (minimum - originValue) * inverse;
        float second = (maximum - originValue) * inverse;
        if (first > second)
            std::swap(first, second);
        minimumT = std::max(minimumT, first);
        maximumT = std::min(maximumT, second);
        if (maximumT < minimumT)
            return false;
    }
    return true;
}

bool IntersectTriangle(
    const Triangle& triangle, const Vec3& origin,
    const Vec3& direction, float maximumDistance,
    float* hitDistance = nullptr)
{
    const Vec3 edgeA = Subtract(triangle.b, triangle.a);
    const Vec3 edgeB = Subtract(triangle.c, triangle.a);
    const Vec3 p = Cross(direction, edgeB);
    const float determinant = Dot(edgeA, p);
    if (std::fabs(determinant) < 0.0000001f)
        return false;
    const float inverse = 1.0f / determinant;
    const Vec3 t = Subtract(origin, triangle.a);
    const float u = Dot(t, p) * inverse;
    if (u < -0.00001f || u > 1.00001f)
        return false;
    const Vec3 q = Cross(t, edgeA);
    const float v = Dot(direction, q) * inverse;
    if (v < -0.00001f || u + v > 1.00001f)
        return false;
    const float distance = Dot(edgeB, q) * inverse;
    if (distance <= 0.03f || distance >= maximumDistance)
        return false;
    if (hitDistance != nullptr)
        *hitDistance = distance;
    return true;
}

bool IsOccluded(
    const Snapshot& snapshot, const Vec3& origin, const Vec3& target)
{
    const Vec3 delta = Subtract(target, origin);
    const float distanceSquared = LengthSquared(delta);
    if (!std::isfinite(distanceSquared) || distanceSquared < 0.0025f
        || snapshot.nodes.empty())
        return false;
    const float distance = std::sqrt(distanceSquared);
    const Vec3 direction = Multiply(delta, 1.0f / distance);
    const float maximumDistance = std::max(0.03f, distance - 0.04f);

    std::array<std::uint32_t, 128> stack{};
    std::size_t stackSize = 1;
    stack[0] = 0;
    while (stackSize > 0)
    {
        const std::uint32_t nodeIndex = stack[--stackSize];
        if (nodeIndex >= snapshot.nodes.size())
            continue;
        const BvhNode& node = snapshot.nodes[nodeIndex];
        if (!IntersectBounds(
                node.bounds, origin, direction, maximumDistance))
            continue;
        if (node.count > 0)
        {
            const std::uint32_t end = node.first + node.count;
            for (std::uint32_t index = node.first;
                 index < end && index < snapshot.indices.size(); ++index)
            {
                const std::uint32_t triangleIndex =
                    snapshot.indices[index];
                if (triangleIndex < snapshot.triangles.size()
                    && IntersectTriangle(
                        snapshot.triangles[triangleIndex], origin,
                        direction, maximumDistance))
                    return true;
            }
            continue;
        }
        if (stackSize + 2 > stack.size())
            continue;
        stack[stackSize++] = node.left;
        stack[stackSize++] = node.right;
    }
    return false;
}

bool FindNearestModel(
    const Snapshot& snapshot, const Vec3& origin, const Vec3& target,
    std::uint32_t& modelIndex, float& hitDistance)
{
    modelIndex = std::numeric_limits<std::uint32_t>::max();
    hitDistance = 0.0f;
    const Vec3 delta = Subtract(target, origin);
    const float distanceSquared = LengthSquared(delta);
    if (!std::isfinite(distanceSquared) || distanceSquared < 0.0025f
        || snapshot.nodes.empty())
        return false;

    const float rayLength = std::sqrt(distanceSquared);
    const Vec3 direction = Multiply(delta, 1.0f / rayLength);
    float nearestDistance = rayLength;
    std::array<std::uint32_t, 128> stack{};
    std::size_t stackSize = 1;
    stack[0] = 0;
    while (stackSize > 0)
    {
        const std::uint32_t nodeIndex = stack[--stackSize];
        if (nodeIndex >= snapshot.nodes.size())
            continue;
        const BvhNode& node = snapshot.nodes[nodeIndex];
        if (!IntersectBounds(
                node.bounds, origin, direction, nearestDistance))
            continue;
        if (node.count > 0)
        {
            const std::uint32_t end = node.first + node.count;
            for (std::uint32_t index = node.first;
                 index < end && index < snapshot.indices.size(); ++index)
            {
                const std::uint32_t triangleIndex =
                    snapshot.indices[index];
                if (triangleIndex >= snapshot.triangles.size())
                    continue;
                const Triangle& triangle =
                    snapshot.triangles[triangleIndex];
                if (triangle.modelIndex >= snapshot.models.size())
                    continue;
                float candidateDistance = 0.0f;
                if (IntersectTriangle(
                        triangle, origin, direction, nearestDistance,
                        &candidateDistance))
                {
                    nearestDistance = candidateDistance;
                    modelIndex = triangle.modelIndex;
                }
            }
            continue;
        }
        if (stackSize + 2 > stack.size())
            continue;
        stack[stackSize++] = node.left;
        stack[stackSize++] = node.right;
    }
    if (modelIndex >= snapshot.models.size())
        return false;
    hitDistance = nearestDistance;
    return true;
}

bool IsSameDisplayedModel(
    const CollisionModel& model, const HitModelInfo& hit)
{
    if (hit.actor != 0)
        return model.actor == hit.actor && model.geometryType != 6;
    return model.geometryType == hit.geometryType
        && model.shape == hit.shape;
}

} // namespace

void SetLogPath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
        return;

    bool writable = false;
    {
        std::lock_guard<std::mutex> lock(g_logMutex);
        g_logPath = path;
        FILE* file = std::fopen(g_logPath.c_str(), "ab");
        if (file != nullptr)
        {
            std::fclose(file);
            writable = true;
        }
    }
    g_logWritable.store(writable, std::memory_order_release);
    if (writable)
        WriteLog("log_session path=%s", path);
}

void LogModuleResolution(
    int pid, std::uintptr_t bss, std::uintptr_t rvaBase,
    std::uintptr_t bssBase, std::uintptr_t driverBase,
    std::uintptr_t mapsBase, std::uintptr_t selectedBase)
{
    WriteLog(
        "module_resolution pid=%d bss=0x%llx "
        "candidates[rva=0x%llx bss=0x%llx driver=0x%llx "
        "maps=0x%llx] selected=0x%llx",
        pid,
        static_cast<unsigned long long>(bss),
        static_cast<unsigned long long>(rvaBase),
        static_cast<unsigned long long>(bssBase),
        static_cast<unsigned long long>(driverBase),
        static_cast<unsigned long long>(mapsBase),
        static_cast<unsigned long long>(selectedBase));
}

bool ClearLog()
{
    std::lock_guard<std::mutex> lock(g_logMutex);
    FILE* file = std::fopen(g_logPath.c_str(), "wb");
    if (file == nullptr)
    {
        g_logWritable.store(false, std::memory_order_release);
        return false;
    }
    std::fprintf(
        file,
        "Unity PhysX bridge diagnostic log\n"
        "RVA_NpPhysics=0x%llx SceneArray=0x%zx "
        "RigidActors=0x%zx\n",
        static_cast<unsigned long long>(kNpPhysicsInstanceRva),
        kSceneArrayOffset, kRigidActorsOffset);
    std::fflush(file);
    std::fclose(file);
    g_logWritable.store(true, std::memory_order_release);
    return true;
}

bool IsLogWritable()
{
    return g_logWritable.load(std::memory_order_acquire);
}

void SetMemoryReader(MemoryReadFn reader)
{
    const MemoryReadFn previous =
        g_reader.exchange(reader, std::memory_order_acq_rel);
    if (previous != reader)
    {
        WriteLog(
            "memory_reader changed available=%d",
            reader != nullptr ? 1 : 0);
        ForceRebuild();
    }
}

void SetLibUnity(std::uintptr_t loadBias)
{
    const std::uintptr_t previous =
        g_libUnity.exchange(loadBias, std::memory_order_acq_rel);
    if (previous != loadBias)
    {
        WriteLog(
            "libunity_changed old=0x%llx new=0x%llx",
            static_cast<unsigned long long>(previous),
            static_cast<unsigned long long>(loadBias));
        std::atomic_store_explicit(
            &g_snapshot, std::shared_ptr<const Snapshot>{},
            std::memory_order_release);
        std::atomic_store_explicit(
            &g_modelSnapshot, std::shared_ptr<const Snapshot>{},
            std::memory_order_release);
        ForceRebuild();
    }
}

void SetEnabled(bool enabled)
{
    const bool previous =
        g_enabled.exchange(enabled, std::memory_order_acq_rel);
    if (previous != enabled)
        WriteLog("bridge_enabled=%d", enabled ? 1 : 0);
    if (previous && !enabled)
    {
        std::atomic_store_explicit(
            &g_snapshot, std::shared_ptr<const Snapshot>{},
            std::memory_order_release);
        std::atomic_store_explicit(
            &g_modelSnapshot, std::shared_ptr<const Snapshot>{},
            std::memory_order_release);
        g_focusValid.store(false, std::memory_order_release);
    }
    else if (!previous && enabled)
    {
        ForceRebuild();
    }
}

void SetIncludeDynamic(bool enabled)
{
    const bool previous =
        g_includeDynamic.exchange(enabled, std::memory_order_acq_rel);
    if (previous != enabled)
    {
        WriteLog("include_dynamic=%d", enabled ? 1 : 0);
        ForceRebuild();
    }
}

void SetCameraFocus(const Vec3& position, float buildRadiusMeters)
{
    if (!IsFinite(position))
        return;
    g_focusX.store(position.x, std::memory_order_relaxed);
    g_focusY.store(position.y, std::memory_order_relaxed);
    g_focusZ.store(position.z, std::memory_order_relaxed);
    g_buildRadius.store(
        std::clamp(buildRadiusMeters, 50.0f, 1500.0f),
        std::memory_order_relaxed);
    g_focusValid.store(true, std::memory_order_release);
}

void Init()
{
    std::call_once(g_workerOnce, [] {
        WriteLog("worker_start");
        std::thread(WorkerMain).detach();
    });
}

void ForceRebuild()
{
    const std::uint64_t generation =
        g_forceGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
    WriteLog(
        "force_rebuild generation=%llu",
        static_cast<unsigned long long>(generation));
}

bool IsReady()
{
    return static_cast<bool>(std::atomic_load_explicit(
        &g_snapshot, std::memory_order_acquire));
}

bool IsModelReady()
{
    return static_cast<bool>(std::atomic_load_explicit(
        &g_modelSnapshot, std::memory_order_acquire));
}

bool IsVisible(const Vec3& origin, const Vec3& target)
{
    const std::shared_ptr<const Snapshot> snapshot =
        std::atomic_load_explicit(
            &g_snapshot, std::memory_order_acquire);
    if (!snapshot || !IsFinite(origin) || !IsFinite(target))
        return true;
    return !IsOccluded(*snapshot, origin, target);
}

void IsVisibleBatch(
    const Vec3& origin, const Vec3* targets, bool* results,
    std::size_t count)
{
    if (targets == nullptr || results == nullptr)
        return;
    const std::shared_ptr<const Snapshot> snapshot =
        std::atomic_load_explicit(
            &g_snapshot, std::memory_order_acquire);
    if (!snapshot || !IsFinite(origin))
    {
        std::fill(results, results + count, true);
        return;
    }
    for (std::size_t index = 0; index < count; ++index)
    {
        results[index] = !IsFinite(targets[index])
            || !IsOccluded(*snapshot, origin, targets[index]);
    }
}

bool QueryHitModel(
    const Vec3& origin, const Vec3& target, HitModelInfo& hit)
{
    hit = {};
    const std::shared_ptr<const Snapshot> snapshot =
        std::atomic_load_explicit(
            &g_modelSnapshot, std::memory_order_acquire);
    if (!snapshot || !IsFinite(origin) || !IsFinite(target))
        return false;

    std::uint32_t modelIndex = 0;
    float distance = 0.0f;
    if (!FindNearestModel(
            *snapshot, origin, target, modelIndex, distance)
        || modelIndex >= snapshot->models.size())
        return false;

    const CollisionModel& model = snapshot->models[modelIndex];
    hit.actor = model.actor;
    hit.shape = model.shape;
    hit.geometryType = model.geometryType;
    hit.distance = distance;
    hit.generation = snapshot->generation;

    std::uint64_t triangleCount = 0;
    for (const CollisionModel& candidate : snapshot->models)
    {
        if (IsSameDisplayedModel(candidate, hit))
            triangleCount += candidate.triangleCount;
    }
    hit.triangleCount = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(
            triangleCount,
            std::numeric_limits<std::uint32_t>::max()));
    const std::uintptr_t previousShape =
        g_lastLoggedModelShape.exchange(
            hit.shape, std::memory_order_relaxed);
    const std::uint64_t previousGeneration =
        g_lastLoggedModelGeneration.exchange(
            hit.generation, std::memory_order_relaxed);
    if (previousShape != hit.shape
        || previousGeneration != hit.generation)
    {
        WriteLog(
            "model_hit generation=%llu type=%u actor=0x%llx "
            "shape=0x%llx distance=%.2f triangles=%u",
            static_cast<unsigned long long>(hit.generation),
            hit.geometryType,
            static_cast<unsigned long long>(hit.actor),
            static_cast<unsigned long long>(hit.shape),
            hit.distance, hit.triangleCount);
    }
    return hit.triangleCount != 0;
}

std::size_t CopyHitModelTriangles(
    const HitModelInfo& hit, DebugTriangle* output,
    std::size_t capacity)
{
    const std::shared_ptr<const Snapshot> snapshot =
        std::atomic_load_explicit(
            &g_modelSnapshot, std::memory_order_acquire);
    if (!snapshot || snapshot->generation != hit.generation
        || output == nullptr || capacity == 0
        || !IsLikelyPointer(hit.shape))
        return 0;

    std::size_t copied = 0;
    for (const CollisionModel& model : snapshot->models)
    {
        if (!IsSameDisplayedModel(model, hit))
            continue;
        const std::size_t first = model.firstTriangle;
        const std::size_t end = std::min<std::size_t>(
            snapshot->triangles.size(),
            first + model.triangleCount);
        for (std::size_t index = first;
             index < end && copied < capacity; ++index)
        {
            const Triangle& triangle = snapshot->triangles[index];
            output[copied++] = {
                triangle.a, triangle.b, triangle.c};
        }
        if (copied >= capacity)
            break;
    }
    const std::size_t expected = std::min<std::size_t>(
        hit.triangleCount, capacity);
    if (copied != expected)
    {
        WriteLog(
            "model_copy_incomplete generation=%llu actor=0x%llx "
            "shape=0x%llx expected=%zu copied=%zu capacity=%zu",
            static_cast<unsigned long long>(hit.generation),
            static_cast<unsigned long long>(hit.actor),
            static_cast<unsigned long long>(hit.shape),
            expected, copied, capacity);
    }
    return copied;
}

std::size_t CopyDebugTriangles(
    const Vec3& center, float radiusMeters, DebugTriangle* output,
    std::size_t capacity, std::uint64_t* generation)
{
    const std::shared_ptr<const Snapshot> snapshot =
        std::atomic_load_explicit(
            &g_snapshot, std::memory_order_acquire);
    if (generation != nullptr)
        *generation = snapshot ? snapshot->generation : 0;
    if (!snapshot || !IsFinite(center) || output == nullptr
        || capacity == 0)
        return 0;

    const float radius =
        std::clamp(radiusMeters, 1.0f, 1500.0f);
    const float radiusSquared = radius * radius;
    std::size_t matched = 0;
    std::size_t copied = 0;
    for (std::size_t index = 0;
         index < snapshot->triangles.size(); ++index)
    {
        const Triangle& triangle = snapshot->triangles[index];
        if (DistanceSquared(triangle.bounds, center) > radiusSquared)
            continue;

        const DebugTriangle debug{
            triangle.a, triangle.b, triangle.c};
        ++matched;
        if (copied < capacity)
        {
            output[copied++] = debug;
            continue;
        }

        // Deterministic reservoir replacement keeps large meshes from
        // monopolizing the first entries while avoiding per-frame RNG.
        std::uint64_t hash =
            static_cast<std::uint64_t>(index)
                + 0x9E3779B97F4A7C15ULL;
        hash = (hash ^ (hash >> 30)) * 0xBF58476D1CE4E5B9ULL;
        hash = (hash ^ (hash >> 27)) * 0x94D049BB133111EBULL;
        hash ^= hash >> 31;
        const std::size_t slot =
            static_cast<std::size_t>(hash % matched);
        if (slot < capacity)
            output[slot] = debug;
    }
    return copied;
}

Stats GetStats()
{
    std::lock_guard<std::mutex> lock(g_statsMutex);
    return g_stats;
}

const char* StateText(State state)
{
    switch (state)
    {
    case State::Disabled:
        return "未启用";
    case State::WaitingForFocus:
        return "等待本地坐标";
    case State::Building:
        return "正在构建";
    case State::Ready:
        return "已就绪";
    case State::Error:
        return "构建失败";
    }
    return "未知";
}

const char* ErrorText(Error error)
{
    switch (error)
    {
    case Error::None:
        return "无";
    case Error::MissingReaderOrModule:
        return "内存读取器或 libunity 基址无效";
    case Error::PhysicsSingletonUnavailable:
        return "NpPhysics 全局对象尚未就绪";
    case Error::SceneUnavailable:
        return "NpScene 数组尚未就绪";
    case Error::ActorArrayInvalid:
        return "NpScene 刚体数组读取失败";
    case Error::NoSupportedGeometry:
        return "没有读到可用碰撞几何";
    case Error::MemoryLimitReached:
        return "已达到三角形内存上限";
    case Error::BuildFailed:
        return "构建过程异常";
    }
    return "未知";
}

} // namespace unity_physx
