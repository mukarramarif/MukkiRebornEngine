#include "Runtime/GameUiOverlay.h"

#include <algorithm>

#include <imgui.h>

namespace mukki
{

namespace
{

constexpr float kAimCursorMarginPixels = 28.0f;

void DrawTextGroup(const GameUiFrame& frame, GameUiAnchor anchor)
{
    bool any = false;
    for (const GameUiText& text : frame.texts)
    {
        if (text.anchor == anchor)
        {
            any = true;
            break;
        }
    }
    if (!any)
    {
        return;
    }

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    if (anchor == GameUiAnchor::TopCenter)
    {
        ImGui::SetNextWindowPos(
            ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + 16.0f),
            ImGuiCond_Always,
            ImVec2(0.5f, 0.0f));
    }
    else
    {
        ImGui::SetNextWindowPos(
            ImVec2(viewport->WorkPos.x + 16.0f, viewport->WorkPos.y + 16.0f),
            ImGuiCond_Always,
            ImVec2(0.0f, 0.0f));
    }
    ImGui::SetNextWindowBgAlpha(0.35f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                                   ImGuiWindowFlags_NoInputs;
    const char* windowName = anchor == GameUiAnchor::TopCenter ? "##GameHudTopCenter" : "##GameHudTopLeft";
    ImGui::Begin(windowName, nullptr, flags);
    bool first = true;
    for (const GameUiText& text : frame.texts)
    {
        if (text.anchor != anchor)
        {
            continue;
        }
        if (!first)
        {
            ImGui::SameLine(0.0f, 18.0f);
        }
        ImGui::TextUnformatted(text.text.c_str());
        first = false;
    }
    ImGui::End();
}

} // namespace

void DrawGameUiOverlay(const GameUiFrame& frame)
{
    DrawTextGroup(frame, GameUiAnchor::TopCenter);
    DrawTextGroup(frame, GameUiAnchor::TopLeft);

    if (frame.reticles.empty() || frame.viewportPixels.z <= 0.0f || frame.viewportPixels.w <= 0.0f)
    {
        return;
    }

    const float minX = frame.viewportPixels.x + kAimCursorMarginPixels;
    const float maxX = frame.viewportPixels.x + frame.viewportPixels.z - kAimCursorMarginPixels;
    const float minY = frame.viewportPixels.y + kAimCursorMarginPixels;
    const float maxY = frame.viewportPixels.y + frame.viewportPixels.w - kAimCursorMarginPixels;
    ImDrawList* drawList = ImGui::GetBackgroundDrawList();
    for (const GameUiReticle& reticle : frame.reticles)
    {
        const float x = std::clamp(reticle.screenPosition.x, minX, std::max(minX, maxX));
        const float y = std::clamp(reticle.screenPosition.y, minY, std::max(minY, maxY));
        const ImU32 color = reticle.offscreen ? IM_COL32(255, 176, 64, 220) : IM_COL32(255, 238, 190, 235);
        const ImVec2 center{x, y};
        drawList->AddCircle(center, 12.0f, color, 32, 2.0f);
        drawList->AddCircle(center, 2.5f, color, 12, 1.5f);
        drawList->AddLine(ImVec2{x - 22.0f, y}, ImVec2{x - 8.0f, y}, color, 2.0f);
        drawList->AddLine(ImVec2{x + 8.0f, y}, ImVec2{x + 22.0f, y}, color, 2.0f);
        drawList->AddLine(ImVec2{x, y - 22.0f}, ImVec2{x, y - 8.0f}, color, 2.0f);
        drawList->AddLine(ImVec2{x, y + 8.0f}, ImVec2{x, y + 22.0f}, color, 2.0f);
    }
}

} // namespace mukki
