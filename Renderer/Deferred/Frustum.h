#pragma once

#include <array>
#include <glm/glm.hpp>

namespace mukki
{

// Six clip planes of a view-projection matrix. Each plane stores (normal.xyz, distance) with a unit
// normal, so a sphere test compares world-space distances directly (inside when
// dot(normal, point) + distance >= -radius).
struct Frustum
{
    std::array<glm::vec4, 6> planes{};
};

// Extracts the frustum planes for the engine's Vulkan clip convention (depth range 0..1, matching
// GLM_FORCE_DEPTH_ZERO_TO_ONE). Returns an uninitialized (all-zero) frustum for degenerate matrices.
[[nodiscard]] Frustum ExtractFrustum(const glm::mat4& viewProjection);

// Conservative sphere/frustum overlap test. Returns false only when the sphere is fully outside at
// least one plane, so a false positive keeps the object visible (safe) while a false negative would
// cull it incorrectly. `radius` is the world-space sphere radius.
[[nodiscard]] bool FrustumIntersectsSphere(
    const Frustum& frustum,
    const glm::vec3& center,
    float radius);

} // namespace mukki
