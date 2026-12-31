#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ECS/Entity.h"
#include "Scene/SceneComponentRegistry.h"
#include "Scene/SceneDescription.h"

namespace mukki
{

class World;

// Result of lowering a SceneDescription into an ECS World. Object entities follow the order of
// SceneDescription::objects; light and probe entities follow their respective scene arrays.
struct SceneLoadResult
{
    inline static constexpr std::size_t kInvalidIndex = static_cast<std::size_t>(-1);

    std::vector<Entity> objects{};
    std::vector<Entity> lights{};
    std::vector<Entity> probes{};
    Entity playerEntity = kInvalidEntity;
    std::size_t playerObjectIndex = kInvalidIndex;
};

// Lowers a scene (loaded from JSON or MRES v4-v17) into engine components + scene-authored
// components from `registry`. Unknown or unsupported component payloads fail with an error naming
// the component and object. Engine runtime components (WorldTransform, RenderObjectId, TracerLine)
// are registered automatically; scene-authored components are registered through the registry.
class SceneLoader
{
public:
    [[nodiscard]] static bool Load(
        const SceneDescription& scene,
        World& world,
        const SceneComponentRegistry& registry,
        SceneLoadResult& out,
        std::string& error);
};

} // namespace mukki
