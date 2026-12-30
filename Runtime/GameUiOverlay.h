#pragma once

#include "Core/Game/GameModule.h"

namespace mukki
{

// Renders the generic GameUiFrame primitive DTOs (HUD text lines + aiming reticle) through ImGui.
// Shared by the runtime and the editor's play-in-editor view; game modules never include ImGui.
void DrawGameUiOverlay(const GameUiFrame& frame);

} // namespace mukki
