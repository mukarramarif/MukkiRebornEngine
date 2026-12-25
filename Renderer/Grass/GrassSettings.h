#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace mukki
{

// Procedural grass rendered through mesh shaders (GPUOpen "Procedural grass rendering"). The patch
// grid streams around the camera: the cull pass derives patch positions from a world-aligned grid,
// samples the terrain heightfield on the GPU and emits the visible patches for the mesh shader.
struct GrassSettings
{
    bool enabled = true;
    // 2 m patches with 32 blades each give ~8 blades/m^2 in the full-detail near field; the cull
    // pass streams the whole grid around the camera and thins the blade count with distance.
    float patchSpacingMeters = 2.0f;   // world grid step between patch centres
    float patchRadiusMeters = 1.0f;    // blade scatter radius inside one patch
    float bladeHeightMeters = 0.65f;   // mean blade height (varied per patch)
    float bladeWidthMeters = 0.03f;    // half width of a fully detailed blade
    // Patches farther than this from the camera are culled. The grid always covers this radius
    // around the camera, so grass follows the viewer without a fixed coverage area.
    float endDistanceMeters = 150.0f;
    // Far meadow tier: a coarse grid of large patches extends the grass silhouette out to
    // `farEndDistanceMeters`. Each far patch grows a handful of very wide blades, so the extra
    // ring stays cheap while the meadow still reads from a sky or far view.
    float farEndDistanceMeters = 1000.0f;
    float farPatchSpacingMeters = 10.0f;
    std::uint32_t farMaxBladesPerPatch = 4u;
    float farWidthScale = 4.0f;
    // Fraction of endDistance where the per-patch blade count starts thinning toward 2 blades.
    float lodStartFraction = 0.3f;
    // Blades are grouped into this many tufts per patch. `clumpRadiusScale` sets the tuft radius
    // relative to the patch radius, so smaller values cluster the blades together more tightly.
    std::uint32_t clumpsPerPatch = 4u;
    float clumpRadiusScale = 0.38f;
    float windStrength = 0.18f;
    float windSpeed = 1.0f;
    float windDirectionRadians = 0.6f;
    float slopeLimitDegrees = 40.0f;
    float roughness = 0.85f;
    glm::vec3 baseColor{0.41f, 0.44f, 0.29f}; // linear albedo
    std::uint32_t seed = 2026u;
};

// Patch record written by grass_cull.comp.slang and read by grass.mesh.slang. 48 bytes.
struct GpuGrassPatch
{
    glm::vec4 positionHeight{0.0f}; // xyz: patch centre (world), w: mean blade height (m)
    glm::vec4 normalRadius{0.0f};   // xyz: terrain normal, w: blade scatter radius (m)
    // x: dominant blade yaw (rad), y: 32-bit patch seed (asfloat), z/w: unused
    glm::vec4 directionSeed{0.0f};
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

// Number of grid cells the cull pass evaluates each frame: a world-aligned square of patches around
// the camera large enough to cover `endDistanceMeters`. Must match the grid derivation in
// grass_cull.comp.slang.
[[nodiscard]] inline std::uint32_t GrassGridCellCount(const GrassSettings& settings)
{
    const float spacing = std::max(settings.patchSpacingMeters, 0.25f);
    const float endDistance = std::max(settings.endDistanceMeters, 1.0f);
    const int halfCount = static_cast<int>(std::ceil(endDistance / spacing));
    const std::uint32_t side = static_cast<std::uint32_t>(2 * halfCount + 1);
    return side * side;
}

// Number of far-tier grid cells the cull pass evaluates each frame (coarse ring out to
// `farEndDistanceMeters`). Must match the grid derivation in grass_cull.comp.slang.
[[nodiscard]] inline std::uint32_t GrassFarGridCellCount(const GrassSettings& settings)
{
    const float spacing = std::max(settings.farPatchSpacingMeters, 0.5f);
    const float endDistance = std::max(settings.farEndDistanceMeters, 1.0f);
    const int halfCount = static_cast<int>(std::ceil(endDistance / spacing));
    const std::uint32_t side = static_cast<std::uint32_t>(2 * halfCount + 1);
    return side * side;
}

// Push constants shared by grass_cull.comp.slang, grass.mesh.slang and grass.frag.slang.
struct GrassPushConstants
{
    // x: time (s), y: previous time (s), z: end distance (m), w: blade width (m)
    glm::vec4 timeParams{0.0f};
    // x: wind strength, y: wind speed, z: wind direction (rad), w: LOD start fraction
    glm::vec4 windParams{0.0f};
    // rgb: linear albedo, a: roughness
    glm::vec4 colorParams{0.0f};
    // x: blades per patch, y: G-buffer object index, z: near grid cell count, w: clumps per patch
    glm::uvec4 patchParams{0u};
    // x: heightfield size (m), y: half size (m), z: resolution (float), w: water level (m)
    glm::vec4 terrainParams{0.0f};
    // x: cell size (m), y: minimum normal.y (slope limit), z: near patch spacing (m), w: near patch radius (m)
    glm::vec4 gridParams{0.0f};
    // x: clump radius scale, y: seed salt, z/w: unused
    glm::vec4 clumpParams{0.0f};
    // x: far patch spacing (m), y: far patch radius (m), z: far end distance (m), w: far grid cell count
    glm::vec4 farParams{0.0f};
    // Per-draw tier state: x: visible patch list base, y: blade cap, z: blade width scale, w: capacity
    glm::vec4 tierParams{0.0f};
};
static_assert(sizeof(GrassPushConstants) == 144, "Unexpected grass push constant layout");

} // namespace mukki
