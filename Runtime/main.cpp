#include "Application/Application.h"
#include "Application/Camera.h"
#include "Application/Input.h"
#include "Application/Keybinds.h"
#include "Audio/AudioEngine.h"
#include "Core/JobSystem.h"
#include "Renderer/Deferred/DeferredRenderer.h"
#include "Renderer/RHI/Device.h"
#include "Renderer/Vulkan/Core/VkDevice.h"
#include "Renderer/Vulkan/UiLayer.h"
#include "Runtime/GameAudioHost.h"
#include "Runtime/GameUiOverlay.h"
#include "Core/Game/ProjectManifest.h"
#include "Runtime/RuntimeHost.h"
#include "Scene/SceneBinary.h"
#include "Scene/SceneDescription.h"
#include "Scene/SceneJson.h"
#include "Utilities/Log.h"
#include "Utilities/PathUtils.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <GLFW/glfw3.h>
#include <glm/gtc/constants.hpp>
#include <imgui.h>

namespace
{

struct RuntimeOptions
{
    int maxFrames = 0;
    std::filesystem::path project{};
    std::string gameModule{};
    std::filesystem::path scene{};
    std::filesystem::path environment{};
    bool hideUi = false;
    bool audioOff = false;
};

void PrintUsage()
{
    std::fprintf(
        stderr,
        "usage: mukki_runtime --project <project.json> [--scene <scene.json|scene.mres>] [--game <module>]\n"
        "       [--frames N] [--hide-ui] [--audio-off] [--env <map.hdr>]\n");
}

bool LoadSceneFile(const std::filesystem::path& path, mukki::SceneDescription& scene, std::string& error)
{
    error.clear();
    const std::string extension = mukki::PathToUtf8(path.extension());
    if (extension == ".json")
    {
        if (!mukki::SceneJson::Load(path, scene, error))
        {
            return false;
        }
        return mukki::PrepareSceneDecorations(scene, error);
    }
    if (extension == ".mres")
    {
        std::error_code existsError{};
        if (!std::filesystem::exists(path, existsError))
        {
            std::filesystem::path jsonPath = path;
            jsonPath.replace_extension(".json");
            if (std::filesystem::exists(jsonPath, existsError))
            {
                return LoadSceneFile(jsonPath, scene, error);
            }
        }
        return mukki::SceneBinary::Read(path, scene, error);
    }
    error = "unsupported scene file extension: " + mukki::PathToUtf8(path);
    return false;
}

class RuntimeApp final : public mukki::Application
{
public:
    RuntimeApp(RuntimeOptions options, std::filesystem::path shaderDirectory)
        : m_options(std::move(options))
        , m_shaderDirectory(std::move(shaderDirectory))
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
        keybinds.Bind("host.toggleCursor", mukki::Binding::Key(GLFW_KEY_TAB));
        keybinds.Bind("app.quit", mukki::Binding::Key(GLFW_KEY_ESCAPE));

        m_camera.SetPerspective(1.0471975512f, GetWindow().GetAspectRatio(), 0.1f, 1000.0f);
        m_camera.SetPosition(glm::vec3{4.0f, 2.5f, 5.0f});
        m_camera.SetRotation(-0.65f, -0.3f);

        mukki::rhi::DeviceDesc deviceDesc{};
        deviceDesc.nativeWindowHandle = GetWindow().GetHandle();
        deviceDesc.applicationName = "Mukki Runtime";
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

        m_renderExtentWidth = m_device->GetSwapchainInfo().extent.width;
        m_renderExtentHeight = m_device->GetSwapchainInfo().extent.height;

        if (!m_ui.Init(*m_device, GetWindow().GetHandle()))
        {
            MRE_CRITICAL("Failed to initialize the ImGui layer");
            RequestExit();
            return;
        }
        // Share the ImGui context created inside the engine DLL with this executable's ImGui copy.
        ImGui::SetCurrentContext(m_ui.GetContext());

