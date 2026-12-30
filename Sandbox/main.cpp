#include "Application/Application.h"
#include "Application/Camera.h"
#include "Application/Input.h"
#include "Application/Keybinds.h"
#include "Application/Window.h"
#include "Assets/ModelAssetInfo.h"
#include "Audio/AudioEngine.h"
#include "Core/JobSystem.h"
#include "ECS/Ecs.h"
#include "Games/Flight/FlightComponents.h"
#include "Games/Flight/FlightGame.h"
#include "Games/Flight/FlightHud.h"
#include "Games/Flight/FlightSerialization.h"
#include "Games/Flight/FlightSystems.h"
#include "PCG/PcgParser.h"
#include "PCG/PcgValidator.h"
#include "Physics/PhysicsWorld.h"
#include "Renderer/Debug/DebugLines.h"
#include "Renderer/Deferred/DeferredRenderer.h"
#include "Renderer/Deferred/RendererSceneAdapter.h"
#include "Renderer/Lighting/Light.h"
#include "Renderer/RHI/Device.h"
#include "Renderer/RHI/Resources.h"
#include "Renderer/Vulkan/Core/VkDevice.h"
#include "Renderer/Vulkan/UiLayer.h"
#include "Scene/SceneBinary.h"
#include "Scene/SceneComponentRegistry.h"
#include "Scene/SceneComponents.h"
#include "Scene/SceneDescription.h"
#include "Scene/SceneJson.h"
#include "Scene/SceneLoader.h"
#include "Scene/SceneSystems.h"
#include "Terrain/TerrainGenerator.h"
#include "Terrain/TerrainMesh.h"
#include "Utilities/Log.h"
#include "Utilities/PathUtils.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <GLFW/glfw3.h>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <imgui.h>
#include <imgui_internal.h> // DockBuilder API for the default dock layout

namespace
{

const char* LightTypeLabel(mukki::LightType type)
{
    switch (type)
    {
    case mukki::LightType::Directional:
        return "directional";
    case mukki::LightType::Point:
        return "point";
    case mukki::LightType::Spot:
        return "spot";
    }
    return "point";
}

// Chase camera offset in airplane local space (behind = +Z, above = +Y, in metres). The POV
// distance slider scales this offset so the camera can sit close behind the plane or far away.
constexpr float kMinFlightCameraDistance = 0.5f;
constexpr float kMaxFlightCameraDistance = 250.0f;
constexpr float kAimCursorMarginPixels = 28.0f;
// The chase camera smooths its pose but is capped so it can never trail far behind the plane: at
// 140 m/s the previous exponential smoothing lagged by tens of metres, which made the plane tiny.
constexpr float kChaseFollowRate = 25.0f;      // 1/s
constexpr float kChaseMaxDistanceScale = 1.15f;
// Clearance kept between the camera and the airplane's bounds so the camera never sits inside the
// model regardless of the instance scale (the flight scene plane is authored 35x).
constexpr float kChaseBoundsMargin = 0.75f;
// Flight near plane. The chase camera sits ~1.5 m from the plane, so a metre-scale near plane
// would clip the model when the POV distance is at its minimum.
constexpr float kFlightNearPlane = 0.25f;
constexpr float kFlightFarPlane = 25000.0f;

// Fallback jet loop (filtered brown noise + rumble) used when the authored clip is missing, so the
// flight demo still has engine audio out of the box. Deterministic, one second, stereo 48 kHz.
std::vector<float> BuildProceduralJetLoop(std::uint32_t sampleRate, std::uint32_t channels)
{
    std::vector<float> samples(static_cast<std::size_t>(sampleRate) * channels);
    std::uint32_t state = 0x12345678u;
    float brown = 0.0f;
    for (std::uint32_t frame = 0; frame < sampleRate; ++frame)
    {
        state = state * 1664525u + 1013904223u;
        const float white = (static_cast<float>(state & 0xFFFFFFu) / 8388608.0f) - 1.0f;
        brown = std::clamp(brown * 0.992f + white * 0.045f, -1.0f, 1.0f);

        const float phase = static_cast<float>(frame) / static_cast<float>(sampleRate);
        const float turbine = 0.35f * std::sin(phase * 6.2831853f * 55.0f) +
                              0.20f * std::sin(phase * 6.2831853f * 108.0f);
        const float value = brown * 0.6f + turbine * 0.4f;
        for (std::uint32_t channel = 0; channel < channels; ++channel)
        {
            samples[static_cast<std::size_t>(frame) * channels + channel] = value * 0.5f;
        }
    }
    return samples;
}


void DrawTexturePreview(const char* label, ImTextureID textureId, float width, float aspect)
{
    if (textureId == 0)
    {
        return;
    }

    ImGui::SeparatorText(label);
    ImGui::Image(ImTextureRef{textureId}, ImVec2(width, width / aspect));
}

class SandboxApp final : public mukki::Application
{
public:
    SandboxApp(
        int maxFrames,
        std::filesystem::path shaderDirectory,
        std::filesystem::path requestedModel,
        std::filesystem::path requestedScene,
        std::filesystem::path requestedEnvironment,
        bool terrainDemo,
        bool shadowMaskView,
        bool staticCamera,
        bool hideUi,
        bool audioOff)
        : m_maxFrames(maxFrames)
        , m_shaderDirectory(std::move(shaderDirectory))
        , m_requestedModel(std::move(requestedModel))
        , m_requestedScene(std::move(requestedScene))
        , m_requestedEnvironment(std::move(requestedEnvironment))
        , m_terrainDemo(terrainDemo)
        , m_shadowMaskView(shadowMaskView)
        , m_staticCamera(staticCamera)
        , m_hideUi(hideUi)
        , m_audioOff(audioOff)
    {
    }

protected:
    void OnStart() override
    {
        mukki::Keybinds& keybinds = GetKeybinds();
        keybinds.Bind("camera.forward", mukki::Binding::Key(GLFW_KEY_W));
        keybinds.Bind("camera.backward", mukki::Binding::Key(GLFW_KEY_S));
        keybinds.Bind("camera.left", mukki::Binding::Key(GLFW_KEY_A));
        keybinds.Bind("camera.right", mukki::Binding::Key(GLFW_KEY_D));
        keybinds.Bind("camera.up", mukki::Binding::Key(GLFW_KEY_E));
        keybinds.Bind("camera.down", mukki::Binding::Key(GLFW_KEY_Q));
        keybinds.Bind("camera.fast", mukki::Binding::Key(GLFW_KEY_LEFT_SHIFT));
        keybinds.Bind("camera.freeCursor", mukki::Binding::Key(GLFW_KEY_LEFT_ALT));
        keybinds.Bind("camera.toggleCursor", mukki::Binding::Key(GLFW_KEY_TAB));
        keybinds.Bind("app.quit", mukki::Binding::Key(GLFW_KEY_ESCAPE));

        // Flight demo controls (active while flight mode is enabled).
        keybinds.Bind("flight.throttleUp", mukki::Binding::Key(GLFW_KEY_W));
        keybinds.Bind("flight.throttleDown", mukki::Binding::Key(GLFW_KEY_S));
        keybinds.Bind("flight.yawLeft", mukki::Binding::Key(GLFW_KEY_A));
        keybinds.Bind("flight.yawRight", mukki::Binding::Key(GLFW_KEY_D));
        keybinds.Bind("flight.reset", mukki::Binding::Key(GLFW_KEY_R));
        keybinds.Bind("flight.toggle", mukki::Binding::Key(GLFW_KEY_F));
        keybinds.Bind("flight.fire", mukki::Binding::Key(GLFW_KEY_SPACE));
        keybinds.Bind("flight.fire", mukki::Binding::Mouse(GLFW_MOUSE_BUTTON_LEFT));
        keybinds.Bind("flight.boost", mukki::Binding::Key(GLFW_KEY_LEFT_SHIFT));
        keybinds.Bind("flight.boost", mukki::Binding::Key(GLFW_KEY_RIGHT_SHIFT));

        m_camera.SetPerspective(1.0471975512f, GetWindow().GetAspectRatio(), 0.1f, 1000.0f);
        m_camera.SetPosition(glm::vec3{4.0f, 2.5f, 5.0f});
        m_camera.SetRotation(-0.65f, -0.3f);

        mukki::rhi::DeviceDesc deviceDesc{};
        deviceDesc.nativeWindowHandle = GetWindow().GetHandle();
        deviceDesc.applicationName = "Mukki Sandbox";
        deviceDesc.initialExtent = mukki::rhi::Extent2D{
            static_cast<std::uint32_t>(GetWindow().GetWidth()),
            static_cast<std::uint32_t>(GetWindow().GetHeight())};
        deviceDesc.enableValidation = true;

        m_device = mukki::vulkan::CreateVulkanDevice(deviceDesc);
        if (m_device == nullptr)
        {
            MRE_CRITICAL("Failed to create the Vulkan device");
            RequestExit();
            return;
        }

        m_renderer = std::make_unique<mukki::DeferredRenderer>();
        mukki::DeferredRenderer::Desc rendererDesc{};
        rendererDesc.shaderDirectory = m_shaderDirectory;
        rendererDesc.jobSystem = &m_jobSystem;
        if (!m_renderer->Init(*m_device, rendererDesc))
        {
            MRE_CRITICAL("Failed to initialize the deferred renderer");
            RequestExit();
            return;
        }

        const mukki::rhi::Extent2D renderExtent = m_device->GetSwapchainInfo().extent;
        m_renderExtentWidth = renderExtent.width;
        m_renderExtentHeight = renderExtent.height;

        if (!m_ui.Init(*m_device, GetWindow().GetHandle()))
        {
            MRE_CRITICAL("Failed to initialize the ImGui layer");
            RequestExit();
            return;
        }

        // Keep the dock layout next to the executable so it survives working directory changes.
        // A layout saved by an older window set is stale; rebuild the default layout when the
        // marker window is missing.
        const std::filesystem::path iniPath = m_shaderDirectory.parent_path() / "imgui.ini";
        std::string iniContents{};
        if (std::ifstream stream{iniPath, std::ios::binary}; stream)
        {
            std::ostringstream buffer;
            buffer << stream.rdbuf();
            iniContents = buffer.str();
        }
        m_hasSavedLayout = iniContents.find("[Window][GI & Lights]") != std::string::npos &&
                           iniContents.find("[Window][Flight]") != std::string::npos &&
                           iniContents.find("[Window][Terrain]") != std::string::npos &&
                           iniContents.find("[Window][Water]") != std::string::npos &&
                           iniContents.find("[Window][PCG]") != std::string::npos;
        m_iniPath = mukki::PathToUtf8(iniPath);
        ImGui::GetIO().IniFilename = m_iniPath.c_str();

        mukki::PhysicsSettings physicsSettings{};
        if (!m_physics.Init(physicsSettings))
        {
            MRE_WARN("Failed to initialize the physics world; physics is disabled");
        }

        InitAudio();

        if (!m_requestedEnvironment.empty())
        {
            mukki::EnvironmentSettings environment = m_renderer->GetEnvironmentSettings();
            environment.environmentMap = m_requestedEnvironment;
            m_renderer->SetEnvironmentSettings(environment);
        }

        ScanSceneFiles();
        ScanEnvironmentMaps();

        if (m_terrainDemo)
        {
            SetupStandaloneLightRig();
            BeginTerrainGeneration();
        }
        else if (!m_requestedModel.empty())
        {
            m_pendingModelPath = m_requestedModel;
            SetupStandaloneLightRig();
        }
        else
        {
            const std::filesystem::path scenePath =
                m_requestedScene.empty() ? DefaultSceneJsonPath() : m_requestedScene;
            if (!scenePath.empty())
            {
                LoadSceneFromJson(scenePath);
            }
        }

        RebuildPhysics();

        if (m_shadowMaskView)
        {
            m_renderer->SetShadowDebugView(true);
        }
    }

    void OnUpdate(float deltaTime) override
    {
        if (m_device == nullptr || m_renderer == nullptr)
        {
            RequestExit();
            return;
        }

        const mukki::Input& input = GetInput();
        const mukki::Keybinds& keybinds = GetKeybinds();

        if (keybinds.IsActionPressed("app.quit"))
        {
            RequestExit();
            return;
        }

        if (keybinds.IsActionPressed("camera.toggleCursor"))
        {
            m_cursorReleased = !m_cursorReleased;
        }

        const bool freeCursor = m_cursorReleased || keybinds.IsActionDown("camera.freeCursor");
        const bool lookEnabled = !freeCursor;
        if (input.IsCursorCaptured() != lookEnabled)
        {
            GetInput().SetCursorCaptured(lookEnabled);
        }

        if (keybinds.IsActionPressed("flight.toggle"))
        {
            SetFlightEnabled(!m_flightEnabled);
        }

        if (m_flightEnabled)
        {
            UpdateFlight(deltaTime, input, keybinds, lookEnabled);
        }
        else
        {
            mukki::CameraInput cameraInput{};
            cameraInput.move.x = keybinds.GetAxis("camera.left", "camera.right");
            cameraInput.move.y = keybinds.GetAxis("camera.backward", "camera.forward");
            cameraInput.vertical = keybinds.GetAxis("camera.down", "camera.up");
            cameraInput.look = input.GetState().mouseDelta;
            cameraInput.fast = keybinds.IsActionDown("camera.fast");
            cameraInput.lookEnabled = lookEnabled;

            if (!m_staticCamera)
            {
                m_controller.Update(m_camera, cameraInput, deltaTime);
            }
        }
        UpdateJetExhaust();
        m_frameTimeMs = deltaTime * 1000.0f;

        m_physics.Step(deltaTime);
        SyncDynamicBodies();
        m_renderer->UpdateAnimations(deltaTime);
        PollTerrainGeneration();
        PollPcgDecorations();
        if (m_terrainPreviewDirty)
        {
            m_terrainPreviewDirty = false;
            UpdateTerrainPreviewTexture();
        }
        UpdateProbeReadback(deltaTime);
        UpdateAudio(deltaTime);
        if (m_renderer->ArePhysicsGizmosEnabled())
        {
            mukki::DebugLines lines{};
            m_physics.BuildDebugLines(lines);
            m_renderer->SetPhysicsDebugLines(std::move(lines));
        }

        if (GetWindow().WasResized())
        {
            const std::uint32_t width = static_cast<std::uint32_t>(GetWindow().GetWidth());
            const std::uint32_t height = static_cast<std::uint32_t>(GetWindow().GetHeight());

            m_renderExtentWidth = width;
            m_renderExtentHeight = height;
            ApplyCameraPerspective();
            m_device->Resize(mukki::rhi::Extent2D{width, height});
            m_renderer->Resize(width, height);
            ReleaseDebugTextures();
            m_renderedFrame = false;
            GetWindow().ClearResizedFlag();
        }

        if (!m_debugTexturesRegistered && m_renderedFrame)
        {
            m_albedoTextureId = m_ui.AddTexture(m_renderer->GetAlbedoTexture());
            m_normalTextureId = m_ui.AddTexture(m_renderer->GetNormalTexture());
            m_positionTextureId = m_ui.AddTexture(m_renderer->GetPositionTexture());
            m_motionTextureId = m_ui.AddTexture(m_renderer->GetMotionTexture());
            m_debugTexturesRegistered = true;
        }

        ++m_frameCount;
        if (m_maxFrames > 0 && m_frameCount > kBenchmarkWarmupFrames)
        {
            const double frameMs = static_cast<double>(m_frameTimeMs);
            m_benchmarkSumMs += frameMs;
            m_benchmarkMaxMs = std::max(m_benchmarkMaxMs, frameMs);
            ++m_benchmarkSamples;
        }
        if (m_maxFrames > 0 && m_frameCount >= m_maxFrames)
        {
            if (m_benchmarkSamples > 0)
            {
                MRE_INFO(
                    "Benchmark: avg {:.2f} ms, max {:.2f} ms over {} frames ({} frame budget); "
                    "draw items {}/{} visible, grass cells {}",
                    m_benchmarkSumMs / static_cast<double>(m_benchmarkSamples),
                    m_benchmarkMaxMs,
                    m_benchmarkSamples,
                    m_benchmarkTargetMs,
                    m_renderer->GetVisibleDrawItemCount(),
                    m_renderer->GetTotalDrawItemCount(),
                    m_renderer->GetGrassGridCellCount());
            }
            RequestExit();
        }
    }

    void OnRender() override
    {
        if (m_device == nullptr || m_renderer == nullptr)
        {
            return;
        }

        if (!m_device->BeginFrame())
        {
            return;
        }

        // The window can resize between the update and the frame begin (the swapchain then
        // recreates inside BeginFrame). Keep the G-buffer and the ImGui debug textures in sync so
        // the depth attachment always matches the swapchain render area.
        const mukki::rhi::Extent2D swapchainExtent = m_device->GetSwapchainInfo().extent;
        if (swapchainExtent.width != m_renderExtentWidth ||
            swapchainExtent.height != m_renderExtentHeight)
        {
            m_renderExtentWidth = swapchainExtent.width;
            m_renderExtentHeight = swapchainExtent.height;
            m_renderer->Resize(swapchainExtent.width, swapchainExtent.height);
            ReleaseDebugTextures();
            m_renderedFrame = false;
        }

        mukki::rhi::CommandList& commandList = m_device->GetCommandList();
        commandList.Begin();

        m_ui.BeginFrame();
        if (!m_hideUi)
        {
            DrawDockspace();
            DrawStatsWindow();
            if (m_showScenesWindow)
            {
                DrawSceneBrowser();
            }
            if (m_showGiLightsWindow)
            {
                DrawGiLightsWindow();
            }
            if (m_showObjectsPhysicsWindow)
            {
                DrawObjectsPhysicsWindow();
            }
            if (m_showVolumetricsWindow)
            {
                DrawVolumetricsWindow();
            }
            if (m_showTerrainWindow)
            {
                DrawTerrainWindow();
            }
            if (m_showWaterWindow)
            {
                DrawWaterWindow();
            }
            if (m_showPcgWindow)
            {
                DrawPcgWindow();
            }
            if (m_showFlightWindow)
            {
                DrawFlightWindow();
            }
            DrawFlightHudOverlay();
            DrawFlightAimCursor();
            if (m_showGBuffer)
            {
                DrawGBufferWindow();
            }
        }
        if (m_showDemoWindow)
        {
            ImGui::ShowDemoWindow(&m_showDemoWindow);
        }

        if (!m_pendingModelPath.empty())
        {
            const std::filesystem::path path = std::move(m_pendingModelPath);
            m_pendingModelPath.clear();
            m_renderer->RequestModelLoad(path);
        }

        if (m_renderer->PollModelLoad())
        {
            ApplyImportedModelLights();
        }
        ApplySceneProbes();

        mukki::FrameView view{};
        view.view = m_camera.GetViewMatrix();
        view.projection = m_camera.GetProjectionMatrix();
        view.viewProjection = m_camera.GetViewProjectionMatrix();
        view.previousViewProjection = m_previousViewProjection;
        view.position = m_camera.GetPosition();
        view.fovYRadians = m_camera.GetFovY();
        view.aspectRatio = m_camera.GetAspectRatio();
        view.nearPlane = m_camera.GetNearPlane();
        view.farPlane = m_camera.GetFarPlane();

        m_renderer->Render(commandList, view);
        m_previousViewProjection = view.viewProjection;

        commandList.BeginGpuZone("ImGui");
        commandList.BeginSwapchainRendering(mukki::rhi::ClearColor{0.0f, 0.0f, 0.0f, 1.0f}, false);
        m_ui.EndFrame(commandList);
        commandList.EndSwapchainRendering();
        commandList.EndGpuZone();

        commandList.End();
        m_device->EndFrame();
        m_renderedFrame = true;
    }

    void OnShutdown() override
    {
        // The GPU may still be executing the last submitted frame; wait before releasing any
        // resources (descriptor sets, textures) that frame references.
        if (m_terrainFuture.valid())
        {
            m_terrainFuture.wait();
        }
        if (m_device != nullptr)
        {
            m_device->WaitIdle();
        }
        ReleaseDebugTextures();
        ReleaseProbeTextures();
        ReleaseTerrainTextures();
        m_ui.Shutdown();
        m_physics.Shutdown();
        m_audio.Shutdown();
        m_renderer.reset();
        m_device.reset();
    }

private:
    // Small default light rig for standalone models and the procedural terrain demo.
    void SetupStandaloneLightRig()
    {
        m_scene.lights.clear();
        m_scene.probes.clear();

        mukki::SceneLight key{};
        key.name = "Key";
        key.light.type = mukki::LightType::Directional;
        key.light.direction = glm::vec3{-0.4f, -1.0f, -0.3f};
        key.light.color = glm::vec3{1.0f, 0.98f, 0.95f};
        key.light.intensity = 3.0f;
        m_scene.lights.push_back(key);

        mukki::SceneLight fill{};
        fill.name = "Fill";
        fill.light.type = mukki::LightType::Point;
        fill.light.position = glm::vec3{1.5f, 1.5f, 1.5f};
        fill.light.color = glm::vec3{0.6f, 0.8f, 1.0f};
        fill.light.intensity = 3.0f;
        fill.light.range = 8.0f;
        m_scene.lights.push_back(fill);

        mukki::SceneLight rim{};
        rim.name = "Rim";
        rim.light.type = mukki::LightType::Point;
        rim.light.position = glm::vec3{-1.5f, 1.0f, -1.5f};
        rim.light.color = glm::vec3{1.0f, 0.7f, 0.4f};
        rim.light.intensity = 2.0f;
        rim.light.range = 8.0f;
        m_scene.lights.push_back(rim);

        mukki::SceneProbe probe{};
        probe.name = "Probe";
        probe.position = glm::vec3{0.0f, 1.0f, 0.0f};
        probe.radius = 0.4f;
        m_scene.probes.push_back(probe);

        ApplySceneLights();
    }

    void ScanSceneFiles()
    {
#ifdef MRE_SCENES_DIR
        m_scenesRoot = std::filesystem::path{MRE_SCENES_DIR};
        if (!std::filesystem::exists(m_scenesRoot))
        {
            MRE_WARN("Scenes directory '{}' does not exist", mukki::PathToUtf8(m_scenesRoot));
            return;
        }

        for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(m_scenesRoot))
        {
            if (!entry.is_regular_file())
            {
                continue;
            }
            if (mukki::PathToUtf8(entry.path().extension()) != ".json")
            {
                continue;
            }

            m_sceneFiles.push_back(entry.path());
        }

        std::sort(m_sceneFiles.begin(), m_sceneFiles.end());

        for (std::size_t index = 0; index < m_sceneFiles.size(); ++index)
        {
            if (mukki::PathToUtf8(m_sceneFiles[index].filename()).find("demo") != std::string::npos)
            {
                m_sceneFileIndex = static_cast<int>(index);
                break;
            }
        }

        MRE_INFO("Found {} scene files in '{}'", m_sceneFiles.size(), mukki::PathToUtf8(m_scenesRoot));
#else
        MRE_WARN("Scenes directory was not configured at build time");
#endif
    }

    void ScanEnvironmentMaps()
    {
#ifdef MRE_ASSET_LIBRARY_DIR
        m_assetLibraryRoot = std::filesystem::path{MRE_ASSET_LIBRARY_DIR};
        if (!std::filesystem::exists(m_assetLibraryRoot))
        {
            MRE_WARN(
                "Asset library directory '{}' does not exist",
                mukki::PathToUtf8(m_assetLibraryRoot));
            return;
        }

        std::error_code error{};
        for (const std::filesystem::directory_entry& entry :
             std::filesystem::recursive_directory_iterator(m_assetLibraryRoot, error))
        {
            if (error || !entry.is_regular_file())
            {
                continue;
            }

            std::string extension = mukki::PathToUtf8(entry.path().extension());
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character) {
                return static_cast<char>(std::tolower(character));
            });
            if (extension == ".hdr")
            {
                m_environmentMaps.push_back(entry.path());
            }
        }

        std::sort(m_environmentMaps.begin(), m_environmentMaps.end());
        MRE_INFO(
            "Found {} HDR environment map(s) in '{}'",
            m_environmentMaps.size(),
            mukki::PathToUtf8(m_assetLibraryRoot));
#else
        MRE_WARN("Asset library directory was not configured at build time");
