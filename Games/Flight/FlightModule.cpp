#include "Core/Game/GameModule.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include "Assets/ModelAssetInfo.h"
#include "ECS/World.h"
#include "Games/Flight/FlightComponents.h"
#include "Games/Flight/FlightGame.h"
#include "Games/Flight/FlightHud.h"
#include "Games/Flight/FlightSerialization.h"
#include "Games/Flight/FlightSystems.h"
#include "Games/Flight/FlightTypes.h"
#include "Scene/SceneComponents.h"
#include "Scene/SceneDescription.h"
#include "Utilities/Log.h"

namespace mukki::flight
{

namespace
{

constexpr float kAimCursorMarginPixels = 28.0f;
constexpr float kExhaustLengthMeters = 1.4f;
constexpr float kExhaustRadiusMeters = 0.22f;
constexpr float kExhaustIntensity = 1.2f;
constexpr glm::vec3 kExhaustCoreColor{4.0f, 2.6f, 1.2f};

Entity FindPlayerEntity(World& world)
{
    Query<Read<PlayerControlled>> query{world};
    for (auto chunk : query.Each(world))
    {
        if (chunk.Count() > 0)
        {
            return chunk.Entities()[0];
        }
    }
    return kInvalidEntity;
}

class FlightGameModule final : public IGameModule
{
public:
    GameModuleInfo GetInfo() const override
    {
        return GameModuleInfo{"Flight Fighter", "1.0"};
    }

    void Register(GameRegistry& registry) override
    {
        registry.RegisterSceneComponent<FighterSettings>();

        registry.RegisterSystemFactory<FlightInputSystem>("FlightInput");
        registry.RegisterSystemFactory<EnemyAiSystem>("EnemyAi");
        registry.RegisterSystemFactory<FlightControlSystem>("FlightControl");
        registry.RegisterSystemFactory<WeaponSystem>("Weapon");
        registry.RegisterSystemFactory<ProjectileSystem>("Projectile");
        registry.RegisterSystemFactory<FlightCollisionSystem>("FlightCollision");
        registry.RegisterSystemFactory<FlightRespawnSystem>("FlightRespawn");
        registry.RegisterSystemFactory(
            "ChaseCamera",
            [](const GameSystemContext& context) -> std::unique_ptr<ISystem>
            {
                return std::make_unique<ChaseCameraSystem>(context.assetInfo, context.uniformModelScale);
            });
        registry.RegisterSystemFactory<GameFlowSystem>("GameFlow");

        registry.AddInputBinding("flight.throttleUp", GameKey::W);
        registry.AddInputBinding("flight.throttleDown", GameKey::S);
        registry.AddInputBinding("flight.yawLeft", GameKey::A);
        registry.AddInputBinding("flight.yawRight", GameKey::D);
        registry.AddInputBinding("flight.reset", GameKey::R);
        registry.AddInputBinding("flight.fire", GameKey::Space);
        registry.AddInputBinding("flight.fire", GameKey::MouseLeft, true);
        registry.AddInputBinding("flight.boost", GameKey::LeftShift);
        registry.AddInputBinding("flight.boost", GameKey::RightShift);
    }

    bool OnWorldCreated(World& world, const GameSceneLoadContext& context, std::string& error) override
    {
        if (context.scene == nullptr || context.loaded == nullptr)
        {
            error = "flight module requires a loaded scene context";
            return false;
        }
        Entity player = kInvalidEntity;
        if (!PrepareFlightScene(
                *context.scene,
                *context.loaded,
                world,
                context.modelAssetInfo,
                context.uniformModelScale,
                context.groundY,
                player,
                error))
        {
            return false;
        }
        return true;
    }

    void UpdateInput(const GameInputSnapshot& input, World& world) override
    {
        const Entity player = FindPlayerEntity(world);
        if (!IsValid(player) || !world.Has<FlightInputState>(player))
        {
            return;
        }
        FlightInputState& state = world.Get<FlightInputState>(player);
        state.mouseDelta = input.mouseDelta;
        state.lookEnabled = input.lookEnabled;
        state.yawAxis = input.GetAxis("flight.yawLeft", "flight.yawRight");
        state.throttleAxis = input.GetAxis("flight.throttleDown", "flight.throttleUp");
        state.fireHeld = input.IsActionDown("flight.fire");
        state.boostHeld = input.IsActionDown("flight.boost");
        state.resetRequested = input.IsActionPressed("flight.reset");
    }

