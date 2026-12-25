#include "Assets/ModelLoaderBackends.h"

#include "Utilities/Log.h"
#include "Utilities/PathUtils.h"
#include "Utilities/Profiling.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include <assimp/Importer.hpp>
#include <assimp/GltfMaterial.h>
#include <assimp/anim.h>
#include <assimp/material.h>
#include <assimp/matrix4x4.h>
#include <assimp/metadata.h>
#include <assimp/pbrmaterial.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/matrix_decompose.hpp>

#include <stb_image.h>

namespace mukki
{
namespace
{

constexpr std::uint32_t kMaxBoneWeights = 4;

glm::mat4 ConvertMatrix(const aiMatrix4x4& source)
{
    // aiMatrix4x4 is row-major; glm::mat4 is column-major, so the conversion transposes.
    return glm::mat4{
        source.a1, source.b1, source.c1, source.d1,
        source.a2, source.b2, source.c2, source.d2,
        source.a3, source.b3, source.c3, source.d3,
        source.a4, source.b4, source.c4, source.d4};
}

glm::vec3 ConvertVec3(const aiVector3D& source)
{
    return glm::vec3{source.x, source.y, source.z};
}

glm::quat ConvertQuat(const aiQuaternion& source)
{
    return glm::quat{source.w, source.x, source.y, source.z};
}

GltfWrapMode ConvertWrapMode(aiTextureMapMode mode)
{
    switch (mode)
    {
    case aiTextureMapMode_Clamp:
        return GltfWrapMode::ClampToEdge;
    case aiTextureMapMode_Mirror:
        return GltfWrapMode::MirroredRepeat;
    case aiTextureMapMode_Wrap:
    default:
        return GltfWrapMode::Repeat;
    }
}

bool DecodeImageBytes(const std::uint8_t* data, std::size_t size, GltfImage& out)
{
    int width = 0;
    int height = 0;
    int components = 0;
    stbi_uc* pixels = stbi_load_from_memory(data, static_cast<int>(size), &width, &height, &components, 4);
    if (pixels == nullptr)
    {
        return false;
    }
    out.width = static_cast<std::uint32_t>(width);
    out.height = static_cast<std::uint32_t>(height);
    const std::size_t count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    out.pixels.assign(pixels, pixels + count);
    stbi_image_free(pixels);
    return true;
}

// Resolves assimp texture references (embedded `*N` or external paths) into GltfImage/GltfTexture
// entries, deduplicating shared images.
struct TextureResolver
{
    GltfModel* model = nullptr;
    const aiScene* scene = nullptr;
    std::filesystem::path baseDirectory{};
    bool skipDecode = false;
    std::unordered_map<std::string, int> imageByKey{};
    std::unordered_map<std::string, int> textureByKey{};

    int Resolve(const aiString& path, aiTextureMapMode wrapS, aiTextureMapMode wrapT)
    {
        const std::string raw = std::string{path.C_Str()};

        std::string imageKey{};
        if (!raw.empty() && raw[0] == '*')
        {
            imageKey = raw;
        }
        else
        {
            std::filesystem::path file = PathFromUtf8(raw);
            if (file.is_relative())
            {
                file = baseDirectory / file;
            }
            std::error_code error{};
            imageKey = PathToUtf8(std::filesystem::absolute(file, error).lexically_normal());
        }

        int imageIndex = -1;
        const auto imageIt = imageByKey.find(imageKey);
        if (imageIt != imageByKey.end())
        {
            imageIndex = imageIt->second;
        }
        else
        {
            GltfImage image{};
            if (!LoadImage(imageKey, image))
            {
                return -1;
            }
            imageIndex = static_cast<int>(model->images.size());
            model->images.push_back(std::move(image));
            imageByKey.emplace(imageKey, imageIndex);
        }

        const std::string textureKey = imageKey + '|' +
                                      std::to_string(static_cast<int>(wrapS)) + '|' +
                                      std::to_string(static_cast<int>(wrapT));
        const auto textureIt = textureByKey.find(textureKey);
        if (textureIt != textureByKey.end())
        {
            return textureIt->second;
        }

        GltfTexture texture{};
        texture.imageIndex = imageIndex;
        texture.wrapS = ConvertWrapMode(wrapS);
        texture.wrapT = ConvertWrapMode(wrapT);
        const int textureIndex = static_cast<int>(model->textures.size());
        model->textures.push_back(std::move(texture));
        textureByKey.emplace(textureKey, textureIndex);
        return textureIndex;
    }

