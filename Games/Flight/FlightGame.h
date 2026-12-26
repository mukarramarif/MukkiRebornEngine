#pragma once

#include <string>

#include "ECS/Entity.h"
#include "ECS/Scheduler.h"
#include "Scene/SceneLoader.h"

namespace mukki
{

class ModelAssetInfoCache;
class RenderExtractSystem;
class World;

namespace flight
{

// Registers every engine and flight component used by the flight/fighter world. Idempotent.
void RegisterFlightWorldComponents(World& world);

struct FlightSystemSet
{
    RenderExtractSystem* renderExtract = nullptr;
};

// Adds the engine transform propagation + render extraction systems and all flight/fighter systems
// to `scheduler` in their phase order. `assetInfo` is used by the chase camera for bounds-aware
// camera offsets; pass nullptr for a simple distance-only chase camera.
[[nodiscard]] FlightSystemSet AddFlightSystems(
    Scheduler& scheduler,
    const ModelAssetInfoCache* assetInfo = nullptr,
    float uniformModelScale = 1.0f);

// Adds the player's flight/fighter components, starts the round state and builds StaticObstacle
// bounds for authored static-physics scene objects from CPU model metadata (not the renderer).
// `loaded` comes from SceneLoader::Load on the same world and scene.
[[nodiscard]] bool PrepareFlightScene(
    const SceneDescription& scene,
    const SceneLoadResult& loaded,
    World& world,
    const ModelAssetInfoCache* assetInfo,
    float uniformModelScale,
    float groundY,
    Entity& outPlayer,
    std::string& error);

} // namespace flight
} // namespace mukki