    void OnSceneObjectChanged(World& world, Entity entity, const SceneObject& object) override
    {
        if (!IsValid(entity) || !world.IsAlive(entity) || !world.Has<LocalTransform>(entity))
        {
            return;
        }
        LocalTransform& local = world.Get<LocalTransform>(entity);
        local.position = object.position;
        local.rotation = BuildObjectRotation(object);
        local.scale = object.scale;
        local.modelRotation = BuildRotation(object.modelRotation);
        if (world.Has<WorldTransform>(entity))
        {
            world.Get<WorldTransform>(entity).matrix = local.ToMatrix();
        }
        if (world.Has<Aircraft>(entity))
        {
            Aircraft& aircraft = world.Get<Aircraft>(entity);
            aircraft.startPosition = local.position;
            aircraft.startOrientation = glm::normalize(local.rotation);
        }
    }

    void OnFrameEnd(World& world, const GameFrameContext& context, GameFrameOutput& output) const override
    {
        const Entity player = FindPlayerEntity(world);
        if (!IsValid(player) || !world.Has<Aircraft>(player) || !world.Has<RoundState>(player) ||
            !world.Has<CrashState>(player) || !world.Has<LocalTransform>(player))
        {
            output = GameFrameOutput{};
            return;
        }

        const LocalTransform& local = world.Get<LocalTransform>(player);
        const Aircraft& aircraft = world.Get<Aircraft>(player);
        const RoundState& round = world.Get<RoundState>(player);
        const CrashState& crash = world.Get<CrashState>(player);

        output = GameFrameOutput{};
        output.gameplayActive = true;
        output.hideGround = true;
        output.groundPlaneExtent = 9000.0f;

        if (world.Has<ChaseCamera>(player))
        {
            const ChaseCamera& chase = world.Get<ChaseCamera>(player);
            if (chase.valid)
            {
                output.camera.valid = true;
                output.camera.position = chase.position;
                output.camera.forward = chase.forward;
                output.camera.up = chase.up;
                output.camera.verticalFovDegrees = 70.0f;
                output.camera.nearPlane = 0.25f;
                output.camera.farPlane = 25000.0f;
            }
        }

        const bool playing = !crash.crashed && !round.gameOver;
        const float boostedThrottle =
            std::clamp(aircraft.throttle + (aircraft.boosting ? 0.35f : 0.0f), 0.0f, 1.0f);

        output.engineAudio.active = playing;
        output.engineAudio.proceduralFallback = true;
        output.engineAudio.position = local.position;
        output.engineAudio.velocity = Forward(local.rotation) * aircraft.speed;
        output.engineAudio.throttle = boostedThrottle;
        output.engineAudio.loop = true;
        output.engineAudio.minDistanceMeters = 5.0f;
        output.engineAudio.maxDistanceMeters = 400.0f;

        if (playing && world.Has<MeshRenderer>(player) && context.modelAssetInfo != nullptr)
        {
            const MeshRenderer& renderer = world.Get<MeshRenderer>(player);
            const std::shared_ptr<const ModelBoundsInfo> bounds =
                context.modelAssetInfo->GetOrLoad(std::filesystem::path{renderer.modelPath});
            if (bounds != nullptr && bounds->valid)
            {
                // The F-16 asset's nose points along +X; the exhaust extends toward -X (the model's
                // tail) after applying the scene modelRotation.
                glm::mat4 basis{1.0f};
                basis[0] = glm::vec4{0.0f, 0.0f, 1.0f, 0.0f};
                basis[1] = glm::vec4{0.0f, 1.0f, 0.0f, 0.0f};
                basis[2] = glm::vec4{-1.0f, 0.0f, 0.0f, 0.0f};
                output.exhaust.enabled = true;
                output.exhaust.transform =
                    glm::translate(glm::mat4{1.0f}, local.position) *
                    glm::mat4_cast(local.rotation) *
                    glm::mat4_cast(local.modelRotation) * basis;
                output.exhaust.nozzleOffset = glm::vec3{
                    (bounds->fittedMin.z + bounds->fittedMax.z) * 0.5f,
                    (bounds->fittedMin.y + bounds->fittedMax.y) * 0.5f,
                    -bounds->fittedMin.x};
                output.exhaust.throttle = boostedThrottle;
                output.exhaust.lengthMeters = kExhaustLengthMeters * (aircraft.boosting ? 1.6f : 1.0f);
                output.exhaust.radiusMeters = kExhaustRadiusMeters * (aircraft.boosting ? 1.2f : 1.0f);
                output.exhaust.intensity = kExhaustIntensity * (aircraft.boosting ? 1.5f : 1.0f);
                output.exhaust.coreColor = kExhaustCoreColor;
                output.exhaust.outerColorScale = 0.25f;
            }
        }
    }

