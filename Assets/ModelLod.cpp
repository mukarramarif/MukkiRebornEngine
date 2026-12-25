#include "Assets/ModelLod.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

#include <meshoptimizer.h>

namespace mukki
{

bool BuildModelLod(const GltfModel& source, float ratio, GltfModel& out, float targetError)
{
    out = GltfModel{};
    out.minBounds = glm::vec3{std::numeric_limits<float>::max()};
    out.maxBounds = glm::vec3{std::numeric_limits<float>::lowest()};

    const float clampedRatio = std::clamp(ratio, 0.01f, 1.0f);
    out.primitives.reserve(source.primitives.size());

    for (const GltfPrimitive& primitive : source.primitives)
    {
        if (primitive.vertices.empty() || primitive.indices.size() < 3u)
        {
            continue;
        }

        GltfPrimitive lod{};
        lod.materialIndex = primitive.materialIndex;
        lod.rasterize = true;
        lod.rayTracing = false;

        const std::size_t indexCount = (primitive.indices.size() / 3u) * 3u;
        const std::size_t targetIndices = std::max<std::size_t>(
            3u,
            static_cast<std::size_t>(static_cast<float>(indexCount) * clampedRatio));

        std::vector<std::uint32_t> simplified(indexCount, 0u);
        std::size_t simplifiedCount = 0;
        if (clampedRatio < 0.999f && indexCount > 12u)
        {
            simplifiedCount = meshopt_simplify(
                simplified.data(),
                primitive.indices.data(),
                indexCount,
                &primitive.vertices.front().position.x,
                primitive.vertices.size(),
                sizeof(GltfVertex),
                targetIndices,
                std::max(targetError, 0.0f),
                0u);
        }

        if (simplifiedCount < 3u || simplifiedCount >= indexCount)
        {
            // Simplification failed or was rejected: keep the full geometry for this primitive.
            lod.vertices = primitive.vertices;
            lod.indices.assign(primitive.indices.begin(), primitive.indices.begin() + indexCount);
        }
        else
        {
            simplified.resize(simplifiedCount);
            std::vector<std::uint32_t> remap(primitive.vertices.size(), 0xFFFFFFFFu);
            lod.vertices.reserve(std::min(primitive.vertices.size(), simplifiedCount));
            lod.indices.reserve(simplifiedCount);
            for (const std::uint32_t index : simplified)
            {
                if (index >= primitive.vertices.size())
                {
                    continue;
                }
                std::uint32_t& mapped = remap[index];
                if (mapped == 0xFFFFFFFFu)
                {
                    mapped = static_cast<std::uint32_t>(lod.vertices.size());
                    lod.vertices.push_back(primitive.vertices[index]);
                }
                lod.indices.push_back(mapped);
            }
            lod.indices.resize((lod.indices.size() / 3u) * 3u);
            if (lod.indices.empty())
            {
                lod.vertices = primitive.vertices;
                lod.indices.assign(primitive.indices.begin(), primitive.indices.begin() + indexCount);
            }
        }

        if (lod.vertices.empty() || lod.indices.empty())
        {
            continue;
        }
        for (const GltfVertex& vertex : lod.vertices)
        {
            out.minBounds = glm::min(out.minBounds, vertex.position);
            out.maxBounds = glm::max(out.maxBounds, vertex.position);
        }
        out.primitives.push_back(std::move(lod));
    }

    if (out.primitives.empty())
    {
        return false;
    }

    out.meshPrimitives.emplace_back();
    for (std::uint32_t primitiveIndex = 0; primitiveIndex < out.primitives.size(); ++primitiveIndex)
    {
        out.meshPrimitives[0].push_back(primitiveIndex);
        const GltfPrimitive& primitive = out.primitives[primitiveIndex];
        out.vertexCount += primitive.vertices.size();
        out.triangleCount += primitive.indices.size() / 3u;
    }

    GltfNode node{};
    node.name = "lod";
    node.meshIndex = 0;
    node.worldTransform = glm::mat4{1.0f};
    node.boundsMin = out.minBounds;
    node.boundsMax = out.maxBounds;
    out.nodes.push_back(std::move(node));
    out.rootNodes.push_back(0);
    return true;
}

std::uint32_t StaticLodForDistance(
    float distanceMeters,
    std::span<const float> distancesMeters,
    std::uint32_t currentLod,
    float hysteresis)
{
    const float distance = std::max(distanceMeters, 0.0f);
    const float margin = 1.0f - std::clamp(hysteresis, 0.0f, 0.5f);
    std::uint32_t target = 0;
    for (std::uint32_t lod = 1u; lod <= distancesMeters.size(); ++lod)
    {
        const float threshold = std::max(distancesMeters[lod - 1u], 0.0f);
        const float bias = lod <= currentLod ? margin : 1.0f;
        if (distance >= threshold * bias)
        {
            target = lod;
        }
        else
        {
            break;
        }
    }
    return target;
}

} // namespace mukki
