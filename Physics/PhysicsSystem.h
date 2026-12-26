#pragma once

#include <cstdint>
#include <memory>
#include <string_view>
#include <unordered_set>

#include "ECS/Query.h"
#include "ECS/Scheduler.h"
#include "Physics/PhysicsWorld.h"
#include "Scene/SceneComponents.h"

namespace mukki
{

class ModelAssetInfoCache;

// Engine physics system: owns a PhysicsWorld, creates Box3D bodies for entities with RigidBody +
// Collider, steps once per frame with the existing fixed-step accumulator, and writes dynamic body
// poses back into LocalTransform/WorldTransform. Collider sizes of zero are fitted from CPU model
// metadata (ModelAssetInfoCache), never from the renderer.
class PhysicsSystem final : public ISystem
{
public:
    PhysicsSystem();
    ~PhysicsSystem() override;

    PhysicsSystem(const PhysicsSystem&) = delete;
    PhysicsSystem& operator=(const PhysicsSystem&) = delete;

    [[nodiscard]] bool Init(const PhysicsSettings& settings = {});
    void Shutdown();
    [[nodiscard]] bool IsInitialized() const;

    [[nodiscard]] PhysicsWorld& GetPhysicsWorld() noexcept { return m_physics; }
    [[nodiscard]] const PhysicsWorld& GetPhysicsWorld() const noexcept { return m_physics; }

    // Optional CPU bounds service used to fit zero-sized colliders. `uniformModelScale` matches
    // the renderer's global model scale.
    void SetModelAssetInfoCache(ModelAssetInfoCache* cache, float uniformModelScale = 1.0f)
    {
        m_assetInfo = cache;
        m_uniformModelScale = uniformModelScale > 0.0f ? uniformModelScale : 1.0f;
    }

    [[nodiscard]] std::string_view GetName() const override { return "PhysicsSystem"; }
    void Describe(SystemDesc& desc) override;
    void OnRegister(World& world) override;
    void Execute(FrameContext& frame) override;

private:
    Query<Read<Collider>, Read<MeshRenderer>, Write<RigidBody>, Write<LocalTransform>, Write<WorldTransform>>
        m_query{};
    PhysicsWorld m_physics{};
    ModelAssetInfoCache* m_assetInfo = nullptr;
    float m_uniformModelScale = 1.0f;
    std::unordered_set<std::uint32_t> m_ownedHandles{};
};

} // namespace mukki