    bool LoadImage(const std::string& key, GltfImage& out)
    {
        if (skipDecode)
        {
            return true;
        }

        if (!key.empty() && key[0] == '*')
        {
            const int index = std::atoi(key.c_str() + 1);
            if (scene == nullptr || index < 0 ||
                index >= static_cast<int>(scene->mNumTextures))
            {
                return false;
            }
            const aiTexture* texture = scene->mTextures[index];
            if (texture->mHeight > 0)
            {
                // Uncompressed BGRA texels.
                const std::size_t pixelCount =
                    static_cast<std::size_t>(texture->mWidth) * texture->mHeight;
                out.width = texture->mWidth;
                out.height = texture->mHeight;
                out.pixels.resize(pixelCount * 4u);
                for (std::size_t pixel = 0; pixel < pixelCount; ++pixel)
                {
                    const aiTexel& texel = texture->pcData[pixel];
                    out.pixels[pixel * 4u + 0u] = texel.r;
                    out.pixels[pixel * 4u + 1u] = texel.g;
                    out.pixels[pixel * 4u + 2u] = texel.b;
                    out.pixels[pixel * 4u + 3u] = texel.a;
                }
                return true;
            }
            // Compressed blob (png/jpg/...).
            const auto* bytes = reinterpret_cast<const std::uint8_t*>(texture->pcData);
            return DecodeImageBytes(bytes, static_cast<std::size_t>(texture->mWidth), out);
        }

        std::ifstream stream{PathFromUtf8(key), std::ios::in | std::ios::binary};
        if (!stream.is_open())
        {
            return false;
        }
        const std::vector<std::uint8_t> bytes{
            std::istreambuf_iterator<char>{stream},
            std::istreambuf_iterator<char>{}};
        if (bytes.empty())
        {
            return false;
        }
        return DecodeImageBytes(bytes.data(), bytes.size(), out);
    }
};

void ConvertMaterial(
    const aiMaterial& source,
    TextureResolver& textures,
    GltfMaterial& out)
{
    aiColor4D baseColor{1.0f, 1.0f, 1.0f, 1.0f};
    if (source.Get(AI_MATKEY_BASE_COLOR, baseColor) == AI_SUCCESS)
    {
        out.baseColorFactor =
            glm::vec4{baseColor.r, baseColor.g, baseColor.b, baseColor.a};
    }
    else
    {
        // FBX/OBJ materials often only carry a classic diffuse color instead of PBR base color.
        aiColor3D diffuse{1.0f, 1.0f, 1.0f};
        if (source.Get(AI_MATKEY_COLOR_DIFFUSE, diffuse) == AI_SUCCESS)
        {
            out.baseColorFactor = glm::vec4{diffuse.r, diffuse.g, diffuse.b, 1.0f};
        }
    }

    ai_real metallic = 1.0f;
    ai_real roughness = 1.0f;
    if (source.Get(AI_MATKEY_METALLIC_FACTOR, metallic) == AI_SUCCESS)
    {
        out.metallicFactor = metallic;
    }
    if (source.Get(AI_MATKEY_ROUGHNESS_FACTOR, roughness) == AI_SUCCESS)
    {
        out.roughnessFactor = roughness;
    }

    aiString alphaMode{};
    if (source.Get(AI_MATKEY_GLTF_ALPHAMODE, alphaMode) == AI_SUCCESS)
    {
        out.alphaMask = alphaMode == aiString{"MASK"};
        out.alphaBlend = alphaMode == aiString{"BLEND"};
    }
    ai_real alphaCutoff = 0.5f;
    if (source.Get(AI_MATKEY_GLTF_ALPHACUTOFF, alphaCutoff) == AI_SUCCESS)
    {
        out.alphaCutoff = alphaCutoff;
    }

    bool twoSided = false;
    if (source.Get(AI_MATKEY_TWOSIDED, twoSided) == AI_SUCCESS)
    {
        out.doubleSided = twoSided;
    }

    ai_real specularFactor = 1.0f;
    if (source.Get(AI_MATKEY_SPECULAR_FACTOR, specularFactor) == AI_SUCCESS)
    {
        out.specularFactor = specularFactor;
    }
    aiColor3D specularColor{1.0f, 1.0f, 1.0f};
    if (source.Get(AI_MATKEY_COLOR_SPECULAR, specularColor) == AI_SUCCESS)
    {
        out.specularColorFactor = glm::vec3{specularColor.r, specularColor.g, specularColor.b};
    }

    ai_real ior = 1.5f;
    if (source.Get(AI_MATKEY_REFRACTI, ior) == AI_SUCCESS)
    {
        out.ior = ior;
    }

    ai_real transmissionFactor = 0.0f;
    if (source.Get(AI_MATKEY_TRANSMISSION_FACTOR, transmissionFactor) == AI_SUCCESS)
    {
        out.transmissionFactor = transmissionFactor;
    }

    ai_real thicknessFactor = 0.0f;
    ai_real attenuationDistance = 0.0f;
    aiColor3D attenuationColor{1.0f, 1.0f, 1.0f};
    if (source.Get(AI_MATKEY_VOLUME_THICKNESS_FACTOR, thicknessFactor) == AI_SUCCESS)
    {
        out.thicknessFactor = thicknessFactor;
    }
    if (source.Get(AI_MATKEY_VOLUME_ATTENUATION_DISTANCE, attenuationDistance) == AI_SUCCESS)
    {
        out.attenuationDistance = attenuationDistance;
    }
    if (source.Get(AI_MATKEY_VOLUME_ATTENUATION_COLOR, attenuationColor) == AI_SUCCESS)
    {
        out.attenuationColor = glm::vec3{attenuationColor.r, attenuationColor.g, attenuationColor.b};
    }

    aiColor3D sheenColor{0.0f, 0.0f, 0.0f};
    ai_real sheenRoughness = 0.0f;
    if (source.Get(AI_MATKEY_SHEEN_COLOR_FACTOR, sheenColor) == AI_SUCCESS)
    {
        out.sheenColorFactor = glm::vec3{sheenColor.r, sheenColor.g, sheenColor.b};
    }
    if (source.Get(AI_MATKEY_SHEEN_ROUGHNESS_FACTOR, sheenRoughness) == AI_SUCCESS)
    {
        out.sheenRoughnessFactor = sheenRoughness;
    }

    ai_real clearcoatFactor = 0.0f;
    ai_real clearcoatRoughness = 0.0f;
    if (source.Get(AI_MATKEY_CLEARCOAT_FACTOR, clearcoatFactor) == AI_SUCCESS)
    {
        out.clearcoatFactor = clearcoatFactor;
    }
    if (source.Get(AI_MATKEY_CLEARCOAT_ROUGHNESS_FACTOR, clearcoatRoughness) == AI_SUCCESS)
    {
        out.clearcoatRoughnessFactor = clearcoatRoughness;
    }

    aiColor3D emissive{0.0f, 0.0f, 0.0f};
    if (source.Get(AI_MATKEY_COLOR_EMISSIVE, emissive) == AI_SUCCESS)
    {
        out.emissiveFactor = glm::vec3{emissive.r, emissive.g, emissive.b};
    }
    ai_real emissiveIntensity = 1.0f;
    if (source.Get(AI_MATKEY_EMISSIVE_INTENSITY, emissiveIntensity) == AI_SUCCESS)
    {
        out.emissiveFactor *= std::max(static_cast<float>(emissiveIntensity), 0.0f);
    }

    aiString path{};
    // GetTexture wants an array of 3 wrap modes (U/V/W).
    aiTextureMapMode mapMode[3] = {
        aiTextureMapMode_Wrap, aiTextureMapMode_Wrap, aiTextureMapMode_Wrap};
    if (source.GetTexture(AI_MATKEY_BASE_COLOR_TEXTURE, &path, nullptr, nullptr, nullptr, nullptr,
            mapMode) == AI_SUCCESS ||
        // FBX/OBJ materials store their colour map under the legacy diffuse slot.
        source.GetTexture(aiTextureType_DIFFUSE, 0, &path, nullptr, nullptr, nullptr, nullptr,
            mapMode) == AI_SUCCESS)
    {
        out.baseColorTexture = textures.Resolve(path, mapMode[0], mapMode[1]);
    }
    if (source.GetTexture(AI_MATKEY_GLTF_PBRMETALLICROUGHNESS_METALLICROUGHNESS_TEXTURE, &path,
            nullptr, nullptr, nullptr, nullptr, mapMode) == AI_SUCCESS)
    {
        out.metallicRoughnessTexture = textures.Resolve(path, mapMode[0], mapMode[1]);
    }
    if (source.GetTexture(AI_MATKEY_TRANSMISSION_TEXTURE, &path, nullptr, nullptr, nullptr, nullptr,
            mapMode) == AI_SUCCESS)
    {
        out.transmissionTexture = textures.Resolve(path, mapMode[0], mapMode[1]);
    }
    if (source.GetTexture(AI_MATKEY_VOLUME_THICKNESS_TEXTURE, &path, nullptr, nullptr, nullptr,
            nullptr, mapMode) == AI_SUCCESS)
    {
        out.thicknessTexture = textures.Resolve(path, mapMode[0], mapMode[1]);
    }
    if (source.GetTexture(AI_MATKEY_SHEEN_COLOR_TEXTURE, &path, nullptr, nullptr, nullptr, nullptr,
            mapMode) == AI_SUCCESS)
    {
        out.sheenColorTexture = textures.Resolve(path, mapMode[0], mapMode[1]);
    }
    if (source.GetTexture(AI_MATKEY_SHEEN_ROUGHNESS_TEXTURE, &path, nullptr, nullptr, nullptr,
            nullptr, mapMode) == AI_SUCCESS)
    {
        out.sheenRoughnessTexture = textures.Resolve(path, mapMode[0], mapMode[1]);
    }
    if (source.GetTexture(AI_MATKEY_CLEARCOAT_TEXTURE, &path, nullptr, nullptr, nullptr, nullptr,
            mapMode) == AI_SUCCESS)
    {
        out.clearcoatTexture = textures.Resolve(path, mapMode[0], mapMode[1]);
    }
    if (source.GetTexture(AI_MATKEY_CLEARCOAT_ROUGHNESS_TEXTURE, &path, nullptr, nullptr, nullptr,
            nullptr, mapMode) == AI_SUCCESS)
    {
        out.clearcoatRoughnessTexture = textures.Resolve(path, mapMode[0], mapMode[1]);
    }
    if (source.GetTexture(AI_MATKEY_CLEARCOAT_NORMAL_TEXTURE, &path, nullptr, nullptr, nullptr,
            nullptr, mapMode) == AI_SUCCESS)
    {
        out.clearcoatNormalTexture = textures.Resolve(path, mapMode[0], mapMode[1]);
    }
    if (source.GetTexture(aiTextureType_EMISSIVE, 0, &path, nullptr, nullptr, nullptr, nullptr,
            mapMode) == AI_SUCCESS)
    {
        out.emissiveTexture = textures.Resolve(path, mapMode[0], mapMode[1]);
    }
    // assimp's glTF importer maps KHR_materials_specular's specularTexture and specularColorTexture
    // to aiTextureType_SPECULAR slots 0 and 1.
    if (source.GetTexture(aiTextureType_SPECULAR, 0, &path, nullptr, nullptr, nullptr, nullptr,
            mapMode) == AI_SUCCESS)
    {
        out.specularTexture = textures.Resolve(path, mapMode[0], mapMode[1]);
    }
    if (source.GetTexture(aiTextureType_SPECULAR, 1, &path, nullptr, nullptr, nullptr, nullptr,
            mapMode) == AI_SUCCESS)
    {
        out.specularColorTexture = textures.Resolve(path, mapMode[0], mapMode[1]);
    }
}

bool IsZUpScene(const aiScene* scene, const std::filesystem::path& path)
{
    if (scene->mMetaData != nullptr)
    {
        std::int32_t upAxis = -1;
        if (scene->mMetaData->Get("UpAxis", upAxis))
        {
            // FBX GlobalSettings: 0 = X, 1 = Y, 2 = Z.
            return upAxis == 2;
        }
    }
    const std::string extension = PathToUtf8(path.extension());
    return extension == ".fbx" || extension == ".blend" || extension == ".3ds";
}

std::string ToLowerAscii(std::string value)
{
    for (char& character : value)
    {
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }
    return value;
}

// Last alphanumeric token of a material name ("knight_rig:usdPreviewSurface_Leather" -> "leather").
std::string MaterialNameToken(const std::string& materialName)
{
    std::string token{};
    std::string current{};
    for (const char character : materialName)
    {
        if (std::isalnum(static_cast<unsigned char>(character)) != 0)
        {
            current.push_back(
                static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
        }
        else if (!current.empty())
        {
            token = current;
            current.clear();
        }
    }
    if (!current.empty())
    {
        token = current;
    }
    return token;
}

// Finds loose diffuse texture files for models that did not reference their textures (common with
// USD -> FBX exports that flatten the material graph to usdPreviewSurface defaults). Searches the
// model directory and a few ancestors, including a sibling Textures/ folder.
struct LooseTextureIndex
{
    std::vector<std::pair<std::string, std::filesystem::path>> files{};

    void Collect(const std::filesystem::path& modelDirectory)
    {
        std::unordered_set<std::string> seen{};
        std::filesystem::path directory = modelDirectory;
        for (int depth = 0; depth < 4 && !directory.empty(); ++depth)
        {
            const std::filesystem::path candidates[] = {
                directory, directory / "Textures", directory / "textures"};
            for (const std::filesystem::path& candidate : candidates)
            {
                std::error_code error{};
                std::filesystem::directory_iterator iterator{candidate, error};
                const std::filesystem::directory_iterator end{};
                for (; error.value() == 0 && iterator != end; iterator.increment(error))
                {
                    const std::filesystem::directory_entry& entry = *iterator;
                    if (!entry.is_regular_file(error))
                    {
                        continue;
                    }
                    const std::string extension = ToLowerAscii(PathToUtf8(entry.path().extension()));
                    if (extension != ".png" && extension != ".jpg" && extension != ".jpeg" &&
                        extension != ".tga" && extension != ".bmp")
                    {
                        continue;
                    }
                    const std::string name = ToLowerAscii(PathToUtf8(entry.path().filename()));
                    if (seen.insert(name).second)
                    {
                        files.emplace_back(name, entry.path());
                    }
                }
            }
            directory = directory.parent_path();
        }
    }

    [[nodiscard]] std::filesystem::path FindDiffuse(const std::string& token) const
    {
        if (token.empty())
        {
            return {};
        }
        for (const auto& [name, path] : files)
        {
            if (name.find(token) == std::string::npos)
            {
                continue;
            }
            if (name.find("diffuse") != std::string::npos ||
                name.find("basecolor") != std::string::npos ||
                name.find("albedo") != std::string::npos)
            {
                return path;
            }
        }
        return {};
    }
};

void ExpandBounds(
    const GltfPrimitive& primitive,
    const glm::mat4& transform,
    glm::vec3& minBounds,
    glm::vec3& maxBounds)
{
    for (const GltfVertex& vertex : primitive.vertices)
    {
        const glm::vec4 worldPosition = transform * glm::vec4{vertex.position, 1.0f};
        minBounds = glm::min(minBounds, glm::vec3{worldPosition});
        maxBounds = glm::max(maxBounds, glm::vec3{worldPosition});
    }
}

// Drops every node whose name and ancestors' names are not in `keepNames` (subtree semantics).
// See the original loader; skins and animations are cleared for filtered models.
bool FilterModelNodes(GltfModel& model, const std::vector<std::string>& keepNames)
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

} // namespace

bool LoadModelWithAssimp(
    const std::filesystem::path& path,
    GltfModel& model,
    const GltfLoadOptions& options)
{
    MRE_PROFILE_ZONE_N("LoadModel");

    std::error_code errorCode{};
    if (!std::filesystem::exists(path, errorCode))
    {
        MRE_ERROR("Model file '{}' does not exist", PathToUtf8(path));
        return false;
    }

    Assimp::Importer importer{};
    importer.SetPropertyInteger(AI_CONFIG_PP_LBW_MAX_WEIGHTS, kMaxBoneWeights);
    const unsigned int flags =
        aiProcess_Triangulate | aiProcess_GenSmoothNormals | aiProcess_LimitBoneWeights |
        aiProcess_ValidateDataStructure;
    const aiScene* scene = importer.ReadFile(PathToUtf8(path), flags);
    if (scene == nullptr || scene->mRootNode == nullptr || scene->mNumMeshes == 0)
    {
        MRE_ERROR("Failed to load '{}': {}", PathToUtf8(path), importer.GetErrorString());
        return false;
    }

    model = GltfModel{};
    model.minBounds = glm::vec3{std::numeric_limits<float>::max()};
    model.maxBounds = glm::vec3{std::numeric_limits<float>::lowest()};

    TextureResolver textures{};
    textures.model = &model;
    textures.scene = scene;
    textures.baseDirectory = path.parent_path();
    textures.skipDecode = options.skipImageDecode;

    // Materials.
    model.materials.reserve(scene->mNumMaterials);
    for (unsigned int index = 0; index < scene->mNumMaterials; ++index)
    {
        GltfMaterial converted{};
        ConvertMaterial(*scene->mMaterials[index], textures, converted);
        model.materials.push_back(std::move(converted));
    }

    // FBX exports sometimes flatten their material graph (e.g. usdPreviewSurface) and drop the
    // texture references entirely. Fall back to matching loose diffuse textures by material name
    // token in the model directory and nearby Textures/ folders.
    if (ToLowerAscii(PathToUtf8(path.extension())) == ".fbx")
    {
        LooseTextureIndex loose{};
        loose.Collect(path.parent_path());
        if (!loose.files.empty())
        {
            for (unsigned int index = 0; index < scene->mNumMaterials; ++index)
            {
                GltfMaterial& material = model.materials[index];
                if (material.baseColorTexture >= 0)
                {
                    continue;
                }
                aiString materialName{};
                scene->mMaterials[index]->Get(AI_MATKEY_NAME, materialName);
                const std::filesystem::path file =
                    loose.FindDiffuse(MaterialNameToken(std::string{materialName.C_Str()}));
                if (file.empty())
                {
                    continue;
                }
                material.baseColorTexture = textures.Resolve(
                    aiString{PathToUtf8(file)}, aiTextureMapMode_Wrap, aiTextureMapMode_Wrap);
            }
        }
    }

    // Primitives: one per non-empty mesh. Assimp can emit meshes without faces (helper/locator
    // geometry); skip those and remap the remaining mesh indices so every primitive has a valid
    // triangle index count.
    std::vector<int> meshToModelMesh(scene->mNumMeshes, -1);

    for (unsigned int meshIndex = 0; meshIndex < scene->mNumMeshes; ++meshIndex)
    {
        const aiMesh* mesh = scene->mMeshes[meshIndex];
        if (mesh->mNumFaces == 0 || mesh->mNumVertices == 0)
        {
            continue;
        }

        GltfPrimitive converted{};
        const std::size_t vertexCount = mesh->mNumVertices;
        converted.vertices.resize(vertexCount);
        for (std::size_t vertex = 0; vertex < vertexCount; ++vertex)
        {
            GltfVertex& out = converted.vertices[vertex];
            out.position = ConvertVec3(mesh->mVertices[vertex]);
            out.normal = mesh->mNormals != nullptr ? ConvertVec3(mesh->mNormals[vertex])
                                                   : glm::vec3{0.0f};
            // assimp normalises UVs to OpenGL convention (V up, origin bottom-left; it also flips
            // glTF's V during import), while the engine samples top-left-origin glTF UVs.
            out.uv = mesh->mTextureCoords[0] != nullptr
                         ? glm::vec2{mesh->mTextureCoords[0][vertex].x,
                                     1.0f - mesh->mTextureCoords[0][vertex].y}
                         : glm::vec2{0.0f};
            for (std::uint32_t slot = 0; slot < kMaxBoneWeights; ++slot)
            {
                out.joints[slot] = 0;
                out.weights[slot] = 0.0f;
            }
        }

        converted.indices.reserve(static_cast<std::size_t>(mesh->mNumFaces) * 3u);
        for (unsigned int face = 0; face < mesh->mNumFaces; ++face)
        {
            const aiFace& source = mesh->mFaces[face];
            if (source.mNumIndices != 3u)
            {
                continue;
            }
            converted.indices.push_back(source.mIndices[0]);
            converted.indices.push_back(source.mIndices[1]);
            converted.indices.push_back(source.mIndices[2]);
        }
        if (converted.indices.empty())
        {
            continue;
        }

        converted.materialIndex =
            mesh->mMaterialIndex >= 0 && mesh->mMaterialIndex < scene->mNumMaterials
                ? static_cast<int>(mesh->mMaterialIndex)
                : -1;

        // Morph target deltas from assimp's anim meshes (glTF targets / FBX blend shapes).
        for (unsigned int anim = 0; anim < mesh->mNumAnimMeshes; ++anim)
        {
            const aiAnimMesh* animMesh = mesh->mAnimMeshes[anim];
            if (animMesh == nullptr || animMesh->mNumVertices != mesh->mNumVertices)
            {
                continue;
            }
            GltfMorphTarget target{};
            target.positionDeltas.resize(vertexCount);
            for (std::size_t vertex = 0; vertex < vertexCount; ++vertex)
            {
                target.positionDeltas[vertex] =
                    ConvertVec3(animMesh->mVertices[vertex]) - ConvertVec3(mesh->mVertices[vertex]);
            }
            if (animMesh->mNormals != nullptr && mesh->mNormals != nullptr)
            {
                target.normalDeltas.resize(vertexCount);
                for (std::size_t vertex = 0; vertex < vertexCount; ++vertex)
                {
                    target.normalDeltas[vertex] =
                        ConvertVec3(animMesh->mNormals[vertex]) - ConvertVec3(mesh->mNormals[vertex]);
                }
            }
            converted.defaultWeights.push_back(animMesh->mWeight);
            converted.morphTargets.push_back(std::move(target));
        }

        model.vertexCount += converted.vertices.size();
        model.triangleCount += converted.indices.size() / 3u;

        const int primitiveIndex = static_cast<int>(model.primitives.size());
        model.primitives.push_back(std::move(converted));
        model.meshPrimitives.push_back({static_cast<std::uint32_t>(primitiveIndex)});
        meshToModelMesh[meshIndex] = static_cast<int>(model.meshPrimitives.size()) - 1;
    }

    // Node hierarchy. assimp exposes one root node; a node may carry several meshes, in which case
    // the extra meshes become synthetic child nodes so every primitive stays reachable.
    const auto rootNode = scene->mRootNode;
    std::vector<const aiNode*> flat{};
    std::unordered_map<const aiNode*, int> flatIndex{};
    const std::function<void(const aiNode*)> collect = [&](const aiNode* node) {
        flatIndex[node] = static_cast<int>(flat.size());
        flat.push_back(node);
        for (unsigned int child = 0; child < node->mNumChildren; ++child)
        {
            collect(node->mChildren[child]);
        }
    };
    collect(rootNode);

    std::vector<int> base(flat.size(), 0);
    int totalNodes = 0;
    for (std::size_t index = 0; index < flat.size(); ++index)
    {
        base[index] = totalNodes;
        const unsigned int meshCount = flat[index]->mNumMeshes;
        totalNodes += meshCount <= 1u ? 1 : static_cast<int>(meshCount);
    }
    model.nodes.resize(static_cast<std::size_t>(totalNodes));

    const bool zUp = IsZUpScene(scene, path);
    const glm::mat4 upAxisRotation = glm::rotate(
        glm::mat4{1.0f}, glm::radians(-90.0f), glm::vec3{1.0f, 0.0f, 0.0f});

    for (std::size_t index = 0; index < flat.size(); ++index)
    {
        const aiNode* source = flat[index];
        const unsigned int meshCount = source->mNumMeshes;
        const int first = base[index];
        const int nodeCount = meshCount <= 1u ? 1 : static_cast<int>(meshCount);

        GltfNode& main = model.nodes[static_cast<std::size_t>(first)];
        main.name = std::string{source->mName.C_Str()};
        main.parent = source->mParent != nullptr ? base[static_cast<std::size_t>(flatIndex[source->mParent])]
                                                 : -1;
        glm::mat4 local = ConvertMatrix(source->mTransformation);
        if (zUp && source->mParent == nullptr)
        {
            local = upAxisRotation * local;
        }
        main.localTransform = local;
        glm::vec3 scale{1.0f};
        glm::vec3 translation{0.0f};
        glm::vec3 skew{0.0f};
        glm::vec4 perspective{0.0f, 0.0f, 0.0f, 1.0f};
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
        if (glm::decompose(local, scale, rotation, translation, skew, perspective))
        {
            main.translation = translation;
            main.rotation = rotation;
            main.scale = scale;
        }

        main.meshIndex = meshCount > 0u ? meshToModelMesh[source->mMeshes[0]] : -1;
        for (unsigned int child = 0; child < source->mNumChildren; ++child)
        {
            main.children.push_back(base[static_cast<std::size_t>(flatIndex[source->mChildren[child]])]);
        }

        for (unsigned int extra = 1; extra < meshCount; ++extra)
        {
            const int extraIndex = first + static_cast<int>(extra);
            GltfNode& node = model.nodes[static_cast<std::size_t>(extraIndex)];
            node.name = main.name + "_mesh" + std::to_string(extra);
            node.parent = first;
            node.meshIndex = meshToModelMesh[source->mMeshes[extra]];
            main.children.push_back(extraIndex);
        }
    }
    model.rootNodes.push_back(base[0]);

    // World transforms and node bounds.
    const auto computeWorld = [&model](
                                  auto&& self,
                                  int nodeIndex,
                                  const glm::mat4& parentTransform) -> void {
        GltfNode& node = model.nodes[static_cast<std::size_t>(nodeIndex)];
        node.worldTransform = parentTransform * node.localTransform;
        for (const int child : node.children)
        {
            self(self, child, node.worldTransform);
        }
    };
    for (const int root : model.rootNodes)
    {
        computeWorld(computeWorld, root, glm::mat4{1.0f});
    }

    // Bone name -> node index map for skinning.
    std::unordered_map<std::string, int> nodeByName{};
    for (std::size_t index = 0; index < model.nodes.size(); ++index)
    {
        nodeByName.emplace(model.nodes[index].name, static_cast<int>(index));
    }

    for (unsigned int meshIndex = 0; meshIndex < scene->mNumMeshes; ++meshIndex)
    {
        const int modelMeshIndex = meshToModelMesh[meshIndex];
        if (modelMeshIndex < 0)
        {
            continue;
        }
        const aiMesh* mesh = scene->mMeshes[meshIndex];
        GltfPrimitive& primitive = model.primitives[static_cast<std::size_t>(modelMeshIndex)];
        if (mesh->mNumBones == 0)
        {
            continue;
        }

        const std::size_t vertexCount = primitive.vertices.size();

        GltfSkin skin{};
        skin.name = std::string{mesh->mName.C_Str()};
        skin.joints.reserve(mesh->mNumBones);
        skin.inverseBindMatrices.reserve(mesh->mNumBones);
        std::vector<int> boneSlot(mesh->mNumBones, -1);
        for (unsigned int bone = 0; bone < mesh->mNumBones; ++bone)
        {
            const aiBone& source = *mesh->mBones[bone];
            const auto nodeIt = nodeByName.find(std::string{source.mName.C_Str()});
            if (nodeIt == nodeByName.end())
            {
                MRE_WARN(
                    "Model '{}' bone '{}' has no matching node",
                    PathToUtf8(path.filename()),
                    source.mName.C_Str());
                continue;
            }
            boneSlot[bone] = static_cast<int>(skin.joints.size());
            skin.joints.push_back(nodeIt->second);
            skin.inverseBindMatrices.push_back(ConvertMatrix(source.mOffsetMatrix));
        }
        if (skin.joints.empty())
        {
            continue;
        }
        const int skinIndex = static_cast<int>(model.skins.size());
        model.skins.push_back(std::move(skin));
        primitive.skinIndex = skinIndex;

        for (unsigned int bone = 0; bone < mesh->mNumBones; ++bone)
        {
            if (boneSlot[bone] < 0)
            {
                continue;
            }
            const aiBone& source = *mesh->mBones[bone];
            const std::uint32_t jointSlot = static_cast<std::uint32_t>(boneSlot[bone]);
            for (unsigned int weight = 0; weight < source.mNumWeights; ++weight)
            {
                const aiVertexWeight& vertexWeight = source.mWeights[weight];
                if (vertexWeight.mVertexId >= vertexCount)
                {
                    continue;
                }
                GltfVertex& out = primitive.vertices[vertexWeight.mVertexId];
                for (std::uint32_t slot = 0; slot < kMaxBoneWeights; ++slot)
                {
                    if (out.weights[slot] > 0.0f)
                    {
                        continue;
                    }
                    out.joints[slot] = jointSlot;
                    out.weights[slot] = static_cast<float>(vertexWeight.mWeight);
                    break;
                }
            }
        }
    }

    // Node bounds (world space) and model bounds.
    for (GltfNode& node : model.nodes)
    {
        if (node.meshIndex < 0 || node.meshIndex >= static_cast<int>(model.primitives.size()))
        {
            continue;
        }
        glm::vec3 nodeMin{std::numeric_limits<float>::max()};
        glm::vec3 nodeMax{std::numeric_limits<float>::lowest()};
        ExpandBounds(model.primitives[static_cast<std::size_t>(node.meshIndex)], node.worldTransform,
            nodeMin, nodeMax);
        node.boundsMin = nodeMin;
        node.boundsMax = nodeMax;
        model.minBounds = glm::min(model.minBounds, nodeMin);
        model.maxBounds = glm::max(model.maxBounds, nodeMax);
    }

    // Animations.
    for (unsigned int animation = 0; animation < scene->mNumAnimations; ++animation)
    {
        const aiAnimation& source = *scene->mAnimations[animation];
        GltfAnimation converted{};
        converted.name = source.mName.length > 0 ? std::string{source.mName.C_Str()}
                                                 : "Clip " + std::to_string(model.animations.size());
        const double rate = source.mTicksPerSecond > 0.0 ? source.mTicksPerSecond : 1.0;

        const auto appendVecSampler = [&converted, rate](const aiVectorKey* keys, unsigned int count) {
            GltfAnimationSampler sampler{};
            sampler.interpolation = GltfInterpolation::Linear;
            if (count > 0 && keys[0].mInterpolation == aiAnimInterpolation_Step)
            {
                sampler.interpolation = GltfInterpolation::Step;
            }
            for (unsigned int key = 0; key < count; ++key)
            {
                sampler.times.push_back(static_cast<float>(keys[key].mTime / rate));
                const glm::vec3 value = ConvertVec3(keys[key].mValue);
                sampler.values.emplace_back(value.x, value.y, value.z, 0.0f);
            }
            converted.duration = std::max(converted.duration, sampler.times.back());
            const int index = static_cast<int>(converted.samplers.size());
            converted.samplers.push_back(std::move(sampler));
            return index;
        };
        const auto appendQuatSampler = [&converted, rate](const aiQuatKey* keys, unsigned int count) {
            GltfAnimationSampler sampler{};
            sampler.interpolation = GltfInterpolation::Linear;
            if (count > 0 && keys[0].mInterpolation == aiAnimInterpolation_Step)
            {
                sampler.interpolation = GltfInterpolation::Step;
            }
            for (unsigned int key = 0; key < count; ++key)
            {
                sampler.times.push_back(static_cast<float>(keys[key].mTime / rate));
                const glm::quat value = ConvertQuat(keys[key].mValue);
                sampler.values.emplace_back(value.x, value.y, value.z, value.w);
            }
            converted.duration = std::max(converted.duration, sampler.times.back());
            const int index = static_cast<int>(converted.samplers.size());
            converted.samplers.push_back(std::move(sampler));
            return index;
        };

        // assimp fills every animated node's aiNodeAnim with position/rotation/scaling keys even
        // when the source only authored one channel, using the node's rest value for the missing
        // ones. Drop channels whose keys stay at the rest value so the animation keeps only the
        // channels that actually move the node.
        const auto isConstantVec = [](const aiVectorKey* keys, unsigned int count, const glm::vec3& rest) {
            for (unsigned int key = 0; key < count; ++key)
            {
                if (glm::distance(ConvertVec3(keys[key].mValue), rest) > 1.0e-4f)
                {
                    return false;
                }
            }
            return true;
        };
        const auto isConstantQuat = [](const aiQuatKey* keys, unsigned int count, const glm::quat& rest) {
            for (unsigned int key = 0; key < count; ++key)
            {
                const glm::quat value = ConvertQuat(keys[key].mValue);
                if (1.0f - std::abs(glm::dot(value, rest)) > 1.0e-4f)
                {
                    return false;
                }
            }
            return true;
        };

        for (unsigned int channel = 0; channel < source.mNumChannels; ++channel)
        {
            const aiNodeAnim& nodeAnim = *source.mChannels[channel];
            const auto nodeIt = nodeByName.find(std::string{nodeAnim.mNodeName.C_Str()});
            if (nodeIt == nodeByName.end())
            {
                continue;
            }
            const int nodeIndex = nodeIt->second;
            const GltfNode& targetNode = model.nodes[static_cast<std::size_t>(nodeIndex)];

            if (nodeAnim.mNumPositionKeys > 0 &&
                !isConstantVec(nodeAnim.mPositionKeys, nodeAnim.mNumPositionKeys,
                    targetNode.translation))
            {
                const int sampler = appendVecSampler(nodeAnim.mPositionKeys, nodeAnim.mNumPositionKeys);
                GltfAnimationChannel c{};
                c.node = nodeIndex;
                c.path = GltfAnimationPath::Translation;
                c.sampler = sampler;
                converted.channels.push_back(c);
            }
            if (nodeAnim.mNumRotationKeys > 0 &&
                !isConstantQuat(nodeAnim.mRotationKeys, nodeAnim.mNumRotationKeys,
                    targetNode.rotation))
            {
                const int sampler = appendQuatSampler(nodeAnim.mRotationKeys, nodeAnim.mNumRotationKeys);
                GltfAnimationChannel c{};
                c.node = nodeIndex;
                c.path = GltfAnimationPath::Rotation;
                c.sampler = sampler;
                converted.channels.push_back(c);
            }
            if (nodeAnim.mNumScalingKeys > 0 &&
                !isConstantVec(nodeAnim.mScalingKeys, nodeAnim.mNumScalingKeys, targetNode.scale))
            {
                const int sampler = appendVecSampler(nodeAnim.mScalingKeys, nodeAnim.mNumScalingKeys);
                GltfAnimationChannel c{};
                c.node = nodeIndex;
                c.path = GltfAnimationPath::Scale;
                c.sampler = sampler;
                converted.channels.push_back(c);
            }
        }

        // Morph weight channels (glTF WEIGHTS / FBX blend shape animation).
        for (unsigned int morph = 0; morph < source.mNumMorphMeshChannels; ++morph)
        {
            const aiMeshMorphAnim& morphAnim = *source.mMorphMeshChannels[morph];
            const auto nodeIt = nodeByName.find(std::string{morphAnim.mName.C_Str()});
            if (nodeIt == nodeByName.end() || morphAnim.mNumKeys == 0)
            {
                continue;
            }
            const int nodeIndex = nodeIt->second;
            if (model.nodes[static_cast<std::size_t>(nodeIndex)].meshIndex < 0)
            {
                continue;
            }
            const int meshIndex = model.nodes[static_cast<std::size_t>(nodeIndex)].meshIndex;
            const GltfPrimitive& primitive = model.primitives[static_cast<std::size_t>(meshIndex)];
            if (primitive.morphTargets.empty())
            {
                continue;
            }

            GltfAnimationSampler sampler{};
            sampler.interpolation = GltfInterpolation::Linear;
            const unsigned int weightCount = morphAnim.mKeys[0].mNumValuesAndWeights;
            for (unsigned int key = 0; key < morphAnim.mNumKeys; ++key)
            {
                const aiMeshMorphKey& sourceKey = morphAnim.mKeys[key];
                sampler.times.push_back(static_cast<float>(sourceKey.mTime / rate));
                for (unsigned int value = 0; value < weightCount; ++value)
                {
                    const double weight = sourceKey.mWeights != nullptr
                                              ? sourceKey.mWeights[value]
                                              : static_cast<double>(sourceKey.mValues[value]);
                    sampler.weights.push_back(static_cast<float>(weight));
                }
            }
            converted.duration = std::max(converted.duration, sampler.times.back());
            const int samplerIndex = static_cast<int>(converted.samplers.size());
            converted.samplers.push_back(std::move(sampler));

            GltfAnimationChannel c{};
            c.node = nodeIndex;
            c.path = GltfAnimationPath::Weights;
            c.sampler = samplerIndex;
            c.weightCount = static_cast<int>(std::min(
                static_cast<unsigned int>(primitive.morphTargets.size()), weightCount));
            converted.channels.push_back(c);
        }

        if (!converted.channels.empty())
        {
            model.animations.push_back(std::move(converted));
        }
    }

    if (!options.nodeFilter.empty() && !FilterModelNodes(model, options.nodeFilter))
    {
        MRE_ERROR("Model file '{}' node filter kept no geometry", PathToUtf8(path));
        return false;
    }

    if (options.mergeStaticPrimitives && !MergeStaticPrimitivesByMaterial(model))
    {
        MRE_ERROR("Model file '{}' merge produced no geometry", PathToUtf8(path));
        return false;
    }

    if (model.primitives.empty() || model.nodes.empty())
    {
        MRE_ERROR("Model file '{}' contains no drawable primitives", PathToUtf8(path));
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