        const bool audioOff = m_options.audioOff || std::getenv("MRE_AUDIO_OFF") != nullptr;
        mukki::AudioSettings audioSettings{};
        audioSettings.backend = audioOff ? mukki::AudioBackend::Null : mukki::AudioBackend::Auto;
        audioSettings.maxVoices = 64;
        if (!m_audio.Init(audioSettings))
        {
            MRE_WARN("Failed to initialize audio; running silent");
        }

        const std::filesystem::path executableDirectory =
            std::filesystem::absolute(m_executablePath).parent_path();

        mukki::ProjectManifest manifest{};
        if (!m_options.project.empty())
        {
            std::string error{};
            if (!mukki::ProjectManifest::Load(m_options.project, manifest, error))
            {
                MRE_CRITICAL("{}", error);
                RequestExit();
                return;
            }
            if (!manifest.name.empty())
            {
                MRE_INFO("Project: {}", manifest.name);
            }
        }

        std::filesystem::path modulePath{};
        if (!m_options.gameModule.empty())
        {
            std::vector<std::filesystem::path> searchDirectories{executableDirectory, std::filesystem::current_path()};
            if (!manifest.projectDirectory.empty())
            {
                searchDirectories.insert(searchDirectories.begin(), manifest.projectDirectory);
            }
            modulePath = mukki::ResolveGameModulePath(m_options.gameModule, searchDirectories);
        }
        else if (!manifest.gameModule.empty())
        {
            modulePath = manifest.ResolveModulePath(executableDirectory);
        }

        if (!modulePath.empty())
        {
            std::string error{};
            if (!m_runtimeHost.LoadModule(modulePath, error))
            {
                MRE_CRITICAL("{}", error);
                RequestExit();
                return;
            }
            m_runtimeHost.BindInputActions(GetKeybinds());
        }

        std::filesystem::path scenePath = m_options.scene;
        if (scenePath.empty())
        {
            scenePath = manifest.ResolveDefaultScenePath();
        }
        else if (scenePath.is_relative())
        {
            std::filesystem::path candidate = manifest.projectDirectory.empty()
                                                   ? scenePath
                                                   : manifest.projectDirectory / scenePath;
            if (std::filesystem::exists(candidate))
            {
                scenePath = candidate;
            }
        }
        if (scenePath.empty())
        {
            MRE_CRITICAL("No scene specified: pass --scene <path> or --project <manifest>");
            RequestExit();
            return;
        }

        std::string error{};
        if (!LoadSceneFile(scenePath, m_scene, error))
        {
            MRE_CRITICAL("Failed to load scene '{}': {}", mukki::PathToUtf8(scenePath), error);
            RequestExit();
            return;
        }
        MRE_INFO("Runtime scene '{}' loaded from '{}'", m_scene.name, mukki::PathToUtf8(scenePath));

        if (!m_renderer->LoadScene(m_scene))
        {
            MRE_CRITICAL("The renderer failed to load scene '{}'", m_scene.name);
            RequestExit();
            return;
        }

        const auto resolveAsset = [this](const std::filesystem::path& path) {
            if (path.empty() || path.is_absolute() || m_scene.assetRoot.empty())
            {
                return path;
            }
            return m_scene.assetRoot / path;
        };
        if (m_scene.hasEnvironment)
        {
            mukki::EnvironmentSettings environment = m_renderer->GetEnvironmentSettings();
            environment.environmentMap = resolveAsset(m_scene.environment.map);
            environment.intensity = m_scene.environment.intensity;
            m_renderer->SetEnvironmentSettings(environment);
        }
        if (!m_options.environment.empty())
        {
            mukki::EnvironmentSettings environment = m_renderer->GetEnvironmentSettings();
            environment.environmentMap = m_options.environment;
            m_renderer->SetEnvironmentSettings(environment);
        }
        if (m_scene.hasClouds)
        {
            m_renderer->SetCloudSettings(m_scene.clouds);
        }
        m_renderer->SetGroundVisible(!m_scene.terrain.enabled);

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

