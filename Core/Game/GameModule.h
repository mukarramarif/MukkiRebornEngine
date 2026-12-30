#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include "ECS/Entity.h"
#include "ECS/Scheduler.h"
#include "Scene/SceneComponentRegistry.h"
#include "Scene/SceneLoader.h"
#include "Utilities/Export.h"

namespace mukki
{

class World;
struct ModelAssetInfoCache;
struct SceneDescription;

// Bumped whenever the game-module ABI below changes. The host passes its version to the module
// entry point; modules reject unknown versions and the host refuses mismatched library versions.
inline constexpr std::uint32_t kGameModuleAbiVersion = 1u;

struct GameModuleInfo
{
    std::string name{};
    std::string version{};
};

// Portable key identifiers used by game input bindings. Hosts translate these to their window/input
// backend without the game module including GLFW, Application or backend headers.
enum class GameKey : std::uint8_t
{
    W = 0,
    S,
    A,
    D,
    Q,
    E,
    R,
    F,
    Space,
    LeftShift,
    RightShift,
    Tab,
    LeftAlt,
    Escape,
    MouseLeft,
    MouseRight,
};

struct GameInputBinding
{
    std::string action{};
    GameKey key = GameKey::Space;
    bool mouse = false;
};

struct GameInputActionState
{
    bool down = false;
    bool pressed = false;
};

// Read-only per-frame input view passed to IGameModule::UpdateInput. Actions are looked up by the
// names registered through GameRegistry::AddInputBinding.
struct GameInputSnapshot
{
    float deltaTime = 0.0f;
    glm::vec2 mouseDelta{0.0f};
    bool lookEnabled = false;
    std::span<const std::string> actionNames{};
    std::span<const GameInputActionState> actionStates{};

    [[nodiscard]] bool IsActionDown(std::string_view action) const;
    [[nodiscard]] bool IsActionPressed(std::string_view action) const;
    [[nodiscard]] float GetAxis(std::string_view negativeAction, std::string_view positiveAction) const;
};

// Context used when a world's game systems are created.
struct GameSystemContext
{
    const ModelAssetInfoCache* assetInfo = nullptr;
    float uniformModelScale = 1.0f;
};

using GameSystemFactory = std::unique_ptr<ISystem> (*)(const GameSystemContext&);

struct GameSystemDescriptor
{
    std::string name{};
    GameSystemFactory factory = nullptr;
};

// Host-owned registry filled by IGameModule::Register. It forwards scene component registration to
// the shared SceneComponentRegistry and records system factories and input bindings for the host.
class GameRegistry
{
public:
    explicit GameRegistry(SceneComponentRegistry& sceneComponents);

    template <typename T>
    void RegisterSceneComponent()
    {
        m_sceneComponents->Register<T>();
    }

    template <typename T>
    void RegisterSystemFactory(std::string name)
    {
        RegisterSystemFactory(
            std::move(name),
            [](const GameSystemContext&) -> std::unique_ptr<ISystem> { return std::make_unique<T>(); });
    }

    void RegisterSystemFactory(std::string name, GameSystemFactory factory);

    // Registers one or more bindings for a named action. Actions are host-facing names such as
    // "fire", "throttleUp" or "reset".
    void AddInputBinding(std::string action, GameKey key, bool mouse = false);
    void AddInputBindings(std::string action, std::span<const GameInputBinding> bindings);

    [[nodiscard]] const std::vector<GameSystemDescriptor>& GetSystemFactories() const noexcept
    {
        return m_systems;
    }

    [[nodiscard]] const std::vector<GameInputBinding>& GetInputBindings() const noexcept
    {
        return m_bindings;
    }

    [[nodiscard]] const std::vector<std::string>& GetActionNames() const noexcept
    {
        return m_actionNames;
    }

