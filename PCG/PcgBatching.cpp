#include "PCG/PcgBatching.h"

#include "Utilities/Log.h"
#include "Utilities/PathUtils.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <string>
#include <utility>

#include <glm/common.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

namespace mukki
{
namespace
{

// Vertices merged into one batch primitive before spilling into another cell.
constexpr std::uint32_t kMaxBatchVertices = 65536u;

// Spatial cell of a groundcover batch, quantised to whole cells.
struct CellKey
{
    std::int32_t x = 0;
    std::int32_t z = 0;

    bool operator<(const CellKey& other) const
    {
        return x != other.x ? x < other.x : z < other.z;
    }
};

CellKey CellFor(const glm::vec3& position, float cellSizeMeters)
{
    const float cell = std::max(cellSizeMeters, 1.0f);
    return CellKey{
        static_cast<std::int32_t>(std::floor(position.x / cell)),
        static_cast<std::int32_t>(std::floor(position.z / cell))};
}

// One source primitive of a groundcover asset (all primitives of the variant's LOD node).
struct SourcePrimitive
{
    const GltfPrimitive* primitive = nullptr;
};

// Instances of one asset variant with the variant's lowest LOD node resolved. The node's world
// transform is baked into the merged vertices (the grass billboard nodes carry a 90 degree X
// rotation and a 0.01 scale that stand the authored flat splat upright at asset size), and
// `bottomLift` raises every instance so the node's bottom touches the anchor instead of its
// origin (the billboard tufts would otherwise be half buried).
struct GroundcoverGroup
{
    const PcgAsset* asset = nullptr;
    std::string variantId{};
    std::vector<SourcePrimitive> sources{};
    std::vector<const DecorationInstance*> instances{};
    glm::mat4 nodeWorld{1.0f};
    float bottomLift = 0.0f;
};

// One spatial batch of merged vertices. Triangles are appended per source primitive, so the index
// buffer stays a valid triangle list.
struct Batch
{
    std::vector<GltfVertex> vertices{};
    std::vector<std::uint32_t> indices{};
    int materialIndex = -1;
};

// Appends one primitive to the merged model covering `batch` vertices in [vertexBegin, vertexEnd).
// Only triangles fully inside the range are kept (instance copies never straddle a split).
void AppendBatch(
    GltfModel& merged,
    const Batch& batch,
    std::uint32_t vertexBegin,
    std::uint32_t vertexEnd)
{
    GltfPrimitive primitive{};
    primitive.materialIndex = batch.materialIndex;
    primitive.vertices.assign(
        batch.vertices.begin() + vertexBegin,
        batch.vertices.begin() + vertexEnd);
    for (std::size_t index = 0; index + 2u < batch.indices.size(); index += 3u)
    {
        const std::uint32_t a = batch.indices[index];
        const std::uint32_t b = batch.indices[index + 1u];
        const std::uint32_t c = batch.indices[index + 2u];
        if (a >= vertexBegin && a < vertexEnd && b >= vertexBegin && b < vertexEnd &&
            c >= vertexBegin && c < vertexEnd)
        {
            primitive.indices.push_back(a - vertexBegin);
            primitive.indices.push_back(b - vertexBegin);
            primitive.indices.push_back(c - vertexBegin);
        }
    }
    if (!primitive.indices.empty())
    {
        merged.primitives.push_back(std::move(primitive));
    }
}

} // namespace

glm::mat4 BuildDecorationInstanceTransform(const DecorationInstance& instance)
{
    glm::mat4 transform = glm::translate(glm::mat4{1.0f}, instance.position);
    transform = glm::rotate(transform, instance.yawRadians, glm::vec3{0.0f, 1.0f, 0.0f});

    // Tilt toward the surface normal by the alignment strength (slerp between upright and the
    // sampled normal).
    const float align = std::clamp(instance.align, 0.0f, 1.0f);
    if (align > 0.0f)
    {
        const glm::vec3 up{0.0f, 1.0f, 0.0f};
        const glm::vec3 normal = glm::length(instance.normal) > 1.0e-4f
                                     ? glm::normalize(instance.normal)
                                     : up;
        const glm::vec3 target = glm::normalize(glm::mix(up, normal, align));
        const float cosine = glm::clamp(glm::dot(up, target), -1.0f, 1.0f);
        const glm::vec3 axis = glm::cross(up, target);
        const float angle = std::acos(cosine);
        if (angle > 1.0e-5f && glm::length(axis) > 1.0e-5f)
        {
            const glm::quat rotation = glm::angleAxis(angle, glm::normalize(axis));
            transform = transform * glm::mat4_cast(rotation);
        }
    }
    return glm::scale(transform, glm::vec3{instance.scale});
}

bool BuildDecorationModels(
    const std::vector<DecorationInstance>& instances,
    const PcgCatalog& catalog,
    std::uint32_t maxProps,
    std::uint32_t maxGroundcoverBatches,
    float groundcoverCellMeters,
    PcgDecorationModels& out,
    std::string& error)
{
    out = PcgDecorationModels{};
    error.clear();

    // Variant by id, falling back to the asset's first variant (instances authored without an
    // explicit variant, e.g. single-form assets like trees).
    const auto resolveVariant = [](const PcgAsset& asset, const std::string& variantId)
        -> const PcgAssetVariant* {
        for (const PcgAssetVariant& candidate : asset.variants)
        {
            if (candidate.id == variantId)
            {
                return &candidate;
            }
        }
        return asset.variants.empty() ? nullptr : &asset.variants.front();
    };

    // Group groundcover instances by (asset, variant); everything else is a prop.
    std::map<std::string, GroundcoverGroup> groups{};
    for (const DecorationInstance& instance : instances)
    {
        const PcgAsset* asset = FindPcgAsset(catalog, instance.assetId);
        if (asset == nullptr)
        {
            continue;
        }
        if (asset->role == "groundcover")
        {
            const std::string key = instance.assetId + "|" + instance.variantId;
            GroundcoverGroup& group = groups[key];
            group.asset = asset;
            group.variantId = instance.variantId;
            group.instances.push_back(&instance);
            out.groundcoverCastShadows = out.groundcoverCastShadows || instance.castShadows;
            out.groundcoverGi = out.groundcoverGi || instance.gi;
        }
        else if (out.props.size() < maxProps)
        {
            PcgPropInstance prop{};
            prop.modelPath = catalog.root / asset->source;
            prop.transform = BuildDecorationInstanceTransform(instance);
            if (const PcgAssetVariant* variant = resolveVariant(*asset, instance.variantId))
            {
                prop.nodeFilter = variant->nodeFilter;
            }
            prop.keepWorldScale = asset->role == "landmark";
            prop.enableLods = asset->role == "landmark";
            prop.castShadows = instance.castShadows;
            prop.gi = instance.gi;
            out.props.push_back(std::move(prop));
        }
        else
        {
            ++out.droppedProps;
        }
    }
    if (out.droppedProps > 0u)
    {
        out.warning = "dropped " + std::to_string(out.droppedProps) +
                      " props over the instance budget";
    }

    GltfModel merged{};
    merged.minBounds = glm::vec3{std::numeric_limits<float>::max()};
    merged.maxBounds = glm::vec3{std::numeric_limits<float>::lowest()};

    for (auto& [key, group] : groups)
    {
        const PcgAsset* asset = group.asset;
        const PcgAssetVariant* variant = resolveVariant(*asset, group.variantId);
        if (variant == nullptr || variant->lodNodes.empty())
        {
            continue;
        }

        GltfModel source{};
        if (!LoadModel(catalog.root / asset->source, source))
        {
            error = "failed to load the groundcover asset '" + asset->id + "'";
            return false;
        }

        // The lowest LOD node (a cross-quad billboard for the demo grass) keeps the merged
        // batches cheap; finer per-cell LOD selection is a follow-up.
        const std::string& lodNodeName = variant->lodNodes.back();
        const auto nodeIt = std::find_if(
            source.nodes.begin(),
            source.nodes.end(),
            [&lodNodeName](const GltfNode& node) { return node.name == lodNodeName; });
        if (nodeIt == source.nodes.end())
        {
            if (out.warning.empty())
            {
                out.warning = "groundcover asset '" + asset->id + "' has no node '" + lodNodeName + "'";
            }
            continue;
        }
        if (nodeIt->meshIndex < 0 ||
            nodeIt->meshIndex >= static_cast<int>(source.meshPrimitives.size()))
        {
            continue;
        }
        group.nodeWorld = nodeIt->worldTransform;
        // Bottom-pivot the tufts: lift by the node's world-space bottom so the geometry sits on
        // the anchor (plus the authored sink) instead of straddling it.
        if (nodeIt->boundsMin.y <= nodeIt->boundsMax.y)
        {
            group.bottomLift = std::max(0.0f, -nodeIt->boundsMin.y);
        }
        for (const std::uint32_t primitiveIndex :
             source.meshPrimitives[static_cast<std::size_t>(nodeIt->meshIndex)])
        {
            SourcePrimitive sourcePrimitive{};
            sourcePrimitive.primitive = &source.primitives[primitiveIndex];
            group.sources.push_back(sourcePrimitive);
        }
        if (group.sources.empty())
        {
            continue;
        }

        // Copy the source textures/images, then the materials, and force alpha MASK so the
        // G-buffer and shadow passes alpha-test the billboard silhouettes (the catalog grass is
        // authored BLEND).
        const std::size_t imageBase = merged.images.size();
        merged.images.insert(merged.images.end(), source.images.begin(), source.images.end());
        const std::size_t textureBase = merged.textures.size();
        merged.textures.insert(merged.textures.end(), source.textures.begin(), source.textures.end());
        for (std::size_t texture = textureBase; texture < merged.textures.size(); ++texture)
        {
            if (merged.textures[texture].imageIndex >= 0)
            {
                merged.textures[texture].imageIndex += static_cast<int>(imageBase);
            }
        }

        const std::size_t materialBase = merged.materials.size();
        merged.materials.insert(merged.materials.end(), source.materials.begin(), source.materials.end());
        for (std::size_t material = materialBase; material < merged.materials.size(); ++material)
        {
            GltfMaterial& patch = merged.materials[material];
            patch.alphaMask = true;
            patch.alphaBlend = false;
            patch.alphaCutoff = 0.5f;
            const auto rebase = [&patch, textureBase](int& textureIndex) {
                if (textureIndex >= 0)
                {
                    textureIndex += static_cast<int>(textureBase);
                }
            };
            rebase(patch.baseColorTexture);
            rebase(patch.metallicRoughnessTexture);
            rebase(patch.specularTexture);
            rebase(patch.specularColorTexture);
            rebase(patch.transmissionTexture);
            rebase(patch.thicknessTexture);
            rebase(patch.sheenColorTexture);
            rebase(patch.sheenRoughnessTexture);
            rebase(patch.emissiveTexture);
            rebase(patch.diffuseTransmissionTexture);
            rebase(patch.diffuseTransmissionColorTexture);
        }

        // Merge the instances into per-cell batches.
        std::map<CellKey, Batch> batches{};
        for (const DecorationInstance* instance : group.instances)
        {
            const glm::mat4 transform = BuildDecorationInstanceTransform(*instance) * group.nodeWorld;
            const glm::mat3 normalMatrix = glm::mat3(transform);
            const float lift = group.bottomLift * instance->scale;
            for (const SourcePrimitive& source : group.sources)
            {
                const GltfPrimitive& primitive = *source.primitive;
                Batch& batch = batches[CellFor(instance->position, groundcoverCellMeters)];
                if (batch.materialIndex < 0)
                {
                    batch.materialIndex =
                        primitive.materialIndex >= 0
                            ? static_cast<int>(materialBase) + primitive.materialIndex
                            : -1;
                }

                const std::uint32_t vertexBase =
                    static_cast<std::uint32_t>(batch.vertices.size());
                batch.vertices.reserve(vertexBase + primitive.vertices.size());
                for (const GltfVertex& vertex : primitive.vertices)
                {
                    GltfVertex transformed = vertex;
                    transformed.position =
                        glm::vec3{transform * glm::vec4{vertex.position, 1.0f}} +
                        glm::vec3{0.0f, lift, 0.0f};
                    transformed.normal = normalMatrix * vertex.normal;
                    batch.vertices.push_back(transformed);
                }
                batch.indices.reserve(batch.indices.size() + primitive.indices.size());
                for (const std::uint32_t index : primitive.indices)
                {
                    batch.indices.push_back(vertexBase + index);
                }
            }
        }

        // Append every batch as one primitive of the merged model, spilling oversized batches.
        // The batch vectors are released right after the copy so the transient merge memory
        // stays at roughly one group's worth instead of doubling with the merged model.
        for (auto& [cell, batch] : batches)
        {
            if (batch.vertices.empty() || batch.indices.empty())
            {
                continue;
            }
            std::uint32_t vertexBegin = 0;
            while (vertexBegin < batch.vertices.size())
            {
                if (merged.primitives.size() >= maxGroundcoverBatches)
                {
                    ++out.droppedBatches;
                    break;
                }
                const std::uint32_t vertexEnd = std::min<std::uint32_t>(
                    static_cast<std::uint32_t>(batch.vertices.size()),
                    vertexBegin + kMaxBatchVertices);
                const std::size_t primitivesBefore = merged.primitives.size();
                AppendBatch(merged, batch, vertexBegin, vertexEnd);
                if (merged.primitives.size() == primitivesBefore)
                {
                    vertexBegin = vertexEnd; // no triangle fell inside the range
                    continue;
                }
                vertexBegin = vertexEnd;
            }
            batch = Batch{}; // release the vertex copies now that the primitive owns them
        }
        out.groundcoverStats.instances += group.instances.size();
    }

    if (merged.primitives.empty())
    {
        out.groundcoverStats.batches = 0;
        out.groundcover = std::nullopt;
        return true;
    }

    // Finalise the model bookkeeping (one identity node per batch primitive, mesh->primitive map,
    // bounds and counts).
    for (std::size_t primitive = 0; primitive < merged.primitives.size(); ++primitive)
    {
        GltfNode node{};
        node.name = "groundcover_" + std::to_string(primitive);
        node.meshIndex = static_cast<int>(primitive);
        node.worldTransform = glm::mat4{1.0f};
        node.parent = -1;
        merged.nodes.push_back(std::move(node));
        merged.rootNodes.push_back(static_cast<int>(primitive));
        merged.meshPrimitives.push_back({static_cast<std::uint32_t>(primitive)});
    }
    for (const GltfPrimitive& primitive : merged.primitives)
    {
        merged.vertexCount += primitive.vertices.size();
        merged.triangleCount += primitive.indices.size() / 3u;
        for (const GltfVertex& vertex : primitive.vertices)
        {
            merged.minBounds = glm::min(merged.minBounds, vertex.position);
            merged.maxBounds = glm::max(merged.maxBounds, vertex.position);
        }
    }
    out.groundcoverStats.batches = merged.primitives.size();
    out.groundcoverStats.vertices = merged.vertexCount;
    out.groundcoverStats.triangles = merged.triangleCount;
    if (out.droppedBatches > 0u)
    {
        out.warning += (out.warning.empty() ? "" : "; ") + std::string{"dropped "} +
                       std::to_string(out.droppedBatches) + " groundcover batches over the budget";
    }
    out.groundcover = std::move(merged);
    return true;
}

} // namespace mukki