        bool hasWorldCollision = m_scene.terrain.enabled;
        for (const mukki::SceneObject& object : m_scene.objects)
        {
            if (object.physics.body == mukki::ScenePhysicsBody::Static)
            {
                hasWorldCollision = true;
                break;
            }
        }
        const float groundY = hasWorldCollision ? 0.0f : -1000000.0f;
        if (!m_runtimeHost.CreateSession(m_scene, *m_renderer, groundY, error))
        {
            MRE_CRITICAL("Failed to create runtime session: {}", error);
            RequestExit();
            return;
        }
        MRE_INFO("Runtime session ready");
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
        if (keybinds.IsActionPressed("host.toggleCursor"))
        {
            m_cursorReleased = !m_cursorReleased;
        }
        const bool freeCursor = m_cursorReleased || keybinds.IsActionDown("camera.freeCursor");
        const bool lookEnabled = !freeCursor;
        if (input.IsCursorCaptured() != lookEnabled)
        {
            GetInput().SetCursorCaptured(lookEnabled);
        }

        m_runtimeHost.Update(deltaTime, input.GetState(), keybinds, lookEnabled);

        const float aspect = GetWindow().GetAspectRatio();
        if (!m_runtimeHost.ApplyGameCamera(m_camera, aspect))
        {
            m_camera.SetPerspective(1.0471975512f, aspect, 0.1f, 1000.0f);
            mukki::CameraInput cameraInput{};
            cameraInput.move.x = keybinds.GetAxis("camera.left", "camera.right");
            cameraInput.move.y = keybinds.GetAxis("camera.backward", "camera.forward");
            cameraInput.vertical = keybinds.GetAxis("camera.down", "camera.up");
            cameraInput.look = input.GetState().mouseDelta;
            cameraInput.fast = keybinds.IsActionDown("camera.fast");
            cameraInput.lookEnabled = lookEnabled;
            m_controller.Update(m_camera, cameraInput, deltaTime);
        }

        if (GetWindow().WasResized())
        {
            const std::uint32_t width = static_cast<std::uint32_t>(GetWindow().GetWidth());
            const std::uint32_t height = static_cast<std::uint32_t>(GetWindow().GetHeight());
            m_renderExtentWidth = width;
            m_renderExtentHeight = height;
            m_device->Resize(mukki::rhi::Extent2D{width, height});
            m_renderer->Resize(width, height);
            GetWindow().ClearResizedFlag();
        }

        m_renderer->UpdateAnimations(deltaTime);
        UpdateAudio(deltaTime);

        ++m_frameCount;
        if (m_options.maxFrames > 0 && m_frameCount >= m_options.maxFrames)
        {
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

        const mukki::rhi::Extent2D swapchainExtent = m_device->GetSwapchainInfo().extent;
        if (swapchainExtent.width != m_renderExtentWidth || swapchainExtent.height != m_renderExtentHeight)
        {
            m_renderExtentWidth = swapchainExtent.width;
            m_renderExtentHeight = swapchainExtent.height;
            m_renderer->Resize(swapchainExtent.width, swapchainExtent.height);
        }

        mukki::rhi::CommandList& commandList = m_device->GetCommandList();
        commandList.Begin();
        m_ui.BeginFrame();
        if (!m_options.hideUi && m_runtimeHost.HasSession())
        {
            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            mukki::GameUiFrame frame{};
            m_runtimeHost.BuildGameUi(
                frame,
                *m_runtimeHost.GetWorld(),
                m_camera.GetViewProjectionMatrix(),
                glm::vec4{viewport->Pos.x, viewport->Pos.y, viewport->Size.x, viewport->Size.y});
            mukki::DrawGameUiOverlay(frame);
        }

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
    }

