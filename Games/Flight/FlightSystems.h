#pragma once

#include <string_view>

#include "Assets/ModelAssetInfo.h"
#include "ECS/Query.h"
#include "ECS/Scheduler.h"
#include "Games/Flight/FlightComponents.h"
#include "Scene/SceneComponents.h"

namespace mukki::flight
{

class FlightInputSystem final : public ISystem
{
public:
    [[nodiscard]] std::string_view GetName() const override { return "FlightInput"; }
    void Describe(SystemDesc& desc) override;
    void OnRegister(World& world) override;
    void Execute(FrameContext& frame) override;

private:
    Query<Read<PlayerControlled>, Read<RoundState>, Write<FlightInputState>> m_query{};
};

class EnemyAiSystem final : public ISystem
{
public:
    [[nodiscard]] std::string_view GetName() const override { return "EnemyAi"; }
    void Describe(SystemDesc& desc) override;
    void OnRegister(World& world) override;
    void Execute(FrameContext& frame) override;

private:
    Query<Read<PlayerControlled>, Read<LocalTransform>, Read<Aircraft>, Write<EngagementState>> m_playerQuery{};
    Query<Read<RoundState>> m_roundQuery{};
    Query<Read<EnemyJet>, Read<LocalTransform>, Read<Aircraft>, Read<Health>, Read<Weapon>, Write<EnemyAi>,
          Write<FlightInputState>>
        m_enemyQuery{};
};

class FlightControlSystem final : public ISystem
{
public:
    [[nodiscard]] std::string_view GetName() const override { return "FlightControl"; }
    void Describe(SystemDesc& desc) override;
    void OnRegister(World& world) override;
    void Execute(FrameContext& frame) override;

private:
    Query<Read<FlightInputState>, Read<CrashState>, Write<Aircraft>, Write<LocalTransform>> m_query{};
    Query<Read<RoundState>> m_roundQuery{};
};

class WeaponSystem final : public ISystem
{
public:
    [[nodiscard]] std::string_view GetName() const override { return "Weapon"; }
    void Describe(SystemDesc& desc) override;
    void OnRegister(World& world) override;
    void Execute(FrameContext& frame) override;

private:
    Query<Read<FlightInputState>, Read<LocalTransform>, Read<Faction>, Write<Weapon>> m_query{};
};

class ProjectileSystem final : public ISystem
{
public:
    [[nodiscard]] std::string_view GetName() const override { return "Projectile"; }
    void Describe(SystemDesc& desc) override;
    void OnRegister(World& world) override;
    void Execute(FrameContext& frame) override;

private:
    Query<Write<Projectile>, Write<TracerLine>> m_projectileQuery{};
    Query<Read<LocalTransform>, Read<Aircraft>, Read<Faction>, Write<Health>> m_targetQuery{};
    Query<Read<PlayerControlled>, Write<RoundState>> m_roundQuery{};
};

class FlightCollisionSystem final : public ISystem
{
public:
    [[nodiscard]] std::string_view GetName() const override { return "FlightCollision"; }
    void Describe(SystemDesc& desc) override;
    void OnRegister(World& world) override;
    void Execute(FrameContext& frame) override;

private:
    Query<Read<StaticObstacle>> m_obstacleQuery{};
    Query<Read<LocalTransform>, Read<Aircraft>, Read<Faction>, Write<CrashState>> m_aircraftQuery{};
};

class FlightRespawnSystem final : public ISystem
{
public:
    [[nodiscard]] std::string_view GetName() const override { return "FlightRespawn"; }
    void Describe(SystemDesc& desc) override;
    void OnRegister(World& world) override;
    void Execute(FrameContext& frame) override;

private:
    Query<Read<PlayerControlled>, Read<RoundState>, Write<FlightInputState>, Write<CrashState>, Write<Aircraft>,
          Write<LocalTransform>, Write<WorldTransform>>
        m_query{};
};

// Smooths the host mouse/keyboard input into FlightInput and updates the chase camera pose stored in
// ChaseCamera (the host copies that pose into its engine Camera).
class ChaseCameraSystem final : public ISystem
{
public:
    ChaseCameraSystem(const ModelAssetInfoCache* assetInfo = nullptr, float uniformModelScale = 1.0f)
        : m_assetInfo(assetInfo)
        , m_uniformModelScale(uniformModelScale > 0.0f ? uniformModelScale : 1.0f)
    {
    }

    [[nodiscard]] std::string_view GetName() const override { return "ChaseCamera"; }
    void Describe(SystemDesc& desc) override;
    void OnRegister(World& world) override;
    void Execute(FrameContext& frame) override;

private:
    Query<Read<PlayerControlled>, Read<LocalTransform>, Read<Aircraft>, Read<MeshRenderer>, Read<CrashState>,
          Write<ChaseCamera>>
        m_query{};
    const ModelAssetInfoCache* m_assetInfo = nullptr;
    float m_uniformModelScale = 1.0f;
};

// Round/game flow: game over, restart in place, wave spawning and enemy accounting. Its structural
// changes go through the per-system CommandBuffer and apply at the Cleanup phase boundary.
class GameFlowSystem final : public ISystem
{
public:
    [[nodiscard]] std::string_view GetName() const override { return "GameFlow"; }
    void Describe(SystemDesc& desc) override;
    void OnRegister(World& world) override;
    void Execute(FrameContext& frame) override;

private:
    Query<Read<PlayerControlled>> m_playerQuery{};
    Query<Read<EnemyJet>> m_enemyQuery{};
    Query<Read<Projectile>> m_projectileQuery{};
};

} // namespace mukki::flight
