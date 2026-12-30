#include "Runtime/RuntimeHost.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>

#include <GLFW/glfw3.h>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include "Application/Camera.h"
#include "ECS/World.h"
#include "Physics/PhysicsSystem.h"
#include "Renderer/Debug/DebugLines.h"
#include "Renderer/Deferred/DeferredRenderer.h"
#include "Renderer/Effects/JetExhaustSettings.h"
#include "Scene/SceneComponents.h"
#include "Scene/SceneSystems.h"
#include "Utilities/Assert.h"
#include "Utilities/Log.h"
#include "Utilities/PathUtils.h"

namespace mukki
{

namespace
{

Binding BindingForGameKey(GameKey key)
{
    switch (key)
    {
    case GameKey::W:
        return Binding::Key(GLFW_KEY_W);
    case GameKey::S:
        return Binding::Key(GLFW_KEY_S);
    case GameKey::A:
        return Binding::Key(GLFW_KEY_A);
    case GameKey::D:
        return Binding::Key(GLFW_KEY_D);
    case GameKey::Q:
        return Binding::Key(GLFW_KEY_Q);
    case GameKey::E:
        return Binding::Key(GLFW_KEY_E);
    case GameKey::R:
        return Binding::Key(GLFW_KEY_R);
    case GameKey::F:
        return Binding::Key(GLFW_KEY_F);
    case GameKey::Space:
        return Binding::Key(GLFW_KEY_SPACE);
    case GameKey::LeftShift:
        return Binding::Key(GLFW_KEY_LEFT_SHIFT);
    case GameKey::RightShift:
        return Binding::Key(GLFW_KEY_RIGHT_SHIFT);
    case GameKey::Tab:
        return Binding::Key(GLFW_KEY_TAB);
    case GameKey::LeftAlt:
        return Binding::Key(GLFW_KEY_LEFT_ALT);
    case GameKey::Escape:
        return Binding::Key(GLFW_KEY_ESCAPE);
    case GameKey::MouseLeft:
        return Binding::Mouse(GLFW_MOUSE_BUTTON_LEFT);
    case GameKey::MouseRight:
        return Binding::Mouse(GLFW_MOUSE_BUTTON_RIGHT);
    }
    return Binding::Key(GLFW_KEY_SPACE);
}

} // namespace

RuntimeHost::RuntimeHost()
    : m_gameRegistry(m_sceneRegistry)
{
    RegisterEngineSceneComponents(m_sceneRegistry);
}

RuntimeHost::~RuntimeHost()
{
    UnloadModule();
}

bool RuntimeHost::LoadModule(const std::filesystem::path& modulePath, std::string& error)
{
    error.clear();
    UnloadModule();

    if (!m_library.Load(modulePath, error))
    {
        return false;
    }

    void* symbol = m_library.GetSymbol("MreCreateGameModule", error);
    if (symbol == nullptr)
    {
        m_library.Unload();
        return false;
    }

    const auto createModule = reinterpret_cast<CreateGameModuleFn>(symbol);
    IGameModule* rawModule = createModule(kGameModuleAbiVersion);
    if (rawModule == nullptr)
    {
        error = "game module '" + modulePath.string() + "' rejected engine ABI version " +
                std::to_string(kGameModuleAbiVersion);
        m_library.Unload();
        return false;
    }

    m_module.reset(rawModule);
    m_moduleInfo = m_module->GetInfo();

    // Start from fresh engine components so a reloaded/replaced module never leaves stale
    // serializer function pointers into an unloaded library.
    m_sceneRegistry.Clear();
    RegisterEngineSceneComponents(m_sceneRegistry);
    m_gameRegistry.Reset();
    m_module->Register(m_gameRegistry);
    m_actionNames = m_gameRegistry.GetActionNames();
    m_actionStates.assign(m_actionNames.size(), GameInputActionState{});

    MRE_INFO("Loaded game module '{}' ({}) from '{}'", m_moduleInfo.name, m_moduleInfo.version,
             PathToUtf8(modulePath));
    return true;
}

void RuntimeHost::UnloadModule()
{
    DestroySession();
    m_module.reset();
    m_library.Unload();
    m_moduleInfo = GameModuleInfo{};
    m_gameRegistry.Reset();
    m_sceneRegistry.Clear();
    RegisterEngineSceneComponents(m_sceneRegistry);
    m_actionNames.clear();
    m_actionStates.clear();
}

void RuntimeHost::BindInputActions(Keybinds& keybinds) const
{
    for (const GameInputBinding& binding : m_gameRegistry.GetInputBindings())
    {
        keybinds.Bind(binding.action, BindingForGameKey(binding.key));
    }
}

bool RuntimeHost::CreateSession(
    const SceneDescription& scene,
    DeferredRenderer& renderer,
    float groundY,
    std::string& error)
{
    DestroySession();
    error.clear();

    auto world = std::make_unique<World>();
    SceneLoadResult loaded{};
    if (!SceneLoader::Load(scene, *world, m_sceneRegistry, loaded, error))
    {
        return false;
    }

    const float modelScale = renderer.GetModelScale();
    if (m_module != nullptr)
    {
        GameSceneLoadContext context{};
        context.scene = &scene;
        context.loaded = &loaded;
        context.modelAssetInfo = &m_modelAssetInfo;
        context.uniformModelScale = modelScale;
        context.groundY = groundY;
        if (!m_module->OnWorldCreated(*world, context, error))
        {
            return false;
        }
    }

    auto scheduler = std::make_unique<Scheduler>(*world);
    const GameSystemContext systemContext{&m_modelAssetInfo, modelScale};

    if (m_module != nullptr)
    {
        for (const GameSystemDescriptor& descriptor : m_gameRegistry.GetSystemFactories())
        {
            std::unique_ptr<ISystem> system = descriptor.factory(systemContext);
            if (system == nullptr || !scheduler->AddSystem(std::move(system)))
            {
                error = "failed to add game system '" + descriptor.name + "'";
                return false;
            }
        }
    }
    else
    {
        auto physics = std::make_unique<PhysicsSystem>();
        PhysicsSettings physicsSettings{};
        physicsSettings.gravity = scene.physics.gravity;
        physicsSettings.stepHz = scene.physics.stepHz;
        physicsSettings.subSteps = scene.physics.subSteps;
        if (!physics->Init(physicsSettings))
        {
            MRE_WARN("RuntimeHost: failed to initialize PhysicsSystem; continuing without physics");
        }
        physics->SetModelAssetInfoCache(&m_modelAssetInfo, modelScale);
        if (!scheduler->AddSystem(std::move(physics)))
        {
            error = "failed to add engine PhysicsSystem";
            return false;
        }
    }

    if (!scheduler->AddSystem(std::make_unique<TransformPropagationSystem>()))
    {
        error = "failed to add TransformPropagationSystem";
        return false;
    }
    auto renderExtract = std::make_unique<RenderExtractSystem>();
    m_renderExtract = renderExtract.get();
    if (!scheduler->AddSystem(std::move(renderExtract)))
    {
        error = "failed to add RenderExtractSystem";
        m_renderExtract = nullptr;
        return false;
    }

    if (!scheduler->Build())
    {
        error = scheduler->GetLastBuildError();
        m_renderExtract = nullptr;
        return false;
    }

    m_world = std::move(world);
    m_scheduler = std::move(scheduler);
    m_renderer = &renderer;
    m_scene = &scene;
    m_loaded = std::move(loaded);
    m_frameOutput = GameFrameOutput{};

    m_adapter.Reset(renderer, renderer.GetSceneObjectCount());
    for (std::size_t index = 1; index <= renderer.GetSceneObjectCount(); ++index)
    {
        m_adapter.SetSceneObjectControlled(static_cast<std::uint64_t>(index), true);
    }
    return true;
}

void RuntimeHost::DestroySession()
{
    if (m_renderer != nullptr)
    {
        m_adapter.DespawnDynamicInstances();
        m_renderer->SetGameplayDebugLines(DebugLines{});
        m_renderer->SetJetExhaust(JetExhaustSettings{});
        m_renderer->SetGroundVisible(m_scene == nullptr || !m_scene->terrain.enabled);
        m_renderer->SetGroundPlaneExtent(10.0f);
    }
    m_adapter = RendererSceneAdapter{};
    m_renderExtract = nullptr;
    m_scheduler.reset();
    m_world.reset();
    m_renderer = nullptr;
    m_scene = nullptr;
    m_loaded = SceneLoadResult{};
    m_frameOutput = GameFrameOutput{};
}

void RuntimeHost::Update(float deltaTime, const InputState& inputState, const Keybinds& keybinds, bool lookEnabled)
{
    if (m_world == nullptr || m_scheduler == nullptr || m_renderer == nullptr)
    {
        return;
    }

    if (m_actionStates.size() < m_actionNames.size())
    {
        m_actionStates.resize(m_actionNames.size(), GameInputActionState{});
    }
    for (std::size_t index = 0; index < m_actionNames.size(); ++index)
    {
        m_actionStates[index].down = keybinds.IsActionDown(m_actionNames[index]);
        m_actionStates[index].pressed = keybinds.IsActionPressed(m_actionNames[index]);
    }

    GameInputSnapshot input{};
    input.deltaTime = deltaTime;
    input.mouseDelta = inputState.mouseDelta;
    input.lookEnabled = lookEnabled;
    input.actionNames = m_actionNames;
    input.actionStates = m_actionStates;

    if (m_module != nullptr)
    {
        m_module->UpdateInput(input, *m_world);
    }
    m_lastInput = input;

    FrameContext frame{*m_world, deltaTime};
    if (!m_scheduler->Execute(frame))
    {
        MRE_ERROR("RuntimeHost scheduler execute failed: {}", m_scheduler->GetLastBuildError());
        return;
    }

    if (m_renderExtract != nullptr)
    {
        const RenderSnapshot& snapshot = m_renderExtract->GetSnapshot();
        m_adapter.Sync(snapshot);
        DebugLines lines{};
        for (const RenderLine& line : snapshot.lines)
        {
            lines.AddLine(line.from, line.to, line.color);
        }
        m_renderer->SetGameplayDebugLines(std::move(lines));
    }

    m_frameOutput = GameFrameOutput{};
    if (m_module != nullptr)
    {
        GameFrameContext context{};
        context.modelAssetInfo = &m_modelAssetInfo;
        context.uniformModelScale = m_renderer->GetModelScale();
        m_module->OnFrameEnd(*m_world, context, m_frameOutput);
    }

    if (m_module != nullptr)
    {
        if (m_frameOutput.gameplayActive)
        {
            m_renderer->SetGroundVisible(!m_frameOutput.hideGround);
            m_renderer->SetGroundPlaneExtent(m_frameOutput.groundPlaneExtent);
        }
        else
        {
            m_renderer->SetGroundVisible(m_scene == nullptr || !m_scene->terrain.enabled);
            m_renderer->SetGroundPlaneExtent(10.0f);
        }
    }

    JetExhaustSettings exhaust{};
    if (m_frameOutput.exhaust.enabled)
    {
        exhaust.enabled = true;
        exhaust.transform = m_frameOutput.exhaust.transform;
        exhaust.nozzleOffset = m_frameOutput.exhaust.nozzleOffset;
        exhaust.throttle = m_frameOutput.exhaust.throttle;
        exhaust.lengthMeters = m_frameOutput.exhaust.lengthMeters;
        exhaust.radiusMeters = m_frameOutput.exhaust.radiusMeters;
        exhaust.intensity = m_frameOutput.exhaust.intensity;
        exhaust.coreColor = m_frameOutput.exhaust.coreColor;
        exhaust.outerColorScale = m_frameOutput.exhaust.outerColorScale;
    }
    m_renderer->SetJetExhaust(exhaust);
}

bool RuntimeHost::ApplyGameCamera(Camera& camera, float aspectRatio) const
{
    if (!m_frameOutput.camera.valid)
    {
        return false;
    }
    const GameCameraView& view = m_frameOutput.camera;
    camera.SetPerspective(
        glm::radians(view.verticalFovDegrees), aspectRatio, view.nearPlane, view.farPlane);
    camera.SetView(view.position, view.forward, view.up);
    return true;
}

void RuntimeHost::BuildGameUi(
    GameUiFrame& frame,
    World& world,
    const glm::mat4& viewProjection,
    const glm::vec4& viewportPixels) const
{
    frame.viewProjection = viewProjection;
    frame.viewportPixels = viewportPixels;
    frame.texts.clear();
    frame.reticles.clear();
    if (m_module != nullptr)
    {
        m_module->DrawGameUi(frame, world);
    }
}

void RuntimeHost::SyncSceneObject(Entity entity, const SceneObject& object)
{
    if (m_module != nullptr && m_world != nullptr && IsValid(entity))
    {
        m_module->OnSceneObjectChanged(*m_world, entity, object);
    }
}

const RenderSnapshot* RuntimeHost::GetRenderSnapshot() const noexcept
{
    return m_renderExtract != nullptr ? &m_renderExtract->GetSnapshot() : nullptr;
}

const GameInputSnapshot& RuntimeHost::GetLastInputSnapshot() const noexcept
{
    return m_lastInput;
}

} // namespace mukki