    void OnShutdown() override
    {
        if (m_device != nullptr)
        {
            m_device->WaitIdle();
        }
        if (m_audio.IsInitialized())
        {
            m_audioHost.Shutdown(m_audio);
        }
        m_runtimeHost.UnloadModule();
        m_ui.Shutdown();
        m_audio.Shutdown();
        m_renderer.reset();
        m_device.reset();
    }

public:
    void SetExecutablePath(std::filesystem::path path) { m_executablePath = std::move(path); }

private:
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
        if (m_runtimeHost.HasSession())
        {
            m_audioHost.Update(m_audio, m_runtimeHost.GetFrameOutput().engineAudio);
        }
        m_audio.Update(deltaTime);
    }

    RuntimeOptions m_options{};
    std::filesystem::path m_shaderDirectory{};
    std::filesystem::path m_executablePath{};
    mukki::JobSystem m_jobSystem{};
    std::unique_ptr<mukki::rhi::Device> m_device{};
    std::unique_ptr<mukki::DeferredRenderer> m_renderer{};
    mukki::vulkan::UiLayer m_ui{};
    mukki::AudioEngine m_audio{};
    mukki::RuntimeHost m_runtimeHost{};
    mukki::GameAudioHost m_audioHost{};
    mukki::Camera m_camera{};
    mukki::FlyCameraController m_controller{};
    glm::mat4 m_previousViewProjection{1.0f};
    glm::vec3 m_previousListenerPosition{0.0f};
    mukki::SceneDescription m_scene{};
    std::uint32_t m_renderExtentWidth = 0;
    std::uint32_t m_renderExtentHeight = 0;
    int m_frameCount = 0;
    bool m_cursorReleased = false;
};

} // namespace

int main(int argc, char** argv)
{
    RuntimeOptions options{};
    for (int index = 1; index < argc; ++index)
    {
        if (std::strcmp(argv[index], "--frames") == 0 && index + 1 < argc)
        {
            options.maxFrames = std::atoi(argv[++index]);
        }
        else if (std::strcmp(argv[index], "--project") == 0 && index + 1 < argc)
        {
            options.project = argv[++index];
        }
        else if (std::strcmp(argv[index], "--game") == 0 && index + 1 < argc)
        {
            options.gameModule = argv[++index];
        }
        else if (std::strcmp(argv[index], "--scene") == 0 && index + 1 < argc)
        {
            options.scene = argv[++index];
        }
        else if (std::strcmp(argv[index], "--env") == 0 && index + 1 < argc)
        {
            std::error_code error{};
            options.environment = std::filesystem::absolute(argv[++index], error);
            if (error)
            {
                options.environment = argv[index];
            }
        }
        else if (std::strcmp(argv[index], "--hide-ui") == 0)
        {
            options.hideUi = true;
        }
        else if (std::strcmp(argv[index], "--audio-off") == 0)
        {
            options.audioOff = true;
        }
        else if (std::strcmp(argv[index], "--help") == 0 || std::strcmp(argv[index], "-h") == 0)
        {
            PrintUsage();
            return EXIT_SUCCESS;
        }
        else
        {
            std::fprintf(stderr, "unknown argument: %s\n", argv[index]);
            PrintUsage();
            return EXIT_FAILURE;
        }
    }

    if (options.project.empty() && options.scene.empty())
    {
        PrintUsage();
        return EXIT_FAILURE;
    }

    mukki::Log::Init(mukki::LogConfig{});
    int exitCode = EXIT_SUCCESS;
    try
    {
        const std::filesystem::path executablePath = std::filesystem::absolute(argv[0]);
        const std::filesystem::path shaderDirectory = executablePath.parent_path() / "shaders";
        RuntimeApp app{options, shaderDirectory};
        app.SetExecutablePath(executablePath);
        if (!app.Init(mukki::WindowDesc{}))
        {
            MRE_CRITICAL("Failed to initialize the runtime application");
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
