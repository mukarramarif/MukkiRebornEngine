#pragma once

#include <cstdint>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace mukki
{

// Procedural jet exhaust / afterburner plume. The renderer builds a cone behind the nozzle in the
// vertex shader and shades it additively over the lit image (jet_exhaust.vert/frag.slang).
struct JetExhaustSettings
{
    bool enabled = false;
    // Plane world transform (translation * orientation * model alignment). The plume extends along
    // this transform's local +Z, so the caller aligns +Z with the engine nozzle direction.
    glm::mat4 transform{1.0f};
    // Nozzle position in the exhaust-local space of `transform`.
    glm::vec3 nozzleOffset{0.0f, 0.65f, 1.15f};
    float throttle = 1.0f;        // 0..1: scales plume length, radius and brightness
    float lengthMeters = 1.5f;
    float radiusMeters = 0.22f;
    float intensity = 1.0f;
    glm::vec3 coreColor{4.0f, 2.6f, 1.2f}; // HDR
    float outerColorScale = 0.25f;         // outer tail = coreColor * scale
};

// Must match JetExhaustPushConstants in Renderer/Shaders/jet_exhaust.slang.
struct JetExhaustPushConstants
{
    glm::mat4 transform{1.0f};
    glm::vec4 nozzleThrottle{0.0f}; // xyz: nozzle offset, w: throttle
    glm::vec4 params{0.0f};         // x: time, y: length, z: radius, w: intensity
    glm::vec4 colors{0.0f};         // rgb: core color, a: outer color scale
};
static_assert(sizeof(JetExhaustPushConstants) == 112, "Unexpected jet exhaust push constant layout");

inline constexpr std::uint32_t kJetExhaustSegments = 24;
inline constexpr std::uint32_t kJetExhaustRings = 10;
inline constexpr std::uint32_t kJetExhaustVertexCount =
    kJetExhaustSegments * kJetExhaustRings * 6;

} // namespace mukki
