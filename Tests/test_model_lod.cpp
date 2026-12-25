#include "Assets/ModelLod.h"

#include <cmath>
#include <cstdint>
#include <span>

#include <glm/common.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <gtest/gtest.h>

namespace
{

// A static single-material wavy grid: enough triangles and curvature for meshoptimizer to
// simplify while keeping the silhouette.
mukki::GltfModel MakeGridModel(int cells)
{
    mukki::GltfModel model{};
    mukki::GltfPrimitive primitive{};
    primitive.materialIndex = 3;

    const int side = cells + 1;
    primitive.vertices.reserve(static_cast<std::size_t>(side * side));
    for (int z = 0; z < side; ++z)
    {
        for (int x = 0; x < side; ++x)
        {
            mukki::GltfVertex vertex{};
            vertex.position = glm::vec3{
                static_cast<float>(x) * 0.5f,
                std::sin(static_cast<float>(x * z) * 0.3f) * 0.25f,
                static_cast<float>(z) * 0.5f};
            vertex.normal = glm::vec3{0.0f, 1.0f, 0.0f};
            vertex.uv = glm::vec2{
                static_cast<float>(x) / static_cast<float>(cells),
                static_cast<float>(z) / static_cast<float>(cells)};
            primitive.vertices.push_back(vertex);
        }
    }
    for (int z = 0; z < cells; ++z)
    {
        for (int x = 0; x < cells; ++x)
        {
            const std::uint32_t a = static_cast<std::uint32_t>(z * side + x);
            const std::uint32_t b = a + 1u;
            const std::uint32_t c = a + static_cast<std::uint32_t>(side);
            const std::uint32_t d = c + 1u;
            primitive.indices.insert(primitive.indices.end(), {a, c, b, b, c, d});
        }
    }

    model.minBounds = glm::vec3{std::numeric_limits<float>::max()};
    model.maxBounds = glm::vec3{std::numeric_limits<float>::lowest()};
    for (const mukki::GltfVertex& vertex : primitive.vertices)
    {
        model.minBounds = glm::min(model.minBounds, vertex.position);
        model.maxBounds = glm::max(model.maxBounds, vertex.position);
    }
    model.vertexCount = primitive.vertices.size();
    model.triangleCount = primitive.indices.size() / 3u;
    model.primitives.push_back(primitive);
    model.meshPrimitives.push_back({0u});
    model.materials.resize(4u);

    mukki::GltfNode node{};
    node.name = "grid";
    node.meshIndex = 0;
    node.worldTransform = glm::mat4{1.0f};
    node.boundsMin = model.minBounds;
    node.boundsMax = model.maxBounds;
    model.nodes.push_back(std::move(node));
    model.rootNodes.push_back(0);
    return model;
}

} // namespace

TEST(ModelLod, SimplifiesAndCompactsGeometry)
{
    const mukki::GltfModel source = MakeGridModel(24);
    ASSERT_GT(source.triangleCount, 1000u);

    mukki::GltfModel lod{};
    ASSERT_TRUE(mukki::BuildModelLod(source, 0.25f, lod));

    ASSERT_EQ(lod.primitives.size(), 1u);
    const mukki::GltfPrimitive& primitive = lod.primitives[0];
    EXPECT_EQ(primitive.materialIndex, 3);
    EXPECT_TRUE(primitive.rasterize);
    // Only LOD 0 enters the ray tracing scene.
    EXPECT_FALSE(primitive.rayTracing);
    EXPECT_GT(lod.triangleCount, 0u);
    EXPECT_LT(lod.triangleCount, source.triangleCount / 2u);
    EXPECT_EQ(primitive.indices.size(), lod.triangleCount * 3u);
    EXPECT_EQ(lod.vertexCount, primitive.vertices.size());
    // Compacted vertices only: every kept vertex is referenced by an index.
    EXPECT_LE(lod.vertexCount, source.vertexCount);

    // LOD models reuse the base model's material indices and carry no textures of their own.
    EXPECT_TRUE(lod.materials.empty());
    ASSERT_EQ(lod.nodes.size(), 1u);
    EXPECT_EQ(lod.nodes[0].meshIndex, 0);
    ASSERT_EQ(lod.meshPrimitives.size(), 1u);
    EXPECT_EQ(lod.meshPrimitives[0].size(), 1u);

    // Simplified vertices are a subset of the source, so bounds cannot grow.
    EXPECT_GE(lod.minBounds.x, source.minBounds.x - 1.0e-4f);
    EXPECT_GE(lod.minBounds.y, source.minBounds.y - 1.0e-4f);
    EXPECT_GE(lod.minBounds.z, source.minBounds.z - 1.0e-4f);
    EXPECT_LE(lod.maxBounds.x, source.maxBounds.x + 1.0e-4f);
    EXPECT_LE(lod.maxBounds.y, source.maxBounds.y + 1.0e-4f);
    EXPECT_LE(lod.maxBounds.z, source.maxBounds.z + 1.0e-4f);
}