#endif
    }

    void DrawStatsWindow()
    {
        ImGui::Begin("Stats", nullptr, ImGuiWindowFlags_MenuBar);
        if (ImGui::BeginMenuBar())
        {
            if (ImGui::BeginMenu("View"))
            {
                ImGui::MenuItem("Scenes", nullptr, &m_showScenesWindow);
                ImGui::MenuItem("GI & Lights", nullptr, &m_showGiLightsWindow);
                ImGui::MenuItem("Objects & Physics", nullptr, &m_showObjectsPhysicsWindow);
                ImGui::MenuItem("Volumetrics", nullptr, &m_showVolumetricsWindow);
                ImGui::MenuItem("Terrain", nullptr, &m_showTerrainWindow);
                ImGui::MenuItem("Water", nullptr, &m_showWaterWindow);
                ImGui::MenuItem("PCG", nullptr, &m_showPcgWindow);
                ImGui::MenuItem("Flight", nullptr, &m_showFlightWindow);
                ImGui::MenuItem("G-buffer", nullptr, &m_showGBuffer);
                ImGui::MenuItem("ImGui demo", nullptr, &m_showDemoWindow);
                ImGui::Separator();
                if (ImGui::MenuItem("Reset layout"))
                {
                    m_resetLayoutRequested = true;
                }
                ImGui::EndMenu();
            }
            ImGui::EndMenuBar();
        }

        ImGui::Text("Frame time: %.2f ms", static_cast<double>(m_frameTimeMs));
        ImGui::Text(
            "Draw items: %u / %u (frustum culled)",
            m_renderer->GetVisibleDrawItemCount(),
            m_renderer->GetTotalDrawItemCount());
        ImGui::Text("Grass grid cells: %u", m_renderer->GetGrassGridCellCount());
        ImGui::Text(
            "Camera: %.2f, %.2f, %.2f",
            static_cast<double>(m_camera.GetPosition().x),
            static_cast<double>(m_camera.GetPosition().y),
            static_cast<double>(m_camera.GetPosition().z));
        ImGui::SeparatorText("Controls");
        ImGui::TextUnformatted("WASD/QE move, Shift fast");
        ImGui::TextUnformatted("Mouse looks around");
        ImGui::TextUnformatted("Tab toggles the cursor, Left Alt holds it free");
        ImGui::TextUnformatted("Esc quits");
        ImGui::End();
    }

    void DrawSceneBrowser()
    {
        ImGui::SetNextWindowPos(ImVec2(560.0f, 20.0f), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(340.0f, 0.0f), ImGuiCond_FirstUseEver);
        ImGui::Begin("Scenes");

        ImGui::Text("Loaded: %s", m_scene.name.empty() ? "none" : m_scene.name.c_str());
        if (m_renderer->IsModelLoading())
        {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4{1.0f, 0.8f, 0.2f, 1.0f}, "(loading model...)");
        }

        if (m_sceneFiles.empty())
        {
            ImGui::TextUnformatted("No scene files found.");
            ImGui::TextUnformatted("Add .json scenes to Sandbox/Scenes and reconfigure.");
        }
        else
        {
            const std::size_t selectedIndex = static_cast<std::size_t>(
                std::clamp(m_sceneFileIndex, 0, static_cast<int>(m_sceneFiles.size()) - 1));
            const std::string selectedName = mukki::PathToUtf8(m_sceneFiles[selectedIndex].filename());
            if (ImGui::BeginCombo("Scene", selectedName.c_str()))
            {
                for (std::size_t index = 0; index < m_sceneFiles.size(); ++index)
                {
                    const bool selected = index == selectedIndex;
                    const std::string name = mukki::PathToUtf8(m_sceneFiles[index].filename());
                    if (ImGui::Selectable(name.c_str(), selected))
                    {
                        m_sceneFileIndex = static_cast<int>(index);
                        LoadSceneFromJson(m_sceneFiles[index]);
                    }
                    if (selected)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }

            if (ImGui::Button("Load"))
            {
                LoadSceneFromJson(m_sceneFiles[selectedIndex]);
            }
            ImGui::SameLine();
            if (ImGui::Button("Reload"))
            {
                LoadSceneFromJson(
                    m_sceneSourcePath.empty() ? m_sceneFiles[selectedIndex] : m_sceneSourcePath);
            }
            ImGui::SameLine();
            if (ImGui::Button("Unload scene"))
            {
                ClearFlight();
                m_renderer->ClearScene();
                m_renderer->SetGroundVisible(true);
                m_terrainActive = false;
                m_terrain = mukki::TerrainHeightfield{};
                ClearTerrainPreview();
                ApplyCameraPerspective();
                m_scene = mukki::SceneDescription{};
                m_sceneSourcePath.clear();
                m_physics.ClearBodies();
                m_probeFillTarget = -1;
                m_sceneStatus = "scene unloaded";
            }
        }

        ImGui::SeparatorText("Transform");
        float modelScale = m_renderer->GetModelScale();
        if (ImGui::SliderFloat("Uniform scale", &modelScale, 0.1f, 10.0f, "%.2f"))
        {
            m_renderer->SetModelScale(modelScale);
            // Colliders are fitted at build time; rebuild so they follow the new scale.
            RebuildPhysics();
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Reset"))
        {
            m_renderer->SetModelScale(1.0f);
            RebuildPhysics();
        }

        ImGui::SeparatorText("Meshlets");
        const bool meshletSupported = m_renderer->IsMeshletRenderingSupported();
        bool meshletEnabled = m_renderer->IsMeshletRenderingEnabled();
        if (!meshletSupported)
        {
            ImGui::BeginDisabled();
        }
        if (ImGui::Checkbox("Mesh shader pipeline", &meshletEnabled))
        {
            m_renderer->SetMeshletRenderingEnabled(meshletEnabled);
        }
        if (!meshletSupported)
        {
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::TextUnformatted("(VK_EXT_mesh_shader unavailable)");
        }
        ImGui::Text(
            "Meshlets: %llu   Triangles: %llu",
            static_cast<unsigned long long>(m_renderer->GetMeshletCount()),
            static_cast<unsigned long long>(m_renderer->GetMeshletTriangleCount()));

        bool meshletDebugView = m_renderer->IsMeshletDebugViewEnabled();
        const bool meshletDebugAvailable =
            meshletSupported && m_renderer->IsMeshletRenderingEnabled();
        if (!meshletDebugAvailable)
        {
            ImGui::BeginDisabled();
        }
        if (ImGui::Checkbox("Meshlet debug view", &meshletDebugView))
        {
            m_renderer->SetMeshletDebugView(meshletDebugView);
        }
        if (!meshletDebugAvailable)
        {
            ImGui::EndDisabled();
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Colors each meshlet; culled meshlets are not drawn.");
        }

        ImGui::SeparatorText("Culling");
        bool frustumCulling = m_renderer->IsFrustumCullingEnabled();
        if (ImGui::Checkbox("View frustum culling", &frustumCulling))
        {
            m_renderer->SetFrustumCullingEnabled(frustumCulling);
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Culls raster draw items and shadow cascade casters outside the view.");
        }

        ImGui::Separator();
        ImGui::Text("Objects: %zu   Lights: %zu", m_scene.objects.size(), m_scene.lights.size());
        ImGui::Text("Vertices: %llu", static_cast<unsigned long long>(m_renderer->GetModelVertexCount()));
        ImGui::Text("Triangles: %llu", static_cast<unsigned long long>(m_renderer->GetModelTriangleCount()));

        ImGui::End();
    }

    std::filesystem::path DefaultSceneJsonPath() const
    {
#ifdef MRE_SCENES_DIR
        return std::filesystem::path{MRE_SCENES_DIR} / "demo.scene.json";
#else
        return {};
#endif
    }

    // Compiles the JSON source to bytecode next to the executable, then loads the bytecode.
    bool LoadSceneFromJson(const std::filesystem::path& jsonPath)
    {
        if (!std::filesystem::exists(jsonPath))
        {
            m_sceneStatus = "scene JSON not found: " + mukki::PathToUtf8(jsonPath);
            MRE_WARN("{}", m_sceneStatus);
            return false;
        }

        m_sceneSourcePath = jsonPath;
        m_sceneBinaryDirectory = m_shaderDirectory.parent_path() / "scenes";
        std::error_code directoryError{};
        std::filesystem::create_directories(m_sceneBinaryDirectory, directoryError);
        const std::filesystem::path binaryPath =
            m_sceneBinaryDirectory / (mukki::PathToUtf8(jsonPath.stem()) + ".mres");

        std::string error{};
        mukki::SceneDescription authored{};
        if (!mukki::SceneJson::Load(jsonPath, authored, error))
        {
            m_sceneStatus = "JSON: " + error;
            MRE_ERROR("{} (scene: {})", m_sceneStatus, mukki::PathToUtf8(jsonPath));
            return false;
        }

        // Validate the decorations block against its catalog and embed the program source.
        if (!mukki::PrepareSceneDecorations(authored, error))
        {
            m_sceneStatus = "decorations: " + error;
            MRE_ERROR("{} (scene: {})", m_sceneStatus, mukki::PathToUtf8(jsonPath));
            return false;
        }

        // The JSON is the authoring format; the engine only ever loads the compiled bytecode.
        if (!mukki::SceneBinary::Write(binaryPath, authored, error))
        {
            m_sceneStatus = "compile: " + error;
            MRE_ERROR("{}", m_sceneStatus);
            return false;
        }

        mukki::SceneDescription loaded{};
        if (!mukki::SceneBinary::Read(binaryPath, loaded, error))
        {
            m_sceneStatus = "bytecode: " + error;
            MRE_ERROR("{}", m_sceneStatus);
            return false;
        }

        m_scene = std::move(loaded);
        m_selectedLight = 0;
        m_selectedObject = 0;
        m_probeFillTarget = -1;
        m_terrainActive = m_scene.terrain.enabled;
        m_terrainSettings = m_scene.terrain.settings;
        if (!m_renderer->LoadScene(m_scene))
        {
            m_sceneStatus = "the renderer failed to load the scene";
            return false;
        }
        m_renderer->SetGroundVisible(!m_scene.terrain.enabled);

        m_terrain = mukki::TerrainHeightfield{};
        if (const mukki::TerrainHeightfield* terrain = m_renderer->GetSceneTerrain())
        {
            m_terrain = *terrain;
            m_terrainPreviewDirty = true;
            char terrainStatus[256];
            std::snprintf(
                terrainStatus,
                sizeof(terrainStatus),
                "scene terrain: %ux%u, %.1f m peak, generated in %.2f s",
                m_terrain.resolution,
                m_terrain.resolution,
                static_cast<double>(m_terrain.stats.maxHeightMeters),
                m_terrain.stats.generationSeconds);
            m_terrainStatus = terrainStatus;
        }
        else
        {
            ClearTerrainPreview();
            m_terrainPreviewDirty = false;
            m_terrainStatus.clear();
        }

        if (m_scene.terrain.enabled)
        {
            ApplyTerrainGiDefaults();
        }

        // Apply the authored animation settings (clip, autoplay, loop, speed, start time).
        for (std::size_t index = 0; index < m_scene.objects.size(); ++index)
        {
            const mukki::SceneAnimation& animation = m_scene.objects[index].animation;
            if (animation.clip.empty())
            {
                continue;
            }
            m_renderer->SetAnimationClip(index, animation.clip);
            m_renderer->SetAnimationSpeed(index, animation.speed);
            m_renderer->SetAnimationLoop(index, animation.loop);
            m_renderer->SetAnimationTime(index, animation.startTime);
            m_renderer->SetAnimationPlaying(index, animation.autoplay);
        }

        mukki::PhysicsSettings physicsSettings = m_physics.GetSettings();
        physicsSettings.gravity = m_scene.physics.gravity;
        physicsSettings.stepHz = m_scene.physics.stepHz;
        physicsSettings.subSteps = m_scene.physics.subSteps;
        m_physics.SetSettings(physicsSettings);
        ApplySceneEnvironment();
        ResetFloorFromSceneBounds();
        RebuildPhysics();
        PrepareFlight();
        ApplySceneAudio();
        ApplyCameraPerspective();
        if (m_scene.terrain.enabled && !m_flightEnabled)
        {
            FrameTerrain();
        }

        m_sceneLightsDirty = false;
        m_sceneStatus = "loaded '" + m_scene.name + "' (" + std::to_string(m_scene.objects.size()) +
                        " objects, " + std::to_string(m_scene.lights.size()) + " lights, " +
                        std::to_string(m_physics.GetBodyCount()) + " bodies" +
                        (m_scene.terrain.enabled ? ", terrain" : "") + ")";
        MRE_INFO("{}", m_sceneStatus);

        // The scene's embedded decoration grammar seeds the PCG editor and runs the pipeline.
        if (m_scene.decorations.enabled)
        {
            PrimePcgFromScene();
        }
        return true;
    }

    std::string SceneOutputStem() const
    {
        return m_sceneSourcePath.empty() ? std::string{"demo.scene"}
                                         : mukki::PathToUtf8(m_sceneSourcePath.stem());
    }

    void SaveSceneJson()
    {
        if (m_sceneBinaryDirectory.empty())
        {
            m_sceneBinaryDirectory = m_shaderDirectory.parent_path() / "scenes";
        }
        std::error_code directoryError{};
        std::filesystem::create_directories(m_sceneBinaryDirectory, directoryError);
        const std::filesystem::path path = m_sceneBinaryDirectory / (SceneOutputStem() + ".json");

        std::string error{};
        if (mukki::SceneJson::Save(path, m_scene, error))
        {
            m_sceneStatus = "saved " + mukki::PathToUtf8(path);
        }
        else
        {
            m_sceneStatus = error;
            MRE_ERROR("{}", error);
        }
    }

    void CompileSceneBinary()
    {
        if (m_sceneBinaryDirectory.empty())
        {
            m_sceneBinaryDirectory = m_shaderDirectory.parent_path() / "scenes";
        }
        std::error_code directoryError{};
        std::filesystem::create_directories(m_sceneBinaryDirectory, directoryError);
        const std::filesystem::path path = m_sceneBinaryDirectory / (SceneOutputStem() + ".mres");

        std::string error{};
        if (mukki::SceneBinary::Write(path, m_scene, error))
        {
            m_sceneStatus = "compiled " + mukki::PathToUtf8(path);
        }
        else
        {
            m_sceneStatus = error;
            MRE_ERROR("{}", error);
        }
    }

    void ApplySceneLights()
    {
        std::vector<mukki::Light> lights{};
        lights.reserve(m_scene.lights.size());
        for (const mukki::SceneLight& sceneLight : m_scene.lights)
        {
            lights.push_back(sceneLight.light);
        }
        m_renderer->SetLights(lights);
    }

    // Imports KHR_lights_punctual fixtures from a standalone glTF model into the scene light list
    // (replacing fixtures from an earlier model load) and pushes the result to the renderer.
    void ApplyImportedModelLights()
    {
        const std::vector<mukki::Light>& imported = m_renderer->GetModelLights();
        if (imported.empty())
        {
            return;
        }
        const auto isImported = [](const mukki::SceneLight& light) {
            return light.name.rfind("glTF light ", 0) == 0;
        };
        m_scene.lights.erase(
            std::remove_if(m_scene.lights.begin(), m_scene.lights.end(), isImported),
            m_scene.lights.end());
        for (std::size_t index = 0; index < imported.size(); ++index)
        {
            mukki::SceneLight sceneLight{};
            sceneLight.name = "glTF light " + std::to_string(index);
            sceneLight.light = imported[index];
            m_scene.lights.push_back(sceneLight);
        }
        ApplySceneLights();
    }

    void ApplySceneProbes()
    {
        std::vector<mukki::GiProbe> probes{};
        probes.reserve(m_scene.probes.size());
        for (const mukki::SceneProbe& sceneProbe : m_scene.probes)
        {
            if (!sceneProbe.enabled)
            {
                continue;
            }

            mukki::GiProbe probe{};
            probe.position = sceneProbe.position;
            probe.radius = std::max(0.05f, sceneProbe.radius);
            probes.push_back(probe);
        }
        m_renderer->SetGiProbes(probes);
    }

    std::uint32_t FindBodyHandleForObject(std::size_t objectIndex) const
    {
        for (const mukki::CollisionBody& body : m_physics.GetBodies())
        {
            if (body.handle != 0 && body.objectIndex == static_cast<std::uint32_t>(objectIndex))
            {
                return body.handle;
            }
        }
        return 0;
    }

    // Recreates the default static floor collider from the adjustable floor settings. Only the
    // ground body is touched so dynamic bodies keep simulating while the floor is edited.
    void UpdateFloorBody()
    {
        if (!m_physics.IsInitialized())
        {
            return;
        }

        if (m_groundBody != 0)
        {
            m_physics.DestroyBody(m_groundBody);
            m_groundBody = 0;
        }
        if (!m_floor.enabled)
        {
            return;
        }

        mukki::BodyDesc ground{};
        ground.type = mukki::BodyType::Static;
        ground.position = glm::vec3{
            m_floor.center.x,
            m_floor.topY - m_floor.thickness * 0.5f,
            m_floor.center.y};
        ground.collider.shape = mukki::ColliderShapeType::Box;
        ground.collider.halfExtents = glm::vec3{
            std::max(m_floor.halfExtentX, 0.5f),
            std::max(m_floor.thickness * 0.5f, 0.05f),
            std::max(m_floor.halfExtentZ, 0.5f)};
        ground.collider.friction = 0.8f;
        m_groundBody = m_physics.CreateBody(ground);
    }

    // Fits the floor defaults to the loaded scene footprint (top surface at the scene minimum Y).
    void ResetFloorFromSceneBounds()
    {
        // A scene terrain replaces the built-in floor unless its collision is disabled.
        m_floor.enabled = !(m_scene.terrain.enabled && m_scene.terrain.collision);
        m_floor.topY = 0.0f;
        m_floor.center = glm::vec2{0.0f};
        m_floor.halfExtentX = 50.0f;
        m_floor.halfExtentZ = 50.0f;
        m_floor.thickness = 1.0f;

        glm::vec3 boundsMin{0.0f};
        glm::vec3 boundsMax{0.0f};
        if (m_renderer != nullptr && m_renderer->GetSceneBounds(boundsMin, boundsMax))
        {
            const glm::vec3 extent = glm::max(boundsMax - boundsMin, glm::vec3{0.0f});
            m_floor.topY = boundsMin.y;
            m_floor.center = glm::vec2{
                (boundsMin.x + boundsMax.x) * 0.5f,
                (boundsMin.z + boundsMax.z) * 0.5f};
            m_floor.halfExtentX = std::max(extent.x * 0.5f + 1.0f, 10.0f);
            m_floor.halfExtentZ = std::max(extent.z * 0.5f + 1.0f, 10.0f);
        }
    }

    // Recreates every collider from the current scene description. Runs after scene loads and on
    // demand from the physics UI; resets dynamic body poses.
    void RebuildPhysics()
    {
        if (!m_physics.IsInitialized() || m_renderer == nullptr)
        {
            return;
        }

        m_physics.ClearBodies();
        m_groundBody = 0;
        UpdateFloorBody();

        // The authored terrain becomes a static Box3D heightfield collider. Dynamic bodies dropped
        // onto it settle on the rendered triangles because the grid layout and winding match
        // BuildTerrainModel.
        if (m_scene.terrain.enabled && m_scene.terrain.collision)
        {
            if (const mukki::TerrainHeightfield* terrain = m_renderer->GetSceneTerrain();
                terrain != nullptr && !terrain->Empty())
            {
                auto heightfield = std::make_shared<mukki::HeightfieldCollider>();
                heightfield->countX = terrain->SideVertices();
                heightfield->countZ = heightfield->countX;
                const float modelScale = std::max(m_renderer->GetModelScale(), 0.001f);
                heightfield->cellSize = glm::vec3{
                    terrain->cellSizeMeters * modelScale,
                    modelScale,
                    terrain->cellSizeMeters * modelScale};
                heightfield->heights = terrain->heights;

                mukki::BodyDesc terrainBody{};
                terrainBody.type = mukki::BodyType::Static;
                terrainBody.objectIndex = mukki::kNoSceneObject;
                terrainBody.position = glm::vec3{
                    -0.5f * static_cast<float>(heightfield->countX - 1u) * heightfield->cellSize.x,
                    0.0f,
                    -0.5f * static_cast<float>(heightfield->countZ - 1u) * heightfield->cellSize.z};
                terrainBody.collider.shape = mukki::ColliderShapeType::Heightfield;
                terrainBody.collider.heightfield = heightfield;
                terrainBody.collider.friction = m_scene.terrain.friction;
                if (m_physics.CreateBody(terrainBody) == 0)
                {
                    MRE_WARN("Failed to create the terrain heightfield collider");
                }
            }
            else
            {
                MRE_WARN("Scene terrain collision is enabled but no heightfield was generated");
            }
        }

        const std::size_t objectCount =
            std::min(m_scene.objects.size(), m_renderer->GetSceneObjectCount());
        for (std::size_t index = 0; index < objectCount; ++index)
        {
            const mukki::SceneObject& object = m_scene.objects[index];
            if (object.physics.body == mukki::ScenePhysicsBody::None)
            {
                continue;
            }

            glm::vec3 fittedMin{0.0f};
            glm::vec3 fittedMax{0.0f};
            if (!m_renderer->GetSceneObjectFittedBounds(index, fittedMin, fittedMax))
            {
                continue;
            }

            const glm::vec3 fittedCenter = (fittedMin + fittedMax) * 0.5f;
            const glm::vec3 fittedHalfExtents =
                glm::max((fittedMax - fittedMin) * 0.5f, glm::vec3{0.01f});
            const glm::quat rotation = mukki::BuildObjectRotation(object);

            mukki::BodyDesc desc{};
            desc.type = object.physics.body == mukki::ScenePhysicsBody::Dynamic
                            ? mukki::BodyType::Dynamic
                            : mukki::BodyType::Static;
            desc.objectIndex = static_cast<std::uint32_t>(index);
            desc.position = object.position;
            desc.rotation = rotation;
            desc.collider.density = object.physics.density;
            desc.collider.friction = object.physics.friction;
            desc.collider.restitution = object.physics.restitution;
            // The auto fitted model is not necessarily centred on the authored object position;
            // keep the difference as a body local offset so colliders track the visuals.
            desc.collider.offset =
                glm::inverse(rotation) * (fittedCenter - object.position) + object.physics.offset;

            const bool authoredExtents = object.physics.halfExtents.x > 0.0f &&
                                         object.physics.halfExtents.y > 0.0f &&
                                         object.physics.halfExtents.z > 0.0f;

            switch (object.physics.shape)
            {
            case mukki::ScenePhysicsShape::Box:
                desc.collider.shape = mukki::ColliderShapeType::Box;
                desc.collider.halfExtents = authoredExtents ? object.physics.halfExtents
                                                            : fittedHalfExtents;
                break;
            case mukki::ScenePhysicsShape::Sphere:
                desc.collider.shape = mukki::ColliderShapeType::Sphere;
                desc.collider.radius = object.physics.radius > 0.0f
                                           ? object.physics.radius
                                           : std::max(
                                                 fittedHalfExtents.x,
                                                 std::max(fittedHalfExtents.y, fittedHalfExtents.z));
                break;
            case mukki::ScenePhysicsShape::Capsule:
                desc.collider.shape = mukki::ColliderShapeType::Capsule;
                desc.collider.radius = object.physics.radius > 0.0f
                                           ? object.physics.radius
                                           : std::max(fittedHalfExtents.x, fittedHalfExtents.z);
                desc.collider.height = object.physics.height > 0.0f
                                           ? object.physics.height
                                           : std::max(
                                                 fittedHalfExtents.y * 2.0f,
                                                 desc.collider.radius * 2.0f + 0.05f);
                break;
            }

            if (m_physics.CreateBody(desc) == 0)
            {
                MRE_WARN("Failed to create a physics body for scene object '{}'", object.name);
            }
        }
    }

    // Post-step transform sync: dynamic bodies drive the scene objects and the renderer.
    void SyncDynamicBodies()
    {
        for (const mukki::CollisionBody& body : m_physics.GetBodies())
        {
            if (body.handle == 0 || body.type != mukki::BodyType::Dynamic ||
                body.objectIndex >= m_scene.objects.size())
            {
                continue;
            }

            glm::vec3 position{0.0f};
            glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
            if (!m_physics.GetBodyTransform(body.handle, position, rotation))
            {
                continue;
            }

            mukki::SceneObject& object = m_scene.objects[body.objectIndex];
            object.position = position;
            object.rotation = mukki::ExtractObjectRotationEuler(rotation);

            if (body.objectIndex < m_renderer->GetSceneObjectCount())
            {
                m_renderer->UpdateSceneObjectTransform(
                    body.objectIndex,
                    mukki::BuildObjectTransform(object));
            }
        }
    }

    std::filesystem::path ResolveSceneAssetPath(const std::filesystem::path& path) const
    {
        if (path.empty() || path.is_absolute() || m_scene.assetRoot.empty())
        {
            return path;
        }
        return m_scene.assetRoot / path;
    }

    // Applies the optional scene authored environment and cloud settings. Absent blocks leave the
    // renderer's current settings alone, so --env and UI edits survive older scenes.
    void ApplySceneEnvironment()
    {
        if (m_renderer == nullptr)
        {
            return;
        }
        if (m_scene.hasEnvironment)
        {
            mukki::EnvironmentSettings environment = m_renderer->GetEnvironmentSettings();
            environment.environmentMap = ResolveSceneAssetPath(m_scene.environment.map);
            environment.intensity = m_scene.environment.intensity;
            m_renderer->SetEnvironmentSettings(environment);
        }
        if (m_scene.hasClouds)
        {
            m_renderer->SetCloudSettings(m_scene.clouds);
        }
    }

    void ApplyCameraPerspective()
    {
        const float aspect = GetWindow().GetAspectRatio();
        if (m_flightEnabled)
        {
            m_camera.SetPerspective(
                glm::radians(70.0f),
                aspect,
                kFlightNearPlane,
                kFlightFarPlane);
        }
        else if (m_terrainActive && !m_terrain.Empty())
        {
            const float modelScale = m_renderer != nullptr ? m_renderer->GetModelScale() : 1.0f;
            const float farPlane =
                std::max(2000.0f, m_terrain.settings.sizeMeters * modelScale * 3.0f);
            m_camera.SetPerspective(glm::radians(60.0f), aspect, 0.5f, farPlane);
        }
        else
        {
            m_camera.SetPerspective(1.0471975512f, aspect, 0.1f, 1000.0f);
        }
    }

    std::filesystem::path ResolveSceneAsset(const std::string& path) const
    {
        std::filesystem::path asset = mukki::PathFromUtf8(path);
        if (asset.is_absolute())
        {
            return asset;
        }
        return m_scene.assetRoot / asset;
    }

    void InitAudio()
    {
        mukki::AudioSettings settings{};
        settings.backend = m_audioOff ? mukki::AudioBackend::Null : mukki::AudioBackend::Auto;
        settings.maxVoices = 64;
        if (!m_audio.Init(settings))
        {
            MRE_WARN("Failed to initialize audio; running silent");
            return;
        }
        m_previousListenerPosition = m_camera.GetPosition();
    }

    void ApplySceneAudio()
    {
        // Tear down the previous scene's audio so re-loads don't leak clips or voices.
        m_audio.StopAll(0.0f);
        m_audio.ReleaseClip(m_musicClip);
        m_audio.ReleaseClip(m_ambienceClip);
        m_audio.ReleaseClip(m_jetClip);
        for (const mukki::AudioClipHandle clip : m_sceneAudioClips)
        {
            m_audio.ReleaseClip(clip);
        }
        m_sceneAudioClips.clear();
        m_musicClip = mukki::kInvalidAudioClip;
        m_ambienceClip = mukki::kInvalidAudioClip;
        m_jetClip = mukki::kInvalidAudioClip;
        m_jetVoice = mukki::kInvalidAudioVoice;
        m_jetAudioPrepared = false;
        m_jetLoop = true;
        m_jetEngineRunning = false;
        m_jetVolumeDb = 0.0f;

        if (!m_audio.IsInitialized() || !m_scene.hasAudio || !m_scene.audio.enabled)
        {
            return;
        }

        m_audio.SetGroupVolumeDb(mukki::AudioGroup::Master, m_scene.audio.masterVolumeDb);

        if (!m_scene.audio.music.clip.empty())
        {
            mukki::AudioClipDesc desc{};
            desc.path = ResolveSceneAsset(m_scene.audio.music.clip);
            desc.stream = true;
            desc.loop = m_scene.audio.music.loop;
            desc.group = mukki::AudioGroup::Music;
            m_musicClip = m_audio.LoadClip(desc);
            if (m_musicClip != mukki::kInvalidAudioClip)
            {
                mukki::AudioVoiceDesc voice{};
                voice.clip = m_musicClip;
                voice.group = mukki::AudioGroup::Music;
                voice.spatialized = false;
                voice.loop = m_scene.audio.music.loop;
                voice.volumeDb = m_scene.audio.music.volumeDb;
                m_audio.Play(voice);
            }
        }

        if (!m_scene.audio.ambience.clip.empty())
        {
            mukki::AudioClipDesc desc{};
            desc.path = ResolveSceneAsset(m_scene.audio.ambience.clip);
            desc.stream = true;
            desc.loop = m_scene.audio.ambience.loop;
            desc.group = mukki::AudioGroup::Ambient;
            m_ambienceClip = m_audio.LoadClip(desc);
            if (m_ambienceClip != mukki::kInvalidAudioClip)
            {
                mukki::AudioVoiceDesc voice{};
                voice.clip = m_ambienceClip;
                voice.group = mukki::AudioGroup::Ambient;
                voice.spatialized = false;
                voice.loop = m_scene.audio.ambience.loop;
                voice.volumeDb = m_scene.audio.ambience.volumeDb;
                m_audio.Play(voice);
            }
        }

        for (std::size_t index = 0; index < m_scene.objects.size(); ++index)
        {
            const mukki::SceneAudio& audio = m_scene.objects[index].audio;
            if (audio.clip.empty())
            {
                continue;
            }

            mukki::AudioClipDesc desc{};
            desc.path = ResolveSceneAsset(audio.clip);
            desc.stream = audio.loop;
            desc.loop = audio.loop;
            desc.group = mukki::AudioGroup::Sfx;

            const bool isPlane = static_cast<int>(index) == m_flightPlayerObjectIndex;
            bool loop = audio.loop;
            mukki::AudioClipHandle clip = mukki::kInvalidAudioClip;
            if (!isPlane || std::filesystem::exists(desc.path))
            {
                clip = m_audio.LoadClip(desc);
            }
            if (clip == mukki::kInvalidAudioClip && isPlane)
            {
                // No authored jet asset: synthesize a loop so the demo still has engine audio.
                const mukki::AudioSettings settings = m_audio.GetSettings();
                const std::vector<float> samples =
                    BuildProceduralJetLoop(settings.sampleRate, settings.channels);
                desc.path.clear();
                clip = m_audio.CreateClip(desc, samples, settings.channels, settings.sampleRate);
                loop = true;
            }
            if (clip == mukki::kInvalidAudioClip)
            {
                continue;
            }
            m_sceneAudioClips.push_back(clip);

            if (isPlane)
            {
                m_jetClip = clip;
                m_jetLoop = loop;
                m_jetVolumeDb = audio.volumeDb;
                m_jetAudioPrepared = true;
                continue;
            }

            if (audio.autoplay)
            {
                mukki::AudioVoiceDesc voice{};
                voice.clip = clip;
                voice.group = mukki::AudioGroup::Sfx;
                voice.spatialized = audio.spatialized;
                voice.loop = audio.loop;
                voice.volumeDb = audio.volumeDb;
                voice.pitch = audio.pitch;
                voice.minDistanceMeters = audio.minDistanceMeters;
                voice.maxDistanceMeters = audio.maxDistanceMeters;
                voice.position = m_scene.objects[index].position;
                m_audio.Play(voice);
            }
        }
    }

    void UpdateAudio(float deltaTime)
    {
        if (!m_audio.IsInitialized())
        {
            return;
        }

        const glm::vec3 position = m_camera.GetPosition();
        const glm::vec3 velocity =
            deltaTime > 1.0e-4f ? (position - m_previousListenerPosition) / deltaTime : glm::vec3{0.0f};
        m_previousListenerPosition = position;

        mukki::AudioListener listener{};
        listener.position = position;
        listener.forward = m_camera.GetForward();
        listener.up = m_camera.GetUp();
        listener.velocity = velocity;
        m_audio.SetListener(listener);

        UpdateJetAudio();
        m_audio.Update(deltaTime);
    }

    // ---- ECS flight/fighter session -------------------------------------------------------
    void ClearFlightWorld()
    {
        m_flightEnabled = false;
        m_flightWorldReady = false;
        m_flightPlayer = mukki::kInvalidEntity;
        m_flightPlayerObjectIndex = -1;
        m_flightSystems = mukki::flight::FlightSystemSet{};
        m_flightScheduler.reset();
        m_flightWorld.reset();
        m_jetExhaustPrepared = false;
    }

    mukki::flight::FlightHudData FlightHud() const
    {
        if (!m_flightWorldReady || m_flightWorld == nullptr)
        {
            return {};
        }
        return mukki::flight::ReadFlightHud(*m_flightWorld, m_flightPlayer);
    }

    // Requests an ECS-side reset. FlightRespawn handles crash/respawn while playing; GameFlow handles
    // a full in-place round restart when the round is over (or when forced here).
    void ResetPlane()
    {
        if (!m_flightWorldReady || m_flightWorld == nullptr)
        {
            return;
        }
        m_flightWorld->Get<mukki::flight::RoundState>(m_flightPlayer).gameOver = true;
        auto& state = m_flightWorld->Get<mukki::flight::FlightInputState>(m_flightPlayer);
        state.resetRequested = true;
        state.boostHeld = false;
        state.stickX = 0.0f;
        state.stickY = 0.0f;

        mukki::FrameContext frame{*m_flightWorld, 0.0f};
        if (m_flightScheduler != nullptr && m_flightScheduler->Execute(frame) &&
            m_flightSystems.renderExtract != nullptr)
        {
            ApplyFlightSnapshot(m_flightSystems.renderExtract->GetSnapshot());
        }
        if (m_flightWorldReady && m_flightWorld->Has<mukki::flight::ChaseCamera>(m_flightPlayer))
        {
            m_flightWorld->Get<mukki::flight::ChaseCamera>(m_flightPlayer).valid = false;
        }
    }

    void SetFlightEnabled(bool enabled)
    {
        if (enabled && (!m_flightWorldReady || m_flightWorld == nullptr))
        {
            m_sceneStatus = "flight mode needs a 'playerPlane' object in the scene";
            return;
        }

        m_flightEnabled = enabled;
        if (enabled)
        {
            ResetPlane();
            // The fighter template takes place entirely in the sky: hide the renderer's built-in
            // ground plane while flying and keep the larger shadow cull extent for the airspace.
            m_renderer->SetGroundVisible(false);
            m_renderer->SetGroundPlaneExtent(9000.0f);
        }
        else
        {
            m_sceneAdapter.DespawnDynamicInstances();
            m_renderer->SetGroundVisible(!m_scene.terrain.enabled);
            m_renderer->SetGroundPlaneExtent(10.0f);
        }
        ApplyCameraPerspective();
    }

    void ApplyFlightSnapshot(const mukki::RenderSnapshot& snapshot)
    {
        m_sceneAdapter.Sync(snapshot);
        mukki::DebugLines lines{};
        for (const mukki::RenderLine& line : snapshot.lines)
        {
            lines.AddLine(line.from, line.to, line.color);
        }
        m_renderer->SetGameplayDebugLines(std::move(lines));
    }

    void PrepareFlightExhaust()
    {
        m_jetExhaustPrepared = false;
        if (m_flightPlayerObjectIndex < 0 || m_renderer == nullptr)
        {
            return;
        }

        // Exhaust frame: local +Z points along the model's tail (-X end, which the scene's
        // modelRotation aligns with the controller's backward direction).
        glm::mat4 basis{1.0f};
        basis[0] = glm::vec4{0.0f, 0.0f, 1.0f, 0.0f};
        basis[1] = glm::vec4{0.0f, 1.0f, 0.0f, 0.0f};
        basis[2] = glm::vec4{-1.0f, 0.0f, 0.0f, 0.0f};
        m_jetExhaustBasis = basis;

        glm::vec3 localMin{0.0f};
        glm::vec3 localMax{0.0f};
        if (m_renderer->GetSceneObjectLocalBounds(
                static_cast<std::size_t>(m_flightPlayerObjectIndex), localMin, localMax))
        {
            m_jetExhaustNozzle = glm::vec3{
                (localMin.z + localMax.z) * 0.5f,
                (localMin.y + localMax.y) * 0.5f,
                -localMin.x};
        }
        m_jetExhaustPrepared = true;
    }

    void PrepareFlight()
    {
        ClearFlightWorld();
        if (m_renderer == nullptr || m_scene.playerPlane.empty())
        {
            return;
        }

        mukki::SceneComponentRegistry registry{};
        mukki::RegisterEngineSceneComponents(registry);
        mukki::flight::RegisterFlightSceneComponents(registry);

        auto world = std::make_unique<mukki::World>();
        mukki::SceneLoadResult loaded{};
        std::string error{};
        if (!mukki::SceneLoader::Load(m_scene, *world, registry, loaded, error))
        {
            MRE_WARN("Flight ECS scene load failed: {}", error);
            m_sceneStatus = "flight ECS: " + error;
            return;
        }
        if (!mukki::IsValid(loaded.playerEntity))
        {
            return;
        }

        // A scene with no terrain and no static world bodies is sky-only: there is no visible
        // ground to crash into, so give aircraft a far-below play-space floor instead.
        bool hasWorldCollision = m_scene.terrain.enabled;
        for (const mukki::SceneObject& object : m_scene.objects)
        {
            if (object.physics.body == mukki::ScenePhysicsBody::Static)
            {
                hasWorldCollision = true;
                break;
            }
        }
        const float flightGroundY = hasWorldCollision ? m_floor.topY : -1000000.0f;

        mukki::Entity player = mukki::kInvalidEntity;
        if (!mukki::flight::PrepareFlightScene(
                m_scene, loaded, *world, &m_modelAssetInfo, m_renderer->GetModelScale(), flightGroundY,
                player, error))
        {
            MRE_WARN("Flight scene preparation failed: {}", error);
            m_sceneStatus = "flight ECS: " + error;
            return;
        }

        auto scheduler = std::make_unique<mukki::Scheduler>(*world);
        const mukki::flight::FlightSystemSet systems = mukki::flight::AddFlightSystems(
            *scheduler, &m_modelAssetInfo, m_renderer->GetModelScale());
        if (!scheduler->Build())
        {
            MRE_ERROR("Flight scheduler build failed: {}", scheduler->GetLastBuildError());
            m_sceneStatus = "flight ECS: " + scheduler->GetLastBuildError();
            return;
        }

        m_flightWorld = std::move(world);
        m_flightScheduler = std::move(scheduler);
        m_flightSystems = systems;
        m_flightPlayer = player;
        m_flightWorldReady = true;
        m_flightPlayerObjectIndex = static_cast<int>(loaded.playerObjectIndex);
        m_sceneAdapter.Reset(*m_renderer, m_renderer->GetSceneObjectCount());
        m_sceneAdapter.SetSceneObjectControlled(
            static_cast<std::uint64_t>(loaded.playerObjectIndex) + 1u, true);
        PrepareFlightExhaust();
        SetFlightEnabled(true);
        MRE_INFO("Flight ECS world prepared for '{}'", m_scene.playerPlane);
    }

    void ClearFlight()
    {
        m_sceneAdapter.DespawnDynamicInstances();
        ClearFlightWorld();
        if (m_renderer != nullptr)
        {
            m_renderer->SetGroundPlaneExtent(10.0f);
            m_renderer->SetGroundVisible(!m_scene.terrain.enabled);
            m_renderer->SetGameplayDebugLines(mukki::DebugLines{});
        }
        m_flightEnabled = false;
        ApplyCameraPerspective();
    }

    // Temporary UI adapter: keep the ECS player start pose aligned with editor object edits.
    void SyncSceneObjectToFlightEcs(std::size_t objectIndex, const mukki::SceneObject& object)
    {
        if (!m_flightWorldReady || m_flightWorld == nullptr ||
            static_cast<int>(objectIndex) != m_flightPlayerObjectIndex)
        {
            return;
        }
        mukki::LocalTransform& local = m_flightWorld->Get<mukki::LocalTransform>(m_flightPlayer);
        local.position = object.position;
        local.rotation = mukki::BuildObjectRotation(object);
        local.scale = object.scale;
        local.modelRotation = mukki::BuildRotation(object.modelRotation);
        m_flightWorld->Get<mukki::WorldTransform>(m_flightPlayer).matrix = local.ToMatrix();
        auto& aircraft = m_flightWorld->Get<mukki::flight::Aircraft>(m_flightPlayer);
        aircraft.startPosition = local.position;
        aircraft.startOrientation = glm::normalize(local.rotation);
    }

    void UpdateJetExhaust()
    {
        mukki::JetExhaustSettings exhaust{};
        if (m_flightEnabled && m_jetExhaustEnabled && m_jetExhaustPrepared && m_flightWorldReady)
        {
            const auto& local = m_flightWorld->Get<mukki::LocalTransform>(m_flightPlayer);
            const auto& aircraft = m_flightWorld->Get<mukki::flight::Aircraft>(m_flightPlayer);
            const auto& crash = m_flightWorld->Get<mukki::flight::CrashState>(m_flightPlayer);
            const auto& round = m_flightWorld->Get<mukki::flight::RoundState>(m_flightPlayer);
            if (!crash.crashed && !round.gameOver)
            {
                exhaust.enabled = true;
                exhaust.transform =
                    glm::translate(glm::mat4{1.0f}, local.position) *
                    glm::mat4_cast(local.rotation) *
                    glm::mat4_cast(local.modelRotation) *
                    m_jetExhaustBasis;
                exhaust.nozzleOffset = m_jetExhaustNozzle + m_jetExhaustOffset;
                const bool boosting = aircraft.boosting;
                exhaust.throttle = std::clamp(aircraft.throttle + (boosting ? 0.35f : 0.0f), 0.0f, 1.0f);
                exhaust.lengthMeters = m_jetExhaustLength * (boosting ? 1.6f : 1.0f);
                exhaust.radiusMeters = m_jetExhaustRadius * (boosting ? 1.2f : 1.0f);
                exhaust.intensity = m_jetExhaustIntensity * (boosting ? 1.5f : 1.0f);
                exhaust.coreColor = m_jetExhaustColor;
                exhaust.outerColorScale = 0.25f;
            }
        }
        if (m_renderer != nullptr)
        {
            m_renderer->SetJetExhaust(exhaust);
        }
    }

    void UpdateJetAudio()
    {
        if (!m_jetAudioPrepared || m_jetClip == mukki::kInvalidAudioClip)
        {
            return;
        }

        bool shouldRun = false;
        glm::vec3 planePosition{0.0f};
        glm::vec3 planeVelocity{0.0f};
        float throttle = 0.0f;
        if (m_flightWorldReady && m_flightWorld != nullptr)
        {
            const auto& local = m_flightWorld->Get<mukki::LocalTransform>(m_flightPlayer);
            const auto& aircraft = m_flightWorld->Get<mukki::flight::Aircraft>(m_flightPlayer);
            const auto& crash = m_flightWorld->Get<mukki::flight::CrashState>(m_flightPlayer);
            const auto& round = m_flightWorld->Get<mukki::flight::RoundState>(m_flightPlayer);
            planePosition = local.position;
            planeVelocity = mukki::flight::Forward(local.rotation) * aircraft.speed;
            throttle = std::clamp(aircraft.throttle + (aircraft.boosting ? 0.35f : 0.0f), 0.0f, 1.0f);
            shouldRun = m_flightEnabled && !crash.crashed && !round.gameOver;
        }

        if (shouldRun && !m_jetEngineRunning)
        {
            mukki::AudioVoiceDesc desc{};
            desc.clip = m_jetClip;
            desc.group = mukki::AudioGroup::Sfx;
            desc.spatialized = true;
            desc.loop = m_jetLoop;
            desc.volumeDb = m_jetLoop ? -26.0f : m_jetVolumeDb;
            desc.pitch = m_jetLoop ? 0.6f : 1.0f;
            desc.minDistanceMeters = 5.0f;
            desc.maxDistanceMeters = 400.0f;
            desc.position = planePosition;
            m_jetVoice = m_audio.Play(desc);
            m_jetEngineRunning = true;
        }
        else if (!shouldRun)
        {
            if (m_jetVoice != mukki::kInvalidAudioVoice)
            {
                m_audio.Stop(m_jetVoice, 0.25f);
                m_jetVoice = mukki::kInvalidAudioVoice;
            }
            m_jetEngineRunning = false;
        }

        if (m_jetVoice != mukki::kInvalidAudioVoice)
        {
            m_audio.SetVoiceTransform(m_jetVoice, planePosition, planeVelocity);
            if (m_jetLoop)
            {
                m_audio.SetVoiceVolumeDb(m_jetVoice, -26.0f + throttle * 26.0f);
                m_audio.SetVoicePitch(m_jetVoice, 0.6f + throttle * 0.9f);
            }
        }
    }

    void UpdateFlight(
        float deltaTime,
        const mukki::Input& input,
        const mukki::Keybinds& keybinds,
        bool lookEnabled)
    {
        if (!m_flightWorldReady || m_flightWorld == nullptr)
        {
            return;
        }

        mukki::flight::FlightInputState& state =
            m_flightWorld->Get<mukki::flight::FlightInputState>(m_flightPlayer);
        state.mouseDelta = input.GetState().mouseDelta;
        state.lookEnabled = lookEnabled;
        state.yawAxis = keybinds.GetAxis("flight.yawLeft", "flight.yawRight");
        state.throttleAxis = keybinds.GetAxis("flight.throttleDown", "flight.throttleUp");
        state.fireHeld = keybinds.IsActionDown("flight.fire");
        state.boostHeld = keybinds.IsActionDown("flight.boost");
        state.resetRequested = keybinds.IsActionPressed("flight.reset");
        state.mouseGain = m_flightMouseGain;
        state.stickReturn = m_flightStickReturn;

        m_flightWorld->Get<mukki::flight::ChaseCamera>(m_flightPlayer).cameraDistance =
            m_flightCameraDistance;

        mukki::FrameContext frame{*m_flightWorld, deltaTime};
        if (!m_flightScheduler->Execute(frame))
        {
            MRE_ERROR("Flight scheduler execute failed: {}", m_flightScheduler->GetLastBuildError());
            return;
        }
        if (m_flightSystems.renderExtract != nullptr)
        {
            ApplyFlightSnapshot(m_flightSystems.renderExtract->GetSnapshot());
        }

        const auto& chase = m_flightWorld->Get<mukki::flight::ChaseCamera>(m_flightPlayer);
        if (chase.valid)
        {
            m_camera.SetView(chase.position, chase.forward, chase.up);
        }
    }

    void DrawDockspace()
    {
        // Passthru keeps the central node transparent so the rendered scene shows through the
        // empty dock space instead of the host window background.
        const ImGuiID dockspaceId =
            ImGui::DockSpaceOverViewport(0, nullptr, ImGuiDockNodeFlags_PassthruCentralNode);
        if (!m_layoutInitialized)
        {
            if (m_hasSavedLayout || BuildDefaultLayout(dockspaceId))
            {
                m_layoutInitialized = true;
            }
        }
        if (m_resetLayoutRequested && BuildDefaultLayout(dockspaceId))
        {
            m_resetLayoutRequested = false;
        }
    }

    // Typed tab groups: Stats/Scenes/G-buffer on the left, the lighting/objects/volumetrics
    // editors tabbed together on the right.
    // Returns false when the viewport has no usable size yet (e.g. the window is still minimized),
    // so the caller retries on a later frame instead of asserting inside DockBuilder.
    bool BuildDefaultLayout(ImGuiID dockspaceId)
    {
        ImVec2 size = ImGui::GetMainViewport()->WorkSize;
        if (size.x <= 0.0f || size.y <= 0.0f)
        {
            size = ImGui::GetIO().DisplaySize;
        }
        if (size.x <= 0.0f || size.y <= 0.0f)
        {
            return false;
        }

        ImGui::DockBuilderRemoveNode(dockspaceId);
        ImGui::DockBuilderAddNode(
            dockspaceId,
            static_cast<ImGuiDockNodeFlags>(
                ImGuiDockNodeFlags_DockSpace | ImGuiDockNodeFlags_PassthruCentralNode));
        ImGui::DockBuilderSetNodeSize(dockspaceId, size);

        ImGuiID leftNode = 0;
        ImGuiID mainNode = 0;
        ImGui::DockBuilderSplitNode(dockspaceId, ImGuiDir_Left, 0.28f, &leftNode, &mainNode);

        ImGui::DockBuilderDockWindow("Stats", leftNode);
        ImGui::DockBuilderDockWindow("Scenes", leftNode);
        ImGui::DockBuilderDockWindow("G-buffer", leftNode);
        ImGui::DockBuilderDockWindow("GI & Lights", mainNode);
        ImGui::DockBuilderDockWindow("Objects & Physics", mainNode);
        ImGui::DockBuilderDockWindow("Volumetrics", mainNode);
        ImGui::DockBuilderDockWindow("Terrain", mainNode);
        ImGui::DockBuilderDockWindow("Water", mainNode);
        ImGui::DockBuilderDockWindow("PCG", mainNode);
        ImGui::DockBuilderDockWindow("Flight", mainNode);
        ImGui::DockBuilderFinish(dockspaceId);
        return true;
    }

    void DrawGiLightsWindow()
    {
        ImGui::Begin("GI & Lights", &m_showGiLightsWindow);

        ImGui::Text(
            "Lights: %zu in scene, %u in renderer",
            m_scene.lights.size(),
            m_renderer->GetLightCount());

        bool debugClusters = m_renderer->IsClusterDebugViewEnabled();
        if (ImGui::Checkbox("Visualize cluster light counts", &debugClusters))
        {
            m_renderer->SetClusterDebugView(debugClusters);
        }
        bool showLightGizmos = m_renderer->AreLightGizmosEnabled();
        if (ImGui::Checkbox("Show light gizmos", &showLightGizmos))
        {
            m_renderer->SetGizmoView(showLightGizmos, m_renderer->AreProbeGizmosEnabled());
        }

        ImGui::SeparatorText("Lights");
        if (ImGui::BeginChild("##light_list", ImVec2(0.0f, 110.0f), ImGuiChildFlags_Borders))
        {
            for (std::size_t index = 0; index < m_scene.lights.size(); ++index)
            {
                const mukki::SceneLight& sceneLight = m_scene.lights[index];
                char label[192];
                std::snprintf(
                    label,
                    sizeof(label),
                    "%s (%s)",
                    sceneLight.name.c_str(),
                    LightTypeLabel(sceneLight.light.type));
                if (ImGui::Selectable(label, m_selectedLight == static_cast<int>(index)))
                {
                    m_selectedLight = static_cast<int>(index);
                }
            }
        }
        ImGui::EndChild();

        if (ImGui::Button("Add light"))
        {
            mukki::SceneLight sceneLight{};
            sceneLight.name = "Light " + std::to_string(m_scene.lights.size());
            sceneLight.light.type = mukki::LightType::Point;
            sceneLight.light.position = glm::vec3{0.0f, 2.0f, 0.0f};
            sceneLight.light.range = 5.0f;
            sceneLight.light.intensity = 1.0f;
            m_scene.lights.push_back(sceneLight);
            m_selectedLight = static_cast<int>(m_scene.lights.size()) - 1;
            m_sceneLightsDirty = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Remove light") && !m_scene.lights.empty())
        {
            const std::size_t index = static_cast<std::size_t>(
                std::clamp(m_selectedLight, 0, static_cast<int>(m_scene.lights.size()) - 1));
            m_scene.lights.erase(m_scene.lights.begin() + static_cast<std::ptrdiff_t>(index));
            m_selectedLight = std::min(m_selectedLight, static_cast<int>(m_scene.lights.size()) - 1);
            m_sceneLightsDirty = true;
        }

        if (m_selectedLight >= 0 && m_selectedLight < static_cast<int>(m_scene.lights.size()))
        {
            DrawLightEditor(m_scene.lights[static_cast<std::size_t>(m_selectedLight)]);
        }

        if (m_sceneLightsDirty)
        {
            ApplySceneLights();
            m_sceneLightsDirty = false;
        }

        DrawShadowSettings();
        DrawGiSettings();
        DrawReflectionSettings();
        DrawSubsurfaceSettings();

        ImGui::End();
    }

    void DrawObjectsPhysicsWindow()
    {
        ImGui::Begin("Objects & Physics", &m_showObjectsPhysicsWindow);

        ImGui::Text("Scene: %s", m_scene.name.empty() ? "(none)" : m_scene.name.c_str());
        ImGui::Text(
            "Objects: %zu   Lights: %zu",
            m_scene.objects.size(),
            m_scene.lights.size());
        if (!m_sceneStatus.empty())
        {
            ImGui::TextWrapped("%s", m_sceneStatus.c_str());
        }

        if (ImGui::Button("Reload JSON -> bytecode"))
        {
            LoadSceneFromJson(
                m_sceneSourcePath.empty() ? DefaultSceneJsonPath() : m_sceneSourcePath);
        }
        ImGui::SameLine();
        if (ImGui::Button("Save JSON"))
        {
            SaveSceneJson();
        }
        ImGui::SameLine();
        if (ImGui::Button("Compile bytecode"))
        {
            CompileSceneBinary();
        }

        ImGui::Checkbox("Show G-buffer window", &m_showGBuffer);
        ImGui::SetItemTooltip(
            "Shows the G-buffer debug tab (albedo, normals, position, motion vectors) in the\n"
            "Stats/Scenes group.");

        ImGui::SeparatorText("Objects");
        if (ImGui::BeginChild("##object_list", ImVec2(0.0f, 90.0f), ImGuiChildFlags_Borders))
        {
            for (std::size_t index = 0; index < m_scene.objects.size(); ++index)
            {
                const mukki::SceneObject& object = m_scene.objects[index];
                char label[256];
                std::snprintf(
                    label,
                    sizeof(label),
                    "%s (%s)",
                    object.name.c_str(),
                    object.modelPath.c_str());
                if (ImGui::Selectable(label, m_selectedObject == static_cast<int>(index)))
                {
                    m_selectedObject = static_cast<int>(index);
                }
            }
        }
        ImGui::EndChild();

        if (m_selectedObject >= 0 && m_selectedObject < static_cast<int>(m_scene.objects.size()))
        {
            DrawObjectEditor(m_scene.objects[static_cast<std::size_t>(m_selectedObject)]);
        }

        DrawProbeSection();

        bool showProbeGizmos = m_renderer->AreProbeGizmosEnabled();
        if (ImGui::Checkbox("Show probe gizmos", &showProbeGizmos))
        {
            m_renderer->SetGizmoView(m_renderer->AreLightGizmosEnabled(), showProbeGizmos);
        }

        DrawPhysicsSettings();

        ImGui::End();
    }

    void DrawVolumetricsWindow()
    {
        ImGui::Begin("Volumetrics", &m_showVolumetricsWindow);
        DrawEnvironmentSettings();
        DrawCloudSettings();
        ImGui::End();
    }

    // Ray traced GI and reflections use a camera-relative ray budget. The default (40 m) is tuned
    // for object-scale scenes; landscapes need a larger radius so terrain bounce and contact
    // occlusion reach the hills around the camera. The UI slider still owns the final value.
    void ApplyTerrainGiDefaults()
    {
        if (m_renderer == nullptr || m_terrain.Empty())
        {
            return;
        }

        mukki::GiSettings gi = m_renderer->GetGiSettings();
        gi.maxDistance = std::clamp(m_terrain.settings.sizeMeters * 0.02f, 40.0f, 200.0f);
        m_renderer->SetGiSettings(gi);

        mukki::ReflectionSettings reflections = m_renderer->GetReflectionSettings();
        reflections.maxDistance = std::max(reflections.maxDistance, gi.maxDistance);
        m_renderer->SetReflectionSettings(reflections);
    }

    void BeginTerrainGeneration()
    {
        if (m_terrainFuture.valid())
        {
            return;
        }

        const mukki::TerrainSettings settings = m_terrainSettings;
        m_terrainStatus = "generating terrain...";
        m_terrainFuture = m_jobSystem.Submit([settings]() { return mukki::GenerateTerrain(settings); });
    }

    void PollTerrainGeneration()
    {
        ReleaseRetiredTerrainTextures();
        if (!m_terrainFuture.valid())
        {
            return;
        }
        if (m_terrainFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        {
            return;
        }

        mukki::TerrainHeightfield heightfield{};
        try
        {
            heightfield = m_terrainFuture.get();
        }
        catch (const std::exception& exception)
        {
            m_terrainStatus = std::string{"terrain generation failed: "} + exception.what();
            MRE_ERROR("{}", m_terrainStatus);
            return;
        }
        m_terrain = std::move(heightfield);
        if (m_renderer == nullptr || m_device == nullptr)
        {
            return;
        }

        mukki::TerrainLodModel terrain = mukki::BuildTerrainLodModel(m_terrain);
        if (!m_renderer->LoadGeneratedTerrain("terrain", std::move(terrain)))
        {
            m_terrainStatus = "failed to upload the generated terrain";
            MRE_ERROR("{}", m_terrainStatus);
            return;
        }

        // The terrain replaces the scene geometry; keep the lights but drop the stale objects so
        // the editors and physics do not address objects that no longer exist.
        ClearFlight();
        m_scene.objects.clear();
        m_scene.playerPlane.clear();
        m_scene.probes.clear();
        m_scene.terrain = mukki::SceneTerrain{};
        m_scene.name = "PCG Terrain";
        m_sceneStatus = "procedural terrain";
        m_selectedObject = 0;
        m_probeFillTarget = -1;
        m_floor = FloorSettings{};
        RebuildPhysics();

        m_renderer->SetModelScale(1.0f);
        m_renderer->SetGroundVisible(false);
        m_renderer->RebuildGrass(m_terrain);
        m_terrainActive = true;
        UpdateTerrainPreviewTexture();
        m_terrainPreviewDirty = false;
        FrameTerrain();
        ApplyTerrainGiDefaults();

        char status[256];
        if (m_terrain.settings.lod.enabled)
        {
            const std::uint32_t chunkCells =
                std::max(m_terrain.settings.lod.chunkCells, 8u);
            const std::uint32_t chunkSide =
                (m_terrain.resolution + chunkCells - 1u) / chunkCells;
            std::snprintf(
                status,
                sizeof(status),
                "generated %ux%u grid (%u vertices), %u chunks x %u LODs in %.2f s",
                m_terrain.resolution,
                m_terrain.resolution,
                m_terrain.VertexCount(),
                chunkSide * chunkSide,
                m_terrain.settings.lod.lodCount,
                m_terrain.stats.generationSeconds);
        }
        else
        {
            std::snprintf(
                status,
                sizeof(status),
                "generated %ux%u grid (%u vertices) in %.2f s",
                m_terrain.resolution,
                m_terrain.resolution,
                m_terrain.VertexCount(),
                m_terrain.stats.generationSeconds);
        }
        m_terrainStatus = status;
        MRE_INFO("{}", m_terrainStatus);

        // The standalone terrain replaces the scene geometry; keep the scene's decoration block
        // running so the landscape stays dressed.
        if (m_scene.decorations.enabled && !m_pcgProgramText.empty())
        {
            RunPcgDecorations();
        }
    }

    void RemoveTerrain()
    {
        if (m_renderer == nullptr)
        {
            return;
        }

        m_renderer->UnloadModel();
        m_renderer->SetGroundVisible(true);
        m_terrainActive = false;
        m_terrain = mukki::TerrainHeightfield{};
        ClearTerrainPreview();
        ApplyCameraPerspective();
        RebuildPhysics();
        m_scene.name.clear();
        m_terrainStatus = "terrain removed";
        m_sceneStatus = "terrain removed";
    }

    void UpdateTerrainPreviewTexture()
    {
        if (m_device == nullptr || m_terrain.Empty())
        {
            return;
        }

        const std::vector<std::uint8_t> pixels = mukki::BuildTerrainPreview(m_terrain);
        if (pixels.empty())
        {
            return;
        }

        const std::uint32_t side = m_terrain.SideVertices();
        const mukki::rhi::TextureDesc desc{
            side,
            side,
            mukki::rhi::Format::R8G8B8A8Srgb,
            mukki::rhi::TextureUsage::Sampled,
            pixels.data(),
            pixels.size()};
        std::unique_ptr<mukki::rhi::Texture> texture = m_device->CreateTexture(desc);
        if (texture == nullptr)
        {
            return;
        }

        ClearTerrainPreview();
        m_terrainPreviewTexture = std::move(texture);
        m_terrainPreviewId = m_ui.AddTexture(*m_terrainPreviewTexture);
    }

    void ClearTerrainPreview()
    {
        if (m_terrainPreviewTexture != nullptr)
        {
            m_retiredTerrainTextures.push_back(
                RetiredTerrainTexture{std::move(m_terrainPreviewTexture), m_terrainPreviewId, m_frameCount});
            m_terrainPreviewId = 0;
        }
    }

    // The preview texture's ImGui descriptor must outlive the frames that referenced it.
    void ReleaseRetiredTerrainTextures()
    {
        const int grace = (m_device != nullptr
                               ? static_cast<int>(m_device->GetFramesInFlight())
                               : 2) +
                          2;
        for (std::size_t index = 0; index < m_retiredTerrainTextures.size();)
        {
            if (m_frameCount - m_retiredTerrainTextures[index].frame >= grace)
            {
                m_ui.RemoveTexture(m_retiredTerrainTextures[index].id);
                m_retiredTerrainTextures.erase(
                    m_retiredTerrainTextures.begin() + static_cast<std::ptrdiff_t>(index));
            }
            else
            {
                ++index;
            }
        }
    }

    void ReleaseTerrainTextures()
    {
        if (m_terrainPreviewId != 0)
        {
            m_ui.RemoveTexture(m_terrainPreviewId);
            m_terrainPreviewId = 0;
        }
        m_terrainPreviewTexture.reset();
        for (const RetiredTerrainTexture& retired : m_retiredTerrainTextures)
        {
            m_ui.RemoveTexture(retired.id);
        }
        m_retiredTerrainTextures.clear();
    }

    void FrameTerrain()
    {
        if (m_terrain.Empty())
        {
            return;
        }

        const float modelScale = m_renderer != nullptr ? m_renderer->GetModelScale() : 1.0f;
        const float size = m_terrain.settings.sizeMeters * modelScale;
        const float peak = m_terrain.stats.maxHeightMeters * modelScale;
        const float farPlane = std::max(2000.0f, size * 3.0f);
        m_camera.SetPerspective(glm::radians(60.0f), GetWindow().GetAspectRatio(), 0.5f, farPlane);

        const float distance = std::max(size * 0.75f, 240.0f);
        const glm::vec3 position{size * 0.15f, peak + size * 0.22f, distance};
        const glm::vec3 target{0.0f, peak * 0.3f, 0.0f};
        m_camera.SetView(position, glm::normalize(target - position), glm::vec3{0.0f, 1.0f, 0.0f});
        m_controller.SyncFromCamera(m_camera);
    }

    // ---------------------------------------------------------------- PCG decorations

    // Outcome of one decoration run: the patch graph, the instances (or the error) and the
    // render-ready models.
    struct PcgRunOutcome
    {
        mukki::PcgTerrainGraph graph{};
        mukki::PcgDecorationResult result{};
        mukki::PcgDecorationModels models{};
        std::string error{};
    };

    // Seeds the PCG editor from the loaded scene's embedded decoration grammar. The renderer has
    // already applied the scene's own decorations; the window re-runs replace them.
    void PrimePcgFromScene()
    {
        m_pcgProgramText = m_scene.decorations.programSource;
        m_pcgCatalogPath = mukki::PathToUtf8(m_scene.decorations.catalogPath);
        m_pcgSeed = m_scene.decorations.seed;
        m_pcgBudgets = m_scene.decorations.budgets;
        m_pcgStatus.clear();
    }

    // Parses and validates the editor state on the main thread (fast); the graph build and the
    // rewrite run happen on the JobSystem.
    void RunPcgDecorations()
    {
        if (m_pcgFuture.valid())
        {
            m_pcgStatus = "decorations are already running";
            return;
        }
        if (m_terrain.Empty())
        {
            m_pcgStatus = "no terrain to decorate; load a terrain scene or generate one first";
            return;
        }

        mukki::PcgCatalog catalog{};
        mukki::PcgAst ast{};
        std::string error{};
        if (!mukki::LoadPcgCatalog(mukki::PathFromUtf8(m_pcgCatalogPath), catalog, error) ||
            !mukki::ParsePcgProgram(m_pcgProgramText, ast, error) ||
            !mukki::ValidatePcgProgram(ast, catalog, error))
        {
            m_pcgStatus = error;
            return;
        }

        m_pcgRuleEnabled.resize(ast.rules.size(), true);
        const mukki::TerrainHeightfield heightfield = m_terrain;
        const std::uint64_t seed = m_pcgSeed;
        const mukki::PcgDecorationBudgets budgets = m_pcgBudgets;
        const std::vector<bool> enabledRules = m_pcgRuleEnabled;
        m_pcgStatus = "running decorations...";
        m_pcgFuture = m_jobSystem.Submit(
            [ast = std::move(ast),
             catalog = std::move(catalog),
             heightfield = std::move(heightfield),
             seed,
             budgets,
             enabledRules = std::move(enabledRules)]() mutable {
                // The per-rule toggles filter the program (already validated above).
                ast.rules.erase(
                    std::remove_if(
                        ast.rules.begin(),
                        ast.rules.end(),
                        [&enabledRules, &ast](const mukki::PcgRule& rule) {
                            const std::size_t index = static_cast<std::size_t>(&rule - ast.rules.data());
                            return !enabledRules[index];
                        }),
                    ast.rules.end());

                const mukki::PcgTerrainGraph graph =
                    mukki::BuildTerrainGraph(heightfield, mukki::PcgQuadtreeSettings{});
                mukki::PcgDecorationSettings settings{};
                settings.seed = seed;
                settings.budgets = budgets;

                PcgRunOutcome outcome{};
                outcome.graph = graph;
                if (!mukki::RunPcgDecorations(
                        ast,
                        catalog,
                        graph,
                        heightfield,
                        settings,
                        outcome.result,
                        outcome.error))
                {
                    outcome.result = mukki::PcgDecorationResult{};
                    return outcome;
                }

                // Build the render-ready models (props + merged groundcover batches) so the
                // renderer can apply them when the run completes.
                if (!mukki::BuildDecorationModels(
                        outcome.result.instances,
                        catalog,
                        mukki::DeferredRenderer::kMaxDecorationProps,
                        mukki::DeferredRenderer::kMaxDecorationBatches,
                        mukki::DeferredRenderer::kDecorationCellMeters,
                        outcome.models,
                        outcome.error))
                {
                    outcome.result = mukki::PcgDecorationResult{};
                    return outcome;
                }
                return outcome;
            });
    }

    void PollPcgDecorations()
    {
        if (!m_pcgFuture.valid())
        {
            return;
        }
        if (m_pcgFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        {
            return;
        }

        PcgRunOutcome outcome = m_pcgFuture.get();
        if (!outcome.error.empty())
        {
            m_pcgStatus = outcome.error;
            m_pcgOutcome = std::move(outcome);
            return;
        }

        char status[256];
        std::snprintf(
            status,
            sizeof(status),
            "%llu instances in %.2f s (%llu rewrites, %llu hosts without a rule%s)",
            static_cast<unsigned long long>(outcome.result.stats.totalInstances),
            outcome.result.stats.seconds,
            static_cast<unsigned long long>(outcome.result.stats.rewrites),
            static_cast<unsigned long long>(outcome.result.stats.hostsWithoutRule),
            outcome.result.stats.budgetExhausted ? ", budgets exhausted" : "");
        m_pcgStatus = status;
        m_pcgOutcome = std::move(outcome);
        UpdatePcgDebugLines();

        // Replace the rendered decoration set with the run's models.
        if (m_renderer != nullptr)
        {
            m_renderer->ApplyDecorations(m_pcgOutcome->models);
        }
        if (m_renderer != nullptr && !m_pcgOutcome->models.warning.empty())
        {
            MRE_WARN("PCG: {}", m_pcgOutcome->models.warning);
        }
    }

    // Rebuilds the PCG gizmos (instance markers and patch borders) from the last run.
    void UpdatePcgDebugLines()
    {
        mukki::DebugLines lines{};
        if (m_renderer == nullptr || !m_pcgOutcome.has_value())
        {
            m_renderer->SetPcgDebugLines(std::move(lines));
            return;
        }

        const PcgRunOutcome& outcome = *m_pcgOutcome;
        if (m_showPcgBorders)
        {
            constexpr std::uint32_t kMaxBorderLines = 8192u;
            const std::size_t stride = std::max<std::size_t>(
                1u,
                (outcome.graph.boundaries.size() + kMaxBorderLines - 1u) / kMaxBorderLines);
            for (std::size_t index = 0; index < outcome.graph.boundaries.size(); index += stride)
            {
                const mukki::PcgBoundary& boundary = outcome.graph.boundaries[index];
                float heightA = 0.0f;
                float heightB = 0.0f;
                mukki::SampleTerrainHeight(m_terrain, boundary.from, heightA);
                mukki::SampleTerrainHeight(m_terrain, boundary.to, heightB);
                lines.AddLine(
                    glm::vec3{boundary.from.x, heightA + 2.0f, boundary.from.y},
                    glm::vec3{boundary.to.x, heightB + 2.0f, boundary.to.y},
                    glm::vec4{0.35f, 0.65f, 1.0f, 1.0f});
            }
        }

        if (m_showPcgMarkers)
        {
            constexpr std::uint32_t kMaxInstanceMarkers = 8192u;
            const std::vector<mukki::DecorationInstance>& instances =
                outcome.result.instances;
            const std::size_t stride = std::max<std::size_t>(
                1u,
                (instances.size() + kMaxInstanceMarkers - 1u) / kMaxInstanceMarkers);
            const glm::vec4 palette[4]{
                {0.3f, 0.9f, 0.4f, 1.0f},
                {0.9f, 0.75f, 0.3f, 1.0f},
                {0.9f, 0.9f, 0.9f, 1.0f},
                {0.4f, 0.6f, 0.9f, 1.0f}};
            for (std::size_t index = 0; index < instances.size(); index += stride)
            {
                const mukki::DecorationInstance& instance = instances[index];
                const glm::vec4 color = palette[instance.ruleIndex % 4u];
                lines.AddCross(instance.position, 0.75f, color);
            }
        }
        m_renderer->SetPcgDebugLines(std::move(lines));
    }

    void DrawPcgWindow()
    {
        ImGui::Begin("PCG", &m_showPcgWindow);

        ImGui::TextWrapped(
            "Host-centric graph grammar over the adaptive quadtree: rules match patch or "
            "boundary hosts, scatter/cluster/asset nodes emit decorations. The scene's "
            "embedded program seeds this editor.");

        if (m_renderer != nullptr && m_renderer->GetSceneDecorations().has_value())
        {
            ImGui::Text(
                "scene decorations: %llu instances",
                static_cast<unsigned long long>(
                    m_renderer->GetSceneDecorations()->stats.totalInstances));
        }

        ImGui::InputText(
            "Catalog",
            m_pcgCatalogPath.data(),
            m_pcgCatalogPath.size() + 1u,
            ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::InputScalar("Seed", ImGuiDataType_U64, &m_pcgSeed);
        ImGui::DragScalar(
            "Max instances",
            ImGuiDataType_U32,
            &m_pcgBudgets.maxInstances,
            1.0f,
            nullptr,
            nullptr,
            "%u");
        ImGui::DragScalar(
            "Max anchors per node",
            ImGuiDataType_U32,
            &m_pcgBudgets.maxAnchorsPerNode,
            1.0f,
            nullptr,
            nullptr,
            "%u");

        ImGui::InputTextMultiline(
            "Program (.pcgg)",
            m_pcgProgramText.data(),
            m_pcgProgramText.size() + 1u,
            ImVec2{-1.0f, 220.0f});

        const bool running = m_pcgFuture.valid();
        if (running)
        {
            ImGui::BeginDisabled();
        }
        if (ImGui::Button("Run decorations"))
        {
            RunPcgDecorations();
        }
        if (running)
        {
            ImGui::EndDisabled();
        }
        if (!m_pcgStatus.empty())
        {
            ImGui::TextWrapped("%s", m_pcgStatus.c_str());
        }

        // Per-rule toggles apply to the next run.
        if (m_pcgOutcome.has_value() && !m_pcgRuleEnabled.empty())
        {
            const mukki::PcgDecorationStats& stats = m_pcgOutcome->result.stats;
            for (std::size_t index = 0; index < stats.rules.size() && index < m_pcgRuleEnabled.size();
                 ++index)
            {
                const mukki::PcgRuleStats& rule = stats.rules[index];
                bool enabled = m_pcgRuleEnabled[index];
                if (ImGui::Checkbox(rule.ruleName.c_str(), &enabled))
                {
                    m_pcgRuleEnabled[index] = enabled;
                }
                ImGui::SameLine();
                ImGui::Text(
                    "applied %llu  emitted %llu",
                    static_cast<unsigned long long>(rule.applications),
                    static_cast<unsigned long long>(rule.instancesEmitted));
            }
        }

        bool markers = m_showPcgMarkers;
        bool borders = m_showPcgBorders;
        if (ImGui::Checkbox("Show instance markers", &markers))
        {
            m_showPcgMarkers = markers;
            UpdatePcgDebugLines();
        }
        if (ImGui::Checkbox("Show patch borders", &borders))
        {
            m_showPcgBorders = borders;
            UpdatePcgDebugLines();
        }
        if (ImGui::Checkbox("Gizmos visible", &m_showPcgGizmosView))
        {
            if (m_renderer != nullptr)
            {
                m_renderer->SetPcgGizmoView(m_showPcgGizmosView);
            }
        }

        ImGui::End();
    }

    // Places the camera in the deepest point of the terrain water volume so the underwater path
    // can be explored without flying blind.
    void DiveCameraUnderwater()
    {
        if (m_renderer == nullptr || m_terrain.Empty() || m_terrain.resolution == 0u)
        {
            return;
        }
        const mukki::WaterSettings& water = m_renderer->GetWaterSettings();
        // Terrain water coordinates are authored in the heightfield's raw world units (the water
        // shader samples the same unscaled heightfield).
        const float level = water.useTerrainWaterLevel
                                ? m_terrain.waterLevelMeters + water.surfaceOffsetMeters
                                : water.levelMeters;
        const std::uint32_t resolution = m_terrain.resolution;
        const std::uint32_t side = resolution + 1u;
        float deepest = level;
        std::uint32_t bestX = 0u;
        std::uint32_t bestZ = 0u;
        for (std::uint32_t z = 0u; z <= resolution; ++z)
        {
            for (std::uint32_t x = 0u; x <= resolution; ++x)
            {
                const float height = m_terrain.heights[static_cast<std::size_t>(z) * side + x];
                if (height < deepest)
                {
                    deepest = height;
                    bestX = x;
                    bestZ = z;
                }
            }
        }
        if (level - deepest < 0.25f)
        {
            m_sceneStatus = "no water depth to dive into";
            return;
        }
        const float size = m_terrain.settings.sizeMeters;
        const float x =
            ((static_cast<float>(bestX) + 0.5f) / static_cast<float>(side) - 0.5f) * size;
        const float z =
            ((static_cast<float>(bestZ) + 0.5f) / static_cast<float>(side) - 0.5f) * size;
        const float eyeHeight = level - std::clamp((level - deepest) * 0.5f, 0.25f, 6.0f);
        m_camera.SetPosition(glm::vec3{x, eyeHeight, z});
        m_controller.SyncFromCamera(m_camera);
    }

    void DrawWaterWindow()
    {
        ImGui::Begin("Water", &m_showWaterWindow);
        if (m_renderer == nullptr)
        {
            ImGui::TextUnformatted("Renderer unavailable");
            ImGui::End();
            return;
        }

        mukki::WaterSettings water = m_renderer->GetWaterSettings();
        bool changed = false;
        if (ImGui::Button("Dive below surface"))
        {
            DiveCameraUnderwater();
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Places the camera in the deepest part of the water volume.");
        }
        ImGui::SameLine();
        ImGui::TextDisabled("Fly below the surface to traverse underwater");
        changed |= ImGui::Checkbox("Enabled", &water.enabled);
        changed |= ImGui::Checkbox("Use terrain water level", &water.useTerrainWaterLevel);
        if (water.useTerrainWaterLevel)
        {
            changed |= ImGui::SliderFloat("Surface offset (m)", &water.surfaceOffsetMeters, 0.0f, 10.0f, "%.2f");
        }
        else
        {
            changed |= ImGui::SliderFloat("Level (m)", &water.levelMeters, -500.0f, 1000.0f, "%.1f");
        }

        ImGui::SeparatorText("Appearance");
        changed |= ImGui::ColorEdit3("Absorption", &water.absorptionColor.x);
        changed |= ImGui::SliderFloat("Scattering density", &water.scatteringDensity, 0.0f, 0.5f, "%.3f");
        changed |= ImGui::ColorEdit3("Scattering", &water.scatteringColor.x);
        changed |= ImGui::SliderFloat("Roughness", &water.roughness, 0.02f, 0.6f, "%.2f");
        changed |= ImGui::SliderFloat("Reflection", &water.reflectionStrength, 0.0f, 2.0f, "%.2f");
        changed |= ImGui::SliderFloat("Refraction", &water.refractionStrength, 0.0f, 2.0f, "%.2f");
        changed |= ImGui::SliderFloat("IOR", &water.ior, 1.0f, 2.0f, "%.3f");
        changed |= ImGui::SliderFloat("Surface opacity", &water.surfaceOpacity, 0.05f, 1.0f, "%.2f");
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Translucency of the top layer; lower lets the scene underneath show through.");
        }

        ImGui::SeparatorText("Underwater volume");
        changed |= ImGui::SliderFloat("Underwater fog", &water.underwaterFogDensity, 0.0f, 3.0f, "%.2f");
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Scales water absorption and in-scattering when the camera is below the surface.");
        }

        ImGui::SeparatorText("Waves");
        changed |= ImGui::Checkbox("Spectral waves (FFT)", &water.spectralWavesEnabled);
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip(
                "Samples a spectral FFT wind-sea height/slope/foam field for near and mid range waves.");
        }
        changed |= ImGui::SliderFloat("Wind direction (deg)", &water.windDirectionDegrees, 0.0f, 360.0f, "%.0f");
        changed |= ImGui::SliderFloat("Wind speed", &water.windSpeed, 0.0f, 10.0f, "%.2f");
        changed |= ImGui::SliderFloat("Wave scale", &water.waveScale, 0.01f, 0.5f, "%.3f");
        changed |= ImGui::SliderFloat("Wave amplitude", &water.waveAmplitude, 0.0f, 1.5f, "%.2f");
        changed |= ImGui::SliderFloat("Choppiness", &water.waveChoppiness, 0.0f, 1.0f, "%.2f");
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip(
                "Gerstner crest sharpening. Higher values compress crests further; waves only crash and form foam past the breaking threshold.");
        }
        changed |= ImGui::SliderFloat("Detail normals", &water.detailNormalStrength, 0.0f, 1.0f, "%.2f");

        ImGui::SeparatorText("Breaking wave foam");
        changed |= ImGui::Checkbox("Foam", &water.foamEnabled);
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Foam only forms once a wave crest crashes (Gerstner crest compression).");
        }
        changed |= ImGui::SliderFloat("Shore foam band (m)", &water.foamThresholdMeters, 0.0f, 5.0f, "%.2f");
        changed |= ImGui::SliderFloat("Foam intensity", &water.foamIntensity, 0.0f, 1.0f, "%.2f");

        ImGui::SeparatorText("Caustics");
        changed |= ImGui::Checkbox("Caustics", &water.causticsEnabled);
        changed |= ImGui::SliderFloat("Caustic strength", &water.causticStrength, 0.0f, 4.0f, "%.2f");
        changed |= ImGui::SliderFloat("Caustic scale", &water.causticScale, 0.1f, 4.0f, "%.2f");
        changed |= ImGui::SliderFloat("Caustic speed", &water.causticSpeed, 0.0f, 4.0f, "%.2f");

        ImGui::SeparatorText("Debug");
        int debugView = static_cast<int>(water.debugView);
        const char* debugItems[] = {"Off", "Normals", "Thickness", "Breaking"};
        if (ImGui::Combo("View", &debugView, debugItems, IM_ARRAYSIZE(debugItems)))
        {
            water.debugView = static_cast<std::uint32_t>(debugView);
            changed = true;
        }

        if (changed)
        {
            m_renderer->SetWaterSettings(water);
        }
        ImGui::End();
    }

    void DrawTerrainWindow()
    {
        ImGui::Begin("Terrain", &m_showTerrainWindow);

        const bool generating = m_terrainFuture.valid();
        ImGui::TextWrapped(
            "Seeded PCG landscape: domain-warped ridged Perlin mountains, FBM greenland, "
            "hydraulic droplet and thermal talus erosion, then biome classification.");
        if (generating)
        {
            ImGui::TextColored(ImVec4{1.0f, 0.8f, 0.2f, 1.0f}, "Generating terrain...");
        }
        if (m_scene.terrain.enabled)
        {
            ImGui::TextDisabled(
                "This scene authors terrain. Generating here replaces the scene with a standalone "
                "landscape; edit the scene JSON to change the authored terrain.");
        }

        ImGui::BeginDisabled(generating);

        ImGui::SeparatorText("World");
        int seed = static_cast<int>(m_terrainSettings.seed);
        if (ImGui::DragInt("Seed", &seed, 1.0f, 0, 999999))
        {
            m_terrainSettings.seed = static_cast<std::uint32_t>(std::max(seed, 0));
        }
        int resolution = static_cast<int>(m_terrainSettings.resolution);
        if (ImGui::SliderInt("Resolution", &resolution, 32, 512))
        {
            m_terrainSettings.resolution = static_cast<std::uint32_t>(std::max(resolution, 8));
        }
        ImGui::SliderFloat("Size (m)", &m_terrainSettings.sizeMeters, 256.0f, 8192.0f, "%.0f");
        ImGui::SliderFloat(
            "Peak height (m)",
            &m_terrainSettings.maxHeightMeters,
            50.0f,
            2000.0f,
            "%.0f");

        if (ImGui::CollapsingHeader("Level of detail", ImGuiTreeNodeFlags_DefaultOpen))
        {
            mukki::TerrainLodSettings& lod = m_terrainSettings.lod;
            ImGui::Checkbox("Chunked LOD", &lod.enabled);
            ImGui::BeginDisabled(!lod.enabled);
            int chunkCells = static_cast<int>(lod.chunkCells);
            if (ImGui::SliderInt("Chunk cells", &chunkCells, 8, 256))
            {
                lod.chunkCells = static_cast<std::uint32_t>(chunkCells);
            }
            int lodCount = static_cast<int>(lod.lodCount);
            if (ImGui::SliderInt("LOD levels", &lodCount, 1, static_cast<int>(mukki::kMaxTerrainLods)))
            {
                lod.lodCount = static_cast<std::uint32_t>(lodCount);
                lod.rayTracingLod = std::min(lod.rayTracingLod, lod.lodCount - 1u);
            }
            ImGui::SliderFloat("LOD 1 distance (m)", &lod.distanceMeters, 50.0f, 8000.0f, "%.0f");
            ImGui::SliderFloat("LOD distance scale", &lod.distanceScale, 1.25f, 4.0f, "%.2f");
            ImGui::SliderFloat("Skirt depth (m)", &lod.skirtDepthMeters, 0.0f, 200.0f, "%.0f");
            ImGui::SameLine();
            ImGui::TextDisabled("0 = auto");
            int rayTracingLod = static_cast<int>(lod.rayTracingLod);
            if (lod.lodCount > 1u)
            {
                if (ImGui::SliderInt(
                        "GI proxy LOD",
                        &rayTracingLod,
                        0,
                        static_cast<int>(lod.lodCount) - 1))
                {
                    lod.rayTracingLod = static_cast<std::uint32_t>(rayTracingLod);
                }
            }
            else
            {
                lod.rayTracingLod = 0u;
                ImGui::TextDisabled("GI proxy LOD: 0 (single level)");
            }
            ImGui::TextDisabled(
                "Chunks use mesh shader culling; the GI/RT proxy stays at a fixed LOD.");
            ImGui::EndDisabled();
        }

        if (ImGui::CollapsingHeader("Mountains & greenland", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::SliderFloat(
                "Continent frequency",
                &m_terrainSettings.continentFrequency,
                0.2f,
                6.0f,
                "%.2f");
            ImGui::SliderFloat(
                "Mountain frequency",
                &m_terrainSettings.mountainFrequency,
                0.5f,
                12.0f,
                "%.2f");
            int octaves = static_cast<int>(m_terrainSettings.octaves);
            if (ImGui::SliderInt("Octaves", &octaves, 1, 10))
            {
                m_terrainSettings.octaves = static_cast<std::uint32_t>(octaves);
            }
            ImGui::SliderFloat("Lacunarity", &m_terrainSettings.lacunarity, 1.5f, 3.0f, "%.2f");
            ImGui::SliderFloat("Persistence", &m_terrainSettings.persistence, 0.2f, 0.8f, "%.2f");
            ImGui::SliderFloat("Ridge sharpness", &m_terrainSettings.ridgeSharpness, 0.5f, 4.0f, "%.2f");
            ImGui::SliderFloat("Mountain coverage", &m_terrainSettings.mountainCoverage, 0.1f, 0.9f, "%.2f");
            ImGui::SliderFloat("Domain warp", &m_terrainSettings.domainWarp, 0.0f, 1.0f, "%.2f");
        }

        if (ImGui::CollapsingHeader("Degradation", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::Checkbox("Hydraulic erosion (droplets)", &m_terrainSettings.hydraulicErosion);
            ImGui::SliderFloat(
                "Droplet density",
                &m_terrainSettings.hydraulicDropletDensity,
                0.0f,
                1.0f,
                "%.2f");
            int lifetime = static_cast<int>(m_terrainSettings.hydraulicLifetime);
            if (ImGui::SliderInt("Droplet lifetime", &lifetime, 5, 60))
            {
                m_terrainSettings.hydraulicLifetime = static_cast<std::uint32_t>(lifetime);
            }
            int brushRadius = static_cast<int>(m_terrainSettings.hydraulicBrushRadius);
            if (ImGui::SliderInt("Erosion brush radius", &brushRadius, 1, 6))
            {
                m_terrainSettings.hydraulicBrushRadius = static_cast<std::uint32_t>(brushRadius);
            }
            ImGui::SliderFloat("Erosion rate", &m_terrainSettings.hydraulicErodeSpeed, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Deposition rate", &m_terrainSettings.hydraulicDepositSpeed, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Sediment capacity", &m_terrainSettings.hydraulicCapacity, 1.0f, 10.0f, "%.2f");
            ImGui::Separator();
            ImGui::Checkbox("Thermal erosion (talus)", &m_terrainSettings.thermalErosion);
            int thermalIterations = static_cast<int>(m_terrainSettings.thermalIterations);
            if (ImGui::SliderInt("Thermal iterations", &thermalIterations, 0, 40))
            {
                m_terrainSettings.thermalIterations = static_cast<std::uint32_t>(thermalIterations);
            }
            ImGui::SliderFloat(
                "Talus angle (deg)",
                &m_terrainSettings.thermalTalusAngleDegrees,
                15.0f,
                60.0f,
                "%.1f");
        }

        if (ImGui::CollapsingHeader("Biomes", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::SliderFloat("Water level", &m_terrainSettings.waterLevel, 0.0f, 0.3f, "%.3f");
            ImGui::SliderFloat("Beach band", &m_terrainSettings.beachBand, 0.0f, 0.1f, "%.3f");
            ImGui::SliderFloat("Tree line", &m_terrainSettings.treeLine, 0.1f, 0.95f, "%.2f");
            ImGui::SliderFloat("Snow line", &m_terrainSettings.snowLine, 0.1f, 0.98f, "%.2f");
            ImGui::SliderFloat("Rock slope", &m_terrainSettings.rockSlope, 0.1f, 0.8f, "%.2f");
            ImGui::SliderFloat("Forest moisture", &m_terrainSettings.forestMoisture, 0.0f, 1.0f, "%.2f");
            ImGui::TextDisabled("Height thresholds are fractions of the peak height.");
        }

        ImGui::Separator();
        if (ImGui::Button("Generate"))
        {
            BeginTerrainGeneration();
        }
        ImGui::SameLine();
        if (ImGui::Button("New seed & generate"))
        {
            ++m_terrainSettings.seed;
            BeginTerrainGeneration();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(m_scene.terrain.enabled);
        if (ImGui::Button("Remove terrain"))
        {
            RemoveTerrain();
        }
        ImGui::EndDisabled();

        ImGui::EndDisabled();

        bool groundVisible = m_renderer->IsGroundVisible();
        if (ImGui::Checkbox("Show ground plane", &groundVisible))
        {
            m_renderer->SetGroundVisible(groundVisible);
        }
        ImGui::SameLine();
        if (ImGui::Button("Frame terrain"))
        {
            FrameTerrain();
        }

        if (!m_terrainStatus.empty())
        {
            ImGui::TextWrapped("%s", m_terrainStatus.c_str());
        }

        if (!m_terrain.Empty())
        {
            ImGui::SeparatorText("Last generation");
            ImGui::Text(
                "Vertices: %u   Triangles: %llu",
                m_terrain.VertexCount(),
                static_cast<unsigned long long>(m_terrain.resolution) * m_terrain.resolution * 2ull);
            ImGui::Text(
                "Time: %.2f s   Droplets: %llu   Thermal passes: %llu",
                m_terrain.stats.generationSeconds,
                static_cast<unsigned long long>(m_terrain.stats.hydraulicDroplets),
                static_cast<unsigned long long>(m_terrain.stats.thermalIterations));
            ImGui::Text(
                "Height: %.1f .. %.1f m (mean %.1f m)",
                static_cast<double>(m_terrain.stats.minHeightMeters),
                static_cast<double>(m_terrain.stats.maxHeightMeters),
                static_cast<double>(m_terrain.stats.meanHeightMeters));
            ImGui::Text("Max slope: %.1f deg", static_cast<double>(m_terrain.stats.maxSlopeDegrees));
            for (std::uint32_t biomeIndex = 0; biomeIndex < mukki::kTerrainBiomeCount; ++biomeIndex)
            {
                ImGui::Text(
                    "%s: %.1f%%",
                    mukki::TerrainBiomeName(static_cast<mukki::TerrainBiome>(biomeIndex)),
                    static_cast<double>(m_terrain.stats.biomeFractions[biomeIndex]) * 100.0);
                if (biomeIndex + 1u < mukki::kTerrainBiomeCount && (biomeIndex % 3u) != 2u)
                {
                    ImGui::SameLine(0.0f, 16.0f);
                }
            }

            if (m_terrainPreviewId != 0)
            {
                ImGui::SeparatorText("Biome preview");
                const float available = ImGui::GetContentRegionAvail().x;
                const float width = std::max(64.0f, std::min(available, 420.0f));
                ImGui::Image(ImTextureRef{m_terrainPreviewId}, ImVec2(width, width));
                ImGui::TextDisabled("Hill-shaded biome albedo (north is up).");
            }
        }

        ImGui::SeparatorText("Procedural grass (mesh shader)");
        mukki::GrassSettings grass = m_renderer->GetGrassSettings();
        bool grassStructuralChanged = false;
        bool grassEnabled = grass.enabled;
        if (ImGui::Checkbox("Enable grass", &grassEnabled))
        {
            grass.enabled = grassEnabled;
            grassStructuralChanged = true;
        }
        ImGui::Text(
            "Streamed grid cells: %u near + %u far",
            m_renderer->GetGrassGridCellCount(),
            m_renderer->GetGrassFarGridCellCount());
        ImGui::TextDisabled("The grid follows the camera; blades are grown per patch in the mesh shader.");

        ImGui::SliderFloat("Patch spacing (m)", &grass.patchSpacingMeters, 1.0f, 12.0f, "%.1f");
        grassStructuralChanged |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SliderFloat("Patch radius (m)", &grass.patchRadiusMeters, 0.5f, 10.0f, "%.1f");
        grassStructuralChanged |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SliderFloat("Blade height (m)", &grass.bladeHeightMeters, 0.1f, 2.0f, "%.2f");
        grassStructuralChanged |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SliderFloat("Slope limit (deg)", &grass.slopeLimitDegrees, 5.0f, 80.0f, "%.0f");
        grassStructuralChanged |= ImGui::IsItemDeactivatedAfterEdit();
        int grassSeed = static_cast<int>(grass.seed);
        if (ImGui::DragInt("Grass seed", &grassSeed, 1.0f, 0, 999999))
        {
            grass.seed = static_cast<std::uint32_t>(std::max(grassSeed, 0));
            grassStructuralChanged |= ImGui::IsItemDeactivatedAfterEdit();
        }

        ImGui::SliderFloat("Blade width (m)", &grass.bladeWidthMeters, 0.005f, 0.12f, "%.3f");
        ImGui::SliderFloat("Cull distance (m)", &grass.endDistanceMeters, 20.0f, 400.0f, "%.0f");
        grassStructuralChanged |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SliderFloat("Far cull distance (m)", &grass.farEndDistanceMeters, 200.0f, 2000.0f, "%.0f");
        grassStructuralChanged |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SliderFloat("Far patch spacing (m)", &grass.farPatchSpacingMeters, 4.0f, 32.0f, "%.0f");
        grassStructuralChanged |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SliderFloat("Far blade width scale", &grass.farWidthScale, 0.5f, 10.0f, "%.1f");
        int farBlades = static_cast<int>(grass.farMaxBladesPerPatch);
        if (ImGui::SliderInt("Far blades per patch", &farBlades, 2, 8))
        {
            grass.farMaxBladesPerPatch = static_cast<std::uint32_t>(std::max(farBlades, 1));
        }
        int clumps = static_cast<int>(grass.clumpsPerPatch);
        if (ImGui::SliderInt("Clumps per patch", &clumps, 1, 8))
        {
            grass.clumpsPerPatch = static_cast<std::uint32_t>(std::max(clumps, 1));
        }
        ImGui::SliderFloat("Clump tightness", &grass.clumpRadiusScale, 0.05f, 1.0f, "%.2f");
        ImGui::SetItemTooltip("Smaller values pull the blades into tighter tufts.");
        ImGui::SliderFloat("LOD start", &grass.lodStartFraction, 0.0f, 0.9f, "%.2f");
        ImGui::SliderFloat("Wind strength", &grass.windStrength, 0.0f, 0.6f, "%.2f");
        ImGui::SliderFloat("Wind speed", &grass.windSpeed, 0.0f, 4.0f, "%.2f");
        ImGui::SliderAngle("Wind direction", &grass.windDirectionRadians, 0.0f, 360.0f);
        ImGui::ColorEdit3("Grass color", &grass.baseColor.x);
        ImGui::SliderFloat("Grass roughness", &grass.roughness, 0.05f, 1.0f, "%.2f");

        m_renderer->SetGrassSettings(grass);
        if (grassStructuralChanged && m_renderer != nullptr && !m_terrain.Empty())
        {
            m_renderer->RebuildGrass(m_terrain);
        }

        ImGui::End();
    }

    void DrawFlightHudOverlay()
    {
        if (!m_flightEnabled || hudIsEmpty())
        {
            return;
        }
        const mukki::flight::FlightHudData hud = FlightHud();
        if (!hud.hasPlayer)
        {
            return;
        }
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(
            ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + 16.0f),
            ImGuiCond_Always,
            ImVec2(0.5f, 0.0f));
        ImGui::SetNextWindowBgAlpha(0.35f);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize |
                                       ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                                       ImGuiWindowFlags_NoInputs;
        ImGui::Begin("##FighterHud", nullptr, flags);
        ImGui::Text(
            "HP %.0f / %.0f   Score %d   Wave %d   Enemies %d",
            static_cast<double>(hud.health),
            static_cast<double>(hud.maxHealth),
            hud.score,
            hud.wave,
            hud.enemiesRemaining);
        if (hud.gameOver)
        {
            ImGui::Text("GAME OVER - Score %d - Press R to restart", hud.score);
        }
        else if (hud.crashed)
        {
            ImGui::TextUnformatted(hud.status.c_str());
        }
        ImGui::End();
    }

    // Projects the aircraft's gun line (position + forward * range) into the current camera view and
    // draws a reticle there. The reticle clamps to the viewport edge when the aim line is off-screen.
    void DrawFlightAimCursor()
    {
        if (!m_flightEnabled || hudIsEmpty())
        {
            return;
        }
        const mukki::flight::RoundState& round =
            m_flightWorld->Get<mukki::flight::RoundState>(m_flightPlayer);
        const mukki::flight::CrashState& crash =
            m_flightWorld->Get<mukki::flight::CrashState>(m_flightPlayer);
        if (round.gameOver || crash.crashed)
        {
            return;
        }

        const mukki::LocalTransform& local = m_flightWorld->Get<mukki::LocalTransform>(m_flightPlayer);
        const glm::vec3 aimPoint =
            local.position + mukki::flight::Forward(local.rotation) * mukki::flight::kGunAimDistanceMeters;
        const glm::vec4 clip = m_camera.GetViewProjectionMatrix() * glm::vec4{aimPoint, 1.0f};
        if (clip.w <= 1.0e-4f)
        {
            return;
        }
        const glm::vec3 ndc{clip.x / clip.w, clip.y / clip.w, clip.z / clip.w};
        if (ndc.z < 0.0f || ndc.z > 1.0f)
        {
            return;
        }

        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const float screenX =
            viewport->Pos.x + (ndc.x * 0.5f + 0.5f) * viewport->Size.x;
        const float screenY =
            viewport->Pos.y + (1.0f - (ndc.y * 0.5f + 0.5f)) * viewport->Size.y;
        const bool offscreen =
            screenX < viewport->Pos.x + kAimCursorMarginPixels ||
            screenX > viewport->Pos.x + viewport->Size.x - kAimCursorMarginPixels ||
            screenY < viewport->Pos.y + kAimCursorMarginPixels ||
            screenY > viewport->Pos.y + viewport->Size.y - kAimCursorMarginPixels;
        const float x = std::clamp(
            screenX,
            viewport->Pos.x + kAimCursorMarginPixels,
            viewport->Pos.x + viewport->Size.x - kAimCursorMarginPixels);
        const float y = std::clamp(
            screenY,
            viewport->Pos.y + kAimCursorMarginPixels,
            viewport->Pos.y + viewport->Size.y - kAimCursorMarginPixels);

        ImDrawList* drawList = ImGui::GetBackgroundDrawList();
        const ImU32 color = offscreen ? IM_COL32(255, 176, 64, 220) : IM_COL32(255, 238, 190, 235);
        const ImVec2 center{x, y};
        drawList->AddCircle(center, 12.0f, color, 32, 2.0f);
        drawList->AddCircle(center, 2.5f, color, 12, 1.5f);
        drawList->AddLine(ImVec2{x - 22.0f, y}, ImVec2{x - 8.0f, y}, color, 2.0f);
        drawList->AddLine(ImVec2{x + 8.0f, y}, ImVec2{x + 22.0f, y}, color, 2.0f);
        drawList->AddLine(ImVec2{x, y - 22.0f}, ImVec2{x, y - 8.0f}, color, 2.0f);
        drawList->AddLine(ImVec2{x, y + 8.0f}, ImVec2{x, y + 22.0f}, color, 2.0f);
    }

    bool hudIsEmpty() const
    {
        return !m_flightWorldReady || m_flightWorld == nullptr || !mukki::IsValid(m_flightPlayer);
    }

    void DrawFlightWindow()
    {
        ImGui::Begin("Flight", &m_showFlightWindow);

        const bool hasPlane = !hudIsEmpty();
        bool enabled = m_flightEnabled;
        if (ImGui::Checkbox("Flight mode (F)", &enabled))
        {
            SetFlightEnabled(enabled);
        }
        if (!hasPlane)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("(author \"playerPlane\" in the scene)");
        }

        const mukki::flight::FlightHudData hud = FlightHud();
        ImGui::Text("Status: %s", hud.status.empty() ? "-" : hud.status.c_str());
        ImGui::Text(
            "Speed: %.0f m/s (%.0f km/h)",
            static_cast<double>(hud.speed),
            static_cast<double>(hud.speed * 3.6f));
        ImGui::Text("Altitude: %.0f m", static_cast<double>(hud.altitude));
        ImGui::Text("Throttle: %.0f %%", static_cast<double>(hud.throttle * 100.0f));
        ImGui::TextUnformatted(hud.boosting ? "Afterburner: ON" : "Afterburner: off");
        ImGui::Text("Bank: %.0f deg", static_cast<double>(glm::degrees(hud.bankRadians)));
        ImGui::Text(
            "Health: %.0f / %.0f  Score: %d  Wave: %d  Enemies: %d  Crashes: %d",
            static_cast<double>(hud.health),
            static_cast<double>(hud.maxHealth),
            hud.score,
            hud.wave,
            hud.enemiesRemaining,
            hud.attempts);

        if (ImGui::Button("Reset / restart round (R)"))
        {
            ResetPlane();
        }
        ImGui::SetItemTooltip("Respawns at the authored start pose; on Game Over restarts the round.");

        ImGui::SeparatorText("Handling");
        if (!hudIsEmpty())
        {
            mukki::flight::Aircraft& aircraft =
                m_flightWorld->Get<mukki::flight::Aircraft>(m_flightPlayer);
            mukki::flight::FlightSettings settings = aircraft.settings;
            bool changed = ImGui::SliderFloat("Max speed (m/s)", &settings.maxSpeed, 120.0f, 500.0f, "%.0f");
            changed |= ImGui::SliderFloat("Pitch rate", &settings.pitchRate, 0.4f, 3.0f, "%.2f");
            changed |= ImGui::SliderFloat("Roll rate", &settings.rollRate, 0.8f, 5.0f, "%.2f");
            changed |= ImGui::SliderFloat("Yaw rate", &settings.yawRate, 0.2f, 2.0f, "%.2f");
            changed |= ImGui::SliderFloat("Auto level", &settings.autoLevelGain, 0.0f, 2.0f, "%.2f");
            changed |= ImGui::SliderFloat("Mouse stick gain", &m_flightMouseGain, 0.001f, 0.02f, "%.3f");
            changed |= ImGui::SliderFloat("Stick return", &m_flightStickReturn, 0.5f, 8.0f, "%.1f");
            if (changed)
            {
                aircraft.settings = settings;
            }
        }

        ImGui::SeparatorText("Camera");
        ImGui::SliderFloat(
            "POV distance (m)",
            &m_flightCameraDistance,
            kMinFlightCameraDistance,
            kMaxFlightCameraDistance,
            "%.1f");
        ImGui::SetItemTooltip(
            "Desired chase distance; the camera is pushed outside the airplane's bounds automatically.");

        ImGui::SeparatorText("Afterburner");
        ImGui::Checkbox("Engine exhaust", &m_jetExhaustEnabled);
        ImGui::SliderFloat("Plume length (m)", &m_jetExhaustLength, 0.2f, 12.0f, "%.1f");
        ImGui::SliderFloat("Plume radius (m)", &m_jetExhaustRadius, 0.02f, 2.0f, "%.2f");
        ImGui::SliderFloat("Plume intensity", &m_jetExhaustIntensity, 0.0f, 5.0f, "%.2f");
        ImGui::ColorEdit3(
            "Plume color",
            &m_jetExhaustColor.x,
            ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float);
        ImGui::DragFloat3("Nozzle nudge", &m_jetExhaustOffset.x, 0.02f, -3.0f, 3.0f);
        ImGui::TextDisabled("Throttle drives the plume; hold Shift for the brighter afterburner plume.");

        ImGui::SeparatorText("Controls");
        ImGui::TextUnformatted("Mouse: pitch / roll (captured cursor)");
        ImGui::TextUnformatted("W/S: throttle, A/D: rudder, Space/LMB: fire, Shift: afterburner");
        ImGui::TextUnformatted("F: toggle flight mode, R: reset / restart, Tab: free cursor");
        ImGui::TextUnformatted("Clear the wave to advance; Game Over restarts with R.");
        ImGui::End();
    }

    void DrawPhysicsSettings()
    {
        ImGui::SeparatorText("Physics (Box3D)");

        mukki::PhysicsSettings settings = m_physics.GetSettings();
        bool changed = ImGui::Checkbox("Physics enabled", &settings.enabled);
        changed |= ImGui::DragFloat3("Gravity", &settings.gravity.x, 0.05f, -100.0f, 100.0f);
        changed |= ImGui::SliderFloat("Step rate (Hz)", &settings.stepHz, 15.0f, 240.0f, "%.0f");
        int subSteps = static_cast<int>(settings.subSteps);
        if (ImGui::SliderInt("Sub-steps", &subSteps, 1, 8))
        {
            settings.subSteps = static_cast<std::uint32_t>(subSteps);
            changed = true;
        }
        if (changed)
        {
            m_physics.SetSettings(settings);
            // Mirror into the scene so Save JSON persists gravity and solver settings.
            m_scene.physics.gravity = settings.gravity;
            m_scene.physics.stepHz = settings.stepHz;
            m_scene.physics.subSteps = settings.subSteps;
        }

        std::size_t staticCount = 0;
        std::size_t dynamicCount = 0;
        std::size_t kinematicCount = 0;
        for (const mukki::CollisionBody& body : m_physics.GetBodies())
        {
            if (body.handle == 0)
            {
                continue;
            }
            switch (body.type)
            {
            case mukki::BodyType::Static:
                ++staticCount;
                break;
            case mukki::BodyType::Dynamic:
                ++dynamicCount;
                break;
            case mukki::BodyType::Kinematic:
                ++kinematicCount;
                break;
            }
        }
        ImGui::Text(
            "Bodies: %zu (static %zu, dynamic %zu, kinematic %zu)",
            m_physics.GetBodyCount(),
            staticCount,
            dynamicCount,
            kinematicCount);
        ImGui::Text(
            "Box3D memory: %.1f KiB",
            static_cast<double>(m_physics.GetByteCount()) / 1024.0);

        ImGui::SeparatorText("Static floor");
        bool floorChanged = ImGui::Checkbox("Floor collider", &m_floor.enabled);
        ImGui::SetItemTooltip(
            "The ground collider dynamic bodies rest on. Disable it to drop them into the void.");
        floorChanged |= ImGui::DragFloat("Floor top (Y)", &m_floor.topY, 0.05f, -1000.0f, 1000.0f, "%.2f");
        floorChanged |= ImGui::DragFloat2("Floor center (XZ)", &m_floor.center.x, 0.1f, -5000.0f, 5000.0f, "%.1f");
        floorChanged |= ImGui::DragFloat("Floor half X", &m_floor.halfExtentX, 0.5f, 0.5f, 10000.0f, "%.1f");
        floorChanged |= ImGui::DragFloat("Floor half Z", &m_floor.halfExtentZ, 0.5f, 0.5f, 10000.0f, "%.1f");
        floorChanged |= ImGui::DragFloat("Floor thickness", &m_floor.thickness, 0.05f, 0.1f, 100.0f, "%.2f");
        ImGui::SameLine();
        if (ImGui::SmallButton("Reset floor"))
        {
            ResetFloorFromSceneBounds();
            floorChanged = true;
        }
        ImGui::SetItemTooltip("Fits the floor to the loaded scene bounds (top surface at the scene minimum Y).");
        if (floorChanged)
        {
            UpdateFloorBody();
        }

        bool showPhysicsGizmos = m_renderer->ArePhysicsGizmosEnabled();
        if (ImGui::Checkbox("Show collision gizmos", &showPhysicsGizmos))
        {
            m_renderer->SetPhysicsGizmoView(showPhysicsGizmos);
        }
        ImGui::SameLine();
        if (ImGui::Button("Rebuild bodies"))
        {
            RebuildPhysics();
            m_sceneStatus = "physics bodies rebuilt";
        }
        ImGui::SetItemTooltip(
            "Recreates every collider from the scene description and resets dynamic body poses.");
        ImGui::TextDisabled("Gravity and step rate are saved with Save JSON; the floor is runtime only.");
    }

    void DrawSubsurfaceSettings()
    {
        ImGui::SeparatorText("Subsurface scattering");

        mukki::DeferredRenderer::SssSettings settings = m_renderer->GetSssSettings();
        bool changed = ImGui::Checkbox("Subsurface scattering", &settings.enabled);
        ImGui::SetItemTooltip(
            "Screen space diffusion of KHR_materials_diffuse_transmission surfaces\n"
            "(thin back-lit materials such as leaves).");

        changed |= ImGui::SliderFloat(
            "Scatter radius (px)",
            &settings.radiusPixels,
            2.0f,
            64.0f,
            "%.0f");
        changed |= ImGui::SliderFloat("Scatter strength", &settings.strength, 0.0f, 4.0f, "%.2f");
        ImGui::SetItemTooltip(
            "Scales the diffused subsurface contribution on top of the sharp term.");

        changed |= ImGui::SliderFloat(
            "Depth tolerance",
            &settings.depthTolerance,
            0.2f,
            8.0f,
            "%.1f");
        ImGui::SetItemTooltip(
            "Blur taps that land farther than this many local pixels in world space are faded\n"
            "so the diffusion does not bleed across depth discontinuities.");

        int iterations = static_cast<int>(settings.iterations);
        if (ImGui::SliderInt("Blur iterations", &iterations, 1, 3))
        {
            settings.iterations = static_cast<std::uint32_t>(iterations);
            changed = true;
        }
        ImGui::SetItemTooltip("Additional ping-pong passes widen the diffusion halo.");

        static const char* kSssDebugViews[] = {"Off", "Blurred SSS", "Sharp source"};
        changed |= ImGui::Combo("SSS debug", &settings.debugView, kSssDebugViews, 3);

        if (changed)
        {
            m_renderer->SetSssSettings(settings);
        }
    }

    void DrawReflectionSettings()
    {
        ImGui::SeparatorText("Ray traced reflections");

        mukki::ReflectionSettings settings = m_renderer->GetReflectionSettings();
        bool changed = ImGui::Checkbox("Reflections", &settings.enabled);
        if (!m_device->IsRayTracingSupported())
        {
            ImGui::SameLine();
            ImGui::TextDisabled("(ray tracing unavailable)");
        }

        changed |= ImGui::SliderFloat(
            "Reflection intensity",
            &settings.intensity,
            0.0f,
            4.0f,
            "%.2f");
        changed |= ImGui::SliderFloat(
            "Reflection max roughness",
            &settings.maxRoughness,
            0.0f,
            1.0f,
            "%.2f");
        changed |= ImGui::SliderFloat(
            "Reflection distance",
            &settings.maxDistance,
            1.0f,
            300.0f,
            "%.0f");
        int samples = static_cast<int>(settings.samples);
        if (ImGui::SliderInt("Reflection samples", &samples, 1, 8))
        {
            settings.samples = static_cast<std::uint32_t>(samples);
            changed = true;
        }
        if (ImGui::SliderFloat(
                "Reflection trace scale",
                &settings.resolutionScale,
                0.25f,
                1.0f,
                "%.2f"))
        {
            changed = true;
        }
        ImGui::SetItemTooltip(
            "Fraction of the swapchain resolution used for the reflection trace.\n"
            "1.0 keeps mirror reflections sharp, lower values trade sharpness for performance.");

        ImGui::SeparatorText("Glass");
        changed |= ImGui::Checkbox("Dispersion", &settings.dispersion);
        int bounces = static_cast<int>(settings.refractionBounces);
        if (ImGui::SliderInt("Refraction bounces", &bounces, 1, 8))
        {
            settings.refractionBounces = static_cast<std::uint32_t>(bounces);
            changed = true;
        }
        changed |= ImGui::SliderFloat(
            "Volume absorption",
            &settings.volumeAbsorptionScale,
            0.0f,
            3.0f,
            "%.2f");

        if (changed)
        {
            m_renderer->SetReflectionSettings(settings);
        }
    }

    static float RadicalInverse(int index, int base)
    {
        float result = 0.0f;
        float fraction = 1.0f;
        while (index > 0)
        {
            fraction /= static_cast<float>(base);
            result += fraction * static_cast<float>(index % base);
            index /= base;
        }
        return result;
    }

    // Distributes probes with a Halton sequence inside the given world bounds. `inset` shrinks the
    // horizontal borders and `bottomFraction`/`topFraction` the vertical band, so a glTF object
    // like a Sponza interior gets probes in its usable volume instead of the whole scene box.
    void FillProbesInBounds(
        const glm::vec3& boundsMin,
        const glm::vec3& boundsMax,
        int count,
        float inset,
        float bottomFraction,
        float topFraction)
    {
        const int probeCount = std::clamp(count, 1, static_cast<int>(mukki::kMaxGiProbes));
        const float clampedInset = std::clamp(inset, 0.0f, 0.45f);
        const float bottom = std::clamp(bottomFraction, 0.0f, 1.0f);
        const float top = std::clamp(topFraction, bottom, 1.0f);
        const glm::vec3 extent = glm::max(boundsMax - boundsMin, glm::vec3{0.0f});
        const glm::vec3 lower{
            boundsMin.x + extent.x * clampedInset,
            boundsMin.y + extent.y * bottom,
            boundsMin.z + extent.z * clampedInset};
        const glm::vec3 upper{
            boundsMax.x - extent.x * clampedInset,
            boundsMin.y + extent.y * top,
            boundsMax.z - extent.z * clampedInset};

        m_scene.probes.clear();
        for (int index = 1; index <= probeCount; ++index)
        {
            const glm::vec3 t{
                RadicalInverse(index, 2),
                RadicalInverse(index, 3),
                RadicalInverse(index, 5)};
            mukki::SceneProbe probe{};
            probe.name = "Auto " + std::to_string(index);
            probe.position = glm::mix(lower, upper, t);
            probe.radius = 0.35f;
            m_scene.probes.push_back(probe);
        }

        m_selectedProbe = m_scene.probes.empty() ? -1 : 0;
        ApplySceneProbes();
        // Let the probe pass run once, then drop the probes the depth check rejects.
        m_probePrunePending = true;
    }

    void FillSceneProbes(int count)
    {
        glm::vec3 boundsMin{0.0f};
        glm::vec3 boundsMax{0.0f};
        if (!m_renderer->GetSceneBounds(boundsMin, boundsMax))
        {
            m_sceneStatus = "probe fill needs a loaded scene";
            return;
        }

        FillProbesInBounds(boundsMin, boundsMax, count, 0.05f, 0.05f, 0.95f);
        m_sceneStatus = "scene probes: " + std::to_string(m_scene.probes.size());
    }

    // Fills probes inside a single object's fitted bounds (e.g. a Sponza interior) so the GI is
    // concentrated where the player actually is.
    void FillTargetProbes(int count)
    {
        if (m_probeFillTarget < 0 ||
            m_probeFillTarget >= static_cast<int>(m_scene.objects.size()))
        {
            FillSceneProbes(count);
            return;
        }

        const std::size_t objectIndex = static_cast<std::size_t>(m_probeFillTarget);
        glm::vec3 boundsMin{0.0f};
        glm::vec3 boundsMax{0.0f};
        if (!m_renderer->GetSceneObjectFittedBounds(objectIndex, boundsMin, boundsMax))
        {
            m_sceneStatus = "probe fill target is not instantiated";
            return;
        }

        FillProbesInBounds(
            boundsMin,
            boundsMax,
            count,
            m_probeFillInset,
            m_probeFillBottom,
            m_probeFillTop);
        m_sceneStatus = "probes inside '" + m_scene.objects[objectIndex].name + "': " +
                        std::to_string(m_scene.probes.size());
    }

    void DrawEnvironmentSettings()
    {
        ImGui::SeparatorText("Environment (IBL)");

        mukki::EnvironmentSettings settings = m_renderer->GetEnvironmentSettings();
        bool changed = ImGui::Checkbox("Image based lighting", &settings.enabled);
        ImGui::SetItemTooltip(
            "Procedural sky providing diffuse SH irradiance, prefiltered specular reflections,\n"
            "the visible background and the sky term of the ray traced GI.");
        changed |= ImGui::SliderFloat("Sky intensity", &settings.intensity, 0.0f, 4.0f, "%.2f");

        // Radiance maps discovered in AssetLibrary/ at startup.
        const std::string currentMap = settings.environmentMap.empty()
                                           ? std::string{"(gradient sky)"}
                                           : mukki::PathToUtf8(settings.environmentMap.filename());
        if (ImGui::BeginCombo("HDR map", currentMap.c_str()))
        {
            if (ImGui::Selectable("(gradient sky)", settings.environmentMap.empty()))
            {
                settings.environmentMap.clear();
                changed = true;
            }

            for (const std::filesystem::path& map : m_environmentMaps)
            {
                const bool selected = map == settings.environmentMap;
                if (ImGui::Selectable(mukki::PathToUtf8(map.filename()).c_str(), selected))
                {
                    settings.environmentMap = map;
                    changed = true;
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }

            // Keep a map selected through --env selectable even when it is outside the library.
            const bool currentInList = std::any_of(
                m_environmentMaps.begin(),
                m_environmentMaps.end(),
                [&settings](const std::filesystem::path& map) { return map == settings.environmentMap; });
            if (!settings.environmentMap.empty() && !currentInList &&
                ImGui::Selectable(currentMap.c_str(), true))
            {
            }

            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip(
            "Radiance .hdr equirectangular maps found in AssetLibrary.\n"
            "The gradient colors below are ignored while a map is selected.");

        changed |= ImGui::ColorEdit3("Sky zenith", &settings.zenithColor.x);
        changed |= ImGui::ColorEdit3("Sky horizon", &settings.horizonColor.x);
        changed |= ImGui::ColorEdit3("Sky ground", &settings.groundColor.x);
        changed |= ImGui::SliderFloat("Sun disc", &settings.sunDiscIntensity, 0.0f, 50.0f, "%.0f");

        if (changed)
        {
            m_renderer->SetEnvironmentSettings(settings);
        }
    }

    void DrawCloudSettings()
    {
        ImGui::SeparatorText("Volumetric clouds (Nubis)");

        mukki::CloudSettings settings = m_renderer->GetCloudSettings();
        bool changed = ImGui::Checkbox("Clouds", &settings.enabled);
        ImGui::SetItemTooltip(
            "Ray marched volumetric clouds over the sky (inflight generated noise + weather).");

        changed |= ImGui::SliderFloat("Coverage", &settings.coverage, 0.0f, 1.0f, "%.2f");
        changed |= ImGui::SliderFloat("Cloud type", &settings.cloudType, 0.0f, 1.0f, "%.2f");
        ImGui::SetItemTooltip("0 stratus, 0.33 cumulus, 0.66 cumulonimbus, 1 cirrus");
        changed |= ImGui::SliderFloat("Density", &settings.density, 0.002f, 0.08f, "%.3f");
        changed |= ImGui::SliderFloat("Detail erosion", &settings.detailStrength, 0.0f, 1.0f, "%.2f");
        changed |= ImGui::SliderFloat("Coverage variation", &settings.coverageVariation, 0.0f, 1.0f, "%.2f");
        changed |= ImGui::SliderFloat("Layer bottom (km)", &settings.layerBottomKm, 0.5f, 4.0f, "%.2f");
        changed |= ImGui::SliderFloat("Layer top (km)", &settings.layerTopKm, 1.0f, 8.0f, "%.2f");
        changed |= ImGui::SliderFloat("Altitude variation (km)", &settings.altitudeVariationKm, 0.0f, 2.0f, "%.2f");
        changed |= ImGui::SliderFloat("Wind speed (m/s)", &settings.windSpeed, 0.0f, 80.0f, "%.0f");
        changed |= ImGui::SliderAngle("Wind direction", &settings.windDirectionRadians);
        changed |= ImGui::SliderFloat("Curl strength", &settings.curlStrength, 0.0f, 3.0f, "%.2f");

        int steps = static_cast<int>(settings.primarySteps);
        if (ImGui::SliderInt("Primary steps", &steps, 16, 128))
        {
            settings.primarySteps = static_cast<std::uint32_t>(steps);
            changed = true;
        }
        int lightSteps = static_cast<int>(settings.lightSteps);
        if (ImGui::SliderInt("Light steps", &lightSteps, 1, 8))
        {
            settings.lightSteps = static_cast<std::uint32_t>(lightSteps);
            changed = true;
        }
        changed |= ImGui::SliderFloat("Cloud trace scale", &settings.resolutionScale, 0.25f, 1.0f, "%.2f");
        changed |= ImGui::SliderFloat("Cloud temporal blend", &settings.temporalBlend, 0.0f, 0.98f, "%.2f");
        changed |= ImGui::SliderFloat("God rays", &settings.godRayIntensity, 0.0f, 3.0f, "%.2f");

        changed |= ImGui::Checkbox("Cloud shadows", &settings.shadowEnabled);
        ImGui::SetItemTooltip(
            "Sun-projected cloud layer shadows on the terrain, objects and water.\n"
            "Uses a ray marched transmittance map centred on the camera.");
        changed |= ImGui::SliderFloat(
            "Shadow strength",
            &settings.shadowStrength,
            0.0f,
            1.0f,
            "%.2f");

        if (changed)
        {
            m_renderer->SetCloudSettings(settings);
        }
    }

    void DrawProbeSection()
    {
        ImGui::SeparatorText("Probes");

        int enabledCount = 0;
        for (const mukki::SceneProbe& probe : m_scene.probes)
        {
            if (probe.enabled)
            {
                ++enabledCount;
            }
        }
        ImGui::Text(
            "%zu placed, %d enabled (max %u on the GPU)",
            m_scene.probes.size(),
            enabledCount,
            mukki::kMaxGiProbes);

        if (ImGui::BeginChild("##probe_list", ImVec2(0.0f, 100.0f), ImGuiChildFlags_Borders))
        {
            for (std::size_t index = 0; index < m_scene.probes.size(); ++index)
            {
                const mukki::SceneProbe& probe = m_scene.probes[index];
                char label[192];
                std::snprintf(
                    label,
                    sizeof(label),
                    "%s%s (%.1f, %.1f, %.1f)",
                    probe.enabled ? "" : "[off] ",
                    probe.name.c_str(),
                    probe.position.x,
                    probe.position.y,
                    probe.position.z);
                if (ImGui::Selectable(label, m_selectedProbe == static_cast<int>(index)))
                {
                    m_selectedProbe = static_cast<int>(index);
                }
            }
        }
        ImGui::EndChild();

        if (ImGui::Button("Add probe"))
        {
            mukki::SceneProbe probe{};
            probe.name = "Probe " + std::to_string(m_scene.probes.size());
            const glm::mat4 view = m_camera.GetViewMatrix();
            const glm::vec3 forward = -glm::vec3{view[2]};
            probe.position = m_camera.GetPosition() + forward * 4.0f;
            probe.radius = 0.4f;
            m_scene.probes.push_back(probe);
            m_selectedProbe = static_cast<int>(m_scene.probes.size()) - 1;
            ApplySceneProbes();
            m_probePrunePending = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Add grid"))
        {
            constexpr int kColumns = 3;
            constexpr int kRows = 2;
            constexpr int kLayers = 3;
            constexpr float kSpacing = 4.0f;
            for (int layer = 0; layer < kLayers; ++layer)
            {
                for (int row = 0; row < kRows; ++row)
                {
                    for (int column = 0; column < kColumns; ++column)
                    {
                        mukki::SceneProbe probe{};
                        probe.name = "Grid " + std::to_string(layer) + "," + std::to_string(row) +
                                     "," + std::to_string(column);
                        probe.position = glm::vec3{
                            (static_cast<float>(column) - 1.0f) * kSpacing,
                            1.5f + static_cast<float>(row) * 2.5f,
                            (static_cast<float>(layer) - 1.0f) * kSpacing};
                        probe.radius = 0.35f;
                        m_scene.probes.push_back(probe);
                    }
                }
            }
            ApplySceneProbes();
            m_sceneStatus = "probe grid added";
            m_probePrunePending = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Remove probe") && !m_scene.probes.empty())
        {
            const std::size_t index = static_cast<std::size_t>(
                std::clamp(m_selectedProbe, 0, static_cast<int>(m_scene.probes.size()) - 1));
            m_scene.probes.erase(m_scene.probes.begin() + static_cast<std::ptrdiff_t>(index));
            m_selectedProbe = std::min(m_selectedProbe, static_cast<int>(m_scene.probes.size()) - 1);
            ApplySceneProbes();
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear probes") && !m_scene.probes.empty())
        {
            m_scene.probes.clear();
            m_selectedProbe = -1;
            ApplySceneProbes();
        }

        // Scene fill: distributes probes over the loaded scene bounds (Halton sequence) so the
        // whole scene can be covered without placing probes by hand. "Maximize" places the GPU
        // limit in one click. The fill target can be a single object so its interior (for example
        // a Sponza hall) gets all the probes.
        glm::vec3 boundsMin{0.0f};
        glm::vec3 boundsMax{0.0f};
        if (m_renderer->GetSceneBounds(boundsMin, boundsMax))
        {
            const glm::vec3 extent = boundsMax - boundsMin;
            ImGui::Text("Scene extent %.1f x %.1f x %.1f", extent.x, extent.y, extent.z);
        }
        else
        {
            ImGui::TextDisabled("Scene extent: no loaded objects");
        }

        std::string targetLabel = "Whole scene";
        if (m_probeFillTarget >= 0 &&
            m_probeFillTarget < static_cast<int>(m_scene.objects.size()))
        {
            targetLabel = m_scene.objects[static_cast<std::size_t>(m_probeFillTarget)].name;
        }
        ImGui::SetNextItemWidth(180.0f);
        if (ImGui::BeginCombo("Fill target", targetLabel.c_str()))
        {
            if (ImGui::Selectable("Whole scene", m_probeFillTarget < 0))
            {
                m_probeFillTarget = -1;
            }
            for (std::size_t index = 0; index < m_scene.objects.size(); ++index)
            {
                const bool selected = static_cast<int>(index) == m_probeFillTarget;
                if (ImGui::Selectable(m_scene.objects[index].name.c_str(), selected))
                {
                    m_probeFillTarget = static_cast<int>(index);
                }
                if (selected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip(
            "Fill target: the whole scene bounds or a single object's fitted bounds.\n"
            "Pick a glTF object (e.g. Sponza) to place all probes inside it.");

        ImGui::SetNextItemWidth(120.0f);
        ImGui::SliderFloat("##probe_inset", &m_probeFillInset, 0.0f, 0.4f, "Inset %.2f");
        ImGui::SetItemTooltip("Shrinks the target bounds horizontally before the fill.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        ImGui::SliderFloat("##probe_bottom", &m_probeFillBottom, 0.0f, 1.0f, "Bottom %.2f");
        ImGui::SetItemTooltip("Lowest probe height as a fraction of the target bounds.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        ImGui::SliderFloat("##probe_top", &m_probeFillTop, 0.0f, 1.0f, "Top %.2f");
        ImGui::SetItemTooltip("Highest probe height as a fraction of the target bounds.");

        ImGui::SetNextItemWidth(130.0f);
        ImGui::SliderInt(
            "##probe_fill_count",
            &m_probeFillCount,
            1,
            static_cast<int>(mukki::kMaxGiProbes),
            "Probes: %d");
        ImGui::SameLine();
        if (ImGui::Button("Fill target"))
        {
            FillTargetProbes(m_probeFillCount);
        }
        ImGui::SetItemTooltip("Fills the selected target with the chosen probe count.");
        ImGui::SameLine();
        if (ImGui::Button("Maximize probes"))
        {
            m_probeFillCount = static_cast<int>(mukki::kMaxGiProbes);
            FillTargetProbes(m_probeFillCount);
        }
        ImGui::SetItemTooltip(
            "Fills the selected target with the GPU limit (max %u).",
            mukki::kMaxGiProbes);
        ImGui::SameLine();
        if (ImGui::Button("Fill scene"))
        {
            FillSceneProbes(m_probeFillCount);
        }
        ImGui::SetItemTooltip("Fills the whole loaded scene bounds, ignoring the target.");

        if (m_selectedProbe >= 0 && m_selectedProbe < static_cast<int>(m_scene.probes.size()))
        {
            mukki::SceneProbe& probe = m_scene.probes[static_cast<std::size_t>(m_selectedProbe)];

            char nameBuffer[128];
            std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", probe.name.c_str());
            if (ImGui::InputText("Probe name", nameBuffer, sizeof(nameBuffer)))
            {
                probe.name = nameBuffer;
            }

            bool changed = false;
            changed |= ImGui::DragFloat3("Probe position", &probe.position.x, 0.05f, -200.0f, 200.0f);
            changed |= ImGui::SliderFloat("Probe radius", &probe.radius, 0.05f, 2.0f, "%.2f");
            changed |= ImGui::Checkbox("Probe enabled", &probe.enabled);
            if (changed)
            {
                ApplySceneProbes();
            }
        }

        ImGui::SeparatorText("Probe irradiance (live)");

        // Punctual lights the probe pass accumulates (mirrors SelectGiLights + the GI light cap).
        const mukki::GiSettings& giSettings = m_renderer->GetGiSettings();
        const std::size_t giLightCap =
            std::min<std::size_t>(giSettings.maxGiLights, mukki::kMaxGiLights);
        std::size_t punctualTotal = 0;
        std::size_t pointSelected = 0;
        std::size_t spotSelected = 0;
        for (const mukki::SceneLight& sceneLight : m_scene.lights)
        {
            const bool point = sceneLight.light.type == mukki::LightType::Point;
            const bool spot = sceneLight.light.type == mukki::LightType::Spot;
            if (!point && !spot)
            {
                continue;
            }
            ++punctualTotal;
            if (pointSelected + spotSelected < giLightCap)
            {
                point ? ++pointSelected : ++spotSelected;
            }
        }
        const std::size_t accumulated = pointSelected + spotSelected;
        if (!giSettings.pointLights)
        {
            ImGui::TextDisabled("Probes ignore punctual lights (\"Point/spot lights in GI\" is off).");
        }
        else if (accumulated == 0)
        {
            ImGui::TextDisabled("Probes accumulate no punctual lights (the scene has none).");
        }
        else
        {
            ImGui::Text(
                "Probes accumulate %zu punctual light(s): %zu point, %zu spot.",
                accumulated,
                pointSelected,
                spotSelected);
            if (punctualTotal > accumulated)
            {
                ImGui::SameLine();
                ImGui::TextDisabled(
                    "(%zu beyond \"GI light count\")",
                    punctualTotal - accumulated);
            }
        }

        ImGui::Checkbox("Live update", &m_probeLive);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(140.0f);
        ImGui::SliderFloat("##probe_refresh", &m_probeLiveInterval, 0.1f, 2.0f, "Every %.1f s");
        ImGui::SameLine();
        if (ImGui::Button("Refresh probes"))
        {
            RefreshProbeReadback();
        }
        ImGui::SetItemTooltip("Reads the GPU probe coefficients back (briefly stalls the GPU).");

        // Depth check results: probes embedded in geometry are skipped by the lighting pass and
        // drawn red in the probe gizmos.
        std::size_t stuckCount = 0;
        for (const mukki::GpuGiProbe& probe : m_probeReadback)
        {
            if (probe.depth.z < 0.5f)
            {
                ++stuckCount;
            }
        }
        if (!m_probeReadback.empty())
        {
            if (stuckCount > 0)
            {
                ImGui::TextColored(
                    ImVec4{1.0f, 0.3f, 0.3f, 1.0f},
                    "%zu probe(s) embedded in geometry (skipped, red gizmos).",
                    stuckCount);
            }
            else
            {
                ImGui::TextDisabled("Depth check: all probes are outside geometry.");
            }
            ImGui::SameLine();
            if (ImGui::Button("Remove stuck probes"))
            {
                PruneStuckProbes();
            }
            ImGui::SetItemTooltip(
                "Removes the probes flagged by the depth check using the latest readback\n"
                "(use Refresh probes if it is stale).");
        }

        if (!m_renderer->IsProbeGiActive())
        {
            ImGui::TextDisabled("Inactive: enable \"Use probes for GI\" and place probes.");
        }
        else if (m_probeReadback.empty())
        {
            ImGui::TextDisabled("Waiting for the first probe readback...");
        }
        else if (m_probeTextureId != 0)
        {
            const float available = ImGui::GetContentRegionAvail().x;
            const float imageWidth = std::max(64.0f, std::min(available, 512.0f));
            const float imageHeight =
                imageWidth * (static_cast<float>(m_probeReadback.size() * 16u) / 32.0f);
            ImGui::Image(ImTextureRef{m_probeTextureId}, ImVec2(imageWidth, imageHeight));
            ImGui::TextDisabled(
                "%zu probes; each row is one probe's 32x16 irradiance map (x azimuth, y elevation)",
                m_probeReadback.size());
        }

        if (m_selectedProbe >= 0 && m_selectedProbe < static_cast<int>(m_probeReadback.size()))
        {
            const mukki::GpuGiProbe& probe =
                m_probeReadback[static_cast<std::size_t>(m_selectedProbe)];
            ImGui::Text(
                "sh0 (%.3f, %.3f, %.3f)   shX (%.3f, %.3f, %.3f)",
                static_cast<double>(probe.sh0.x),
                static_cast<double>(probe.sh0.y),
                static_cast<double>(probe.sh0.z),
                static_cast<double>(probe.shX.x),
                static_cast<double>(probe.shX.y),
                static_cast<double>(probe.shX.z));
            ImGui::Text(
                "shY (%.3f, %.3f, %.3f)   shZ (%.3f, %.3f, %.3f)",
                static_cast<double>(probe.shY.x),
                static_cast<double>(probe.shY.y),
                static_cast<double>(probe.shY.z),
                static_cast<double>(probe.shZ.x),
                static_cast<double>(probe.shZ.y),
                static_cast<double>(probe.shZ.z));
        }
    }

    void DrawShadowSettings()
    {
        ImGui::SeparatorText("Shadows");

        mukki::ShadowSettings settings = m_renderer->GetShadowSettings();
        bool changed = ImGui::Checkbox("Enabled", &settings.enabled);

        changed |= ImGui::SliderFloat("Distance", &settings.distance, 5.0f, 500.0f, "%.1f");
        changed |= ImGui::SliderFloat("Depth bias", &settings.depthBias, 0.0f, 5.0f, "%.2f");
        changed |= ImGui::SliderFloat("Normal bias", &settings.normalBias, 0.0f, 1.0f, "%.3f");

        changed |= ImGui::Checkbox("Ray traced sun shadows", &settings.rtSunShadows);
        if (settings.rtSunShadows && !m_device->IsRayTracingSupported())
        {
            ImGui::SameLine();
            ImGui::TextDisabled("(ray tracing unavailable)");
        }
        int rtSamples = static_cast<int>(settings.rtShadowSamples);
        if (ImGui::SliderInt("RT shadow samples", &rtSamples, 1, 16))
        {
            settings.rtShadowSamples = static_cast<std::uint32_t>(rtSamples);
            changed = true;
        }
        changed |= ImGui::SliderFloat(
            "RT sun angular radius (deg)",
            &settings.rtSunAngularRadiusDegrees,
            0.0f,
            3.0f,
            "%.2f");

        changed |= ImGui::Checkbox("Accumulate RT shadows", &settings.rtShadowAccumulation);
        ImGui::SetItemTooltip(
            "Averages the ray traced sun mask over frames (motion reprojected).\n"
            "Disable to inspect the raw per-frame trace.");

        changed |= ImGui::Checkbox("Dynamic point shadows", &settings.dynamicPointShadows);
        ImGui::SetItemTooltip(
            "When enabled, each point light's shadow map only re-renders when the light or the\n"
            "scene geometry changes (moving lights still update every frame).");

        bool shadowMaskView = m_renderer->IsShadowDebugViewEnabled();
        if (ImGui::Checkbox("Shadow mask view", &shadowMaskView))
        {
            m_renderer->SetShadowDebugView(shadowMaskView);
        }
        ImGui::SetItemTooltip("Shows the accumulated ray traced sun visibility mask.");

        ImGui::Text(
            "%u cascades at %u, %u spot maps, %u point atlases",
            static_cast<unsigned>(settings.cascadeCount),
            static_cast<unsigned>(settings.resolution),
            static_cast<unsigned>(mukki::kMaxSpotShadowLights),
            static_cast<unsigned>(mukki::kMaxPointShadowLights));

        if (changed)
        {
            m_renderer->SetShadowSettings(settings);
        }
    }

    void DrawGiSettings()
    {
        ImGui::SeparatorText("Global illumination");

        mukki::GiSettings settings = m_renderer->GetGiSettings();
        bool changed = ImGui::Checkbox("Ray traced GI", &settings.enabled);

        if (!m_device->IsRayTracingSupported())
        {
            ImGui::SameLine();
            ImGui::TextDisabled("(ray tracing unavailable)");
        }

        bool giOnly = m_renderer->IsGiDebugViewEnabled();
        if (ImGui::Checkbox("GI only view", &giOnly))
        {
            m_renderer->SetGiDebugView(giOnly);
        }
        ImGui::SameLine();
        ImGui::TextDisabled("(ambient + indirect + reflections, no direct light)");

        changed |= ImGui::SliderFloat("Trace scale", &settings.resolutionScale, 0.25f, 1.0f, "%.2f");
        int traceSamples = static_cast<int>(settings.traceSamples);
        if (ImGui::SliderInt("Trace samples", &traceSamples, 1, 4))
        {
            settings.traceSamples = static_cast<std::uint32_t>(traceSamples);
            changed = true;
        }
        changed |= ImGui::SliderFloat("GI intensity", &settings.intensity, 0.0f, 4.0f, "%.2f");

        changed |= ImGui::Checkbox("Use probes for GI", &settings.useProbes);
        ImGui::SameLine();
        ImGui::TextDisabled("(probe objects)");
        int probeRays = static_cast<int>(settings.probeRays);
        if (ImGui::SliderInt("Probe rays", &probeRays, 16, 256))
        {
            settings.probeRays = static_cast<std::uint32_t>(probeRays);
            changed = true;
        }
        changed |= ImGui::SliderFloat(
            "Probe hysteresis",
            &settings.probeHysteresis,
            0.0f,
            0.98f,
            "%.2f");
        changed |= ImGui::SliderFloat("Max ray distance", &settings.maxDistance, 1.0f, 200.0f, "%.0f");
        changed |= ImGui::SliderFloat("Bounce feedback", &settings.feedbackIntensity, 0.0f, 1.5f, "%.2f");
        changed |= ImGui::SliderFloat(
            "Specular min roughness",
            &settings.specularMinRoughness,
            0.0f,
            0.5f,
            "%.3f");
        changed |= ImGui::SliderFloat("Temporal alpha min", &settings.temporalAlphaMin, 0.005f, 0.5f, "%.3f");
        changed |= ImGui::SliderFloat("Phi depth", &settings.phiDepth, 0.1f, 10.0f, "%.2f");
        changed |= ImGui::SliderFloat("Phi normal", &settings.phiNormal, 1.0f, 128.0f, "%.1f");
        changed |= ImGui::SliderFloat("Phi luminance", &settings.phiLuminance, 0.5f, 16.0f, "%.2f");
        changed |= ImGui::SliderFloat("Phi hit distance", &settings.phiHitDistance, 0.5f, 16.0f, "%.2f");

        int iterations = static_cast<int>(settings.atrousIterations);
        if (ImGui::SliderInt("À-trous iterations", &iterations, 1, 8))
        {
            settings.atrousIterations = static_cast<std::uint32_t>(iterations);
            changed = true;
        }
        changed |= ImGui::Checkbox("Sun shadow ray", &settings.sunShadowRay);

        ImGui::SeparatorText("GI punctual lights");
        changed |= ImGui::Checkbox("Point/spot lights in GI", &settings.pointLights);
        int giLights = static_cast<int>(settings.maxGiLights);
        if (ImGui::SliderInt("GI light count", &giLights, 1, static_cast<int>(mukki::kMaxGiLights)))
        {
            settings.maxGiLights = static_cast<std::uint32_t>(giLights);
            changed = true;
        }
        changed |= ImGui::Checkbox("GI light shadows", &settings.pointLightShadows);
        changed |= ImGui::SliderFloat(
            "GI light shadow bias",
            &settings.pointLightShadowBias,
            0.0f,
            0.2f,
            "%.3f");

        int sunSamples = static_cast<int>(settings.sunShadowSamples);
        if (ImGui::SliderInt("Sun shadow samples", &sunSamples, 1, 16))
        {
            settings.sunShadowSamples = static_cast<std::uint32_t>(sunSamples);
            changed = true;
        }
        changed |= ImGui::SliderFloat(
            "Sun angular radius (deg)",
            &settings.sunAngularRadiusDegrees,
            0.0f,
            3.0f,
            "%.2f");

        if (changed)
        {
            m_renderer->SetGiSettings(settings);
        }
    }

    void DrawObjectEditor(mukki::SceneObject& object)
    {
        const std::size_t index = static_cast<std::size_t>(std::max(m_selectedObject, 0));
        const bool dynamicBody = object.physics.body == mukki::ScenePhysicsBody::Dynamic;
        ImGui::Text("Model: %s", object.modelPath.c_str());

        bool changed = false;
        changed |= ImGui::DragFloat3("Object position", &object.position.x, 0.05f, -100.0f, 100.0f);
        changed |= ImGui::DragFloat3("Object rotation (deg)", &object.rotation.x, 0.5f, -360.0f, 360.0f);
        changed |= ImGui::DragFloat3(
            "Model rotation (deg)",
            &object.modelRotation.x,
            0.5f,
            -360.0f,
            360.0f);
        ImGui::SetItemTooltip(
            "Local rotation of the model inside the object. Use it when the asset's forward axis\n"
            "is not the engine's -Z.");
        if (dynamicBody)
        {
            ImGui::BeginDisabled();
        }
        changed |= ImGui::DragFloat3("Object scale", &object.scale.x, 0.02f, 0.01f, 100.0f);
        if (dynamicBody)
        {
            ImGui::EndDisabled();
            ImGui::SetItemTooltip(
                "Dynamic bodies bake the scale into their collider. Author halfExtents/radius\n"
                "instead so the collider matches the visual.");
        }

        if (changed)
        {
            if (index < m_renderer->GetSceneObjectCount())
            {
                m_renderer->UpdateSceneObjectTransform(index, mukki::BuildObjectTransform(object));
                if (dynamicBody)
                {
                    const std::uint32_t handle = FindBodyHandleForObject(index);
                    if (handle != 0)
                    {
                        m_physics.TeleportBody(
                            handle,
                            object.position,
                            mukki::BuildObjectRotation(object));
                    }
                }
                if (m_flightEnabled)
                {
                    SyncSceneObjectToFlightEcs(index, object);
                }
                m_sceneStatus = "object '" + object.name + "' updated";
            }
            else
            {
                m_sceneStatus = "object is not instantiated in the renderer";
            }
        }

        ImGui::SeparatorText("Physics collider");
        bool physicsChanged = false;

        static const char* kBodyNames[] = {"None", "Static", "Dynamic"};
        int body = static_cast<int>(object.physics.body);
        if (ImGui::Combo("Body", &body, kBodyNames, 3))
        {
            object.physics.body = static_cast<mukki::ScenePhysicsBody>(body);
            physicsChanged = true;
        }

        static const char* kShapeNames[] = {"Box", "Sphere", "Capsule"};
        int shape = static_cast<int>(object.physics.shape);
        if (ImGui::Combo("Shape", &shape, kShapeNames, 3))
        {
            object.physics.shape = static_cast<mukki::ScenePhysicsShape>(shape);
            physicsChanged = true;
        }

        switch (object.physics.shape)
        {
        case mukki::ScenePhysicsShape::Box:
            physicsChanged |= ImGui::DragFloat3(
                "Half extents (0 = fit)",
                &object.physics.halfExtents.x,
                0.02f,
                0.0f,
                100.0f);
            break;
        case mukki::ScenePhysicsShape::Sphere:
            physicsChanged |= ImGui::DragFloat(
                "Radius (0 = fit)",
                &object.physics.radius,
                0.02f,
                0.0f,
                100.0f,
                "%.3f");
            break;
        case mukki::ScenePhysicsShape::Capsule:
            physicsChanged |= ImGui::DragFloat(
                "Radius (0 = fit)",
                &object.physics.radius,
                0.02f,
                0.0f,
                100.0f,
                "%.3f");
            physicsChanged |= ImGui::DragFloat(
                "Height (0 = fit)",
                &object.physics.height,
                0.02f,
                0.0f,
                200.0f,
                "%.3f");
            break;
        }
        physicsChanged |= ImGui::DragFloat3("Collider offset", &object.physics.offset.x, 0.01f, -20.0f, 20.0f);
        physicsChanged |= ImGui::DragFloat("Density", &object.physics.density, 5.0f, 0.0f, 100000.0f, "%.0f");
        physicsChanged |= ImGui::DragFloat("Friction", &object.physics.friction, 0.005f, 0.0f, 1.0f, "%.3f");
        physicsChanged |= ImGui::DragFloat("Restitution", &object.physics.restitution, 0.005f, 0.0f, 1.0f, "%.3f");

        if (physicsChanged)
        {
            m_physicsDirty = true;
        }
        if (m_physicsDirty)
        {
            m_physicsDirty = false;
            RebuildPhysics();
            m_sceneStatus = "physics bodies rebuilt";
        }

        if (m_renderer->HasAnimation(index))
        {
            ImGui::SeparatorText("Animation");
            const std::vector<std::string> clips = m_renderer->GetAnimationClips(index);
            if (clips.empty())
            {
                ImGui::TextDisabled("No animation clips");
            }
            else
            {
                const std::string currentClip = m_renderer->GetAnimationClipName(index);
                if (ImGui::BeginCombo("Clip", currentClip.empty() ? "(none)" : currentClip.c_str()))
                {
                    if (ImGui::Selectable("(none)", currentClip.empty()))
                    {
                        object.animation.clip.clear();
                        m_renderer->SetAnimationClip(index, "");
                    }
                    for (const std::string& clip : clips)
                    {
                        if (ImGui::Selectable(clip.c_str(), clip == currentClip))
                        {
                            object.animation.clip = clip;
                            m_renderer->SetAnimationClip(index, clip);
                        }
                    }
                    ImGui::EndCombo();
                }

                bool playing = m_renderer->IsAnimationPlaying(index);
                if (ImGui::Checkbox("Play", &playing))
                {
                    object.animation.autoplay = playing;
                    m_renderer->SetAnimationPlaying(index, playing);
                }
                ImGui::SameLine();
                if (ImGui::Checkbox("Loop", &object.animation.loop))
                {
                    m_renderer->SetAnimationLoop(index, object.animation.loop);
                }

                float speed = m_renderer->GetAnimationSpeed(index);
                if (ImGui::DragFloat("Speed", &speed, 0.05f, 0.0f, 10.0f, "%.2f"))
                {
                    object.animation.speed = speed;
                    m_renderer->SetAnimationSpeed(index, speed);
                }

                const float duration = m_renderer->GetAnimationDuration(index);
                float time = m_renderer->GetAnimationTime(index);
                if (duration > 0.0f &&
                    ImGui::SliderFloat("Time", &time, 0.0f, duration, "%.2f"))
                {
                    object.animation.startTime = time;
                    m_renderer->SetAnimationTime(index, time);
                }
            }
        }

        // Quick probe fill for this object's interior (for example a Sponza hall) so the GI is
        // concentrated where the player walks.
        if (ImGui::Button("Fill probes inside"))
        {
            m_probeFillTarget = static_cast<int>(index);
            FillTargetProbes(m_probeFillCount);
        }
        ImGui::SetItemTooltip(
            "Replaces the probe list with %d probes distributed inside this object's bounds.\n"
            "Use the Inset / Bottom / Top sliders in the Probes section to tune the volume.",
            m_probeFillCount);
    }

    void DrawLightEditor(mukki::SceneLight& sceneLight)
    {
        mukki::Light& light = sceneLight.light;

        char nameBuffer[128];
        std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", sceneLight.name.c_str());
        if (ImGui::InputText("Name", nameBuffer, sizeof(nameBuffer)))
        {
            sceneLight.name = nameBuffer;
            m_sceneLightsDirty = true;
        }

        const char* typeNames[] = {"Directional", "Point", "Spot"};
        int type = static_cast<int>(light.type);
        if (ImGui::Combo("Type", &type, typeNames, 3))
        {
            light.type = static_cast<mukki::LightType>(type);
            m_sceneLightsDirty = true;
        }

        if (light.type != mukki::LightType::Directional)
        {
            if (ImGui::DragFloat3("Position", &light.position.x, 0.05f, -100.0f, 100.0f))
            {
                m_sceneLightsDirty = true;
            }
        }

        if (light.type != mukki::LightType::Point)
        {
            // Keep the raw vector so dragging one component does not renormalize the others; the
            // renderer normalizes directions when it uploads lights and builds shadow matrices.
            if (ImGui::DragFloat3("Direction", &light.direction.x, 0.01f, -1.0f, 1.0f))
            {
                m_sceneLightsDirty = true;
            }
        }

        if (ImGui::Checkbox("Casts shadows", &light.castShadows))
        {
            m_sceneLightsDirty = true;
        }
        switch (light.type)
        {
        case mukki::LightType::Directional:
            ImGui::TextUnformatted("(only the first shadow-casting directional light is used)");
            break;
        case mukki::LightType::Spot:
            ImGui::Text("(up to %u spot shadow maps)", static_cast<unsigned>(mukki::kMaxSpotShadowLights));
            break;
        case mukki::LightType::Point:
            ImGui::Text(
                "(up to %u point shadow slots, six faces each)",
                static_cast<unsigned>(mukki::kMaxPointShadowLights));
            break;
        }

        if (ImGui::ColorEdit3("Color", &light.color.x))
        {
            m_sceneLightsDirty = true;
        }

        if (ImGui::DragFloat("Strength", &light.intensity, 0.05f, 0.0f, 100.0f))
        {
            m_sceneLightsDirty = true;
        }

        if (light.type != mukki::LightType::Directional)
        {
            if (ImGui::DragFloat("Range", &light.range, 0.1f, 0.1f, 200.0f))
            {
                m_sceneLightsDirty = true;
            }
        }

        if (light.type == mukki::LightType::Spot)
        {
            float innerDegrees = glm::degrees(light.innerConeAngle);
            float outerDegrees = glm::degrees(light.outerConeAngle);
            bool changed = false;
            changed |= ImGui::DragFloat("Inner cone (deg)", &innerDegrees, 0.5f, 0.0f, 89.0f);
            changed |= ImGui::DragFloat("Outer cone (deg)", &outerDegrees, 0.5f, 1.0f, 89.0f);
            if (changed)
            {
                light.innerConeAngle = glm::radians(std::min(innerDegrees, outerDegrees));
                light.outerConeAngle = glm::radians(std::max(innerDegrees, outerDegrees));
                m_sceneLightsDirty = true;
            }
        }
    }

    void DrawGBufferWindow()
    {
        if (!m_showGBuffer)
        {
            return;
        }

        ImGui::Begin("G-buffer", &m_showGBuffer);

        const float previewWidth = ImGui::GetContentRegionAvail().x;
        const float width = static_cast<float>(m_renderer->GetAlbedoTexture().GetWidth());
        const float height = static_cast<float>(m_renderer->GetAlbedoTexture().GetHeight());
        const float aspect = height > 0.0f ? width / height : 1.0f;

        DrawTexturePreview("Albedo (metalness in A)", m_albedoTextureId, previewWidth, aspect);
        DrawTexturePreview("Normal (roughness in A)", m_normalTextureId, previewWidth, aspect);
        DrawTexturePreview("Position", m_positionTextureId, previewWidth, aspect);
        DrawTexturePreview("Motion vectors (pixels)", m_motionTextureId, previewWidth, aspect);
        ImGui::End();
    }

    void ReleaseDebugTextures()
    {
        if (!m_debugTexturesRegistered)
        {
            return;
        }

        m_ui.RemoveTexture(m_albedoTextureId);
        m_ui.RemoveTexture(m_normalTextureId);
        m_ui.RemoveTexture(m_positionTextureId);
        m_ui.RemoveTexture(m_motionTextureId);
        m_albedoTextureId = 0;
        m_normalTextureId = 0;
        m_positionTextureId = 0;
        m_motionTextureId = 0;
        m_debugTexturesRegistered = false;
    }

    // Reads the GPU probe coefficients back and rebuilds the irradiance atlas. The readback stalls
    // the device, so it runs on a timer (and on demand) rather than every frame.
    void RefreshProbeReadback()
    {
        if (m_renderer == nullptr || !m_renderer->ReadGiProbes(m_probeReadback))
        {
            m_probeReadback.clear();
            return;
        }
        RebuildProbeIrradianceTexture();
        if (m_probePrunePending)
        {
            m_probePrunePending = false;
            PruneStuckProbes();
        }
    }

    // Removes probes the depth check flagged as embedded in geometry. Probes are matched by
    // position because disabled probes are not uploaded to the GPU.
    void PruneStuckProbes()
    {
        if (m_probeReadback.empty())
        {
            return;
        }

        std::size_t removed = 0;
        for (const mukki::GpuGiProbe& gpu : m_probeReadback)
        {
            if (gpu.depth.z >= 0.5f)
            {
                continue;
            }

            const glm::vec3 position{gpu.position};
            for (auto it = m_scene.probes.begin(); it != m_scene.probes.end(); ++it)
            {
                if (it->enabled && glm::length(it->position - position) < 1.0e-3f)
                {
                    m_scene.probes.erase(it);
                    ++removed;
                    break;
                }
            }
        }

        if (removed == 0)
        {
            return;
        }

        m_selectedProbe = m_scene.probes.empty()
                              ? -1
                              : std::min(
                                    m_selectedProbe,
                                    static_cast<int>(m_scene.probes.size()) - 1);
        ApplySceneProbes();
        m_sceneStatus = "removed " + std::to_string(removed) + " probe(s) stuck in geometry";
    }

    void UpdateProbeReadback(float deltaTime)
    {
        ReleaseRetiredProbeTextures();
        // The readback stalls the device: only refresh while the probe view is actually visible.
        if (!m_probeLive || !m_showObjectsPhysicsWindow || m_renderer == nullptr ||
            !m_renderer->IsProbeGiActive())
        {
            return;
        }

        m_probeReadbackTimer += deltaTime;
        if (m_probeReadbackTimer < m_probeLiveInterval)
        {
            return;
        }
        m_probeReadbackTimer = 0.0f;
        RefreshProbeReadback();
    }

    // Builds a 32x16 equirectangular irradiance thumbnail per probe (stacked vertically) and shows
    // it as a UI image.
    void RebuildProbeIrradianceTexture()
    {
        constexpr std::uint32_t kThumbnailWidth = 32;
        constexpr std::uint32_t kThumbnailHeight = 16;
        if (m_probeReadback.empty() || m_device == nullptr)
        {
            return;
        }

        const std::uint32_t height =
            kThumbnailHeight * static_cast<std::uint32_t>(m_probeReadback.size());
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(kThumbnailWidth) * height * 4);
        for (std::size_t probeIndex = 0; probeIndex < m_probeReadback.size(); ++probeIndex)
        {
            const mukki::GpuGiProbe& probe = m_probeReadback[probeIndex];
            for (std::uint32_t y = 0; y < kThumbnailHeight; ++y)
            {
                const float theta = (static_cast<float>(y) + 0.5f) / kThumbnailHeight * 3.14159265f;
                for (std::uint32_t x = 0; x < kThumbnailWidth; ++x)
                {
                    const float phi = (static_cast<float>(x) + 0.5f) / kThumbnailWidth * 6.28318531f;
                    const glm::vec3 direction{
                        std::sin(theta) * std::cos(phi),
                        std::cos(theta),
                        std::sin(theta) * std::sin(phi)};
                    const glm::vec3 irradiance = glm::max(
                        glm::vec3{probe.sh0} + glm::vec3{probe.shX} * direction.x +
                            glm::vec3{probe.shY} * direction.y + glm::vec3{probe.shZ} * direction.z,
                        glm::vec3{0.0f});

                    const std::size_t offset =
                        (probeIndex * kThumbnailHeight + y) * kThumbnailWidth + x;
                    for (int channel = 0; channel < 3; ++channel)
                    {
                        const float value = irradiance[channel];
                        const float tonemapped = value / (1.0f + value);
                        const float encoded = std::pow(std::clamp(tonemapped, 0.0f, 1.0f), 1.0f / 2.2f);
                        pixels[offset * 4 + static_cast<std::size_t>(channel)] =
                            static_cast<std::uint8_t>(encoded * 255.0f + 0.5f);
                    }
                    pixels[offset * 4 + 3] = 255;
                }
            }
        }

        const mukki::rhi::TextureDesc desc{
            kThumbnailWidth,
            height,
            mukki::rhi::Format::R8G8B8A8Srgb,
            mukki::rhi::TextureUsage::Sampled,
            pixels.data(),
            pixels.size()};
        std::unique_ptr<mukki::rhi::Texture> texture = m_device->CreateTexture(desc);
        if (texture == nullptr)
        {
            return;
        }

        if (m_probeTexture != nullptr)
        {
            m_retiredProbeTextures.push_back(
                RetiredProbeTexture{std::move(m_probeTexture), m_probeTextureId, m_frameCount});
            m_probeTextureId = 0;
        }
        m_probeTexture = std::move(texture);
        m_probeTextureId = m_ui.AddTexture(*m_probeTexture);
    }

    // The UI image and its ImGui descriptor must outlive the frames that referenced them.
    void ReleaseRetiredProbeTextures()
    {
        const int grace = (m_device != nullptr
                               ? static_cast<int>(m_device->GetFramesInFlight())
                               : 2) +
                          2;
        for (std::size_t index = 0; index < m_retiredProbeTextures.size();)
        {
            if (m_frameCount - m_retiredProbeTextures[index].frame >= grace)
            {
                m_ui.RemoveTexture(m_retiredProbeTextures[index].id);
                m_retiredProbeTextures.erase(
                    m_retiredProbeTextures.begin() + static_cast<std::ptrdiff_t>(index));
            }
            else
            {
                ++index;
            }
        }
    }

    void ReleaseProbeTextures()
    {
        if (m_probeTextureId != 0)
        {
            m_ui.RemoveTexture(m_probeTextureId);
            m_probeTextureId = 0;
        }
        m_probeTexture.reset();
        for (const RetiredProbeTexture& retired : m_retiredProbeTextures)
        {
            m_ui.RemoveTexture(retired.id);
        }
        m_retiredProbeTextures.clear();
        m_probeReadback.clear();
    }

    struct FloorSettings
    {
        bool enabled = true;
        float topY = 0.0f;
        glm::vec2 center{0.0f};
        float halfExtentX = 50.0f;
        float halfExtentZ = 50.0f;
        float thickness = 1.0f;
    };

    struct RetiredProbeTexture
    {
        std::unique_ptr<mukki::rhi::Texture> texture{};
        ImTextureID id = 0;
        int frame = 0;
    };

    struct RetiredTerrainTexture
    {
        std::unique_ptr<mukki::rhi::Texture> texture{};
        ImTextureID id = 0;
        int frame = 0;
    };

    mukki::Camera m_camera{};
    mukki::FlyCameraController m_controller{};
    glm::mat4 m_previousViewProjection{1.0f};
    mukki::JobSystem m_jobSystem{};
    std::unique_ptr<mukki::rhi::Device> m_device{};
    std::unique_ptr<mukki::DeferredRenderer> m_renderer{};
    mukki::vulkan::UiLayer m_ui{};
    mukki::PhysicsWorld m_physics{};
    mukki::SceneDescription m_scene{};
    mukki::AudioEngine m_audio{};
    bool m_audioOff = false;
    mukki::AudioClipHandle m_musicClip = mukki::kInvalidAudioClip;
    mukki::AudioClipHandle m_ambienceClip = mukki::kInvalidAudioClip;
    mukki::AudioClipHandle m_jetClip = mukki::kInvalidAudioClip;
    mukki::AudioVoiceHandle m_jetVoice = mukki::kInvalidAudioVoice;
    bool m_jetAudioPrepared = false;
    bool m_jetLoop = true;
    bool m_jetEngineRunning = false;
    float m_jetVolumeDb = 0.0f;
    std::vector<mukki::AudioClipHandle> m_sceneAudioClips{};
    glm::vec3 m_previousListenerPosition{0.0f};
    FloorSettings m_floor{};
    std::uint32_t m_groundBody = 0;
    // ECS flight/fighter session and renderer migration adapter.
    mukki::ModelAssetInfoCache m_modelAssetInfo{};
    mukki::RendererSceneAdapter m_sceneAdapter{};
    std::unique_ptr<mukki::World> m_flightWorld{};
    std::unique_ptr<mukki::Scheduler> m_flightScheduler{};
    mukki::flight::FlightSystemSet m_flightSystems{};
    mukki::Entity m_flightPlayer = mukki::kInvalidEntity;
    int m_flightPlayerObjectIndex = -1;
    bool m_flightWorldReady = false;
    float m_flightMouseGain = 0.006f;
    float m_flightStickReturn = 2.5f;
    float m_flightCameraDistance = 160.0f;

    // Procedural afterburner plume driven by the flight throttle (DeferredRenderer::SetJetExhaust).
    bool m_jetExhaustEnabled = true;
    float m_jetExhaustLength = 1.4f;
    float m_jetExhaustRadius = 0.22f;
    float m_jetExhaustIntensity = 1.2f;
    glm::vec3 m_jetExhaustColor{4.0f, 2.6f, 1.2f};
    glm::vec3 m_jetExhaustOffset{0.0f};
    glm::mat4 m_jetExhaustBasis{1.0f};
    glm::vec3 m_jetExhaustNozzle{0.0f, 0.78f, 1.2f};
    bool m_jetExhaustPrepared = false;
    std::uint32_t m_renderExtentWidth = 0;
    std::uint32_t m_renderExtentHeight = 0;
    std::vector<mukki::GpuGiProbe> m_probeReadback{};
    std::unique_ptr<mukki::rhi::Texture> m_probeTexture{};
    std::vector<RetiredProbeTexture> m_retiredProbeTextures{};
    ImTextureID m_probeTextureId = 0;
    float m_probeReadbackTimer = 0.0f;
    float m_probeLiveInterval = 0.5f;
    mukki::TerrainSettings m_terrainSettings{};
    mukki::TerrainHeightfield m_terrain{};
    std::future<mukki::TerrainHeightfield> m_terrainFuture{};
    std::unique_ptr<mukki::rhi::Texture> m_terrainPreviewTexture{};
    std::vector<RetiredTerrainTexture> m_retiredTerrainTextures{};
    ImTextureID m_terrainPreviewId = 0;
    std::string m_terrainStatus{};
    bool m_terrainActive = false;
    bool m_terrainPreviewDirty = false;
    std::string m_iniPath{};
    std::vector<std::filesystem::path> m_sceneFiles{};
    std::filesystem::path m_scenesRoot{};
    std::filesystem::path m_pendingModelPath{};
    ImTextureID m_albedoTextureId = 0;
    ImTextureID m_normalTextureId = 0;
    ImTextureID m_positionTextureId = 0;
    ImTextureID m_motionTextureId = 0;
    std::filesystem::path m_shaderDirectory{};
    std::filesystem::path m_sceneBinaryDirectory{};
    std::filesystem::path m_sceneSourcePath{};
    std::filesystem::path m_requestedModel{};
    std::filesystem::path m_requestedScene{};
    std::filesystem::path m_requestedEnvironment{};
    std::filesystem::path m_assetLibraryRoot{};
    std::vector<std::filesystem::path> m_environmentMaps{};
    std::string m_sceneStatus{};
    float m_frameTimeMs = 0.0f;
    // Headless benchmark summary logged when `--frames` finishes (skips warmup frames).
    double m_benchmarkSumMs = 0.0;
    double m_benchmarkMaxMs = 0.0;
    int m_benchmarkSamples = 0;
    int m_benchmarkTargetMs = 30;
    int m_selectedLight = 0;
    int m_selectedObject = 0;
    int m_selectedProbe = -1;
    int m_probeFillCount = static_cast<int>(mukki::kMaxGiProbes);
    int m_probeFillTarget = -1;
    float m_probeFillInset = 0.08f;
    float m_probeFillBottom = 0.05f;
    float m_probeFillTop = 0.95f;
    int m_sceneFileIndex = 0;
    int m_maxFrames = 0;
    int m_frameCount = 0;
    inline static constexpr int kBenchmarkWarmupFrames = 15;
    bool m_terrainDemo = false;
    bool m_shadowMaskView = false;
    bool m_staticCamera = false;
    bool m_hideUi = false;
    bool m_sceneLightsDirty = false;
    bool m_physicsDirty = false;
    bool m_debugTexturesRegistered = false;
    bool m_renderedFrame = false;
    bool m_cursorReleased = false;
    bool m_showScenesWindow = true;
    bool m_showGiLightsWindow = true;
    bool m_showObjectsPhysicsWindow = true;
    bool m_showVolumetricsWindow = true;
    bool m_showTerrainWindow = true;
    bool m_showWaterWindow = true;
    bool m_showPcgWindow = true;
    bool m_showFlightWindow = true;

    // PCG decoration pipeline state (the PCG window).
    std::string m_pcgProgramText{};
    std::string m_pcgCatalogPath = "AssetLibrary/PCG/catalog.json";
    std::uint64_t m_pcgSeed = 1337ull;
    mukki::PcgDecorationBudgets m_pcgBudgets{};
    std::string m_pcgStatus{};
    std::vector<bool> m_pcgRuleEnabled{};
    std::future<PcgRunOutcome> m_pcgFuture{};
    std::optional<PcgRunOutcome> m_pcgOutcome{};
    bool m_showPcgMarkers = false;
    bool m_showPcgBorders = false;
    bool m_showPcgGizmosView = false;
    bool m_showGBuffer = true;
    bool m_showDemoWindow = false;
    bool m_layoutInitialized = false;
    bool m_hasSavedLayout = false;
    bool m_resetLayoutRequested = false;
    bool m_flightEnabled = false;
    bool m_probeLive = true;
    bool m_probePrunePending = false;
};

} // namespace

int main(int argc, char** argv)
{
    int maxFrames = 0;
    std::filesystem::path requestedModel{};
    std::filesystem::path requestedScene{};
    std::filesystem::path requestedEnvironment{};
    bool terrainDemo = false;
    bool shadowMaskView = false;
    bool staticCamera = false;
    bool hideUi = false;
    bool audioOff = false;
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
        {
            maxFrames = std::atoi(argv[i + 1]);
        }
        else if (std::strcmp(argv[i], "--terrain") == 0)
        {
            terrainDemo = true;
        }
        else if (std::strcmp(argv[i], "--shadow-mask") == 0)
        {
            shadowMaskView = true;
        }
        else if (std::strcmp(argv[i], "--static-camera") == 0)
        {
            staticCamera = true;
        }
        else if (std::strcmp(argv[i], "--hide-ui") == 0)
        {
            hideUi = true;
        }
        else if (std::strcmp(argv[i], "--audio-off") == 0)
        {
            audioOff = true;
        }
        else if (std::strcmp(argv[i], "--model") == 0 && i + 1 < argc)
        {
            requestedModel = argv[i + 1];
        }
        else if (std::strcmp(argv[i], "--scene") == 0 && i + 1 < argc)
        {
            requestedScene = argv[i + 1];
        }
        else if (std::strcmp(argv[i], "--env") == 0 && i + 1 < argc)
        {
            // Absolute so the environment dropdown can match the scanned library entries.
            std::error_code absoluteError{};
            const std::filesystem::path requested = argv[i + 1];
            requestedEnvironment = std::filesystem::absolute(requested, absoluteError);
            if (absoluteError)
            {
                requestedEnvironment = requested;
            }
        }
    }

    // Respect the headless override in addition to the CLI flag (used by CI / tests).
    if (std::getenv("MRE_AUDIO_OFF") != nullptr)
    {
        audioOff = true;
    }

    mukki::Log::Init(mukki::LogConfig{});

    int exitCode = EXIT_SUCCESS;
    try
    {
        const std::filesystem::path shaderDirectory =
            std::filesystem::absolute(argv[0]).parent_path() / "shaders";

        SandboxApp app{
            maxFrames,
            shaderDirectory,
            requestedModel,
            requestedScene,
            requestedEnvironment,
            terrainDemo,
            shadowMaskView,
            staticCamera,
            hideUi,
            audioOff};
        if (!app.Init(mukki::WindowDesc{}))
        {
            MRE_CRITICAL("Failed to initialize the application");
            mukki::Log::Shutdown();
            return EXIT_FAILURE;
        }

        app.Run();
        app.Shutdown();
    }
    catch (const std::exception& exception)
    {
        MRE_CRITICAL("Unhandled exception: {}", exception.what());
        exitCode = EXIT_FAILURE;
    }

    mukki::Log::Shutdown();
    return exitCode;
}
