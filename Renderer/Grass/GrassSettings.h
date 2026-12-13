#pragma once

#include <cstdint>

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace mukki
{

// Procedural grass rendered through mesh shaders (GPUOpen "Procedural grass rendering"). The
// renderer generates a deterministic patch grid from the terrain heightfield; one mesh shader
// workgroup grows a whole patch of Bezier grass blades, with the blade count reduced by distance.
struct GrassSettings
{
    bool enabled = true;
    // Patches are generated over a square around the world origin. Bounded coverage keeps the patch
    // buffer small; streaming the grid around the camera is a follow-up.
    float coverageRadiusMeters = 600.0f;
    float patchSpacingMeters = 4.0f;   // grid step between patch centres
    float patchRadiusMeters = 3.0f;    // blade scatter radius inside one patch
    float bladeHeightMeters = 0.65f;   // mean blade height (varied per patch)
    float bladeWidthMeters = 0.035f;   // half width of a fully detailed blade
    // Patches farther than this from the camera are culled entirely.
    float endDistanceMeters = 130.0f;
    // Fraction of endDistance where the per-patch blade count starts thinning toward 2 blades.
    float lodStartFraction = 0.35f;
    float windStrength = 0.18f;
    float windSpeed = 1.0f;
    float windDirectionRadians = 0.6f;
    float slopeLimitDegrees = 40.0f;
    float roughness = 0.85f;
    glm::vec3 baseColor{0.41f, 0.44f, 0.29f}; // linear albedo
    std::uint32_t seed = 2026u;
};

// Patch record shared with grass.slang. 48 bytes, 16-byte aligned.
struct GpuGrassPatch
{
    glm::vec4 positionHeight{0.0f}; // xyz: patch centre (world), w: mean blade height (m)
    glm::vec4 normalRadius{0.0f};   // xyz: terrain normal, w: blade scatter radius (m)
    glm::vec4 directionSeed{0.0f};  // x: dominant blade yaw (rad), y: seed in [0, 1), z/w: unused
};
static_assert(sizeof(GpuGrassPatch) == 48, "Unexpected grass patch layout");

// 8 vertices / 6 triangles per blade and at most 32 blades keeps the mesh shader output within the
// guaranteed 256 vertex / 256 primitive limits of VK_EXT_mesh_shader.
inline constexpr std::uint32_t kGrassMaxBladesPerPatch = 32;
inline constexpr std::uint32_t kGrassVerticesPerBlade = 8;
inline constexpr std::uint32_t kGrassTrianglesPerBlade = 6;
static_assert(kGrassMaxBladesPerPatch * kGrassVerticesPerBlade == 256);
static_assert(kGrassMaxBladesPerPatch * kGrassTrianglesPerBlade == 192);

inline constexpr std::uint32_t kGrassMeshGroupSize = 128;
inline constexpr std::uint32_t kGrassCullGroupSize = 64;

// Push constants shared by grass_cull.comp.slang, grass.mesh.slang and grass.frag.slang.
struct GrassPushConstants
{
    // x: time (s), y: previous time (s), z: end distance (m), w: blade width (m)
    glm::vec4 timeParams{0.0f};
    // x: wind strength, y: wind speed, z: wind direction (rad), w: LOD start fraction
    glm::vec4 windParams{0.0f};
    // rgb: linear albedo, a: roughness
    glm::vec4 colorParams{0.0f};
    // x: max blades per patch, y: G-buffer object index, z: patch count, w: unused
    glm::uvec4 patchParams{0u};
};
static_assert(sizeof(GrassPushConstants) == 64, "Unexpected grass push constant layout");

} // namespace mukki
