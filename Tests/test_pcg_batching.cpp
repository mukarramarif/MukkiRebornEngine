#include "PCG/PcgBatching.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace mukki
{
namespace
{

// Writes a minimal two-mesh glTF (a "Full" triangle and a "Billboard_LOD2" quad) plus its bin
// buffer into `directory` and returns the .gltf path. The material is authored BLEND so the tests
// can verify the alpha MASK override.
std::filesystem::path WriteTestGltf(const std::filesystem::path& directory)
{
    std::error_code createError{};
    std::filesystem::create_directories(directory, createError);
    const std::filesystem::path gltfPath = directory / "batch.gltf";
    const std::filesystem::path binPath = directory / "batch.bin";

    // Buffer layout (all little endian): triangle position/normal/uv, quad position/normal/uv,
    // triangle indices, quad indices.
    std::vector<float> floats{};
    const auto appendVec3 = [&floats](float x, float y, float z) {
        floats.push_back(x);
        floats.push_back(y);
        floats.push_back(z);
    };
    const auto appendVec2 = [&floats](float x, float y) {
        floats.push_back(x);
        floats.push_back(y);
    };

    const std::size_t trianglePositionOffset = floats.size() * sizeof(float);
    appendVec3(0.0f, 0.0f, 0.0f);
    appendVec3(1.0f, 0.0f, 0.0f);
    appendVec3(0.0f, 0.0f, 1.0f);
    const std::size_t triangleNormalOffset = floats.size() * sizeof(float);
    for (int vertex = 0; vertex < 3; ++vertex)
    {
        appendVec3(0.0f, 1.0f, 0.0f);
    }
    const std::size_t triangleUvOffset = floats.size() * sizeof(float);
    appendVec2(0.0f, 0.0f);
    appendVec2(1.0f, 0.0f);
    appendVec2(0.0f, 1.0f);
    const std::size_t quadPositionOffset = floats.size() * sizeof(float);
    appendVec3(-0.5f, 0.0f, -0.5f);
    appendVec3(0.5f, 0.0f, -0.5f);
    appendVec3(0.5f, 0.0f, 0.5f);
    appendVec3(-0.5f, 0.0f, 0.5f);
    const std::size_t quadNormalOffset = floats.size() * sizeof(float);
    for (int vertex = 0; vertex < 4; ++vertex)
    {
        appendVec3(0.0f, 1.0f, 0.0f);
    }
    const std::size_t quadUvOffset = floats.size() * sizeof(float);
    appendVec2(0.0f, 0.0f);
    appendVec2(1.0f, 0.0f);
    appendVec2(1.0f, 1.0f);
    appendVec2(0.0f, 1.0f);
    const std::size_t floatBytes = floats.size() * sizeof(float);

    const std::uint32_t triangleIndices[3] = {0u, 1u, 2u};
    const std::uint32_t quadIndices[6] = {0u, 1u, 2u, 0u, 2u, 3u};
    const std::size_t triangleIndexOffset = floatBytes;
    const std::size_t quadIndexOffset = floatBytes + sizeof(triangleIndices);
    const std::size_t totalBytes = floatBytes + sizeof(triangleIndices) + sizeof(quadIndices);

    std::vector<std::byte> bin(totalBytes);
    std::memcpy(bin.data(), floats.data(), floatBytes);
    std::memcpy(bin.data() + triangleIndexOffset, triangleIndices, sizeof(triangleIndices));
    std::memcpy(bin.data() + quadIndexOffset, quadIndices, sizeof(quadIndices));
    {
        std::ofstream stream{binPath, std::ios::binary | std::ios::trunc};
        stream.write(reinterpret_cast<const char*>(bin.data()), static_cast<std::streamsize>(bin.size()));
    }

    const auto vec3View = [](std::size_t offset, std::size_t count) {
        return std::string{"{\"buffer\":0,\"byteOffset\":"} + std::to_string(offset) +
               ",\"byteLength\":" + std::to_string(count * 12u) + "}";
    };
    const auto vec2View = [](std::size_t offset, std::size_t count) {
        return std::string{"{\"buffer\":0,\"byteOffset\":"} + std::to_string(offset) +
               ",\"byteLength\":" + std::to_string(count * 8u) + "}";
    };
    const auto indexView = [](std::size_t offset, std::size_t count) {
        return std::string{"{\"buffer\":0,\"byteOffset\":"} + std::to_string(offset) +
               ",\"byteLength\":" + std::to_string(count * 4u) + "}";
    };
    const auto accessor = [](std::size_t view, int componentType, const char* type, int count) {
        return std::string{"{\"bufferView\":"} + std::to_string(view) +
               ",\"componentType\":" + std::to_string(componentType) + ",\"count\":" +
               std::to_string(count) + ",\"type\":\"" + type + "\"}";
    };

    const std::string json =
        std::string{"{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"} +
        "\"scenes\":[{\"nodes\":[0,1]}]," +
        "\"nodes\":[{\"name\":\"Full\",\"mesh\":0},{\"name\":\"Billboard_LOD2\",\"mesh\":1,"
        "\"rotation\":[0.7071068,0,0,0.7071068],\"scale\":[0.5,0.5,0.5]}]," +
        "\"meshes\":[" +
        "{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2},"
        "\"indices\":3,\"material\":0}]}," +
        "{\"primitives\":[{\"attributes\":{\"POSITION\":4,\"NORMAL\":5,\"TEXCOORD_0\":6},"
        "\"indices\":7,\"material\":0}]}]," +
        "\"materials\":[{\"alphaMode\":\"BLEND\","
        "\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.1,0.5,0.1,1.0]}}]," +
        "\"bufferViews\":[" +
        vec3View(trianglePositionOffset, 3) + "," + vec3View(triangleNormalOffset, 3) + "," +
        vec2View(triangleUvOffset, 3) + "," + vec3View(quadPositionOffset, 4) + "," +
        vec3View(quadNormalOffset, 4) + "," + vec2View(quadUvOffset, 4) + "," +
        indexView(triangleIndexOffset, 3) + "," + indexView(quadIndexOffset, 6) + "]," +
        "\"accessors\":[" + accessor(0, 5126, "VEC3", 3) + "," + accessor(1, 5126, "VEC3", 3) +
        "," + accessor(2, 5126, "VEC2", 3) + "," + accessor(6, 5125, "SCALAR", 3) + "," +
        accessor(3, 5126, "VEC3", 4) + "," + accessor(4, 5126, "VEC3", 4) + "," +
        accessor(5, 5126, "VEC2", 4) + "," + accessor(7, 5125, "SCALAR", 6) + "]," +
        "\"buffers\":[{\"uri\":\"batch.bin\",\"byteLength\":" + std::to_string(totalBytes) +
        "}]}";

    std::ofstream stream{gltfPath, std::ios::trunc};
    stream << json;
    return gltfPath;
}

PcgCatalog MakeCatalog(const std::filesystem::path& gltfPath)
{
    PcgCatalog catalog{};
    catalog.root = gltfPath.parent_path();

    PcgAsset grass{};
    grass.id = "grass";
    grass.role = "groundcover";
    grass.source = gltfPath.filename();
    grass.variants = {
        PcgAssetVariant{"VarA", {"Full", "Billboard_LOD2"}},
    };
    catalog.assets.push_back(std::move(grass));

    PcgAsset rock{};
    rock.id = "rock";
    rock.role = "prop";
    rock.source = gltfPath.filename();
    rock.variants = {PcgAssetVariant{"default", {"Full"}, {"Full"}}};
    catalog.assets.push_back(std::move(rock));
    return catalog;
}

DecorationInstance MakeGrass(glm::vec3 position, float scale = 1.0f)
{
    DecorationInstance instance{};
    instance.assetId = "grass";
    instance.variantId = "VarA";
    instance.position = position;
    instance.scale = scale;
    instance.yawRadians = 0.0f;
    instance.normal = glm::vec3{0.0f, 1.0f, 0.0f};
    return instance;
}

DecorationInstance MakeRock(glm::vec3 position, float scale = 1.0f)
{
    DecorationInstance instance{};
    instance.assetId = "rock";
    instance.variantId = "default";
    instance.position = position;
    instance.scale = scale;
    instance.yawRadians = 0.0f;
    instance.normal = glm::vec3{0.0f, 1.0f, 0.0f};
    return instance;
}

TEST(PcgBatching, BuildsPropsAndMergedGroundcoverBatches)
{
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "mukki_pcg_batch_test";
    const std::filesystem::path gltfPath = WriteTestGltf(directory);
    const PcgCatalog catalog = MakeCatalog(gltfPath);

    std::vector<DecorationInstance> instances{};
    // Two grass instances in one cell, one in a distant cell, plus props.
    instances.push_back(MakeGrass(glm::vec3{10.0f, 5.0f, 10.0f}, 2.0f));
    instances.push_back(MakeGrass(glm::vec3{20.0f, 5.0f, 20.0f}, 1.0f));
    instances.push_back(MakeGrass(glm::vec3{1000.0f, 5.0f, 1000.0f}, 3.0f));
    instances.push_back(MakeRock(glm::vec3{-5.0f, 0.0f, -5.0f}, 4.0f));
    instances.push_back(MakeRock(glm::vec3{-50.0f, 0.0f, -50.0f}));

    PcgDecorationModels models{};
    std::string error{};
    ASSERT_TRUE(BuildDecorationModels(instances, catalog, 100u, 100u, 128.0f, models, error))
        << error;

    // Props keep their instance transforms and carry the variant's node filter (used to prune
    // overlapping LOD copies when the renderer loads the model).
    ASSERT_EQ(models.props.size(), 2u);
    EXPECT_EQ(models.props[0].modelPath, catalog.root / gltfPath.filename());
    EXPECT_FLOAT_EQ(models.props[0].transform[3].x, -5.0f);
    EXPECT_FLOAT_EQ(models.props[0].transform[3].z, -5.0f);
    EXPECT_FLOAT_EQ(models.props[0].transform[0][0], 4.0f); // uniform scale on the X basis
    ASSERT_EQ(models.props[0].nodeFilter.size(), 1u);
    EXPECT_EQ(models.props[0].nodeFilter[0], "Full");
    EXPECT_FALSE(models.props[0].keepWorldScale);

    // Groundcover: two spatial cells, merged from the lowest LOD node (the quad).
    ASSERT_TRUE(models.groundcover.has_value());
    const GltfModel& model = *models.groundcover;
    ASSERT_EQ(model.primitives.size(), 2u);
    EXPECT_EQ(models.groundcoverStats.batches, 2u);
    EXPECT_EQ(models.groundcoverStats.instances, 3u);
    EXPECT_EQ(models.groundcoverStats.triangles, 6u);
    EXPECT_EQ(model.nodes.size(), 2u);
    EXPECT_EQ(model.meshPrimitives.size(), 2u);

    // Every batch uses the alpha MASK override; the first cell holds two quads, the distant
    // cell one.
    for (std::size_t index = 0; index < model.primitives.size(); ++index)
    {
        const GltfPrimitive& primitive = model.primitives[index];
        const std::size_t expectedQuads = index == 0u ? 2u : 1u;
        EXPECT_EQ(primitive.vertices.size(), expectedQuads * 4u);
        EXPECT_EQ(primitive.indices.size(), expectedQuads * 6u);
        ASSERT_GE(primitive.materialIndex, 0);
        const GltfMaterial& material =
            model.materials[static_cast<std::size_t>(primitive.materialIndex)];
        EXPECT_TRUE(material.alphaMask);
        EXPECT_FALSE(material.alphaBlend);
        EXPECT_FLOAT_EQ(material.alphaCutoff, 0.5f);
    }

    // The single-instance cell keeps the authored scale and the node transform (0.5 scale plus a
    // 90 degree X rotation standing the flat quad upright), and the bottom-pivot lift raises the
    // tuft so its lowest vertex touches the anchor height (5 m) instead of straddling it.
    const GltfPrimitive& distant = model.primitives[1];
    EXPECT_FLOAT_EQ(distant.vertices[0].position.x, 1000.0f - 0.25f * 3.0f);
    EXPECT_FLOAT_EQ(distant.vertices[0].position.y, 5.0f + 0.5f * 3.0f);
    EXPECT_FLOAT_EQ(distant.vertices[0].position.z, 1000.0f);
    EXPECT_FLOAT_EQ(distant.vertices[2].position.x, 1000.0f + 0.25f * 3.0f);
    EXPECT_FLOAT_EQ(distant.vertices[2].position.y, 5.0f);
    EXPECT_FLOAT_EQ(distant.vertices[2].position.z, 1000.0f);

    std::error_code removeError{};
    std::filesystem::remove_all(directory, removeError);
}

TEST(PcgBatching, CapsPropsAndBatches)
{
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "mukki_pcg_batch_test_caps";
    const std::filesystem::path gltfPath = WriteTestGltf(directory);
    const PcgCatalog catalog = MakeCatalog(gltfPath);

    std::vector<DecorationInstance> instances{};
    for (std::uint32_t index = 0; index < 6u; ++index)
    {
        instances.push_back(MakeRock(glm::vec3{static_cast<float>(index), 0.0f, 0.0f}));
        instances.push_back(MakeGrass(glm::vec3{
            static_cast<float>(index) * 500.0f,
            0.0f,
            static_cast<float>(index) * 500.0f}));
    }

    PcgDecorationModels models{};
    std::string error{};
    ASSERT_TRUE(BuildDecorationModels(instances, catalog, 3u, 2u, 128.0f, models, error))
        << error;

    EXPECT_EQ(models.props.size(), 3u);
    EXPECT_EQ(models.droppedProps, 3u);
    ASSERT_TRUE(models.groundcover.has_value());
    EXPECT_EQ(models.groundcover->primitives.size(), 2u);
    EXPECT_EQ(models.droppedBatches, 4u);
    EXPECT_FALSE(models.warning.empty());

    std::error_code removeError{};
    std::filesystem::remove_all(directory, removeError);
}

TEST(PcgBatching, IgnoresUnknownAssetsAndMissingLodNodes)
{
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "mukki_pcg_batch_test_missing";
    const std::filesystem::path gltfPath = WriteTestGltf(directory);
    PcgCatalog catalog = MakeCatalog(gltfPath);

    DecorationInstance unknown{};
    unknown.assetId = "not_in_the_catalog";

    std::vector<DecorationInstance> instances{};
    instances.push_back(unknown);

    PcgDecorationModels models{};
    std::string error{};
    ASSERT_TRUE(BuildDecorationModels(instances, catalog, 100u, 100u, 128.0f, models, error))
        << error;
    EXPECT_TRUE(models.props.empty());
    EXPECT_FALSE(models.groundcover.has_value());

    // A variant whose LOD node list does not resolve produces a warning, not an error.
    PcgCatalog badLod = catalog;
    badLod.assets[0].variants[0].lodNodes = {"DoesNotExist"};
    instances.clear();
    instances.push_back(MakeGrass(glm::vec3{0.0f}));
    ASSERT_TRUE(BuildDecorationModels(instances, badLod, 100u, 100u, 128.0f, models, error))
        << error;
    EXPECT_FALSE(models.groundcover.has_value());
    EXPECT_FALSE(models.warning.empty());

    std::error_code removeError{};
    std::filesystem::remove_all(directory, removeError);
}

TEST(PcgBatching, InstanceTransformTiltsTowardTheSurfaceNormal)
{
    DecorationInstance instance{};
    instance.position = glm::vec3{1.0f, 2.0f, 3.0f};
    instance.scale = 2.0f;
    instance.yawRadians = 0.0f;
    instance.normal = glm::vec3{0.0f, 1.0f, 0.0f};
    instance.align = 0.0f;

    glm::mat4 transform = BuildDecorationInstanceTransform(instance);
    EXPECT_FLOAT_EQ(transform[3].x, 1.0f);
    EXPECT_FLOAT_EQ(transform[3].y, 2.0f);
    EXPECT_FLOAT_EQ(transform[3].z, 3.0f);
    EXPECT_FLOAT_EQ(transform[0][0], 2.0f);

    // Full alignment tilts the local up axis onto the (normalized) surface normal.
    instance.align = 1.0f;
    instance.normal = glm::normalize(glm::vec3{0.5f, 0.5f, 0.0f});
    transform = BuildDecorationInstanceTransform(instance);
    const glm::vec3 up = glm::normalize(
        glm::vec3{transform * glm::vec4{0.0f, 1.0f, 0.0f, 0.0f}});
    const float kSqrtHalf = 0.70710678f;
    EXPECT_NEAR(up.x, kSqrtHalf, 1.0e-4f);
    EXPECT_NEAR(up.y, kSqrtHalf, 1.0e-4f);
    EXPECT_NEAR(up.z, 0.0f, 1.0e-4f);

    std::error_code removeError{};
    std::filesystem::remove_all(
        std::filesystem::temp_directory_path() / "mukki_pcg_batch_test_missing",
        removeError);
}

} // namespace
} // namespace mukki
