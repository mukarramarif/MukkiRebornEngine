#include "Renderer/Deferred/Frustum.h"

#include <glm/geometric.hpp>

namespace mukki
{
namespace
{

glm::vec4 NormalizePlane(const glm::vec4& plane)
{
    const float length = glm::length(glm::vec3{plane});
    return length > 0.0f ? plane / length : plane;
}

} // namespace

Frustum ExtractFrustum(const glm::mat4& viewProjection)
{
    // Rows of the column-major matrix. Clip space is x,y in [-w, w], z in [0, w] (Vulkan with a
    // zero-to-one depth range), so the planes are the row combinations below.
    const glm::vec4 row0{
        viewProjection[0][0],
        viewProjection[1][0],
        viewProjection[2][0],
        viewProjection[3][0]};
    const glm::vec4 row1{
        viewProjection[0][1],
        viewProjection[1][1],
        viewProjection[2][1],
        viewProjection[3][1]};
    const glm::vec4 row2{
        viewProjection[0][2],
        viewProjection[1][2],
        viewProjection[2][2],
        viewProjection[3][2]};
    const glm::vec4 row3{
        viewProjection[0][3],
        viewProjection[1][3],
        viewProjection[2][3],
        viewProjection[3][3]};

    Frustum frustum{};
    frustum.planes[0] = NormalizePlane(row3 + row0); // left:   x >= -w
    frustum.planes[1] = NormalizePlane(row3 - row0); // right:  x <= w
    frustum.planes[2] = NormalizePlane(row3 + row1); // bottom: y >= -w
    frustum.planes[3] = NormalizePlane(row3 - row1); // top:    y <= w
    frustum.planes[4] = NormalizePlane(row2);        // near:   z >= 0
    frustum.planes[5] = NormalizePlane(row3 - row2); // far:    z <= w
    return frustum;
}

bool FrustumIntersectsSphere(const Frustum& frustum, const glm::vec3& center, float radius)
{
    const float clampedRadius = radius > 0.0f ? radius : 0.0f;
    for (const glm::vec4& plane : frustum.planes)
    {
        const float distance = glm::dot(glm::vec3{plane}, center) + plane.w;
        if (distance < -clampedRadius)
        {
            return false;
        }
    }
    return true;
}

} // namespace mukki
