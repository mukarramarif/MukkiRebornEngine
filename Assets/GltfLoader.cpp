#include "Assets/ModelLoader.h"
#include "Assets/ModelLoaderBackends.h"

#include "Utilities/Assert.h"
#include "Utilities/Log.h"
#include "Utilities/PathUtils.h"
#include "Utilities/Profiling.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>

#define STB_IMAGE_IMPLEMENTATION
#define TINYGLTF_IMPLEMENTATION
#define TINYGLTF_NO_STB_IMAGE_WRITE
// KHR_draco_mesh_compression: tinygltf decodes compressed primitive buffers through draco.
#define TINYGLTF_ENABLE_DRACO
#include <tiny_gltf.h>
#include <meshoptimizer.h>

#include <nlohmann/json.hpp>

#include <glm/common.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace mukki
{
namespace
{

struct AccessorView
{
    const std::uint8_t* data = nullptr;
    std::size_t stride = 0;
    std::size_t count = 0;
    int componentType = 0;
    int componentCount = 0;
    bool normalized = false;
};

bool ComponentCountOf(int type, int& out)
{
    switch (type)
    {
    case TINYGLTF_TYPE_SCALAR:
        out = 1;
        return true;
    case TINYGLTF_TYPE_VEC2:
        out = 2;
        return true;
    case TINYGLTF_TYPE_VEC3:
        out = 3;
        return true;
    case TINYGLTF_TYPE_VEC4:
        out = 4;
        return true;
    case TINYGLTF_TYPE_MAT4:
        out = 16;
        return true;
    default:
        return false;
    }
}

bool ComponentSizeOf(int componentType, std::size_t& out)
{
    switch (componentType)
    {
    case TINYGLTF_COMPONENT_TYPE_FLOAT:
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
        out = 4;
        return true;
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
    case TINYGLTF_COMPONENT_TYPE_SHORT:
        out = 2;
        return true;
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
    case TINYGLTF_COMPONENT_TYPE_BYTE:
        out = 1;
        return true;
    default:
        return false;
    }
}

bool GetAccessorView(const tinygltf::Model& gltf, int accessorIndex, AccessorView& out)
{
    if (accessorIndex < 0 || accessorIndex >= static_cast<int>(gltf.accessors.size()))
    {
        return false;
    }

    const tinygltf::Accessor& accessor = gltf.accessors[accessorIndex];
    if (accessor.bufferView < 0 || accessor.bufferView >= static_cast<int>(gltf.bufferViews.size()))
    {
        return false;
    }

    const tinygltf::BufferView& view = gltf.bufferViews[accessor.bufferView];
    if (view.buffer < 0 || view.buffer >= static_cast<int>(gltf.buffers.size()))
    {
        return false;
    }

    int componentCount = 0;
    if (!ComponentCountOf(accessor.type, componentCount))
    {
        return false;
    }

    std::size_t componentSize = 0;
    if (!ComponentSizeOf(accessor.componentType, componentSize))
    {
        return false;
    }

    const tinygltf::Buffer& buffer = gltf.buffers[view.buffer];
    out.data = buffer.data.data() + view.byteOffset + accessor.byteOffset;
    out.stride = view.byteStride != 0 ? view.byteStride : componentSize * static_cast<std::size_t>(componentCount);
    out.count = accessor.count;
    out.componentType = accessor.componentType;
    out.componentCount = componentCount;
    out.normalized = accessor.normalized;
    return true;
}

// Materializes an accessor into tightly packed bytes, applying sparse overrides. Morph target
// accessors are commonly sparse (base bufferView missing or partial, with explicit overrides).
bool ExpandAccessor(const tinygltf::Model& gltf, int accessorIndex, std::vector<std::uint8_t>& out)
{
    out.clear();
    if (accessorIndex < 0 || accessorIndex >= static_cast<int>(gltf.accessors.size()))
    {
        return false;
    }
    const tinygltf::Accessor& accessor = gltf.accessors[accessorIndex];

    int componentCount = 0;
    std::size_t componentSize = 0;
    if (!ComponentCountOf(accessor.type, componentCount) ||
        !ComponentSizeOf(accessor.componentType, componentSize))
    {
        return false;
    }
    const std::size_t elementSize = componentSize * static_cast<std::size_t>(componentCount);
    const std::size_t count = static_cast<std::size_t>(accessor.count);
    out.assign(count * elementSize, 0);

    if (accessor.bufferView >= 0 && accessor.bufferView < static_cast<int>(gltf.bufferViews.size()))
    {
        const tinygltf::BufferView& view = gltf.bufferViews[accessor.bufferView];
        if (view.buffer >= 0 && view.buffer < static_cast<int>(gltf.buffers.size()))
        {
            const tinygltf::Buffer& buffer = gltf.buffers[view.buffer];
            const std::size_t sourceStride = view.byteStride != 0 ? view.byteStride : elementSize;
            const std::uint8_t* source =
                buffer.data.data() + view.byteOffset + accessor.byteOffset;
            for (std::size_t element = 0; element < count; ++element)
            {
                std::memcpy(
                    out.data() + element * elementSize,
                    source + element * sourceStride,
                    elementSize);
            }
        }
    }

    if (accessor.sparse.isSparse)
    {
        const auto readSparseView = [&gltf](
                                        int bufferViewIndex,
                                        std::size_t byteOffset,
                                        const std::uint8_t*& data) -> bool {
            if (bufferViewIndex < 0 ||
                bufferViewIndex >= static_cast<int>(gltf.bufferViews.size()))
            {
                return false;
            }
            const tinygltf::BufferView& view = gltf.bufferViews[bufferViewIndex];
            if (view.buffer < 0 || view.buffer >= static_cast<int>(gltf.buffers.size()))
            {
                return false;
            }
            const tinygltf::Buffer& buffer = gltf.buffers[view.buffer];
            data = buffer.data.data() + view.byteOffset + byteOffset;
            return true;
        };

        std::size_t indexSize = 0;
        if (!ComponentSizeOf(accessor.sparse.indices.componentType, indexSize))
        {
            return false;
        }
        const std::uint8_t* indexData = nullptr;
        const std::uint8_t* valueData = nullptr;
        if (!readSparseView(
                accessor.sparse.indices.bufferView,
                accessor.sparse.indices.byteOffset,
                indexData) ||
            !readSparseView(
                accessor.sparse.values.bufferView,
                accessor.sparse.values.byteOffset,
                valueData))
        {
            return false;
        }

        const std::size_t sparseCount = static_cast<std::size_t>(accessor.sparse.count);
        for (std::size_t sparse = 0; sparse < sparseCount; ++sparse)
        {
            std::uint32_t target = 0;
            std::memcpy(&target, indexData + sparse * indexSize, indexSize);
            if (target >= count)
            {
                continue;
            }
            std::memcpy(
                out.data() + static_cast<std::size_t>(target) * elementSize,
                valueData + sparse * elementSize,
                elementSize);
        }
    }
    return true;
}

float ReadComponent(const std::uint8_t* element, int componentIndex, int componentType, bool normalized)
{
    switch (componentType)
    {
    case TINYGLTF_COMPONENT_TYPE_FLOAT:
    {
        float value = 0.0f;
        std::memcpy(&value, element + componentIndex * 4, sizeof(float));
        return value;
    }
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
    {
        std::uint32_t value = 0;
        std::memcpy(&value, element + componentIndex * 4, sizeof(std::uint32_t));
        return static_cast<float>(value);
    }
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
    {
        std::uint16_t value = 0;
        std::memcpy(&value, element + componentIndex * 2, sizeof(std::uint16_t));
        return normalized ? static_cast<float>(value) / 65535.0f : static_cast<float>(value);
    }
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
    {
        const std::uint8_t value = element[componentIndex];
        return normalized ? static_cast<float>(value) / 255.0f : static_cast<float>(value);
    }
    case TINYGLTF_COMPONENT_TYPE_BYTE:
    {
        // KHR_mesh_quantization: signed normalized byte attributes map to [-1, 1].
        const std::int8_t value = static_cast<std::int8_t>(element[componentIndex]);
        if (!normalized)
        {
            return static_cast<float>(value);
        }
        return std::max(static_cast<float>(value) / 127.0f, -1.0f);
    }
    case TINYGLTF_COMPONENT_TYPE_SHORT:
    {
        std::int16_t value = 0;
        std::memcpy(&value, element + componentIndex * 2, sizeof(std::int16_t));
        if (!normalized)
        {
            return static_cast<float>(value);
        }
        return std::max(static_cast<float>(value) / 32767.0f, -1.0f);
    }
    default:
        return 0.0f;
    }
}

bool ReadFloats(
    const tinygltf::Model& gltf,
    int accessorIndex,
    int expectedComponents,
    std::vector<float>& out)
{
    AccessorView view{};
    if (!GetAccessorView(gltf, accessorIndex, view) || view.componentCount != expectedComponents)
    {
        return false;
    }

    out.resize(view.count * static_cast<std::size_t>(expectedComponents));
    for (std::size_t element = 0; element < view.count; ++element)
    {
        const std::uint8_t* source = view.data + element * view.stride;
        for (int component = 0; component < expectedComponents; ++component)
        {
            out[element * static_cast<std::size_t>(expectedComponents) + component] =
                ReadComponent(source, component, view.componentType, view.normalized);
        }
    }

    return true;
}

bool ReadMatrix4s(const tinygltf::Model& gltf, int accessorIndex, std::vector<glm::mat4>& out)
{
    AccessorView view{};
    if (!GetAccessorView(gltf, accessorIndex, view) || view.componentCount != 16)
    {
        return false;
    }

    out.resize(view.count);
    for (std::size_t element = 0; element < view.count; ++element)
    {
        const std::uint8_t* source = view.data + element * view.stride;
        for (int component = 0; component < 16; ++component)
        {
            // Column-major: component = column * 4 + row.
            out[element][component / 4][component % 4] =
                ReadComponent(source, component, view.componentType, view.normalized);
        }
    }
    return true;
}

// Reads JOINTS_0 (u8/u16/u32) and WEIGHTS_0 (f32 or normalized u8/u16) into the interleaved
// vertex attributes.
bool ReadSkinningAttributes(
    const tinygltf::Model& gltf,
    int jointsAccessor,
    int weightsAccessor,
    std::size_t vertexCount,
    GltfPrimitive& out)
{
    AccessorView joints{};
    AccessorView weights{};
    if (!GetAccessorView(gltf, jointsAccessor, joints) || joints.componentCount != 4 ||
        !GetAccessorView(gltf, weightsAccessor, weights) || weights.componentCount != 4)
    {
        return false;
    }
    if (joints.count != vertexCount || weights.count != vertexCount)
    {
        return false;
    }

    for (std::size_t vertex = 0; vertex < vertexCount; ++vertex)
    {
        const std::uint8_t* jointSource = joints.data + vertex * joints.stride;
        const std::uint8_t* weightSource = weights.data + vertex * weights.stride;
        for (int component = 0; component < 4; ++component)
        {
            const float joint =
                ReadComponent(jointSource, component, joints.componentType, false);
            const float weight =
                ReadComponent(weightSource, component, weights.componentType, weights.normalized);
            out.vertices[vertex].joints[component] =
                static_cast<std::uint32_t>(std::max(joint, 0.0f));
            out.vertices[vertex].weights[component] = weight;
        }
    }
    return true;
}

// Reads a morph target delta accessor (VEC3 float or normalized integer) into per-vertex deltas.
// Sparse accessors are materialized first; vertices past the accessor count stay zero per spec.
bool ReadMorphDeltas(
    const tinygltf::Model& gltf,
    int accessorIndex,
    std::size_t vertexCount,
    std::vector<glm::vec3>& out)
{
    out.assign(vertexCount, glm::vec3{0.0f});
    if (accessorIndex < 0 || accessorIndex >= static_cast<int>(gltf.accessors.size()))
    {
        return false;
    }
    const tinygltf::Accessor& accessor = gltf.accessors[accessorIndex];
    int componentCount = 0;
    std::size_t componentSize = 0;
    if (!ComponentCountOf(accessor.type, componentCount) || componentCount != 3 ||
        !ComponentSizeOf(accessor.componentType, componentSize))
    {
        return false;
    }

    std::vector<std::uint8_t> bytes{};
    if (!ExpandAccessor(gltf, accessorIndex, bytes))
    {
        return false;
    }

    const std::size_t elementSize = componentSize * 3u;
    const std::size_t count = std::min<std::size_t>(accessor.count, vertexCount);
    for (std::size_t vertex = 0; vertex < count; ++vertex)
    {
        const std::uint8_t* source = bytes.data() + vertex * elementSize;
        for (int component = 0; component < 3; ++component)
        {
            out[vertex][component] =
                ReadComponent(source, component, accessor.componentType, accessor.normalized);
        }
    }
    return true;
}

bool ReadIndices(const tinygltf::Model& gltf, int accessorIndex, std::vector<std::uint32_t>& out)
{
    AccessorView view{};
    if (!GetAccessorView(gltf, accessorIndex, view) || view.componentCount != 1)
    {
        return false;
    }

    out.resize(view.count);
    for (std::size_t element = 0; element < view.count; ++element)
    {
        const std::uint8_t* source = view.data + element * view.stride;
        switch (view.componentType)
        {
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
        {
            std::uint32_t value = 0;
            std::memcpy(&value, source, sizeof(std::uint32_t));
            out[element] = value;
            break;
        }
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
        {
            std::uint16_t value = 0;
            std::memcpy(&value, source, sizeof(std::uint16_t));
            out[element] = value;
            break;
        }
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
            out[element] = source[0];
            break;
        default:
            return false;
        }
    }

    return true;
}

void ConvertImageToRgba(const tinygltf::Image& source, GltfImage& out)
{
    out.width = static_cast<std::uint32_t>(std::max(source.width, 0));
    out.height = static_cast<std::uint32_t>(std::max(source.height, 0));

    const std::size_t pixelCount = static_cast<std::size_t>(out.width) * out.height;
    out.pixels.assign(pixelCount * 4, 255);

    const int components = source.component;
    const int bits = source.bits;
    if (components <= 0 || pixelCount == 0)
    {
        return;
    }

    const std::size_t bytesPerComponent = bits == 16 ? 2 : 1;
    const std::size_t requiredBytes = pixelCount * static_cast<std::size_t>(components) * bytesPerComponent;
    if ((bits != 8 && bits != 16) || source.image.size() < requiredBytes)
    {
        MRE_WARN("Unsupported glTF image format ({} bits, {} components)", bits, components);
        return;
    }

    const auto sampleChannel = [&source, components, bits, bytesPerComponent](
                                   std::size_t pixel,
                                   int component) -> std::uint8_t {
        const std::size_t offset = (pixel * static_cast<std::size_t>(components) +
                                    static_cast<std::size_t>(component)) *
                                   bytesPerComponent;
        if (bits == 16)
        {
            std::uint16_t value = 0;
            std::memcpy(&value, source.image.data() + offset, sizeof(std::uint16_t));
            return static_cast<std::uint8_t>((static_cast<std::uint32_t>(value) * 255u + 32767u) / 65535u);
        }
        return source.image[offset];
    };

    for (std::size_t pixel = 0; pixel < pixelCount; ++pixel)
    {
        std::uint8_t* dst = out.pixels.data() + pixel * 4;

        if (components >= 3)
        {
            dst[0] = sampleChannel(pixel, 0);
            dst[1] = sampleChannel(pixel, 1);
            dst[2] = sampleChannel(pixel, 2);
            dst[3] = components >= 4 ? sampleChannel(pixel, 3) : 255;
        }
        else if (components == 1)
        {
            const std::uint8_t gray = sampleChannel(pixel, 0);
            dst[0] = gray;
            dst[1] = gray;
            dst[2] = gray;
            dst[3] = 255;
        }
        else
        {
            const std::uint8_t gray = sampleChannel(pixel, 0);
            dst[0] = gray;
            dst[1] = gray;
            dst[2] = gray;
            dst[3] = sampleChannel(pixel, 1);
        }
    }
}

GltfWrapMode ConvertWrapMode(int wrap)
{
    switch (wrap)
    {
    case TINYGLTF_TEXTURE_WRAP_CLAMP_TO_EDGE:
        return GltfWrapMode::ClampToEdge;
    case TINYGLTF_TEXTURE_WRAP_MIRRORED_REPEAT:
        return GltfWrapMode::MirroredRepeat;
    case TINYGLTF_TEXTURE_WRAP_REPEAT:
    default:
        return GltfWrapMode::Repeat;
    }
}

// Reads a node's local TRS and the composed matrix. Matrix-authored nodes keep the identity TRS;
// animation channels replace the individual properties either way.
void ReadNodeLocalTrs(
    const tinygltf::Node& node,
    glm::vec3& translation,
    glm::quat& rotation,
    glm::vec3& scale,
    glm::mat4& matrix)
{
    if (node.matrix.size() == 16)
    {
        matrix = glm::make_mat4(node.matrix.data());
        return;
    }

    if (node.translation.size() == 3)
    {
        translation = glm::vec3{
            static_cast<float>(node.translation[0]),
            static_cast<float>(node.translation[1]),
            static_cast<float>(node.translation[2])};
    }
    if (node.rotation.size() == 4)
    {
        rotation = glm::quat{
            static_cast<float>(node.rotation[3]),
            static_cast<float>(node.rotation[0]),
            static_cast<float>(node.rotation[1]),
            static_cast<float>(node.rotation[2])};
    }
    if (node.scale.size() == 3)
    {
        scale = glm::vec3{
            static_cast<float>(node.scale[0]),
            static_cast<float>(node.scale[1]),
            static_cast<float>(node.scale[2])};
    }
    matrix = ComposeNodeTransform(translation, rotation, scale);
}

void ExpandBounds(const GltfPrimitive& primitive, const glm::mat4& transform, glm::vec3& minBounds, glm::vec3& maxBounds)
{
    for (const GltfVertex& vertex : primitive.vertices)
    {
        const glm::vec4 worldPosition = transform * glm::vec4{vertex.position, 1.0f};
        minBounds = glm::min(minBounds, glm::vec3{worldPosition});
        maxBounds = glm::max(maxBounds, glm::vec3{worldPosition});
    }
}

// Fills the full node array (index aligned with the glTF nodes), links parents/children and
// computes the rest-pose world transforms parent-first from the scene roots.
void BuildNodes(const tinygltf::Model& gltf, GltfModel& out)
{
    out.nodes.resize(gltf.nodes.size());
    for (std::size_t index = 0; index < gltf.nodes.size(); ++index)
    {
        const tinygltf::Node& node = gltf.nodes[index];
        GltfNode& converted = out.nodes[index];
        converted.name = node.name;
        converted.meshIndex = node.mesh;
        converted.skinIndex = node.skin;
        ReadNodeLocalTrs(
            node,
            converted.translation,
            converted.rotation,
            converted.scale,
            converted.localTransform);
        for (const int child : node.children)
        {
            if (child >= 0 && child < static_cast<int>(out.nodes.size()))
            {
                converted.children.push_back(child);
                out.nodes[static_cast<std::size_t>(child)].parent = static_cast<int>(index);
            }
        }
    }

    const auto computeWorld = [&out](
                                  auto&& self,
                                  int nodeIndex,
                                  const glm::mat4& parentTransform) -> void {
        GltfNode& node = out.nodes[static_cast<std::size_t>(nodeIndex)];
        node.worldTransform = parentTransform * node.localTransform;
        for (const int child : node.children)
        {
            self(self, child, node.worldTransform);
        }
    };
    for (const int root : out.rootNodes)
    {
        if (root >= 0 && root < static_cast<int>(out.nodes.size()))
        {
            computeWorld(computeWorld, root, glm::mat4{1.0f});
        }
    }
}

// Drops every node whose name and ancestors' names are not in `keepNames` (subtree semantics:
// once a kept name is hit, the whole subtree below it is kept). Primitives referenced only by
// dropped nodes are removed and the mesh primitive lists remapped; skins and animations are
// cleared because filtered models are static decoration props. Node world transforms and bounds
// are already baked by BuildNodes, so dropping container nodes does not move the kept geometry.
// Returns false when the filter keeps no nodes.
bool FilterGltfNodes(GltfModel& model, const std::vector<std::string>& keepNames)
{
    const std::unordered_set<std::string> names{keepNames.begin(), keepNames.end()};

    std::vector<bool> keep(model.nodes.size(), false);
    const auto markSubtree = [&](auto&& self, int nodeIndex, bool keepAncestor) -> void {
        if (nodeIndex < 0 || nodeIndex >= static_cast<int>(model.nodes.size()))
        {
            return;
        }
        const GltfNode& node = model.nodes[static_cast<std::size_t>(nodeIndex)];
        const bool keepNode = keepAncestor || names.count(node.name) > 0u;
        keep[static_cast<std::size_t>(nodeIndex)] = keepNode;
        for (const int child : node.children)
        {
            self(self, child, keepNode);
        }
    };
    for (const int root : model.rootNodes)
    {
        markSubtree(markSubtree, root, false);
    }
    // Orphaned chains never reach a scene root; still filter them for consistency.
    for (std::size_t index = 0; index < model.nodes.size(); ++index)
    {
        if (!keep[index] && model.nodes[index].parent < 0)
        {
            markSubtree(markSubtree, static_cast<int>(index), false);
        }
    }

    std::vector<int> newIndex(model.nodes.size(), -1);
    std::vector<GltfNode> keptNodes{};
    keptNodes.reserve(model.nodes.size());
    for (std::size_t index = 0; index < model.nodes.size(); ++index)
    {
        if (!keep[index])
        {
            continue;
        }
        newIndex[index] = static_cast<int>(keptNodes.size());
        keptNodes.push_back(model.nodes[index]);
    }
    if (keptNodes.empty())
    {
        return false;
    }

    std::vector<int> newRoots{};
    for (std::size_t index = 0; index < keptNodes.size(); ++index)
    {
        GltfNode& node = keptNodes[index];
        if (node.parent >= 0 && keep[static_cast<std::size_t>(node.parent)])
        {
            node.parent = newIndex[static_cast<std::size_t>(node.parent)];
        }
        else
        {
            node.parent = -1;
            newRoots.push_back(static_cast<int>(index));
        }
        std::vector<int> keptChildren{};
        for (const int child : node.children)
        {
            if (child >= 0 && keep[static_cast<std::size_t>(child)])
            {
                keptChildren.push_back(newIndex[static_cast<std::size_t>(child)]);
            }
        }
        node.children = std::move(keptChildren);
    }

    // Rebuild the mesh primitive lists from the kept nodes (a mesh shared by several kept nodes
    // is visited once) and drop primitives only the dropped nodes referenced.
    std::vector<bool> keepPrimitive(model.primitives.size(), false);
    std::vector<std::uint8_t> visitedMesh(model.meshPrimitives.size(), 0u);
    std::vector<std::vector<std::uint32_t>> newMeshPrimitives(model.meshPrimitives.size());
    for (const GltfNode& node : keptNodes)
    {
        if (node.meshIndex < 0 || node.meshIndex >= static_cast<int>(model.meshPrimitives.size()) ||
            visitedMesh[static_cast<std::size_t>(node.meshIndex)] != 0u)
        {
            continue;
        }
        visitedMesh[static_cast<std::size_t>(node.meshIndex)] = 1u;
        std::vector<std::uint32_t>& primitives =
            newMeshPrimitives[static_cast<std::size_t>(node.meshIndex)];
        for (const std::uint32_t primitiveIndex :
             model.meshPrimitives[static_cast<std::size_t>(node.meshIndex)])
        {
            keepPrimitive[primitiveIndex] = true;
            primitives.push_back(primitiveIndex);
        }
    }

    std::vector<std::uint32_t> primitiveRemap(model.primitives.size(), 0u);
    std::vector<GltfPrimitive> keptPrimitives{};
    keptPrimitives.reserve(model.primitives.size());
    for (std::size_t index = 0; index < model.primitives.size(); ++index)
    {
        if (!keepPrimitive[index])
        {
            continue;
        }
        primitiveRemap[index] = static_cast<std::uint32_t>(keptPrimitives.size());
        keptPrimitives.push_back(std::move(model.primitives[index]));
    }
    for (std::vector<std::uint32_t>& primitives : newMeshPrimitives)
    {
        for (std::uint32_t& primitiveIndex : primitives)
        {
            primitiveIndex = primitiveRemap[primitiveIndex];
        }
    }

    model.nodes = std::move(keptNodes);
    model.rootNodes = std::move(newRoots);
    model.primitives = std::move(keptPrimitives);
    model.meshPrimitives = std::move(newMeshPrimitives);
    model.skins.clear();
    model.animations.clear();

    model.vertexCount = 0;
    model.triangleCount = 0;
    for (const GltfPrimitive& primitive : model.primitives)
    {
        model.vertexCount += primitive.vertices.size();
        model.triangleCount += primitive.indices.size() / 3u;
    }
    model.minBounds = glm::vec3{std::numeric_limits<float>::max()};
    model.maxBounds = glm::vec3{std::numeric_limits<float>::lowest()};
    for (const GltfNode& node : model.nodes)
    {
        if (node.boundsMin.x > node.boundsMax.x)
        {
            continue;
        }
        model.minBounds = glm::min(model.minBounds, node.boundsMin);
        model.maxBounds = glm::max(model.maxBounds, node.boundsMax);
    }
    return true;
}

// Bakes every node's world transform into its primitives and merges primitives that share a
// material. Returns false when no geometry survived; animated/skinned models are left untouched.
bool MergeStaticPrimitivesByMaterial(GltfModel& model)
{
    if (!model.skins.empty() || !model.animations.empty())
    {
        return !model.primitives.empty();
    }

    std::unordered_map<int, GltfPrimitive> mergedByMaterial{};
    std::vector<int> materialOrder{};
    for (const GltfNode& node : model.nodes)
    {
        if (node.meshIndex < 0 || node.meshIndex >= static_cast<int>(model.meshPrimitives.size()))
        {
            continue;
        }
        const glm::mat4& transform = node.worldTransform;
        const glm::mat3 linear{transform};
        const bool mirrored = glm::determinant(linear) < 0.0f;
        const glm::mat3 normalMatrix = glm::transpose(glm::inverse(linear));
        for (const std::uint32_t primitiveIndex :
             model.meshPrimitives[static_cast<std::size_t>(node.meshIndex)])
        {
            if (primitiveIndex >= model.primitives.size())
            {
                continue;
            }
            const GltfPrimitive& source = model.primitives[primitiveIndex];
            if (source.vertices.empty() || source.indices.size() < 3u)
            {
                continue;
            }

            auto found = mergedByMaterial.find(source.materialIndex);
            if (found == mergedByMaterial.end())
            {
                materialOrder.push_back(source.materialIndex);
                GltfPrimitive fresh{};
                fresh.materialIndex = source.materialIndex;
                fresh.rasterize = true;
                fresh.rayTracing = true;
                found = mergedByMaterial.emplace(source.materialIndex, std::move(fresh)).first;
            }
            GltfPrimitive& target = found->second;

            const std::uint32_t vertexBase = static_cast<std::uint32_t>(target.vertices.size());
            target.vertices.reserve(vertexBase + source.vertices.size());
            for (const GltfVertex& vertex : source.vertices)
            {
                GltfVertex transformed = vertex;
                transformed.position = glm::vec3{transform * glm::vec4{vertex.position, 1.0f}};
                transformed.normal = normalMatrix * vertex.normal;
                transformed.joints[0] = 0u;
                transformed.joints[1] = 0u;
                transformed.joints[2] = 0u;
                transformed.joints[3] = 0u;
                transformed.weights[0] = 0.0f;
                transformed.weights[1] = 0.0f;
                transformed.weights[2] = 0.0f;
                transformed.weights[3] = 0.0f;
                target.vertices.push_back(transformed);
            }
            const std::size_t indexBase = target.indices.size();
            target.indices.resize(indexBase + (source.indices.size() / 3u) * 3u);
            for (std::size_t triangle = 0; triangle + 2u < source.indices.size(); triangle += 3u)
            {
                target.indices[indexBase + triangle] = vertexBase + source.indices[triangle];
                target.indices[indexBase + triangle + 1u] =
                    vertexBase + source.indices[triangle + (mirrored ? 2u : 1u)];
                target.indices[indexBase + triangle + 2u] =
                    vertexBase + source.indices[triangle + (mirrored ? 1u : 2u)];
            }
        }
    }

    if (materialOrder.empty())
    {
        return false;
    }

    std::vector<GltfPrimitive> primitives{};
    primitives.reserve(materialOrder.size());
    for (const int materialIndex : materialOrder)
    {
        primitives.push_back(std::move(mergedByMaterial[materialIndex]));
    }

    model.primitives = std::move(primitives);
    model.meshPrimitives.clear();
    model.meshPrimitives.emplace_back();
    model.vertexCount = 0;
    model.triangleCount = 0;
    model.minBounds = glm::vec3{std::numeric_limits<float>::max()};
    model.maxBounds = glm::vec3{std::numeric_limits<float>::lowest()};
    for (std::uint32_t primitiveIndex = 0; primitiveIndex < model.primitives.size(); ++primitiveIndex)
    {
        model.meshPrimitives[0].push_back(primitiveIndex);
        const GltfPrimitive& primitive = model.primitives[primitiveIndex];
        model.vertexCount += primitive.vertices.size();
        model.triangleCount += primitive.indices.size() / 3u;
        for (const GltfVertex& vertex : primitive.vertices)
        {
            model.minBounds = glm::min(model.minBounds, vertex.position);
            model.maxBounds = glm::max(model.maxBounds, vertex.position);
        }
    }

    GltfNode node{};
    node.name = "merged";
    node.meshIndex = 0;
    node.localTransform = glm::mat4{1.0f};
    node.worldTransform = glm::mat4{1.0f};
    node.boundsMin = model.minBounds;
    node.boundsMax = model.maxBounds;
    model.nodes.clear();
    model.nodes.push_back(std::move(node));
    model.rootNodes.clear();
    model.rootNodes.push_back(0);
    return true;
}

// --- EXT_mesh_gpu_instancing -------------------------------------------------------------

// Dense scatter exports (grass, meadow clumps) carry thousands of instances of very heavy
// meshes; expand a strided subset and simplify their shared mesh so the scene stays renderable
// in real time. Sparse instanced trees keep every instance with a moderate triangle budget.
constexpr std::size_t kDenseInstanceCount = 128;
constexpr std::uint32_t kDenseInstanceTriangleBudget = 1200;
constexpr std::uint32_t kDenseInstanceExpansion = 800;
constexpr std::size_t kMediumInstanceCount = 16;
constexpr std::uint32_t kMediumInstanceTriangleBudget = 60000;
constexpr std::uint32_t kSparseInstanceTriangleBudget = 120000;

struct InstanceTransformSet
{
    std::vector<glm::vec3> translations{};
    std::vector<glm::quat> rotations{};
    std::vector<glm::vec3> scales{};
};

bool ReadGltfInstancing(
    const tinygltf::Model& gltf,
    const tinygltf::Node& node,
    InstanceTransformSet& out,
    std::size_t& outCount)
{
    const auto extension = node.extensions.find("EXT_mesh_gpu_instancing");
    if (extension == node.extensions.end())
    {
        return false;
    }
    const tinygltf::Value& value = extension->second;
    if (!value.IsObject() || !value.Has("attributes"))
    {
        return false;
    }
    const tinygltf::Value& attributes = value.Get("attributes");
    if (!attributes.IsObject())
    {
        return false;
    }

    const auto readAccessorIndex = [&attributes](const char* key) -> int {
        if (!attributes.Has(key))
        {
            return -1;
        }
        const tinygltf::Value& accessor = attributes.Get(key);
        return accessor.IsNumber() ? static_cast<int>(accessor.GetNumberAsInt()) : -1;
    };
    const int translationAccessor = readAccessorIndex("TRANSLATION");
    const int rotationAccessor = readAccessorIndex("ROTATION");
    const int scaleAccessor = readAccessorIndex("SCALE");
    const auto countOf = [&gltf](int accessor) -> std::size_t {
        if (accessor < 0 || accessor >= static_cast<int>(gltf.accessors.size()))
        {
            return 0;
        }
        return static_cast<std::size_t>(gltf.accessors[static_cast<std::size_t>(accessor)].count);
    };

    std::size_t count = 0;
    for (const int accessor : {translationAccessor, rotationAccessor, scaleAccessor})
    {
        if (accessor < 0)
        {
            continue;
        }
        const std::size_t accessorCount = countOf(accessor);
        if (count == 0)
        {
            count = accessorCount;
        }
        else if (accessorCount != count)
        {
            MRE_WARN(
                "glTF node '{}' instancing accessors disagree on count; ignoring",
                node.name);
            return false;
        }
    }
    if (count == 0)
    {
        return false;
    }

    out = InstanceTransformSet{};
    out.translations.assign(count, glm::vec3{0.0f});
    out.rotations.assign(count, glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
    out.scales.assign(count, glm::vec3{1.0f});
    std::vector<float> values{};
    if (translationAccessor >= 0)
    {
        if (!ReadFloats(gltf, translationAccessor, 3, values) || values.size() != count * 3u)
        {
            return false;
        }
        for (std::size_t index = 0; index < count; ++index)
        {
            out.translations[index] = glm::vec3{
                values[index * 3u], values[index * 3u + 1u], values[index * 3u + 2u]};
        }
    }
    if (rotationAccessor >= 0)
    {
        if (!ReadFloats(gltf, rotationAccessor, 4, values) || values.size() != count * 4u)
        {
            return false;
        }
        for (std::size_t index = 0; index < count; ++index)
        {
            out.rotations[index] = glm::quat{
                values[index * 4u + 3u],
                values[index * 4u],
                values[index * 4u + 1u],
                values[index * 4u + 2u]};
        }
    }
    if (scaleAccessor >= 0)
    {
        if (!ReadFloats(gltf, scaleAccessor, 3, values) || values.size() != count * 3u)
        {
            return false;
        }
        for (std::size_t index = 0; index < count; ++index)
        {
            out.scales[index] = glm::vec3{
                values[index * 3u], values[index * 3u + 1u], values[index * 3u + 2u]};
        }
    }
    outCount = count;
    return true;
}

// Rebinds a primitive onto the vertices referenced by `keptIndices`, preserving UVs and
// per-vertex attributes exactly (morph deltas are subset through the same remap).
void CompactPrimitive(GltfPrimitive& primitive, const std::vector<std::uint32_t>& keptIndices)
{
    const std::size_t oldVertexCount = primitive.vertices.size();
    if (oldVertexCount == 0u)
    {
        return;
    }
    std::vector<std::uint32_t> remap(oldVertexCount, 0xFFFFFFFFu);
    std::vector<GltfVertex> vertices{};
    std::vector<std::uint32_t> indices{};
    vertices.reserve(std::min(oldVertexCount, keptIndices.size()));
    indices.reserve(keptIndices.size());
    for (const std::uint32_t index : keptIndices)
    {
        if (index >= oldVertexCount)
        {
            continue;
        }
        std::uint32_t& mapped = remap[index];
        if (mapped == 0xFFFFFFFFu)
        {
            mapped = static_cast<std::uint32_t>(vertices.size());
            vertices.push_back(primitive.vertices[index]);
        }
        indices.push_back(mapped);
    }
    indices.resize((indices.size() / 3u) * 3u);
    if (indices.empty() || vertices.empty())
    {
        return;
    }
    for (GltfMorphTarget& target : primitive.morphTargets)
    {
        if (target.positionDeltas.size() == oldVertexCount)
        {
            std::vector<glm::vec3> deltas(vertices.size());
            for (std::size_t old = 0; old < oldVertexCount; ++old)
            {
                if (remap[old] != 0xFFFFFFFFu)
                {
                    deltas[remap[old]] = target.positionDeltas[old];
                }
            }
            target.positionDeltas = std::move(deltas);
        }
        if (target.normalDeltas.size() == oldVertexCount)
        {
            std::vector<glm::vec3> deltas(vertices.size());
            for (std::size_t old = 0; old < oldVertexCount; ++old)
            {
                if (remap[old] != 0xFFFFFFFFu)
                {
                    deltas[remap[old]] = target.normalDeltas[old];
                }
            }
            target.normalDeltas = std::move(deltas);
        }
    }
    primitive.vertices = std::move(vertices);
    primitive.indices = std::move(indices);
}

// Foliage (leaf cards, grass blades, needle twigs) is built from many small disconnected
// components. Running meshopt_simplify across them merges vertices over UV seams and shreds the
// cards into speckles, so drop whole components on a uniform stride instead: every surviving
// card/blade keeps its exact shape, UVs and normals. Returns false for smooth meshes (few
// components or large ones), which stay on the meshopt path.
bool DecimatePrimitiveByComponents(GltfPrimitive& primitive, std::size_t targetTriangles)
{
    const std::size_t triangleCount = primitive.indices.size() / 3u;
    const std::size_t vertexCount = primitive.vertices.size();
    if (triangleCount < 16u || vertexCount == 0u)
    {
        return false;
    }

    std::vector<std::uint32_t> parent(vertexCount);
    for (std::uint32_t index = 0; index < vertexCount; ++index)
    {
        parent[index] = index;
    }
    const auto findRoot = [&parent](std::uint32_t index) {
        while (parent[index] != index)
        {
            parent[index] = parent[parent[index]];
            index = parent[index];
        }
        return index;
    };
    for (std::size_t triangle = 0; triangle < triangleCount; ++triangle)
    {
        const std::uint32_t a = primitive.indices[triangle * 3u];
        const std::uint32_t b = primitive.indices[triangle * 3u + 1u];
        const std::uint32_t c = primitive.indices[triangle * 3u + 2u];
        if (a >= vertexCount || b >= vertexCount || c >= vertexCount)
        {
            continue;
        }
        const std::uint32_t rootA = findRoot(a);
        const std::uint32_t rootB = findRoot(b);
        const std::uint32_t rootC = findRoot(c);
        parent[rootB] = rootA;
        parent[rootC] = rootA;
    }

    std::vector<std::uint32_t> rootComponent(vertexCount, 0xFFFFFFFFu);
    std::vector<std::uint32_t> triangleComponent(triangleCount, 0u);
    std::vector<std::uint32_t> componentTriangleCounts{};
    for (std::size_t triangle = 0; triangle < triangleCount; ++triangle)
    {
        const std::uint32_t vertex = primitive.indices[triangle * 3u];
        if (vertex >= vertexCount)
        {
            continue;
        }
        const std::uint32_t root = findRoot(vertex);
        std::uint32_t& component = rootComponent[root];
        if (component == 0xFFFFFFFFu)
        {
            component = static_cast<std::uint32_t>(componentTriangleCounts.size());
            componentTriangleCounts.push_back(0u);
        }
        triangleComponent[triangle] = component;
        ++componentTriangleCounts[component];
    }
    const std::size_t componentCount = componentTriangleCounts.size();
    if (componentCount < 16u || triangleCount / componentCount > 256u)
    {
        return false;
    }

    std::vector<std::size_t> offsets(componentCount + 1u, 0u);
    for (std::size_t component = 0; component < componentCount; ++component)
    {
        offsets[component + 1u] = offsets[component] + componentTriangleCounts[component];
    }
    std::vector<std::size_t> cursor(offsets.begin(), offsets.end() - 1);
    std::vector<std::uint32_t> componentTriangles(offsets.back(), 0u);
    for (std::size_t triangle = 0; triangle < triangleCount; ++triangle)
    {
        const std::uint32_t component = triangleComponent[triangle];
        if (component < componentCount)
        {
            componentTriangles[cursor[component]++] = static_cast<std::uint32_t>(triangle);
        }
    }

    const std::size_t keepComponents = std::clamp<std::size_t>(
        (targetTriangles * componentCount + triangleCount / 2u) / triangleCount,
        1u,
        componentCount);
    std::vector<std::uint32_t> kept{};
    kept.reserve(triangleCount * 3u);
    for (std::size_t keptIndex = 0; keptIndex < keepComponents; ++keptIndex)
    {
        const std::size_t component = (keptIndex * componentCount) / keepComponents;
        for (std::size_t entry = offsets[component]; entry < offsets[component + 1u]; ++entry)
        {
            const std::uint32_t triangle = componentTriangles[entry];
            kept.push_back(primitive.indices[triangle * 3u]);
            kept.push_back(primitive.indices[triangle * 3u + 1u]);
            kept.push_back(primitive.indices[triangle * 3u + 2u]);
        }
    }
    CompactPrimitive(primitive, kept);
    return true;
}

void SimplifyMeshPrimitives(GltfModel& model, int meshIndex, std::uint32_t targetTriangles)
{
    if (meshIndex < 0 || meshIndex >= static_cast<int>(model.meshPrimitives.size()))
    {
        return;
    }
    const std::vector<std::uint32_t>& primitiveIndices =
        model.meshPrimitives[static_cast<std::size_t>(meshIndex)];
    std::uint64_t totalTriangles = 0;
    for (const std::uint32_t primitiveIndex : primitiveIndices)
    {
        totalTriangles += model.primitives[primitiveIndex].indices.size() / 3u;
    }
    if (totalTriangles == 0 || totalTriangles <= targetTriangles)
    {
        return;
    }

    // Keep a small floor per primitive so materials do not vanish, then spread the remaining
    // budget proportionally to the triangle counts.
    constexpr std::uint64_t kPrimitiveFloorTriangles = 12u;
    std::uint64_t floorTotal = 0;
    for (const std::uint32_t primitiveIndex : primitiveIndices)
    {
        const std::uint64_t triangles = model.primitives[primitiveIndex].indices.size() / 3u;
        floorTotal += std::min(triangles, kPrimitiveFloorTriangles);
    }
    const std::uint64_t remainingBudget =
        targetTriangles > floorTotal ? targetTriangles - floorTotal : 0u;

    for (const std::uint32_t primitiveIndex : primitiveIndices)
    {
        GltfPrimitive& primitive = model.primitives[primitiveIndex];
        const std::size_t triangleCount = primitive.indices.size() / 3u;
        if (triangleCount <= 4u || primitive.vertices.empty() || primitive.indices.empty())
        {
            continue;
        }
        const std::uint64_t floor = std::min<std::uint64_t>(triangleCount, kPrimitiveFloorTriangles);
        const std::uint64_t share =
            (remainingBudget * triangleCount + totalTriangles / 2u) / totalTriangles;
        const std::size_t target = static_cast<std::size_t>(
            std::min<std::uint64_t>(triangleCount, floor + share));
        if (target >= triangleCount)
        {
            continue;
        }
        if (DecimatePrimitiveByComponents(primitive, target))
        {
            continue;
        }

        const std::size_t indexCount = triangleCount * 3u;
        const std::size_t targetIndices = std::max<std::size_t>(3u, target * 3u);
        std::vector<std::uint32_t> simplified(indexCount, 0u);
        const std::size_t simplifiedCount = meshopt_simplify(
            simplified.data(),
            primitive.indices.data(),
            indexCount,
            &primitive.vertices.front().position.x,
            primitive.vertices.size(),
            sizeof(GltfVertex),
            targetIndices,
            0.8f,
            0u);
        if (simplifiedCount < 3u || simplifiedCount >= indexCount)
        {
            continue;
        }
        simplified.resize(simplifiedCount);
        CompactPrimitive(primitive, simplified);
    }
}

// Expands EXT_mesh_gpu_instancing nodes into per-instance nodes sharing their mesh. Runs before
// the node bounds loop so the added instances receive world bounds and join the model bounds.
void ExpandGltfInstancing(const tinygltf::Model& gltf, GltfModel& model)
{
    if (model.nodes.size() != gltf.nodes.size())
    {
        return;
    }

    std::unordered_set<int> animatedNodes{};
    for (const GltfAnimation& animation : model.animations)
    {
        for (const GltfAnimationChannel& channel : animation.channels)
        {
            animatedNodes.insert(channel.node);
        }
    }

    struct PendingInstance
    {
        std::size_t gltfNodeIndex = 0;
        int meshIndex = -1;
        std::uint32_t expandedCount = 0;
        std::size_t totalCount = 0;
        InstanceTransformSet transforms{};
    };
    std::vector<PendingInstance> pending{};
    std::unordered_map<int, std::uint32_t> meshTriangleBudget{};

    for (std::size_t gltfNodeIndex = 0; gltfNodeIndex < gltf.nodes.size(); ++gltfNodeIndex)
    {
        const tinygltf::Node& source = gltf.nodes[gltfNodeIndex];
        InstanceTransformSet transforms{};
        std::size_t instanceCount = 0;
        if (!ReadGltfInstancing(gltf, source, transforms, instanceCount))
        {
            continue;
        }
        const GltfNode& node = model.nodes[gltfNodeIndex];
        if (node.meshIndex < 0 || node.skinIndex >= 0 ||
            animatedNodes.count(static_cast<int>(gltfNodeIndex)) != 0u)
        {
            continue;
        }
        const std::uint32_t budget = instanceCount >= kDenseInstanceCount
                                        ? kDenseInstanceTriangleBudget
                                        : (instanceCount >= kMediumInstanceCount
                                               ? kMediumInstanceTriangleBudget
                                               : kSparseInstanceTriangleBudget);
        const std::uint32_t cap = instanceCount >= kDenseInstanceCount
                                      ? kDenseInstanceExpansion
                                      : static_cast<std::uint32_t>(instanceCount);
        PendingInstance entry{};
        entry.gltfNodeIndex = gltfNodeIndex;
        entry.meshIndex = node.meshIndex;
        entry.expandedCount = std::min(cap, static_cast<std::uint32_t>(instanceCount));
        entry.totalCount = instanceCount;
        entry.transforms = std::move(transforms);
        pending.push_back(std::move(entry));
        const auto existing = meshTriangleBudget.find(node.meshIndex);
        if (existing == meshTriangleBudget.end())
        {
            meshTriangleBudget.emplace(node.meshIndex, budget);
        }
        else
        {
            existing->second = std::min(existing->second, budget);
        }
    }
    if (pending.empty())
    {
        return;
    }

    std::uint64_t trianglesBefore = 0;
    for (const GltfPrimitive& primitive : model.primitives)
    {
        trianglesBefore += primitive.indices.size() / 3u;
    }
    for (const auto& [meshIndex, budget] : meshTriangleBudget)
    {
        SimplifyMeshPrimitives(model, meshIndex, budget);
    }

    std::size_t totalInstances = 0;
    std::size_t mergedNodes = 0;
    std::vector<GltfNode> addedNodes{};
    for (const PendingInstance& instance : pending)
    {
        totalInstances += instance.expandedCount;
        GltfNode& originalNode = model.nodes[instance.gltfNodeIndex];
        const GltfNode templateNode = originalNode;
        const glm::mat4 baseWorld = templateNode.worldTransform;
        std::vector<glm::mat4> matrices{};
        matrices.reserve(instance.expandedCount);
        for (std::uint32_t index = 0; index < instance.expandedCount; ++index)
        {
            const std::size_t sourceIndex = instance.totalCount <= instance.expandedCount
                                                ? index
                                                : (static_cast<std::size_t>(index) * instance.totalCount) /
                                                      instance.expandedCount;
            matrices.push_back(
                baseWorld * ComposeNodeTransform(
                                 instance.transforms.translations[sourceIndex],
                                 instance.transforms.rotations[sourceIndex],
                                 instance.transforms.scales[sourceIndex]));
        }

        if (instance.totalCount >= kDenseInstanceCount)
        {
            // Dense scatter (grass/meadow patches): bake the selected instances into world-space
            // primitives grouped by the mesh's materials so the field costs a handful of draw
            // items instead of one per instance and primitive.
            const std::vector<std::uint32_t> sourcePrimitives =
                model.meshPrimitives[static_cast<std::size_t>(instance.meshIndex)];
            const int newMeshIndex = static_cast<int>(model.meshPrimitives.size());
            model.meshPrimitives.emplace_back();
            for (const std::uint32_t sourcePrimitiveIndex : sourcePrimitives)
            {
                const GltfPrimitive& sourcePrimitive = model.primitives[sourcePrimitiveIndex];
                if (sourcePrimitive.vertices.empty() || sourcePrimitive.indices.empty())
                {
                    continue;
                }
                GltfPrimitive merged{};
                merged.materialIndex = sourcePrimitive.materialIndex;
                merged.rasterize = sourcePrimitive.rasterize;
                merged.rayTracing = sourcePrimitive.rayTracing;
                merged.vertices.reserve(sourcePrimitive.vertices.size() * matrices.size());
                merged.indices.reserve(sourcePrimitive.indices.size() * matrices.size());
                for (const glm::mat4& matrix : matrices)
                {
                    const glm::mat3 linear{matrix};
                    const glm::mat3 normalMatrix = glm::transpose(glm::inverse(linear));
                    const std::uint32_t vertexBase =
                        static_cast<std::uint32_t>(merged.vertices.size());
                    for (const GltfVertex& vertex : sourcePrimitive.vertices)
                    {
                        GltfVertex transformed = vertex;
                        transformed.position = glm::vec3{matrix * glm::vec4{vertex.position, 1.0f}};
                        transformed.normal = normalMatrix * vertex.normal;
                        transformed.joints[0] = 0u;
                        transformed.joints[1] = 0u;
                        transformed.joints[2] = 0u;
                        transformed.joints[3] = 0u;
                        transformed.weights[0] = 0.0f;
                        transformed.weights[1] = 0.0f;
                        transformed.weights[2] = 0.0f;
                        transformed.weights[3] = 0.0f;
                        merged.vertices.push_back(transformed);
                    }
                    for (const std::uint32_t index : sourcePrimitive.indices)
                    {
                        merged.indices.push_back(vertexBase + index);
                    }
                }
                const std::uint32_t newPrimitiveIndex =
                    static_cast<std::uint32_t>(model.primitives.size());
                model.primitives.push_back(std::move(merged));
                model.meshPrimitives[static_cast<std::size_t>(newMeshIndex)].push_back(
                    newPrimitiveIndex);
            }
            if (model.meshPrimitives[static_cast<std::size_t>(newMeshIndex)].empty())
            {
                originalNode.meshIndex = -1;
            }
            else
            {
                originalNode.meshIndex = newMeshIndex;
                originalNode.skinIndex = -1;
                originalNode.localTransform = glm::mat4{1.0f};
                originalNode.worldTransform = glm::mat4{1.0f};
                ++mergedNodes;
            }
            originalNode.boundsMin = glm::vec3{std::numeric_limits<float>::max()};
            originalNode.boundsMax = glm::vec3{std::numeric_limits<float>::lowest()};
            continue;
        }

        originalNode.meshIndex = -1;
        originalNode.skinIndex = -1;
        originalNode.boundsMin = glm::vec3{std::numeric_limits<float>::max()};
        originalNode.boundsMax = glm::vec3{std::numeric_limits<float>::lowest()};
        for (std::uint32_t index = 0; index < instance.expandedCount; ++index)
        {
            GltfNode clone = templateNode;
            clone.name = templateNode.name + "_inst" + std::to_string(index);
            clone.parent = -1;
            clone.children.clear();
            clone.skinIndex = -1;
            clone.localTransform = matrices[index];
            clone.worldTransform = matrices[index];
            clone.boundsMin = glm::vec3{std::numeric_limits<float>::max()};
            clone.boundsMax = glm::vec3{std::numeric_limits<float>::lowest()};
            addedNodes.push_back(std::move(clone));
        }
    }
    model.nodes.insert(
        model.nodes.end(),
        std::make_move_iterator(addedNodes.begin()),
        std::make_move_iterator(addedNodes.end()));

    // Drop primitives no node references any more (the source meshes of dense bakes and the
    // original instanced nodes), then remap the mesh lists onto the compacted array so the
    // renderer does not upload unused vertex data.
    std::vector<std::uint8_t> meshReferenced(model.meshPrimitives.size(), 0u);
    for (const GltfNode& node : model.nodes)
    {
        if (node.meshIndex >= 0 && node.meshIndex < static_cast<int>(model.meshPrimitives.size()))
        {
            meshReferenced[static_cast<std::size_t>(node.meshIndex)] = 1u;
        }
    }
    std::vector<std::uint32_t> remap(model.primitives.size(), 0xFFFFFFFFu);
    std::vector<GltfPrimitive> keptPrimitives{};
    for (std::size_t meshIndex = 0; meshIndex < model.meshPrimitives.size(); ++meshIndex)
    {
        if (meshReferenced[meshIndex] == 0u)
        {
            model.meshPrimitives[meshIndex].clear();
            continue;
        }
        std::vector<std::uint32_t>& primitiveIndices = model.meshPrimitives[meshIndex];
        for (std::uint32_t& primitiveIndex : primitiveIndices)
        {
            if (primitiveIndex >= model.primitives.size())
            {
                continue;
            }
            if (remap[primitiveIndex] == 0xFFFFFFFFu)
            {
                remap[primitiveIndex] = static_cast<std::uint32_t>(keptPrimitives.size());
                keptPrimitives.push_back(std::move(model.primitives[primitiveIndex]));
            }
            primitiveIndex = remap[primitiveIndex];
        }
    }
    model.primitives = std::move(keptPrimitives);

    model.vertexCount = 0;
    model.triangleCount = 0;
    for (const GltfPrimitive& primitive : model.primitives)
    {
        model.vertexCount += primitive.vertices.size();
        model.triangleCount += primitive.indices.size() / 3u;
    }
    MRE_INFO(
        "glTF instancing: {} node(s), {} instance(s) ({} merged dense node(s)), mesh triangles {} -> {}",
        pending.size(),
        totalInstances,
        mergedNodes,
        trianglesBefore,
        model.triangleCount);
}

// ---------------------------------------------------------------------------------------------
// EXT_meshopt_compression. tinygltf does not decode the extension, so compressed bufferViews are
// expanded with meshoptimizer before tinygltf parses the document: each fallback buffer (the
// buffer that bufferViews normally reference) is filled from the compressed sources and exposed
// to tinygltf as a base64 data URI.
// ---------------------------------------------------------------------------------------------

std::string Base64Encode(const std::vector<std::uint8_t>& data)
{
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out{};
    out.reserve(((data.size() + 2u) / 3u) * 4u);
    for (std::size_t index = 0; index < data.size(); index += 3u)
    {
        const std::uint32_t b0 = data[index];
        const std::uint32_t b1 = index + 1u < data.size() ? data[index + 1u] : 0u;
        const std::uint32_t b2 = index + 2u < data.size() ? data[index + 2u] : 0u;
        const std::uint32_t triple = (b0 << 16u) | (b1 << 8u) | b2;
        out.push_back(kAlphabet[(triple >> 18u) & 0x3Fu]);
        out.push_back(kAlphabet[(triple >> 12u) & 0x3Fu]);
        out.push_back(index + 1u < data.size() ? kAlphabet[(triple >> 6u) & 0x3Fu] : '=');
        out.push_back(index + 2u < data.size() ? kAlphabet[triple & 0x3Fu] : '=');
    }
    return out;
}

bool DecodeBase64(const std::string& text, std::vector<std::uint8_t>& out)
{
    const auto lookup = [](char character) -> int {
        if (character >= 'A' && character <= 'Z')
        {
            return character - 'A';
        }
        if (character >= 'a' && character <= 'z')
        {
            return character - 'a' + 26;
        }
        if (character >= '0' && character <= '9')
        {
            return character - '0' + 52;
        }
        if (character == '+')
        {
            return 62;
        }
        if (character == '/')
        {
            return 63;
        }
        return -1;
    };
    out.clear();
    std::uint32_t accumulator = 0;
    int bits = 0;
    for (const char character : text)
    {
        if (character == '=')
        {
            break;
        }
        const int value = lookup(character);
        if (value < 0)
        {
            continue;
        }
        accumulator = (accumulator << 6u) | static_cast<std::uint32_t>(value);
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            out.push_back(static_cast<std::uint8_t>((accumulator >> bits) & 0xFFu));
        }
    }
    return true;
}

bool ReadGltfSourceBuffer(
    const std::filesystem::path& gltfPath,
    const nlohmann::json& buffer,
    std::vector<std::uint8_t>& out,
    std::string& error)
{
    if (!buffer.contains("uri") || !buffer["uri"].is_string())
    {
        error = "meshopt buffer has no uri";
        return false;
    }
    const std::string uri = buffer["uri"].get<std::string>();
    if (uri.rfind("data:", 0) == 0)
    {
        const std::size_t comma = uri.find(',');
        if (comma == std::string::npos || uri.find("base64") == std::string::npos)
        {
            error = "unsupported meshopt data URI";
            return false;
        }
        return DecodeBase64(uri.substr(comma + 1u), out);
    }

    std::ifstream stream{gltfPath.parent_path() / std::filesystem::path{uri}, std::ios::binary};
    if (!stream.is_open())
    {
        error = "failed to open meshopt buffer '" + uri + "'";
        return false;
    }
    out.assign(std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{});
    return true;
}

// Rewrites an ASCII glTF document whose bufferViews use EXT_meshopt_compression: the compressed
// bufferViews are decoded into their fallback buffers and those buffers are injected as data
// URIs so tinygltf can load the document. Returns false when the document needs no rewriting
// (no extension) or when decoding fails (error is set on failure).
bool DecodeMeshoptCompressionJson(
    const std::filesystem::path& gltfPath,
    const std::vector<char>& bytes,
    std::string& outJson,
    std::string& error)
{
    nlohmann::json document{};
    try
    {
        document = nlohmann::json::parse(bytes.begin(), bytes.end());
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
    if (!document.is_object() || !document.contains("bufferViews"))
    {
        return false;
    }

    const auto& bufferViews = document["bufferViews"];
    if (!bufferViews.is_array())
    {
        return false;
    }
    bool hasMeshopt = false;
    for (const auto& view : bufferViews)
    {
        if (view.is_object() && view.contains("extensions") &&
            view["extensions"].is_object() &&
            view["extensions"].contains("EXT_meshopt_compression"))
        {
            hasMeshopt = true;
            break;
        }
    }
    if (!hasMeshopt)
    {
        return false;
    }

    if (!document.contains("buffers") || !document["buffers"].is_array())
    {
        error = "meshopt document has no buffers";
        return false;
    }
    auto& buffers = document["buffers"];
    std::vector<std::vector<std::uint8_t>> bufferData(buffers.size());
    std::vector<bool> fallback(buffers.size(), false);
    std::vector<bool> rewritten(buffers.size(), false);
    for (std::size_t index = 0; index < buffers.size(); ++index)
    {
        const auto& buffer = buffers[index];
        const std::size_t byteLength = buffer.value("byteLength", std::size_t{0});
        const bool isFallback = buffer.contains("extensions") &&
                                buffer["extensions"].is_object() &&
                                buffer["extensions"].contains("EXT_meshopt_compression") &&
                                buffer["extensions"]["EXT_meshopt_compression"].value("fallback", false);
        if (isFallback)
        {
            fallback[index] = true;
            bufferData[index].assign(byteLength, 0u);
            continue;
        }
        if (!ReadGltfSourceBuffer(gltfPath, buffer, bufferData[index], error))
        {
            return false;
        }
    }

    for (const auto& view : bufferViews)
    {
        if (!view.is_object() || !view.contains("extensions") ||
            !view["extensions"].is_object() ||
            !view["extensions"].contains("EXT_meshopt_compression"))
        {
            continue;
        }
        const auto& extension = view["extensions"]["EXT_meshopt_compression"];
        const int sourceBuffer = extension.value("buffer", -1);
        const std::size_t sourceOffset = extension.value("byteOffset", std::size_t{0});
        const std::size_t sourceLength = extension.value("byteLength", std::size_t{0});
        const std::size_t stride = extension.value("byteStride", std::size_t{0});
        const std::size_t count = extension.value("count", std::size_t{0});
        const std::string mode = extension.value("mode", std::string{});
        const std::string filter = extension.value("filter", std::string{"NONE"});
        const int targetBuffer = view.value("buffer", -1);
        const std::size_t targetOffset = view.value("byteOffset", std::size_t{0});
        const std::size_t targetLength = view.value("byteLength", std::size_t{0});
        if (sourceBuffer < 0 || sourceBuffer >= static_cast<int>(bufferData.size()) ||
            targetBuffer < 0 || targetBuffer >= static_cast<int>(bufferData.size()) ||
            count == 0u || stride == 0u)
        {
            error = "meshopt bufferView has invalid indices";
            return false;
        }
        const std::vector<std::uint8_t>& source = bufferData[static_cast<std::size_t>(sourceBuffer)];
        if (sourceOffset + sourceLength > source.size())
        {
            error = "meshopt compressed data is out of bounds";
            return false;
        }
        const std::size_t requiredLength = std::max(targetLength, count * stride);
        std::vector<std::uint8_t>& target = bufferData[static_cast<std::size_t>(targetBuffer)];
        if (target.size() < targetOffset + requiredLength)
        {
            target.resize(targetOffset + requiredLength, 0u);
        }
        std::uint8_t* destination = target.data() + targetOffset;
        const std::uint8_t* sourceData = source.data() + sourceOffset;
        int result = -1;
        if (mode == "ATTRIBUTES")
        {
            result = meshopt_decodeVertexBuffer(
                destination, count, stride, sourceData, sourceLength);
            if (result == 0)
            {
                if (filter == "OCTAHEDRAL")
                {
                    meshopt_decodeFilterOct(destination, count, stride);
                }
                else if (filter == "QUATERNION")
                {
                    meshopt_decodeFilterQuat(destination, count, stride);
                }
                else if (filter == "EXPONENTIAL")
                {
                    meshopt_decodeFilterExp(destination, count, stride);
                }
                else if (filter == "COLOR")
                {
                    meshopt_decodeFilterColor(destination, count, stride);
                }
            }
        }
        else if (mode == "TRIANGLES")
        {
            result = meshopt_decodeIndexBuffer(
                destination, count, stride, sourceData, sourceLength);
        }
        else if (mode == "INDICES")
        {
            result = meshopt_decodeIndexSequence(
                destination, count, stride, sourceData, sourceLength);
        }
        else
        {
            error = "meshopt bufferView has unknown mode '" + mode + "'";
            return false;
        }
        if (result != 0)
        {
            error = "meshopt decode failed for bufferView mode '" + mode + "'";
            return false;
        }
        rewritten[static_cast<std::size_t>(targetBuffer)] = true;
    }

    for (std::size_t index = 0; index < buffers.size(); ++index)
    {
        if (!fallback[index] && !rewritten[index])
        {
            continue;
        }
        buffers[index]["byteLength"] = bufferData[index].size();
        buffers[index]["uri"] =
            "data:application/octet-stream;base64," + Base64Encode(bufferData[index]);
        if (buffers[index].contains("extensions"))
        {
            buffers[index].erase("extensions");
        }
    }
    outJson = document.dump();
    return true;
}

} // namespace

bool LoadModelWithTinyGltf(
    const std::filesystem::path& path,
    GltfModel& model,
    const GltfLoadOptions& options)
{
    MRE_PROFILE_ZONE_N("LoadModelWithTinyGltf");

    std::error_code errorCode{};
    if (!std::filesystem::exists(path, errorCode))
    {
        MRE_ERROR("glTF file '{}' does not exist", PathToUtf8(path));
        return false;
    }

    std::ifstream stream{path, std::ios::in | std::ios::binary};
    if (!stream.is_open())
    {
        MRE_ERROR("Failed to open glTF file '{}'", PathToUtf8(path));
        return false;
    }

    const std::vector<char> bytes{
        std::istreambuf_iterator<char>{stream},
        std::istreambuf_iterator<char>{}};
    if (bytes.empty())
    {
        MRE_ERROR("glTF file '{}' is empty", PathToUtf8(path));
        return false;
    }

    tinygltf::TinyGLTF context;
    // Some exporters list alternative encodings (for example .dds next to .png) in the images
    // array. Skip images stb_image cannot identify instead of failing the whole load; textures
    // that reference them are simply unbound.
    context.SetImageLoader(
        [](tinygltf::Image* image,
           int imageIndex,
           std::string* errorsOut,
           std::string* warningsOut,
           int requestedWidth,
           int requestedHeight,
           const unsigned char* imageBytes,
           int imageSize,
           void* userData) -> bool {
            (void)userData;
            int width = 0;
            int height = 0;
            int components = 0;
            if (imageBytes == nullptr || imageSize <= 0 ||
                !stbi_info_from_memory(imageBytes, imageSize, &width, &height, &components))
            {
                image->width = 0;
                image->height = 0;
                image->component = 0;
                image->bits = 0;
                image->pixel_type = 0;
                image->image.clear();
                return true;
            }
            return tinygltf::LoadImageData(
                image,
                imageIndex,
                errorsOut,
                warningsOut,
                requestedWidth,
                requestedHeight,
                imageBytes,
                imageSize,
                nullptr);
        },
        nullptr);
    tinygltf::Model gltf{};
    std::string errors{};
    std::string warnings{};
    const std::string baseDirectory = PathToUtf8(path.parent_path());

    const bool isBinary = path.extension() == ".glb";
    static constexpr char kMeshoptExtension[] = "EXT_meshopt_compression";
    const bool usesMeshopt =
        std::search(
            bytes.begin(),
            bytes.end(),
            kMeshoptExtension,
            kMeshoptExtension + std::strlen(kMeshoptExtension)) != bytes.end();
    std::string meshoptJson{};
    const char* asciiData = bytes.data();
    std::size_t asciiSize = bytes.size();
    if (usesMeshopt && !isBinary)
    {
        std::string meshoptError{};
        if (DecodeMeshoptCompressionJson(path, bytes, meshoptJson, meshoptError))
        {
            asciiData = meshoptJson.data();
            asciiSize = meshoptJson.size();
        }
        else if (!meshoptError.empty())
        {
            MRE_ERROR(
                "Failed to decode EXT_meshopt_compression in '{}': {}",
                PathToUtf8(path.filename()),
                meshoptError);
            return false;
        }
    }
    else if (usesMeshopt && isBinary)
    {
        MRE_WARN(
            "glTF '{}' uses EXT_meshopt_compression inside a GLB; compressed bufferViews are not decoded",
            PathToUtf8(path.filename()));
    }

    const bool loaded = isBinary
                            ? context.LoadBinaryFromMemory(
                                  &gltf,
                                  &errors,
                                  &warnings,
                                  reinterpret_cast<const unsigned char*>(bytes.data()),
                                  static_cast<unsigned int>(bytes.size()),
                                  baseDirectory)
                            : context.LoadASCIIFromString(
                                  &gltf,
                                  &errors,
                                  &warnings,
                                  asciiData,
                                  static_cast<unsigned int>(asciiSize),
                                  baseDirectory);

    if (!warnings.empty())
    {
        MRE_WARN("glTF loader warnings for '{}': {}", PathToUtf8(path.filename()), warnings);
    }

    if (!loaded)
    {
        MRE_ERROR("Failed to load '{}': {}", PathToUtf8(path), errors);
        return false;
    }

    model = GltfModel{};
    model.minBounds = glm::vec3{std::numeric_limits<float>::max()};
    model.maxBounds = glm::vec3{std::numeric_limits<float>::lowest()};

    std::size_t skippedImages = 0;
    for (const tinygltf::Image& image : gltf.images)
    {
        GltfImage converted{};
        if (options.skipImageDecode)
        {
            // Metadata only; the pixel buffer stays empty.
            converted.width = static_cast<std::uint32_t>(std::max(image.width, 0));
            converted.height = static_cast<std::uint32_t>(std::max(image.height, 0));
        }
        else
        {
            ConvertImageToRgba(image, converted);
        }
        if (converted.width == 0 || converted.height == 0)
        {
            ++skippedImages;
        }
        model.images.push_back(std::move(converted));
    }
    if (skippedImages > 0 && !options.skipImageDecode)
    {
        MRE_INFO(
            "glTF '{}' skipped {} image(s) in an unsupported format",
            PathToUtf8(path.filename()),
            skippedImages);
    }

    for (const tinygltf::Texture& texture : gltf.textures)
    {
        GltfTexture converted{};
        converted.imageIndex = texture.source;
        if (texture.sampler >= 0 && texture.sampler < static_cast<int>(gltf.samplers.size()))
        {
            const tinygltf::Sampler& sampler = gltf.samplers[static_cast<std::size_t>(texture.sampler)];
            converted.wrapS = ConvertWrapMode(sampler.wrapS);
            converted.wrapT = ConvertWrapMode(sampler.wrapT);
        }
        model.textures.push_back(converted);
    }

    // Derived roughness/metalness images for KHR_materials_pbrSpecularGlossiness materials,
    // keyed by the source specular-glossiness texture index so shared textures are converted once.
    std::unordered_map<int, int> derivedSpecGlossTextures{};
    for (const tinygltf::Material& material : gltf.materials)
    {
        GltfMaterial converted{};
        if (material.pbrMetallicRoughness.baseColorFactor.size() == 4)
        {
            converted.baseColorFactor = glm::vec4{
                static_cast<float>(material.pbrMetallicRoughness.baseColorFactor[0]),
                static_cast<float>(material.pbrMetallicRoughness.baseColorFactor[1]),
                static_cast<float>(material.pbrMetallicRoughness.baseColorFactor[2]),
                static_cast<float>(material.pbrMetallicRoughness.baseColorFactor[3])};
        }

        converted.metallicFactor = static_cast<float>(material.pbrMetallicRoughness.metallicFactor);
        converted.roughnessFactor = static_cast<float>(material.pbrMetallicRoughness.roughnessFactor);
        converted.doubleSided = material.doubleSided;
        converted.alphaMask = material.alphaMode == "MASK";
        converted.alphaBlend = material.alphaMode == "BLEND";
        converted.alphaCutoff = static_cast<float>(material.alphaCutoff);

        const auto extensionValue = [&material](const char* name) -> const tinygltf::Value* {
            const auto found = material.extensions.find(name);
            return found == material.extensions.end() ? nullptr : &found->second;
        };
        const auto readNumber = [](const tinygltf::Value& value, const char* key, float fallback) {
            if (!value.Has(key) || !value.Get(key).IsNumber())
            {
                return fallback;
            }
            return static_cast<float>(value.Get(key).GetNumberAsDouble());
        };
        const auto readColor = [](const tinygltf::Value& value, const char* key, const glm::vec3& fallback) {
            if (!value.Has(key))
            {
                return fallback;
            }
            const tinygltf::Value& color = value.Get(key);
            if (!color.IsArray() || color.ArrayLen() != 3)
            {
                return fallback;
            }
            return glm::vec3{
                static_cast<float>(color.Get(0).GetNumberAsDouble()),
                static_cast<float>(color.Get(1).GetNumberAsDouble()),
                static_cast<float>(color.Get(2).GetNumberAsDouble())};
        };
        const auto readTextureIndex = [](const tinygltf::Value& value, const char* key) -> int {
            if (!value.Has(key))
            {
                return -1;
            }
            const tinygltf::Value& info = value.Get(key);
            if (!info.IsObject() || !info.Has("index") || !info.Get("index").IsNumber())
            {
                return -1;
            }
            return static_cast<int>(info.Get("index").GetNumberAsInt());
        };
        const auto readVec2 = [](const tinygltf::Value& value, const char* key, const glm::vec2& fallback) {
            if (!value.Has(key))
            {
                return fallback;
            }
            const tinygltf::Value& array = value.Get(key);
            if (!array.IsArray() || array.ArrayLen() != 2)
            {
                return fallback;
            }
            return glm::vec2{
                static_cast<float>(array.Get(0).GetNumberAsDouble()),
                static_cast<float>(array.Get(1).GetNumberAsDouble())};
        };
        // KHR_texture_transform on a textureInfo extension value.
        const auto readTransformValue = [&readNumber, &readVec2](
                                            const tinygltf::Value& transform,
                                            int baseTexCoord) -> GltfTextureTransform {
            GltfTextureTransform result{};
            result.texCoord = baseTexCoord;
            if (!transform.IsObject())
            {
                return result;
            }
            result.offset = readVec2(transform, "offset", result.offset);
            result.rotation = readNumber(transform, "rotation", result.rotation);
            result.scale = readVec2(transform, "scale", result.scale);
            if (transform.Has("texCoord") && transform.Get("texCoord").IsNumber())
            {
                result.texCoord = transform.Get("texCoord").GetNumberAsInt();
            }
            return result;
        };
        const auto readExtensionTransform = [&readTransformValue](
                                                 const tinygltf::ExtensionMap& extensions,
                                                 int baseTexCoord) -> GltfTextureTransform {
            const auto found = extensions.find("KHR_texture_transform");
            if (found == extensions.end())
            {
                return GltfTextureTransform{};
            }
            return readTransformValue(found->second, baseTexCoord);
        };
        const auto readValueTransform = [&readTransformValue](
                                            const tinygltf::Value& info,
                                            int baseTexCoord) -> GltfTextureTransform {
            if (!info.IsObject() || !info.Has("extensions"))
            {
                return GltfTextureTransform{};
            }
            const tinygltf::Value& extensions = info.Get("extensions");
            if (!extensions.IsObject() || !extensions.Has("KHR_texture_transform"))
            {
                return GltfTextureTransform{};
            }
            return readTransformValue(extensions.Get("KHR_texture_transform"), baseTexCoord);
        };
        int warnedTexCoordSet = 0;
        const auto noteTransform = [&warnedTexCoordSet](const GltfTextureTransform& transform) {
            if (transform.texCoord != 0 && warnedTexCoordSet == 0)
            {
                warnedTexCoordSet = 1;
                MRE_WARN(
                    "glTF KHR_texture_transform selects TEXCOORD_{}; only TEXCOORD_0 is loaded",
                    transform.texCoord);
            }
        };

        if (const tinygltf::Value* specular = extensionValue("KHR_materials_specular"))
        {
            converted.specularFactor = readNumber(*specular, "specularFactor", converted.specularFactor);
            converted.specularColorFactor =
                readColor(*specular, "specularColorFactor", converted.specularColorFactor);
            converted.specularTexture = readTextureIndex(*specular, "specularTexture");
            converted.specularColorTexture = readTextureIndex(*specular, "specularColorTexture");
            converted.specularTransform =
                readValueTransform(specular->Get("specularTexture"), 0);
            converted.specularColorTransform =
                readValueTransform(specular->Get("specularColorTexture"), 0);
            noteTransform(converted.specularTransform);
        }

        if (const tinygltf::Value* iorExtension = extensionValue("KHR_materials_ior"))
        {
            converted.ior = readNumber(*iorExtension, "ior", converted.ior);
        }

        if (const tinygltf::Value* transmission = extensionValue("KHR_materials_transmission"))
        {
            converted.transmissionFactor =
                readNumber(*transmission, "transmissionFactor", converted.transmissionFactor);
            converted.transmissionTexture = readTextureIndex(*transmission, "transmissionTexture");
            converted.transmissionTransform =
                readValueTransform(transmission->Get("transmissionTexture"), 0);
            noteTransform(converted.transmissionTransform);
        }

        if (const tinygltf::Value* volume = extensionValue("KHR_materials_volume"))
        {
            converted.thicknessFactor = readNumber(*volume, "thicknessFactor", converted.thicknessFactor);
            converted.thicknessTexture = readTextureIndex(*volume, "thicknessTexture");
            converted.attenuationColor = readColor(*volume, "attenuationColor", converted.attenuationColor);
            converted.attenuationDistance =
                readNumber(*volume, "attenuationDistance", converted.attenuationDistance);
            converted.thicknessTransform = readValueTransform(volume->Get("thicknessTexture"), 0);
            noteTransform(converted.thicknessTransform);
        }

        if (const tinygltf::Value* dispersion = extensionValue("KHR_materials_dispersion"))
        {
            converted.dispersion = readNumber(*dispersion, "dispersion", converted.dispersion);
        }

        if (const tinygltf::Value* diffuseTransmission =
                extensionValue("KHR_materials_diffuse_transmission"))
        {
            converted.diffuseTransmissionFactor = readNumber(
                *diffuseTransmission,
                "diffuseTransmissionFactor",
                converted.diffuseTransmissionFactor);
            converted.diffuseTransmissionTexture = readTextureIndex(
                *diffuseTransmission,
                "diffuseTransmissionTexture");
            converted.diffuseTransmissionColorFactor = readColor(
                *diffuseTransmission,
                "diffuseTransmissionColorFactor",
                converted.diffuseTransmissionColorFactor);
            converted.diffuseTransmissionColorTexture = readTextureIndex(
                *diffuseTransmission,
                "diffuseTransmissionColorTexture");
            converted.diffuseTransmissionTransform = readValueTransform(
                diffuseTransmission->Get("diffuseTransmissionTexture"), 0);
            converted.diffuseTransmissionColorTransform = readValueTransform(
                diffuseTransmission->Get("diffuseTransmissionColorTexture"), 0);
            noteTransform(converted.diffuseTransmissionTransform);
        }

        if (const tinygltf::Value* sheen = extensionValue("KHR_materials_sheen"))
        {
            converted.sheenColorFactor =
                readColor(*sheen, "sheenColorFactor", converted.sheenColorFactor);
            converted.sheenRoughnessFactor =
                readNumber(*sheen, "sheenRoughnessFactor", converted.sheenRoughnessFactor);
            converted.sheenColorTexture = readTextureIndex(*sheen, "sheenColorTexture");
            converted.sheenRoughnessTexture = readTextureIndex(*sheen, "sheenRoughnessTexture");
            converted.sheenColorTransform =
                readValueTransform(sheen->Get("sheenColorTexture"), 0);
            converted.sheenRoughnessTransform =
                readValueTransform(sheen->Get("sheenRoughnessTexture"), 0);
            noteTransform(converted.sheenColorTransform);
        }

        if (const tinygltf::Value* clearcoat = extensionValue("KHR_materials_clearcoat"))
        {
            converted.clearcoatFactor =
                readNumber(*clearcoat, "clearcoatFactor", converted.clearcoatFactor);
            converted.clearcoatRoughnessFactor = readNumber(
                *clearcoat,
                "clearcoatRoughnessFactor",
                converted.clearcoatRoughnessFactor);
            converted.clearcoatTexture = readTextureIndex(*clearcoat, "clearcoatTexture");
            converted.clearcoatRoughnessTexture =
                readTextureIndex(*clearcoat, "clearcoatRoughnessTexture");
            converted.clearcoatNormalTexture =
                readTextureIndex(*clearcoat, "clearcoatNormalTexture");
            converted.clearcoatTransform =
                readValueTransform(clearcoat->Get("clearcoatTexture"), 0);
            converted.clearcoatRoughnessTransform =
                readValueTransform(clearcoat->Get("clearcoatRoughnessTexture"), 0);
            noteTransform(converted.clearcoatTransform);
        }

        converted.emissiveFactor = glm::vec3{
            static_cast<float>(material.emissiveFactor.size() > 0 ? material.emissiveFactor[0] : 0.0),
            static_cast<float>(material.emissiveFactor.size() > 1 ? material.emissiveFactor[1] : 0.0),
            static_cast<float>(material.emissiveFactor.size() > 2 ? material.emissiveFactor[2] : 0.0)};
        if (const tinygltf::Value* emissiveStrength =
                extensionValue("KHR_materials_emissive_strength"))
        {
            const float strength =
                readNumber(*emissiveStrength, "emissiveStrength", 1.0f);
            converted.emissiveFactor *= std::max(strength, 0.0f);
        }
        const int emissiveTextureIndex = material.emissiveTexture.index;
        if (emissiveTextureIndex >= 0 &&
            emissiveTextureIndex < static_cast<int>(gltf.textures.size()))
        {
            converted.emissiveTexture = emissiveTextureIndex;
        }

        const int baseColorTextureIndex = material.pbrMetallicRoughness.baseColorTexture.index;
        if (baseColorTextureIndex >= 0 && baseColorTextureIndex < static_cast<int>(gltf.textures.size()))
        {
            converted.baseColorTexture = baseColorTextureIndex;
        }
        converted.baseColorTransform = readExtensionTransform(
            material.pbrMetallicRoughness.baseColorTexture.extensions,
            material.pbrMetallicRoughness.baseColorTexture.texCoord);
        noteTransform(converted.baseColorTransform);

        const int metalRoughnessTextureIndex = material.pbrMetallicRoughness.metallicRoughnessTexture.index;
        if (metalRoughnessTextureIndex >= 0 &&
            metalRoughnessTextureIndex < static_cast<int>(gltf.textures.size()))
        {
            converted.metallicRoughnessTexture = metalRoughnessTextureIndex;
        }
        converted.metallicRoughnessTransform = readExtensionTransform(
            material.pbrMetallicRoughness.metallicRoughnessTexture.extensions,
            material.pbrMetallicRoughness.metallicRoughnessTexture.texCoord);
        noteTransform(converted.metallicRoughnessTransform);
        converted.emissiveTransform = readExtensionTransform(
            material.emissiveTexture.extensions, material.emissiveTexture.texCoord);
        noteTransform(converted.emissiveTransform);

        // KHR_materials_pbrSpecularGlossiness: convert to the metallic-roughness representation the
        // renderer consumes. Diffuse becomes base color, glossiness becomes roughness, and the
        // specular color is pre-divided by the dielectric F0 so the G-buffer's
        // min(dielectricF0 * specularColor, 1) recovers it (see gbuffer.frag.slang).
        if (const tinygltf::Value* specGloss =
                extensionValue("KHR_materials_pbrSpecularGlossiness"))
        {
            converted.specularGlossiness = true;
            // The specular-glossiness extension replaces the metallic-roughness work-flow.
            converted.metallicFactor = 0.0f;
            converted.baseColorFactor = glm::vec4{1.0f};
            converted.baseColorTexture = -1;
            converted.baseColorTransform = GltfTextureTransform{};
            converted.metallicRoughnessTexture = -1;
            converted.metallicRoughnessTransform = GltfTextureTransform{};
            converted.specularColorTexture = -1;
            converted.specularColorTransform = GltfTextureTransform{};

            if (specGloss->Has("diffuseFactor"))
            {
                const tinygltf::Value& factor = specGloss->Get("diffuseFactor");
                if (factor.IsArray() && factor.ArrayLen() == 4)
                {
                    converted.baseColorFactor = glm::vec4{
                        static_cast<float>(factor.Get(0).GetNumberAsDouble()),
                        static_cast<float>(factor.Get(1).GetNumberAsDouble()),
                        static_cast<float>(factor.Get(2).GetNumberAsDouble()),
                        static_cast<float>(factor.Get(3).GetNumberAsDouble())};
                }
            }
            const int diffuseTexture = readTextureIndex(*specGloss, "diffuseTexture");
            if (diffuseTexture >= 0 && diffuseTexture < static_cast<int>(gltf.textures.size()))
            {
                converted.baseColorTexture = diffuseTexture;
                converted.baseColorTransform =
                    readValueTransform(specGloss->Get("diffuseTexture"), 0);
                noteTransform(converted.baseColorTransform);
            }

            const glm::vec3 specularFactor =
                readColor(*specGloss, "specularFactor", glm::vec3{1.0f});
            const float glossinessFactor = readNumber(*specGloss, "glossinessFactor", 1.0f);
            converted.roughnessFactor = std::clamp(1.0f - glossinessFactor, 0.0f, 1.0f);

            const float ior = std::max(converted.ior, 1.0f);
            const float dielectricF0 = std::max(
                ((ior - 1.0f) / (ior + 1.0f)) * ((ior - 1.0f) / (ior + 1.0f)),
                1.0e-4f);
            converted.specularFactor = 1.0f;
            converted.specularTexture = -1;
            converted.specularColorFactor = specularFactor / dielectricF0;

            const int specGlossTexture = readTextureIndex(*specGloss, "specularGlossinessTexture");
            if (specGlossTexture >= 0 && specGlossTexture < static_cast<int>(gltf.textures.size()))
            {
                converted.specularColorTexture = specGlossTexture;
                converted.specularColorTransform =
                    readValueTransform(specGloss->Get("specularGlossinessTexture"), 0);
                noteTransform(converted.specularColorTransform);

                const auto existing = derivedSpecGlossTextures.find(specGlossTexture);
                if (existing != derivedSpecGlossTextures.end())
                {
                    converted.metallicRoughnessTexture = existing->second;
                    converted.metallicRoughnessTransform = converted.specularColorTransform;
                }
                else if (specGlossTexture < static_cast<int>(model.textures.size()))
                {
                    const GltfTexture& source = model.textures[static_cast<std::size_t>(specGlossTexture)];
                    if (source.imageIndex >= 0 &&
                        source.imageIndex < static_cast<int>(model.images.size()))
                    {
                        const GltfImage& sourceImage =
                            model.images[static_cast<std::size_t>(source.imageIndex)];
                        const std::size_t pixelCount =
                            static_cast<std::size_t>(sourceImage.width) * sourceImage.height;
                        if (pixelCount > 0 && sourceImage.pixels.size() == pixelCount * 4u)
                        {
                            GltfImage roughnessImage = sourceImage;
                            for (std::size_t pixel = 0; pixel < pixelCount; ++pixel)
                            {
                                std::uint8_t* dst = roughnessImage.pixels.data() + pixel * 4u;
                                // The renderer reads roughness from .g and metalness from .b. The
                                // specular-glossiness texture stores glossiness in alpha.
                                dst[0] = 0;
                                dst[1] = static_cast<std::uint8_t>(255u - dst[3]);
                                dst[2] = 0;
                                dst[3] = 255;
                            }
                            const int derivedImageIndex = static_cast<int>(model.images.size());
                            model.images.push_back(std::move(roughnessImage));

                            GltfTexture derivedTexture = source;
                            derivedTexture.imageIndex = derivedImageIndex;
                            const int derivedTextureIndex = static_cast<int>(model.textures.size());
                            model.textures.push_back(derivedTexture);
                            derivedSpecGlossTextures.emplace(specGlossTexture, derivedTextureIndex);
                            converted.metallicRoughnessTexture = derivedTextureIndex;
                            converted.metallicRoughnessTransform = converted.specularColorTransform;
                        }
                    }
                }
            }
        }

        model.materials.push_back(converted);
    }

    std::vector<std::vector<std::uint32_t>>& meshPrimitives = model.meshPrimitives;
    meshPrimitives.resize(gltf.meshes.size());

    for (std::size_t meshIndex = 0; meshIndex < gltf.meshes.size(); ++meshIndex)
    {
        const tinygltf::Mesh& mesh = gltf.meshes[meshIndex];
        for (const tinygltf::Primitive& primitive : mesh.primitives)
        {
            if (primitive.mode != TINYGLTF_MODE_TRIANGLES)
            {
                continue;
            }

            const auto positionAttribute = primitive.attributes.find("POSITION");
            if (positionAttribute == primitive.attributes.end())
            {
                continue;
            }

            std::vector<float> positions{};
            if (!ReadFloats(gltf, positionAttribute->second, 3, positions))
            {
                continue;
            }

            const std::size_t vertexCount = positions.size() / 3;
            std::vector<float> normals{};
            const auto normalAttribute = primitive.attributes.find("NORMAL");
            if (normalAttribute == primitive.attributes.end() ||
                !ReadFloats(gltf, normalAttribute->second, 3, normals) ||
                normals.size() != vertexCount * 3)
            {
                normals.assign(vertexCount * 3, 0.0f);
            }

            std::vector<float> texCoords{};
            const auto uvAttribute = primitive.attributes.find("TEXCOORD_0");
            if (uvAttribute == primitive.attributes.end() ||
                !ReadFloats(gltf, uvAttribute->second, 2, texCoords) ||
                texCoords.size() != vertexCount * 2)
            {
                texCoords.assign(vertexCount * 2, 0.0f);
            }

            GltfPrimitive converted{};
            converted.vertices.resize(vertexCount);
            for (std::size_t vertex = 0; vertex < vertexCount; ++vertex)
            {
                converted.vertices[vertex].position = glm::vec3{
                    positions[vertex * 3 + 0],
                    positions[vertex * 3 + 1],
                    positions[vertex * 3 + 2]};
                converted.vertices[vertex].normal = glm::vec3{
                    normals[vertex * 3 + 0],
                    normals[vertex * 3 + 1],
                    normals[vertex * 3 + 2]};
                converted.vertices[vertex].uv = glm::vec2{
                    texCoords[vertex * 2 + 0],
                    texCoords[vertex * 2 + 1]};
            }

            if (primitive.indices >= 0)
            {
                if (!ReadIndices(gltf, primitive.indices, converted.indices))
                {
                    converted.indices.clear();
                }
            }

            if (converted.indices.empty())
            {
                converted.indices.resize(vertexCount);
                for (std::size_t vertex = 0; vertex < vertexCount; ++vertex)
                {
                    converted.indices[vertex] = static_cast<std::uint32_t>(vertex);
                }
            }

            const auto jointsAttribute = primitive.attributes.find("JOINTS_0");
            const auto weightsAttribute = primitive.attributes.find("WEIGHTS_0");
            if (jointsAttribute != primitive.attributes.end() &&
                weightsAttribute != primitive.attributes.end())
            {
                ReadSkinningAttributes(
                    gltf,
                    jointsAttribute->second,
                    weightsAttribute->second,
                    vertexCount,
                    converted);
            }

            // Morph target deltas (POSITION/NORMAL; TANGENT deltas are not consumed by the
            // engine's vertex format). Sparse accessors are expanded before reading.
            bool warnedTangent = false;
            for (const auto& target : primitive.targets)
            {
                GltfMorphTarget morph{};
                const auto positionTarget = target.find("POSITION");
                if (positionTarget != target.end() &&
                    !ReadMorphDeltas(gltf, positionTarget->second, vertexCount, morph.positionDeltas))
                {
                    MRE_WARN(
                        "glTF mesh {} has an invalid morph target position accessor",
                        meshIndex);
                }
                const auto normalTarget = target.find("NORMAL");
                if (normalTarget != target.end() &&
                    !ReadMorphDeltas(gltf, normalTarget->second, vertexCount, morph.normalDeltas))
                {
                    MRE_WARN(
                        "glTF mesh {} has an invalid morph target normal accessor",
                        meshIndex);
                }
                if (!warnedTangent && target.find("TANGENT") != target.end())
                {
                    MRE_WARN(
                        "glTF mesh {} morph target tangents are ignored (no tangent attribute)",
                        meshIndex);
                    warnedTangent = true;
                }
                converted.morphTargets.push_back(std::move(morph));
            }
            // Mesh-level default weights apply to every primitive of the mesh.
            converted.defaultWeights.assign(mesh.weights.begin(), mesh.weights.end());

            converted.materialIndex = primitive.material;

            model.vertexCount += converted.vertices.size();
            model.triangleCount += converted.indices.size() / 3;

            meshPrimitives[meshIndex].push_back(static_cast<std::uint32_t>(model.primitives.size()));
            model.primitives.push_back(std::move(converted));
        }
    }

    if (gltf.defaultScene >= 0 && gltf.defaultScene < static_cast<int>(gltf.scenes.size()))
    {
        for (const int nodeIndex : gltf.scenes[static_cast<std::size_t>(gltf.defaultScene)].nodes)
        {
            model.rootNodes.push_back(nodeIndex);
        }
    }

    BuildNodes(gltf, model);

    // KHR_lights_punctual: tinygltf parses the light definitions into gltf.lights and each node's
    // reference into node.light. Instantiate every referenced light in model space using the node's
    // rest-pose world transform (glTF lights emit along local -Z).
    for (std::size_t nodeIndex = 0;
         nodeIndex < gltf.nodes.size() && nodeIndex < model.nodes.size();
         ++nodeIndex)
    {
        const tinygltf::Node& node = gltf.nodes[nodeIndex];
        if (node.light < 0 || node.light >= static_cast<int>(gltf.lights.size()))
        {
            continue;
        }
        const tinygltf::Light& source = gltf.lights[static_cast<std::size_t>(node.light)];
        const glm::mat4& world = model.nodes[nodeIndex].worldTransform;

        GltfLight light{};
        light.name = source.name;
        light.position = glm::vec3{world * glm::vec4{0.0f, 0.0f, 0.0f, 1.0f}};
        const glm::vec3 forward = glm::vec3{world * glm::vec4{0.0f, 0.0f, -1.0f, 0.0f}};
        const float forwardLength = glm::length(forward);
        light.direction = forwardLength > 1.0e-6f ? forward / forwardLength
                                                   : glm::vec3{0.0f, 0.0f, -1.0f};
        if (source.color.size() >= 3)
        {
            light.color = glm::vec3{
                static_cast<float>(source.color[0]),
                static_cast<float>(source.color[1]),
                static_cast<float>(source.color[2])};
        }
        light.intensity = static_cast<float>(source.intensity);
        light.range = static_cast<float>(source.range);
        if (source.type == "directional")
        {
            light.type = GltfLightType::Directional;
        }
        else if (source.type == "spot")
        {
            light.type = GltfLightType::Spot;
            light.innerConeAngle = static_cast<float>(source.spot.innerConeAngle);
            light.outerConeAngle = static_cast<float>(source.spot.outerConeAngle);
        }
        else
        {
            light.type = GltfLightType::Point;
        }
        // The influence range follows the node's world scale, matching how positions scale.
        const glm::mat3 linear{world};
        const float worldScale = std::max(
            {glm::length(linear[0]), glm::length(linear[1]), glm::length(linear[2])});
        light.range *= worldScale;
        model.lights.push_back(std::move(light));
    }

    if (options.nodeFilter.empty() && !options.mergeStaticPrimitives)
    {
        ExpandGltfInstancing(gltf, model);
    }

    for (GltfNode& node : model.nodes)
    {
        if (node.meshIndex < 0 || node.meshIndex >= static_cast<int>(meshPrimitives.size()))
        {
            continue;
        }
        glm::vec3 nodeMin{std::numeric_limits<float>::max()};
        glm::vec3 nodeMax{std::numeric_limits<float>::lowest()};
        for (const std::uint32_t primitiveIndex : meshPrimitives[static_cast<std::size_t>(node.meshIndex)])
        {
            ExpandBounds(
                model.primitives[primitiveIndex],
                node.worldTransform,
                nodeMin,
                nodeMax);
            // Skins attach to nodes while primitives are shared across nodes; mark the mesh's
            // primitives skinned when any node using the mesh has a skin.
            if (node.skinIndex >= 0 && model.primitives[primitiveIndex].skinIndex < 0)
            {
                model.primitives[primitiveIndex].skinIndex = node.skinIndex;
            }
        }
        node.boundsMin = nodeMin;
        node.boundsMax = nodeMax;
        model.minBounds = glm::min(model.minBounds, nodeMin);
        model.maxBounds = glm::max(model.maxBounds, nodeMax);
    }

    for (const tinygltf::Skin& skin : gltf.skins)
    {
        GltfSkin converted{};
        converted.name = skin.name;
        converted.skeletonRoot = skin.skeleton;
        for (const int joint : skin.joints)
        {
            if (joint < 0 || joint >= static_cast<int>(model.nodes.size()))
            {
                MRE_WARN(
                    "glTF skin '{}' references node {} outside the node array",
                    converted.name,
                    joint);
                continue;
            }
            converted.joints.push_back(joint);
        }

        if (skin.inverseBindMatrices >= 0)
        {
            if (!ReadMatrix4s(gltf, skin.inverseBindMatrices, converted.inverseBindMatrices) ||
                converted.inverseBindMatrices.size() != converted.joints.size())
            {
                MRE_WARN(
                    "glTF skin '{}' inverse bind matrices do not match its joints",
                    converted.name);
                converted.inverseBindMatrices.assign(converted.joints.size(), glm::mat4{1.0f});
            }
        }
        else
        {
            converted.inverseBindMatrices.assign(converted.joints.size(), glm::mat4{1.0f});
        }
        model.skins.push_back(std::move(converted));
    }

    for (const tinygltf::Animation& animation : gltf.animations)
    {
        GltfAnimation converted{};
        // Anonymous clips get an indexed name so the empty string stays reserved as the
        // "no clip" sentinel in the animation API.
        converted.name = animation.name.empty()
                             ? "Clip " + std::to_string(model.animations.size())
                             : animation.name;

        // Samplers are kept positionally aligned with the source array so channel sampler
        // indices stay valid even when a sampler is rejected.
        for (const tinygltf::AnimationSampler& sampler : animation.samplers)
        {
            GltfAnimationSampler convertedSampler{};
            if (sampler.interpolation == "STEP")
            {
                convertedSampler.interpolation = GltfInterpolation::Step;
            }
            else if (sampler.interpolation == "CUBICSPLINE")
            {
                convertedSampler.interpolation = GltfInterpolation::CubicSpline;
            }

            if (!ReadFloats(gltf, sampler.input, 1, convertedSampler.times))
            {
                MRE_WARN(
                    "glTF animation '{}' has an invalid sampler input",
                    converted.name);
                converted.samplers.push_back(std::move(convertedSampler));
                continue;
            }

            AccessorView output{};
            if (!GetAccessorView(gltf, sampler.output, output) ||
                (output.componentCount != 1 && output.componentCount != 3 &&
                 output.componentCount != 4))
            {
                MRE_WARN(
                    "glTF animation '{}' has an invalid sampler output",
                    converted.name);
                converted.samplers.push_back(std::move(convertedSampler));
                continue;
            }

            const std::size_t valuesPerKey =
                convertedSampler.interpolation == GltfInterpolation::CubicSpline ? 3u : 1u;
            // Weights channels carry one extra value per morph target, so the exact count is
            // validated per channel once the target path is known; here only reject samplers
            // that cannot even cover their keys.
            if (output.count < convertedSampler.times.size() * valuesPerKey)
            {
                MRE_WARN(
                    "glTF animation '{}' sampler has fewer values than keys",
                    converted.name);
                convertedSampler.times.clear();
                converted.samplers.push_back(std::move(convertedSampler));
                continue;
            }

            // SCALAR outputs drive WEIGHTS channels (one value per key per morph target); all
            // other channels use vec3/vec4 outputs stored in `values`.
            if (output.componentCount == 1)
            {
                convertedSampler.weights.resize(output.count);
                for (std::size_t element = 0; element < output.count; ++element)
                {
                    const std::uint8_t* source = output.data + element * output.stride;
                    convertedSampler.weights[element] =
                        ReadComponent(source, 0, output.componentType, output.normalized);
                }
            }
            else
            {
                convertedSampler.values.resize(output.count);
                for (std::size_t element = 0; element < output.count; ++element)
                {
                    const std::uint8_t* source = output.data + element * output.stride;
                    glm::vec4 value{0.0f};
                    for (int component = 0; component < output.componentCount; ++component)
                    {
                        value[component] = ReadComponent(
                            source,
                            component,
                            output.componentType,
                            output.normalized);
                    }
                    convertedSampler.values[element] = value;
                }
            }
            converted.duration = std::max(converted.duration, convertedSampler.times.back());
            converted.samplers.push_back(std::move(convertedSampler));
        }

        bool warnedCubicRotation = false;
        for (const tinygltf::AnimationChannel& channel : animation.channels)
        {
            GltfAnimationChannel convertedChannel{};
            convertedChannel.node = channel.target_node;
            convertedChannel.sampler = channel.sampler;
            if (channel.target_path == "translation")
            {
                convertedChannel.path = GltfAnimationPath::Translation;
            }
            else if (channel.target_path == "rotation")
            {
                convertedChannel.path = GltfAnimationPath::Rotation;
            }
            else if (channel.target_path == "scale")
            {
                convertedChannel.path = GltfAnimationPath::Scale;
            }
            else if (channel.target_path == "weights")
            {
                convertedChannel.path = GltfAnimationPath::Weights;
                // The channel drives as many weights as the node's mesh has morph targets.
                const int node = channel.target_node;
                if (node < 0 || node >= static_cast<int>(model.nodes.size()) ||
                    model.nodes[static_cast<std::size_t>(node)].meshIndex < 0)
                {
                    MRE_WARN(
                        "glTF animation '{}' weights channel targets a node without a mesh",
                        converted.name);
                    continue;
                }
                const int meshIndex = model.nodes[static_cast<std::size_t>(node)].meshIndex;
                if (meshIndex < 0 || meshIndex >= static_cast<int>(meshPrimitives.size()) ||
                    meshPrimitives[static_cast<std::size_t>(meshIndex)].empty())
                {
                    MRE_WARN(
                        "glTF animation '{}' weights channel targets a mesh without primitives",
                        converted.name);
                    continue;
                }
                const std::uint32_t primitiveIndex =
                    meshPrimitives[static_cast<std::size_t>(meshIndex)].front();
                convertedChannel.weightCount = static_cast<int>(
                    model.primitives[primitiveIndex].morphTargets.size());
                if (convertedChannel.weightCount <= 0)
                {
                    MRE_WARN(
                        "glTF animation '{}' weights channel targets a mesh without morph targets",
                        converted.name);
                    continue;
                }
            }
            else
            {
                MRE_WARN(
                    "glTF animation '{}' has an unknown channel path '{}'",
                    converted.name,
                    channel.target_path);
                continue;
            }

            if (convertedChannel.node < 0 ||
                convertedChannel.node >= static_cast<int>(model.nodes.size()) ||
                convertedChannel.sampler < 0 ||
                convertedChannel.sampler >= static_cast<int>(converted.samplers.size()) ||
                converted.samplers[static_cast<std::size_t>(convertedChannel.sampler)].times.empty())
            {
                MRE_WARN(
                    "glTF animation '{}' has an invalid channel target",
                    converted.name);
                continue;
            }

            // Morph channels are the only ones allowed extra values per key (one per morph
            // target); TRS channels must match key-for-key so the evaluator's indexing stays
            // valid.
            const GltfAnimationSampler& channelSampler =
                converted.samplers[static_cast<std::size_t>(convertedChannel.sampler)];
            const std::size_t channelValuesPerKey =
                channelSampler.interpolation == GltfInterpolation::CubicSpline ? 3u : 1u;
            const std::size_t valuesPerKeyCount =
                convertedChannel.path == GltfAnimationPath::Weights
                    ? static_cast<std::size_t>(convertedChannel.weightCount)
                    : 1u;
            const std::size_t expectedValues =
                channelSampler.times.size() * valuesPerKeyCount * channelValuesPerKey;
            const std::size_t actualValues =
                convertedChannel.path == GltfAnimationPath::Weights
                    ? channelSampler.weights.size()
                    : channelSampler.values.size();
            if (actualValues != expectedValues)
            {
                MRE_WARN(
                    "glTF animation '{}' channel '{}' sampler key and value counts mismatch",
                    converted.name,
                    channel.target_path);
                continue;
            }

            if (convertedChannel.path == GltfAnimationPath::Rotation && !warnedCubicRotation &&
                channelSampler.interpolation == GltfInterpolation::CubicSpline)
            {
                MRE_WARN(
                    "glTF animation '{}' cubic spline rotations are approximated with slerp",
                    converted.name);
                warnedCubicRotation = true;
            }

            converted.channels.push_back(convertedChannel);
        }

        if (!converted.channels.empty())
        {
            model.animations.push_back(std::move(converted));
        }
    }

    if (!options.nodeFilter.empty() && !FilterGltfNodes(model, options.nodeFilter))
    {
        MRE_ERROR("glTF file '{}' node filter kept no geometry", PathToUtf8(path));
        return false;
    }

    // EXT_mesh_opacity_micromap is an offline ray tracing acceleration structure (pbrt exporter);
    // alpha coverage is already evaluated from the base color alpha textures, so the micromaps
    // need no runtime representation. Count them so the log shows the extension was seen.
    std::size_t opacityMicromapPrimitives = 0;
    for (const tinygltf::Mesh& mesh : gltf.meshes)
    {
        for (const tinygltf::Primitive& primitive : mesh.primitives)
        {
            if (primitive.extensions.count("EXT_mesh_opacity_micromap") != 0u)
            {
                ++opacityMicromapPrimitives;
            }
        }
    }
    if (opacityMicromapPrimitives > 0u)
    {
        MRE_INFO(
            "glTF '{}' uses EXT_mesh_opacity_micromap on {} primitive(s); alpha textures drive coverage",
            PathToUtf8(path.filename()),
            opacityMicromapPrimitives);
    }

    if (options.mergeStaticPrimitives && !MergeStaticPrimitivesByMaterial(model))
    {
        MRE_ERROR("glTF file '{}' merge produced no geometry", PathToUtf8(path));
        return false;
    }

    if (model.primitives.empty() || model.nodes.empty())
    {
        MRE_ERROR("glTF file '{}' contains no drawable primitives", PathToUtf8(path));
        return false;
    }

    MRE_INFO(
        "Loaded '{}': {} primitives, {} nodes, {} skins, {} animations, {} materials, {} images, {} vertices, {} triangles",
        PathToUtf8(path.filename()),
        model.primitives.size(),
        model.nodes.size(),
        model.skins.size(),
        model.animations.size(),
        model.materials.size(),
        model.images.size(),
        model.vertexCount,
        model.triangleCount);

    return true;
}

} // namespace mukki