    void DrawGameUi(GameUiFrame& frame, World& world) const override
    {
        const Entity player = FindPlayerEntity(world);
        if (!IsValid(player))
        {
            return;
        }

        const FlightHudData hud = ReadFlightHud(world, player);
        if (!hud.hasPlayer)
        {
            return;
        }

        char line[256]{};
        std::snprintf(
            line,
            sizeof(line),
            "HP %.0f / %.0f   Score %d   Wave %d   Enemies %d",
            static_cast<double>(hud.health),
            static_cast<double>(hud.maxHealth),
            hud.score,
            hud.wave,
            hud.enemiesRemaining);
        frame.texts.push_back(GameUiText{line, GameUiAnchor::TopCenter});

        if (hud.gameOver)
        {
            std::snprintf(line, sizeof(line), "GAME OVER - Score %d - Press R to restart", hud.score);
            frame.texts.push_back(GameUiText{line, GameUiAnchor::TopCenter});
        }
        else if (hud.crashed && !hud.status.empty())
        {
            frame.texts.push_back(GameUiText{hud.status, GameUiAnchor::TopCenter});
        }

        if (hud.gameOver || hud.crashed)
        {
            return;
        }

        if (!world.Has<LocalTransform>(player) || frame.viewportPixels.z <= 0.0f || frame.viewportPixels.w <= 0.0f)
        {
            return;
        }
        const LocalTransform& local = world.Get<LocalTransform>(player);
        const glm::vec3 aimPoint = local.position + Forward(local.rotation) * kGunAimDistanceMeters;
        const glm::vec4 clip = frame.viewProjection * glm::vec4{aimPoint, 1.0f};
        if (clip.w <= 1.0e-4f)
        {
            return;
        }
        const glm::vec3 ndc{clip.x / clip.w, clip.y / clip.w, clip.z / clip.w};
        if (ndc.z < 0.0f || ndc.z > 1.0f)
        {
            return;
        }
        const float screenX = frame.viewportPixels.x + (ndc.x * 0.5f + 0.5f) * frame.viewportPixels.z;
        const float screenY = frame.viewportPixels.y + (1.0f - (ndc.y * 0.5f + 0.5f)) * frame.viewportPixels.w;
        const bool offscreen =
            screenX < frame.viewportPixels.x + kAimCursorMarginPixels ||
            screenX > frame.viewportPixels.x + frame.viewportPixels.z - kAimCursorMarginPixels ||
            screenY < frame.viewportPixels.y + kAimCursorMarginPixels ||
            screenY > frame.viewportPixels.y + frame.viewportPixels.w - kAimCursorMarginPixels;
        frame.reticles.push_back(GameUiReticle{glm::vec2{screenX, screenY}, offscreen});
    }
};

} // namespace

std::unique_ptr<IGameModule> CreateFlightGameModule()
{
    return std::make_unique<FlightGameModule>();
}

} // namespace mukki::flight

extern "C" MRE_GAME_API mukki::IGameModule* MreCreateGameModule(std::uint32_t engineAbiVersion)
{
    if (engineAbiVersion != mukki::kGameModuleAbiVersion)
    {
        return nullptr;
    }
    return mukki::flight::CreateFlightGameModule().release();
}
