#include "Terrain/TerrainMesh.h"

#include "Utilities/Assert.h"
#include "Utilities/Log.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace mukki
{

namespace
{

void SetupTerrainMaterial(GltfModel& model, const TerrainHeightfield& heightfield)
{
    GltfMaterial material{};
    material.baseColorFactor = glm::vec4{1.0f};
    material.metallicFactor = 0.0f;
    material.roughnessFactor = 0.92f;
    material.baseColorTexture = 0;
    model.materials.push_back(material);

    GltfTexture texture{};
    texture.imageIndex = 0;
    texture.wrapS = GltfWrapMode::ClampToEdge;
    texture.wrapT = GltfWrapMode::ClampToEdge;
    model.textures.push_back(texture);

    GltfImage image{};
    const std::uint32_t albedoResolution =
        heightfield.albedoResolution > 0u ? heightfield.albedoResolution : heightfield.SideVertices();
    MRE_ASSERT(
        heightfield.albedo.size() ==
            static_cast<std::size_t>(albedoResolution) * albedoResolution * 4u,
        "Terrain albedo must match its declared resolution");
    image.width = albedoResolution;
    image.height = albedoResolution;
    image.pixels = heightfield.albedo;
    model.images.push_back(std::move(image));
}

// Grid coordinates from `start` to `end` (inclusive) with the given stride. The final coordinate is
// always emitted so neighbouring chunks share their exact boundary.
std::vector<std::uint32_t> BuildAxis(std::uint32_t start, std::uint32_t end, std::uint32_t stride)
{
    MRE_ASSERT(start <= end, "Terrain axis start must not exceed its end");
    MRE_ASSERT(stride > 0u, "Terrain axis stride must be positive");

    std::vector<std::uint32_t> axis{};
    axis.reserve((end - start) / stride + 2u);
    for (std::uint32_t value = start; value <= end; value += stride)
    {
        axis.push_back(value);
    }
    if (axis.back() != end)
    {
        axis.push_back(end);
    }
    return axis;
}

// Builds one heightfield patch. The indices of the top surface come first, so a ray tracing BLAS
// could skip the crack-hiding skirts by shortening its index count.
GltfPrimitive BuildTerrainPrimitive(
    const TerrainHeightfield& heightfield,
    const std::vector<std::uint32_t>& xAxis,
    const std::vector<std::uint32_t>& zAxis,
    float skirtDepthMeters,
    bool rasterize,
    bool rayTracing)
{
    MRE_ASSERT(!xAxis.empty() && !zAxis.empty(), "Terrain primitive requires a non-empty grid");

    GltfPrimitive primitive{};
    primitive.materialIndex = 0;
    primitive.rasterize = rasterize;
    primitive.rayTracing = rayTracing;

    const std::uint32_t resolution = heightfield.resolution;
    const float halfSize = heightfield.settings.sizeMeters * 0.5f;
    const float inverseResolution = 1.0f / static_cast<float>(resolution);
    const bool hasNormals = heightfield.normals.size() == heightfield.VertexCount();

    const std::size_t topVertexCount = xAxis.size() * zAxis.size();
    primitive.vertices.resize(topVertexCount);
    for (std::size_t iz = 0; iz < zAxis.size(); ++iz)
    {
        for (std::size_t ix = 0; ix < xAxis.size(); ++ix)
        {
            const std::uint32_t x = xAxis[ix];
            const std::uint32_t z = zAxis[iz];
            const std::size_t source = heightfield.Index(x, z);
            GltfVertex& vertex = primitive.vertices[iz * xAxis.size() + ix];
            vertex.position = glm::vec3{
                static_cast<float>(x) * inverseResolution * heightfield.settings.sizeMeters -
                    halfSize,
                heightfield.heights[source],
                static_cast<float>(z) * inverseResolution * heightfield.settings.sizeMeters -
                    halfSize};
            vertex.normal = hasNormals ? heightfield.normals[source] : glm::vec3{0.0f, 1.0f, 0.0f};
            vertex.uv = glm::vec2{
                static_cast<float>(x) * inverseResolution,
                static_cast<float>(z) * inverseResolution};
            vertex.joints[0] = 0u;
            vertex.joints[1] = 0u;
            vertex.joints[2] = 0u;
            vertex.joints[3] = 0u;
            vertex.weights[0] = 1.0f;
            vertex.weights[1] = 0.0f;
            vertex.weights[2] = 0.0f;
            vertex.weights[3] = 0.0f;
        }
    }

    const auto topIndex = [&xAxis](std::size_t ix, std::size_t iz) {
        return static_cast<std::uint32_t>(iz * xAxis.size() + ix);
    };

    // Counter-clockwise seen from above so the default back-face setup keeps the top visible.
    primitive.indices.reserve((xAxis.size() - 1u) * (zAxis.size() - 1u) * 6u);
    for (std::size_t iz = 0; iz + 1u < zAxis.size(); ++iz)
    {
        for (std::size_t ix = 0; ix + 1u < xAxis.size(); ++ix)
        {
            const std::uint32_t a = topIndex(ix, iz);
            const std::uint32_t b = topIndex(ix + 1u, iz);
            const std::uint32_t c = topIndex(ix, iz + 1u);
            const std::uint32_t d = topIndex(ix + 1u, iz + 1u);
            primitive.indices.push_back(a);
            primitive.indices.push_back(c);
            primitive.indices.push_back(b);
            primitive.indices.push_back(b);
            primitive.indices.push_back(c);
            primitive.indices.push_back(d);
        }
    }

    if (skirtDepthMeters > 0.0f)
    {
        // One lowered copy per perimeter vertex; the four side strips share the corner copies.
        std::vector<std::uint32_t> bottomIndex(topVertexCount, std::numeric_limits<std::uint32_t>::max());
        const auto ensureBottom = [&](std::size_t ix, std::size_t iz) {
            const std::uint32_t top = topIndex(ix, iz);
            std::uint32_t& bottom = bottomIndex[top];
            if (bottom == std::numeric_limits<std::uint32_t>::max())
            {
                GltfVertex skirt = primitive.vertices[top];
                skirt.position.y -= skirtDepthMeters;
                bottom = static_cast<std::uint32_t>(primitive.vertices.size());
                primitive.vertices.push_back(skirt);
            }
            return bottom;
        };

        const auto addSkirtQuad = [&primitive](std::uint32_t topA, std::uint32_t topB,
                                               std::uint32_t bottomA, std::uint32_t bottomB) {
            primitive.indices.push_back(topA);
            primitive.indices.push_back(topB);
            primitive.indices.push_back(bottomB);
            primitive.indices.push_back(topA);
            primitive.indices.push_back(bottomB);
            primitive.indices.push_back(bottomA);
        };

        const std::size_t lastX = xAxis.size() - 1u;
        const std::size_t lastZ = zAxis.size() - 1u;
        for (std::size_t ix = 0; ix < lastX; ++ix)
        {
            addSkirtQuad(
                topIndex(ix, 0),
                topIndex(ix + 1u, 0),
                ensureBottom(ix, 0),
                ensureBottom(ix + 1u, 0));
            addSkirtQuad(
                topIndex(ix, lastZ),
                topIndex(ix + 1u, lastZ),
                ensureBottom(ix, lastZ),
                ensureBottom(ix + 1u, lastZ));
        }
        for (std::size_t iz = 0; iz < lastZ; ++iz)
        {
            addSkirtQuad(
                topIndex(0, iz),
                topIndex(0, iz + 1u),
                ensureBottom(0, iz),
                ensureBottom(0, iz + 1u));
            addSkirtQuad(
                topIndex(lastX, iz),
                topIndex(lastX, iz + 1u),
                ensureBottom(lastX, iz),
                ensureBottom(lastX, iz + 1u));
        }
    }

    return primitive;
}

} // namespace

GltfModel BuildTerrainModel(const TerrainHeightfield& heightfield)
{
    MRE_ASSERT(!heightfield.Empty(), "Terrain mesh requires a generated heightfield");
    MRE_ASSERT(heightfield.resolution > 0u, "Terrain mesh requires at least one cell");

    GltfModel model{};
    if (heightfield.Empty() || heightfield.resolution == 0u)
    {
        return model;
    }

    const std::uint32_t resolution = heightfield.resolution;
    const std::size_t vertexCount = heightfield.VertexCount();
    const float halfSize = heightfield.settings.sizeMeters * 0.5f;

    std::vector<std::uint32_t> axis(resolution + 1u);
    for (std::uint32_t index = 0; index <= resolution; ++index)
    {
        axis[index] = index;
    }

    model.primitives.push_back(BuildTerrainPrimitive(
        heightfield,
        axis,
        axis,
        0.0f,
        true,
        true));
    model.meshPrimitives.push_back({0u});

    GltfNode node{};
    node.name = "Terrain";
    node.meshIndex = 0;
    node.worldTransform = glm::mat4{1.0f};
    model.nodes.push_back(std::move(node));
    model.rootNodes.push_back(0);

    SetupTerrainMaterial(model, heightfield);

    float minHeight = heightfield.heights.empty() ? 0.0f : heightfield.heights[0];
    float maxHeight = minHeight;
    for (const float height : heightfield.heights)
    {
        minHeight = std::min(minHeight, height);
        maxHeight = std::max(maxHeight, height);
    }

    model.minBounds = glm::vec3{-halfSize, minHeight, -halfSize};
    model.maxBounds = glm::vec3{halfSize, maxHeight, halfSize};
    model.vertexCount = vertexCount;
    model.triangleCount = static_cast<std::uint64_t>(resolution) * resolution * 2u;
    return model;
}

TerrainLodModel BuildTerrainLodModel(const TerrainHeightfield& heightfield)
{
    TerrainLodModel result{};
    if (heightfield.Empty() || heightfield.resolution == 0u)
    {
        return result;
    }

    const TerrainLodSettings& lod = heightfield.settings.lod;
    result.lodSettings = lod;
    if (!lod.enabled)
    {
        result.model = BuildTerrainModel(heightfield);
        return result;
    }

    const std::uint32_t resolution = heightfield.resolution;
    std::uint32_t chunkCells =
        std::clamp(lod.chunkCells, 8u, std::max(resolution, 8u));
    const std::uint32_t lodCount = std::clamp(lod.lodCount, 1u, kMaxTerrainLods);
    const std::uint32_t rayTracingLod = std::min(lod.rayTracingLod, lodCount - 1u);

    // Each chunk/LOD pair is a draw item; keep the terrain below the renderer's draw item budget by
    // coarsening the chunks when a very fine chunk size would exceed it.
    constexpr std::uint32_t kMaxTerrainPrimitives = 3072u;
    std::uint32_t chunkCountX = (resolution + chunkCells - 1u) / chunkCells;
    while (1u + chunkCountX * chunkCountX * lodCount > kMaxTerrainPrimitives &&
           chunkCells < resolution)
    {
        ++chunkCells;
        chunkCountX = (resolution + chunkCells - 1u) / chunkCells;
    }
    if (chunkCells != lod.chunkCells)
    {
        MRE_WARN(
            "Terrain LOD chunk size raised from {} to {} cells to fit {} LOD draw items",
            lod.chunkCells,
            chunkCells,
            kMaxTerrainPrimitives);
    }

    const std::uint32_t chunkCountZ = chunkCountX;
    const float halfSize = heightfield.settings.sizeMeters * 0.5f;

    result.chunkCountX = chunkCountX;
    result.chunkCountZ = chunkCountZ;
    result.lodCount = lodCount;
    result.lodSettings = lod;
    result.lodSettings.chunkCells = chunkCells;
    result.lodSettings.lodCount = lodCount;
    result.lodSettings.rayTracingLod = rayTracingLod;
    result.rayTracingPrimitive = 0;
    result.chunks.reserve(static_cast<std::size_t>(chunkCountX) * chunkCountZ * lodCount);

    // Ray tracing proxy: one stable mesh at a reduced LOD. Raster chunks below are excluded from
    // the BLAS/TLAS, so the GI trace cost does not follow the rendered LOD or the camera.
    const std::uint32_t proxyStride = 1u << rayTracingLod;
    const std::vector<std::uint32_t> proxyAxis = BuildAxis(0u, resolution, proxyStride);
    result.model.primitives.push_back(BuildTerrainPrimitive(
        heightfield,
        proxyAxis,
        proxyAxis,
        0.0f,
        false,
        true));
    result.model.vertexCount += result.model.primitives.front().vertices.size();
    result.model.triangleCount += result.model.primitives.front().indices.size() / 3u;

    for (std::uint32_t level = 0; level < lodCount; ++level)
    {
        const std::uint32_t stride = 1u << level;
        // Auto skirts drop a full terrain height range below the edge. That is conservative (the
        // height difference between two LOD edge interpolants is bounded by the terrain relief) and
        // costs only one extra vertex per perimeter sample.
        const float skirtDepth = lod.skirtDepthMeters > 0.0f
                                     ? lod.skirtDepthMeters
                                     : std::max(1.0f, heightfield.settings.maxHeightMeters);

        for (std::uint32_t chunkZ = 0; chunkZ < chunkCountZ; ++chunkZ)
        {
            for (std::uint32_t chunkX = 0; chunkX < chunkCountX; ++chunkX)
            {
                const std::uint32_t startX = chunkX * chunkCells;
                const std::uint32_t startZ = chunkZ * chunkCells;
                const std::uint32_t endX = std::min(startX + chunkCells, resolution);
                const std::uint32_t endZ = std::min(startZ + chunkCells, resolution);

                const std::vector<std::uint32_t> xAxis = BuildAxis(startX, endX, stride);
                const std::vector<std::uint32_t> zAxis = BuildAxis(startZ, endZ, stride);

                const std::uint32_t primitiveIndex =
                    static_cast<std::uint32_t>(result.model.primitives.size());
                GltfPrimitive primitive = BuildTerrainPrimitive(
                    heightfield,
                    xAxis,
                    zAxis,
                    skirtDepth,
                    true,
                    false);

                glm::vec3 boundsMin{std::numeric_limits<float>::max()};
                glm::vec3 boundsMax{std::numeric_limits<float>::lowest()};
                const std::size_t topVertexCount = xAxis.size() * zAxis.size();
                for (std::size_t vertex = 0; vertex < topVertexCount; ++vertex)
                {
                    boundsMin = glm::min(boundsMin, primitive.vertices[vertex].position);
                    boundsMax = glm::max(boundsMax, primitive.vertices[vertex].position);
                }

                TerrainChunk chunk{};
                chunk.chunkIndex = chunkZ * chunkCountX + chunkX;
                chunk.lod = level;
                chunk.primitiveIndex = primitiveIndex;
                chunk.boundsCenter = (boundsMin + boundsMax) * 0.5f;
                chunk.boundsRadius = glm::length(boundsMax - boundsMin) * 0.5f;
                result.chunks.push_back(chunk);

                result.model.vertexCount += primitive.vertices.size();
                result.model.triangleCount += primitive.indices.size() / 3u;
                result.model.primitives.push_back(std::move(primitive));
            }
        }
    }

    std::vector<std::uint32_t> primitiveIndices(result.model.primitives.size());
    for (std::size_t index = 0; index < primitiveIndices.size(); ++index)
    {
        primitiveIndices[index] = static_cast<std::uint32_t>(index);
    }
    result.model.meshPrimitives.push_back(std::move(primitiveIndices));

    GltfNode node{};
    node.name = "Terrain";
    node.meshIndex = 0;
    node.worldTransform = glm::mat4{1.0f};
    result.model.nodes.push_back(std::move(node));
    result.model.rootNodes.push_back(0);

    SetupTerrainMaterial(result.model, heightfield);

    float minHeight = heightfield.heights.empty() ? 0.0f : heightfield.heights[0];
    float maxHeight = minHeight;
    for (const float height : heightfield.heights)
    {
        minHeight = std::min(minHeight, height);
        maxHeight = std::max(maxHeight, height);
    }

    result.model.minBounds = glm::vec3{-halfSize, minHeight, -halfSize};
    result.model.maxBounds = glm::vec3{halfSize, maxHeight, halfSize};
    return result;
}

} // namespace mukki
