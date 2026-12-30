#pragma once

#include "Renderer/RHI/Device.h"
#include "Renderer/RHI/Resources.h"

#include <imgui.h>

struct GLFWwindow;
struct ImGuiContext;

namespace mukki::vulkan
{

class VkDevice;

class UiLayer
{
public:
    UiLayer() = default;
    ~UiLayer();

    UiLayer(const UiLayer&) = delete;
    UiLayer& operator=(const UiLayer&) = delete;

    bool Init(rhi::Device& device, GLFWwindow* window);
    void Shutdown();

    void BeginFrame();
    void EndFrame(rhi::CommandList& commandList);

    [[nodiscard]] ImTextureID AddTexture(const rhi::Texture& texture);
    void RemoveTexture(ImTextureID textureId);

    [[nodiscard]] bool IsInitialized() const { return m_initialized; }

    // ImGui is a static library linked into both the shared engine and its host executables.
    // Hosts must point their ImGui copy at the engine's context after Init so both operate on the
    // same context object (instead of two independent GImGui copies).
    [[nodiscard]] ImGuiContext* GetContext() const;

private:
    VkDevice* m_device = nullptr;
    bool m_initialized = false;
};

} // namespace mukki::vulkan
