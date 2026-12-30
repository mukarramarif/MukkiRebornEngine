#include "Games/Flight/FlightGame.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include "Assets/ModelAssetInfo.h"
#include "ECS/World.h"
#include "Games/Flight/FlightComponents.h"
#include "Games/Flight/FlightSystems.h"
#include "Scene/SceneComponents.h"
#include "Scene/SceneSystems.h"
#include "Utilities/Assert.h"
#include "Utilities/Log.h"

namespace mukki::flight
{

namespace
{

constexpr float kDefaultAirspaceRadius = 12000.0f;
constexpr float kDefaultCollisionRadius = 3.0f;
constexpr float kDefaultStartSpeed = 140.0f;
constexpr float kDefaultStartThrottle = 0.6f;

} // namespace

void RegisterFlightWorldComponents(World& world)
{
    world.RegisterComponent<NameComponent>();
    world.RegisterComponent<LocalTransform>();
    world.RegisterComponent<WorldTransform>();
    world.RegisterComponent<MeshRenderer>();
    world.RegisterComponent<LightComponent>();
    world.RegisterComponent<GiProbeComponent>();
    world.RegisterComponent<RigidBody>();
    world.RegisterComponent<Collider>();
    world.RegisterComponent<RenderObjectId>();
    world.RegisterComponent<TracerLine>();

    world.RegisterComponent<PlayerControlled>();
    world.RegisterComponent<EnemyJet>();
    world.RegisterComponent<Faction>();
    world.RegisterComponent<Aircraft>();
    world.RegisterComponent<FlightInputState>();
    world.RegisterComponent<CrashState>();
    world.RegisterComponent<ChaseCamera>();
    world.RegisterComponent<FighterSettings>();
    world.RegisterComponent<Health>();
    world.RegisterComponent<Weapon>();
    world.RegisterComponent<EnemyAi>();
    world.RegisterComponent<EngagementState>();
    world.RegisterComponent<Projectile>();
    world.RegisterComponent<RoundState>();
    world.RegisterComponent<StaticObstacle>();
}

FlightSystemSet AddFlightSystems(
    Scheduler& scheduler,
    const ModelAssetInfoCache* assetInfo,
    float uniformModelScale)
{
    const auto add = [&scheduler](std::unique_ptr<ISystem> system)
    {
        const bool added = scheduler.AddSystem(std::move(system));
        MRE_ASSERT(added, "Failed to register a flight system");
        (void)added;
    };

    add(std::make_unique<FlightInputSystem>());
    add(std::make_unique<EnemyAiSystem>());
    add(std::make_unique<FlightControlSystem>());
    add(std::make_unique<WeaponSystem>());
    add(std::make_unique<ProjectileSystem>());
    add(std::make_unique<FlightCollisionSystem>());
    add(std::make_unique<TransformPropagationSystem>());
    add(std::make_unique<FlightRespawnSystem>());
    add(std::make_unique<ChaseCameraSystem>(assetInfo, uniformModelScale));

    auto renderExtract = std::make_unique<RenderExtractSystem>();
    FlightSystemSet result{};
    result.renderExtract = renderExtract.get();
    add(std::move(renderExtract));

    add(std::make_unique<GameFlowSystem>());
    return result;
}

bool PrepareFlightScene(
    const SceneDescription& scene,
    const SceneLoadResult& loaded,
    World& world,
    const ModelAssetInfoCache* assetInfo,
    float uniformModelScale,
    float groundY,
    Entity& outPlayer,
    std::string& error)
{
    error.clear();
    outPlayer = kInvalidEntity;
    RegisterFlightWorldComponents(world);

    if (scene.playerPlane.empty() || !IsValid(loaded.playerEntity) || loaded.playerObjectIndex >= scene.objects.size() ||
        loaded.playerObjectIndex >= loaded.objects.size() || !world.IsAlive(loaded.playerEntity))
    {
        error = "flight scene has no valid 'playerPlane' object";
        return false;
    }

    const Entity player = loaded.playerEntity;
    const SceneObject& playerObject = scene.objects[loaded.playerObjectIndex];
    if (!world.Has<LocalTransform>(player) || !world.Has<MeshRenderer>(player))
    {
        error = "player entity is missing LocalTransform/MeshRenderer components";
        return false;
    }
    const LocalTransform playerLocal = world.Get<LocalTransform>(player);
    const MeshRenderer playerRenderer = world.Get<MeshRenderer>(player);

    FighterSettings settings{};
    if (world.Has<FighterSettings>(player))
    {
        settings = world.Get<FighterSettings>(player);
    }

    if (!world.Has<PlayerControlled>(player))
    {
        world.Emplace<PlayerControlled>(player, PlayerControlled{});
    }
    if (!world.Has<Faction>(player))
    {
        world.Emplace<Faction>(player, Faction{Faction::Value::Player});
    }
    if (!world.Has<FighterSettings>(player))
    {
        world.Emplace<FighterSettings>(player, settings);
    }
    if (!world.Has<Aircraft>(player))
    {
        Aircraft aircraft{};
        aircraft.startPosition = playerLocal.position;
        aircraft.startOrientation = glm::normalize(playerLocal.rotation);
        aircraft.startSpeed = std::clamp(kDefaultStartSpeed, aircraft.settings.minSpeed, aircraft.settings.maxSpeed);
        aircraft.startThrottle = kDefaultStartThrottle;
        aircraft.speed = aircraft.startSpeed;
        aircraft.throttle = aircraft.startThrottle;
        aircraft.groundY = groundY;
        aircraft.airspaceRadius = kDefaultAirspaceRadius;
        aircraft.collisionRadius = kDefaultCollisionRadius;
        world.Emplace<Aircraft>(player, aircraft);
    }
    else
    {
        Aircraft& aircraft = world.Get<Aircraft>(player);
        aircraft.startPosition = playerLocal.position;
        aircraft.startOrientation = glm::normalize(playerLocal.rotation);
        aircraft.groundY = groundY;
    }
    if (!world.Has<FlightInputState>(player))
    {
        world.Emplace<FlightInputState>(player, FlightInputState{});
    }
    if (!world.Has<CrashState>(player))
    {
        world.Emplace<CrashState>(player, CrashState{});
    }
    if (!world.Has<ChaseCamera>(player))
    {
        world.Emplace<ChaseCamera>(player, ChaseCamera{});
    }
    if (!world.Has<Health>(player))
    {
        world.Emplace<Health>(player, Health{settings.playerHealth, settings.playerHealth});
    }
    if (!world.Has<Weapon>(player))
    {
        Weapon weapon{};
        weapon.fireInterval = settings.playerFireInterval;
        weapon.projectileSpeed = settings.playerProjectileSpeed;
        weapon.damage = settings.playerProjectileDamage;
        weapon.lifetime = settings.playerProjectileLifetime;
        weapon.muzzleOffset = 4.0f;
        world.Emplace<Weapon>(player, weapon);
    }
    if (!world.Has<RoundState>(player))
    {
        world.Emplace<RoundState>(player, RoundState{});
    }
    if (!world.Has<EngagementState>(player))
    {
        world.Emplace<EngagementState>(player, EngagementState{});
    }

    // Static obstacle AABBs come from CPU model metadata, never from the renderer.
    if (assetInfo != nullptr)
    {
        const float scale = uniformModelScale > 0.0f ? uniformModelScale : 1.0f;
        for (std::size_t index = 0; index < scene.objects.size() && index < loaded.objects.size(); ++index)
        {
            const SceneObject& object = scene.objects[index];
            if (object.physics.body != ScenePhysicsBody::Static)
            {
                continue;
            }
            const Entity entity = loaded.objects[index];
            if (!world.IsAlive(entity) || !world.Has<LocalTransform>(entity))
            {
                continue;
            }
            const std::shared_ptr<const ModelBoundsInfo> info =
                assetInfo->GetOrLoad(ResolveModelPath(scene, object));
            if (info == nullptr || !info->valid)
            {
                continue;
            }
            glm::vec3 boundsMin{0.0f};
            glm::vec3 boundsMax{0.0f};
            const LocalTransform local = world.Get<LocalTransform>(entity);
            if (!TransformModelBoundsToWorldAabb(*info, local.ToMatrix(), scale, boundsMin, boundsMax))
            {
                continue;
            }
            const glm::vec3 center = (boundsMin + boundsMax) * 0.5f;
            const glm::vec3 halfExtents = glm::max((boundsMax - boundsMin) * 0.5f, glm::vec3{0.01f});
            StaticObstacle obstacle{};
            obstacle.min = center - halfExtents;
            obstacle.max = center + halfExtents;
            if (world.Has<StaticObstacle>(entity))
            {
                world.Set<StaticObstacle>(entity, obstacle);
            }
            else
            {
                world.Emplace<StaticObstacle>(entity, obstacle);
            }
        }
    }

    outPlayer = player;
    MRE_INFO(
        "Prepared ECS flight entity for scene object '{}' (model '{}')",
        playerObject.name,
        playerRenderer.modelPath);
    return true;
}

} // namespace mukki::flight
