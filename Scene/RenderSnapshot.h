#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include "Renderer/Lighting/Light.h"

namespace mukki
{

// Renderer-facing snapshot DTOs. They contain no ECS types: RenderExtractSystem fills them from
// components and the renderer (or its migration adapter) consumes them.
struct RenderMeshInstance
{
    std::uint64_t objectId = 0;
    std::string modelPath{};
    glm::mat4 transform{1.0f};
    bool visible = true;
};

struct RenderLightInstance
{
    std::uint64_t objectId = 0;
    Light light{};
};

struct RenderProbeInstance
{
    std::uint64_t objectId = 0;
    glm::vec3 position{0.0f};
    float radius = 0.5f;
    bool enabled = true;
};

struct RenderLine
{
    glm::vec3 from{0.0f};
    glm::vec3 to{0.0f};
    glm::vec4 color{1.0f};
};

struct RenderSnapshot
{
    std::vector<RenderMeshInstance> meshes{};
    std::vector<RenderLightInstance> lights{};
    std::vector<RenderProbeInstance> probes{};
    std::vector<RenderLine> lines{};
    std::uint64_t revision = 0;
};

} // namespace mukki
