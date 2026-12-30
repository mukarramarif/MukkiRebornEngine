#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>

#include "Application/Input.h"
#include "Application/Keybinds.h"
#include "Assets/ModelAssetInfo.h"
#include "Core/Game/GameModule.h"
#include "ECS/Entity.h"
#include "ECS/Scheduler.h"
#include "Renderer/Deferred/RendererSceneAdapter.h"
#include "Scene/RenderSnapshot.h"
#include "Scene/SceneComponentRegistry.h"
#include "Scene/SceneDescription.h"
#include "Scene/SceneLoader.h"
#include "Utilities/DynamicLibrary.h"

namespace mukki
{

class Camera;
class DeferredRenderer;
class RenderExtractSystem;
class World;

// Generic host-side owner of a game/module simulation session. It owns the ECS World, Scheduler,
// game-module instance, dynamic library handle, model metadata and the renderer migration adapter.
// mukki_runtime, mukki_editor and the transitional sandbox all use this host; none of them link a
// game module target at build time.
class RuntimeHost
{
public:
    RuntimeHost();
    ~RuntimeHost();

    RuntimeHost(const RuntimeHost&) = delete;
    RuntimeHost& operator=(const RuntimeHost&) = delete;

    // Loads a game module shared library and calls IGameModule::Register once. The module stays
    // loaded until UnloadModule()/destruction.
    [[nodiscard]] bool LoadModule(const std::filesystem::path& modulePath, std::string& error);
    void UnloadModule();
    [[nodiscard]] bool HasModule() const noexcept { return m_module != nullptr; }
    [[nodiscard]] const GameModuleInfo& GetModuleInfo() const noexcept { return m_moduleInfo; }

    // Binds the loaded module's registered input actions into the host keybinds. Call once after
    // LoadModule and before reading input actions.
    void BindInputActions(Keybinds& keybinds) const;

    // Loads the scene into a fresh World, applies the game module's OnWorldCreated hook, builds the
    // schedule (game systems + engine transform/extraction systems) and resets the renderer adapter.
    // If no module is loaded this creates an engine-only session (also driving PhysicsSystem).
    [[nodiscard]] bool CreateSession(
        const SceneDescription& scene,
        DeferredRenderer& renderer,
        float groundY,
        std::string& error);
    void DestroySession();
    [[nodiscard]] bool HasSession() const noexcept { return m_world != nullptr; }

    // Advances the session once: game input mapping, scheduler execution, render extraction,
    // renderer adapter sync, and presentation request collection.
    void Update(float deltaTime, const InputState& inputState, const Keybinds& keybinds, bool lookEnabled);

    // Applies the module camera request and perspective to the host camera. Returns false when the
    // module did not request a camera pose.
    [[nodiscard]] bool ApplyGameCamera(Camera& camera, float aspectRatio) const;

    // Populates the module UI frame for the given camera/viewport. The host draws the returned
    // primitive DTOs through its own UI backend.
    void BuildGameUi(GameUiFrame& frame, World& world, const glm::mat4& viewProjection, const glm::vec4& viewportPixels) const;

    // Lets the editor keep gameplay components aligned with an edited scene object.
    void SyncSceneObject(Entity entity, const SceneObject& object);

    [[nodiscard]] World* GetWorld() noexcept { return m_world.get(); }
    [[nodiscard]] const World* GetWorld() const noexcept { return m_world.get(); }
    [[nodiscard]] Scheduler* GetScheduler() noexcept { return m_scheduler.get(); }
    [[nodiscard]] const SceneLoadResult& GetSceneLoadResult() const noexcept { return m_loaded; }
    [[nodiscard]] const GameFrameOutput& GetFrameOutput() const noexcept { return m_frameOutput; }
    [[nodiscard]] const RenderSnapshot* GetRenderSnapshot() const noexcept;
    [[nodiscard]] ModelAssetInfoCache& GetModelAssetInfo() noexcept { return m_modelAssetInfo; }
    [[nodiscard]] const ModelAssetInfoCache& GetModelAssetInfo() const noexcept { return m_modelAssetInfo; }
    [[nodiscard]] const GameInputSnapshot& GetLastInputSnapshot() const noexcept;

private:
    SceneComponentRegistry m_sceneRegistry{};
    GameRegistry m_gameRegistry;
    DynamicLibrary m_library{};
    std::unique_ptr<IGameModule> m_module{};
    GameModuleInfo m_moduleInfo{};

    ModelAssetInfoCache m_modelAssetInfo{};
    mutable GameInputSnapshot m_lastInput{};

    std::unique_ptr<World> m_world{};
    std::unique_ptr<Scheduler> m_scheduler{};
    RenderExtractSystem* m_renderExtract = nullptr;
    RendererSceneAdapter m_adapter{};
    DeferredRenderer* m_renderer = nullptr;
    const SceneDescription* m_scene = nullptr;
    SceneLoadResult m_loaded{};

    std::vector<std::string> m_actionNames{};
    std::vector<GameInputActionState> m_actionStates{};
    GameFrameOutput m_frameOutput{};
};

} // namespace mukki
