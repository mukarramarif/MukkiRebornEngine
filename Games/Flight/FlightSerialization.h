#pragma once

#include "Scene/SceneComponentRegistry.h"

namespace mukki::flight
{

// Registers the game's scene-serialisable components (currently FighterSettings) with a scene
// component registry. The engine components come from RegisterEngineSceneComponents().
void RegisterFlightSceneComponents(SceneComponentRegistry& registry);

} // namespace mukki::flight