    // Drops module-registered factories/bindings when a module is unloaded/replaced.
    void Reset() noexcept
    {
        m_systems.clear();
        m_bindings.clear();
        m_actionNames.clear();
    }

private:
    SceneComponentRegistry* m_sceneComponents = nullptr;
    std::vector<GameSystemDescriptor> m_systems{};
    std::vector<GameInputBinding> m_bindings{};
    std::vector<std::string> m_actionNames{};
};

struct GameSceneLoadContext
{
    const SceneDescription* scene = nullptr;
    const SceneLoadResult* loaded = nullptr;
    ModelAssetInfoCache* modelAssetInfo = nullptr;
    float uniformModelScale = 1.0f;
    float groundY = 0.0f;
};

struct GameFrameContext
{
    const ModelAssetInfoCache* modelAssetInfo = nullptr;
    float uniformModelScale = 1.0f;
};

struct GameCameraView
{
    bool valid = false;
    glm::vec3 position{0.0f};
    glm::vec3 forward{0.0f, 0.0f, -1.0f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    float verticalFovDegrees = 70.0f;
    float nearPlane = 0.25f;
    float farPlane = 25000.0f;
};

// Renderer-independent presentation request for a nozzle/engine plume.
struct GameExhaustEffect
{
    bool enabled = false;
    glm::mat4 transform{1.0f};
    glm::vec3 nozzleOffset{0.0f};
    float throttle = 0.0f;
    float lengthMeters = 1.4f;
    float radiusMeters = 0.22f;
    float intensity = 1.2f;
    glm::vec3 coreColor{4.0f, 2.6f, 1.2f};
    float outerColorScale = 0.25f;
};

// Loopable game sound driver (e.g. an engine/afterburner loop). The host owns the audio backend.
struct GameAudioLoop
{
    bool active = false;
    std::string clipPath{};
    bool proceduralFallback = false;
    glm::vec3 position{0.0f};
    glm::vec3 velocity{0.0f};
    float throttle = 0.0f;
    float volumeDb = 0.0f;
    bool loop = true;
    float minDistanceMeters = 5.0f;
    float maxDistanceMeters = 400.0f;
};

struct GameFrameOutput
{
    bool gameplayActive = false;
    bool hideGround = false;
    float groundPlaneExtent = 10.0f;
    GameCameraView camera{};
    GameExhaustEffect exhaust{};
    GameAudioLoop engineAudio{};
};

enum class GameUiAnchor : std::uint8_t
{
    TopCenter = 0,
    TopLeft,
};

struct GameUiText
{
    std::string text{};
    GameUiAnchor anchor = GameUiAnchor::TopCenter;
};

struct GameUiReticle
{
    glm::vec2 screenPosition{0.0f};
    bool offscreen = false;
};

// Narrow UI DTO populated by IGameModule::DrawGameUi. The host renders it with its own UI backend;
// modules never include ImGui or renderer backend headers.
struct GameUiFrame
{
    glm::mat4 viewProjection{1.0f};
    // x, y, width, height of the viewport in pixels (the module projects world aim points into it).
    glm::vec4 viewportPixels{0.0f};
    std::vector<GameUiText> texts{};
    std::vector<GameUiReticle> reticles{};
};

class IGameModule
{
public:
    virtual ~IGameModule() = default;

    [[nodiscard]] virtual GameModuleInfo GetInfo() const = 0;

    // Called once per host. Register component serializers/world registrations, system factories and
    // input bindings here.
    virtual void Register(GameRegistry& registry) = 0;

    // Called after SceneLoader::Load created the world entities. The module adds its player/runtime
    // components and static gameplay metadata to the world. Returns false with an error on failure.
    virtual bool OnWorldCreated(World& world, const GameSceneLoadContext& context, std::string& error) = 0;

    // Feeds the generic input snapshot into the world's game input components before the scheduler
    // executes. Called once per frame by the host.
    virtual void UpdateInput(const GameInputSnapshot& input, World& world) = 0;

    // Optional hook for editor edits: keeps gameplay components aligned with an edited scene object.
    virtual void OnSceneObjectChanged(World& world, Entity entity, const SceneObject& object)
    {
        (void)world;
        (void)entity;
        (void)object;
    }

    // Reads the post-simulation world and fills presentation requests (camera, exhaust, audio).
    virtual void OnFrameEnd(World& world, const GameFrameContext& context, GameFrameOutput& output) const = 0;

    // Populates HUD text and reticle drawing commands. Called only by the runtime/PIE host.
    virtual void DrawGameUi(GameUiFrame& frame, World& world) const = 0;
};

using CreateGameModuleFn = IGameModule* (*)(std::uint32_t engineAbiVersion);

// Entry point exported by every loadable game module.
MRE_GAME_MODULE_ENTRY IGameModule* MreCreateGameModule(std::uint32_t engineAbiVersion);

} // namespace mukki