TEST(ModelLod, FullRatioKeepsGeometry)
{
    const mukki::GltfModel source = MakeGridModel(4);
    mukki::GltfModel lod{};
    ASSERT_TRUE(mukki::BuildModelLod(source, 1.0f, lod));
    EXPECT_EQ(lod.primitives.size(), 1u);
    EXPECT_EQ(lod.triangleCount, source.triangleCount);
    EXPECT_EQ(lod.vertexCount, source.vertexCount);
}

TEST(ModelLod, EmptyModelFails)
{
    const mukki::GltfModel empty{};
    mukki::GltfModel lod{};
    EXPECT_FALSE(mukki::BuildModelLod(empty, 0.5f, lod));
}

TEST(ModelLod, SelectsByDistanceWithHysteresis)
{
    const float thresholds[] = {100.0f, 300.0f};
    const std::span<const float> distances{thresholds};

    EXPECT_EQ(mukki::StaticLodForDistance(-5.0f, distances, 0u, 0.0f), 0u);
    EXPECT_EQ(mukki::StaticLodForDistance(0.0f, distances, 0u, 0.0f), 0u);
    EXPECT_EQ(mukki::StaticLodForDistance(99.0f, distances, 0u, 0.0f), 0u);
    EXPECT_EQ(mukki::StaticLodForDistance(100.0f, distances, 0u, 0.0f), 1u);
    EXPECT_EQ(mukki::StaticLodForDistance(299.0f, distances, 0u, 0.0f), 1u);
    EXPECT_EQ(mukki::StaticLodForDistance(300.0f, distances, 0u, 0.0f), 2u);
    EXPECT_EQ(mukki::StaticLodForDistance(10000.0f, distances, 0u, 0.0f), 2u);

    // 15% hysteresis: moving farther switches at the threshold, moving closer refines only once
    // clearly inside the finer band (below 85% of the threshold).
    EXPECT_EQ(mukki::StaticLodForDistance(110.0f, distances, 0u, 0.15f), 1u);
    EXPECT_EQ(mukki::StaticLodForDistance(95.0f, distances, 1u, 0.15f), 1u);
    EXPECT_EQ(mukki::StaticLodForDistance(86.0f, distances, 1u, 0.15f), 1u);
    EXPECT_EQ(mukki::StaticLodForDistance(84.0f, distances, 1u, 0.15f), 0u);
    EXPECT_EQ(mukki::StaticLodForDistance(260.0f, distances, 2u, 0.15f), 2u);
    EXPECT_EQ(mukki::StaticLodForDistance(250.0f, distances, 2u, 0.15f), 1u);

    // No thresholds means a single LOD; a stale current LOD never selects past the list.
    EXPECT_EQ(mukki::StaticLodForDistance(10000.0f, std::span<const float>{}, 3u, 0.15f), 0u);
    EXPECT_EQ(mukki::StaticLodForDistance(10000.0f, std::span<const float>{thresholds, 1u}, 5u, 0.15f), 1u);
}
