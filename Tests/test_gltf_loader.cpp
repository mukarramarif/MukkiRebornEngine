#include "Assets/ModelLoader.h"
#include "Utilities/PathUtils.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace
{

std::filesystem::path SampleModelsRoot()
{
    return std::filesystem::path{MRE_SOURCE_DIR} / "ThirdParty/glTF-Sample-Models/2.0";
}

std::filesystem::path AssetLibraryRoot()
{
    return std::filesystem::path{MRE_SOURCE_DIR} / "AssetLibrary";
}

// Clean CI checkouts without Git LFS objects contain the small LFS pointer text instead of the
// model; skip asset-dependent tests rather than attempting to parse the pointer as glTF/JSON.
bool IsGitLfsPointer(const std::filesystem::path& path)
{
    std::ifstream stream{path, std::ios::binary};
    if (!stream)
    {
        return false;
    }
    std::string firstLine{};
    std::getline(stream, firstLine);
    if (!firstLine.empty() && firstLine.back() == '\r')
    {
        firstLine.pop_back();
    }
    return firstLine.rfind("version https://git-lfs.github.com/spec/v1", 0) == 0;
}

TEST(GltfLoader, ParsesDiffuseTransmissionMaterials)
{
    const std::filesystem::path modelPath =
        std::filesystem::path{MRE_SOURCE_DIR} /
        "ThirdParty/glTF-Sample-Assets/Models/DiffuseTransmissionPlant/glTF/DiffuseTransmissionPlant.gltf";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "glTF-Sample-Assets submodule is not initialized";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));

    const auto leaves = std::find_if(
        model.materials.begin(),
        model.materials.end(),
        [](const mukki::GltfMaterial& material) {
            return material.diffuseTransmissionFactor > 0.0f;
        });
    ASSERT_NE(leaves, model.materials.end());
    EXPECT_NEAR(leaves->diffuseTransmissionFactor, 0.1f, 1.0e-4f);
    EXPECT_FLOAT_EQ(leaves->diffuseTransmissionColorFactor.r, 1.0f);
    EXPECT_FLOAT_EQ(leaves->diffuseTransmissionColorFactor.g, 1.0f);
    EXPECT_FLOAT_EQ(leaves->diffuseTransmissionColorFactor.b, 1.0f);
    EXPECT_GE(leaves->diffuseTransmissionColorTexture, 0);
    EXPECT_EQ(leaves->diffuseTransmissionTexture, -1);
    EXPECT_TRUE(leaves->alphaMask);

    // Materials without the extension stay disabled.
    const auto opaque = std::find_if(
        model.materials.begin(),
        model.materials.end(),
        [](const mukki::GltfMaterial& material) {
            return material.diffuseTransmissionFactor == 0.0f;
        });
    EXPECT_NE(opaque, model.materials.end());
}

TEST(GltfLoader, ParsesClearcoatMaterials)
{
    const std::filesystem::path modelPath = SampleModelsRoot() / "ToyCar/glTF/ToyCar.gltf";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "glTF sample models submodule is not initialized";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));

    const auto clearcoat = std::find_if(
        model.materials.begin(),
        model.materials.end(),
        [](const mukki::GltfMaterial& material) {
            return material.clearcoatFactor > 0.0f;
        });
    ASSERT_NE(clearcoat, model.materials.end());
    EXPECT_NEAR(clearcoat->clearcoatFactor, 1.0f, 1.0e-4f);
    EXPECT_GE(clearcoat->clearcoatTexture, 0);
    // The sample leaves the roughness factor and texture at their defaults.
    EXPECT_FLOAT_EQ(clearcoat->clearcoatRoughnessFactor, 0.0f);
    EXPECT_EQ(clearcoat->clearcoatRoughnessTexture, -1);
}

TEST(GltfLoader, LoadsFlightDemoAirplane)
{
    const std::filesystem::path modelPath =
        AssetLibraryRoot() / "aviation_aircraft_airplane_model/scene.gltf";
    if (!std::filesystem::exists(modelPath) || IsGitLfsPointer(modelPath))
    {
        GTEST_SKIP() << "flight demo airplane asset is not checked out (Git LFS)";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));

    EXPECT_GT(model.vertexCount, 10000u);
    EXPECT_GT(model.triangleCount, 10000u);
    ASSERT_FALSE(model.materials.empty());

    // The cockpit glass is an alphaMode = BLEND material, so it goes through the transparent pass.
    const bool hasBlendGlass = std::any_of(
        model.materials.begin(),
        model.materials.end(),
        [](const mukki::GltfMaterial& material) {
            return material.alphaBlend && material.baseColorFactor.a < 1.0f;
        });
    EXPECT_TRUE(hasBlendGlass);

    // The model must be usable from the flight corridor: forward -Z, up +Y.
    const glm::vec3 size = model.maxBounds - model.minBounds;
    EXPECT_GT(size.x, size.z);
}

TEST(GltfLoader, LoadsFlightDemoSkyscraper)
{
    const std::filesystem::path modelPath =
        AssetLibraryRoot() / "skyscraper_with_interior_with_animation_video/scene.gltf";
    if (!std::filesystem::exists(modelPath) || IsGitLfsPointer(modelPath))
    {
        GTEST_SKIP() << "flight demo skyscraper asset is not checked out (Git LFS)";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));

    EXPECT_GT(model.vertexCount, 100000u);
    EXPECT_GT(model.triangleCount, 100000u);
    EXPECT_GE(model.materials.size(), 6u);
    EXPECT_FALSE(model.primitives.empty());

    // The tower is much taller than it is wide.
    const glm::vec3 size = model.maxBounds - model.minBounds;
    EXPECT_GT(size.y, size.x * 2.0f);
    EXPECT_GT(size.y, size.z * 2.0f);
}

TEST(GltfLoader, LoadsKnightFbx)
{
    const std::filesystem::path modelPath =
        AssetLibraryRoot() / "pkg_e_knight_anim/pkg_e_knight_anim/Exports/FBX/Knight_USD_002.fbx";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "knight FBX asset is not present";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));

    EXPECT_FALSE(model.primitives.empty());
    EXPECT_FALSE(model.nodes.empty());
    EXPECT_GT(model.vertexCount, 0u);
    EXPECT_GT(model.triangleCount, 0u);
    EXPECT_FALSE(model.materials.empty());
    EXPECT_FALSE(model.animations.empty());

    // The USD-exported FBX dropped its texture links; loose Textures/*_diffuse_* files are mapped
    // by material name token (cloth, leather, shield, sword).
    EXPECT_GE(model.images.size(), 4u);
    const auto textured = std::count_if(
        model.materials.begin(),
        model.materials.end(),
        [](const mukki::GltfMaterial& material) { return material.baseColorTexture >= 0; });
    EXPECT_GE(textured, 4);

    // 3ds Max FBX is Z-up; LoadModel rotates the root to Y-up. Note: this USD-exported FBX
    // contains no skin clusters, so its node clip cannot deform the mesh (geometry/textures only).
    const glm::vec3 size = model.maxBounds - model.minBounds;
    EXPECT_GT(size.y, 0.0f);
}

TEST(GltfLoader, LoadsDamagedHelmet)
{
    const std::filesystem::path modelPath = SampleModelsRoot() / "DamagedHelmet/glTF/DamagedHelmet.gltf";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "glTF sample models submodule is not initialized";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));

    EXPECT_GT(model.vertexCount, 0u);
    EXPECT_GT(model.triangleCount, 0u);
    EXPECT_FALSE(model.primitives.empty());
    EXPECT_FALSE(model.nodes.empty());
    EXPECT_FALSE(model.materials.empty());
    EXPECT_FALSE(model.images.empty());
    EXPECT_FALSE(model.textures.empty());
    EXPECT_GE(model.materials[0].baseColorTexture, 0);
    EXPECT_LT(model.materials[0].baseColorTexture, static_cast<int>(model.textures.size()));
    EXPECT_GE(model.materials[0].metallicRoughnessTexture, 0);
    EXPECT_LT(model.materials[0].metallicRoughnessTexture, static_cast<int>(model.textures.size()));

    // DamagedHelmet's textures use the default sampler, which wraps (UVs range beyond [0, 1]).
    for (const mukki::GltfTexture& texture : model.textures)
    {
        EXPECT_EQ(texture.wrapS, mukki::GltfWrapMode::Repeat);
        EXPECT_EQ(texture.wrapT, mukki::GltfWrapMode::Repeat);
    }
}

TEST(GltfLoader, ParsesTransmissionMaterials)
{
    const std::filesystem::path modelPath =
        SampleModelsRoot() / "TransmissionTest/glTF/TransmissionTest.gltf";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "glTF sample models submodule is not initialized";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));

    const bool hasTransmission = std::any_of(
        model.materials.begin(),
        model.materials.end(),
        [](const mukki::GltfMaterial& material) { return material.transmissionFactor > 0.0f; });
    EXPECT_TRUE(hasTransmission);

    for (const mukki::GltfMaterial& material : model.materials)
    {
        EXPECT_GT(material.ior, 1.0f);
    }
}

TEST(GltfLoader, ParsesVolumeAbsorption)
{
    const std::filesystem::path modelPath =
        SampleModelsRoot() / "DragonAttenuation/glTF/DragonAttenuation.gltf";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "glTF sample models submodule is not initialized";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));

    const bool hasVolume = std::any_of(
        model.materials.begin(),
        model.materials.end(),
        [](const mukki::GltfMaterial& material) {
            return material.attenuationDistance > 0.0f &&
                   (material.attenuationColor.r < 1.0f || material.attenuationColor.g < 1.0f ||
                    material.attenuationColor.b < 1.0f);
        });
    EXPECT_TRUE(hasVolume);
}

TEST(GltfLoader, ParsesAlphaBlendMaterials)
{
    const std::filesystem::path modelPath =
        SampleModelsRoot() / "AlphaBlendModeTest/glTF/AlphaBlendModeTest.gltf";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "glTF sample models submodule is not initialized";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));

    const bool hasBlend = std::any_of(
        model.materials.begin(),
        model.materials.end(),
        [](const mukki::GltfMaterial& material) { return material.alphaBlend; });
    EXPECT_TRUE(hasBlend);
}

TEST(GltfLoader, ParsesEmissiveMaterials)
{
    const std::filesystem::path modelPath = SampleModelsRoot() / "Lantern/glTF/Lantern.gltf";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "glTF sample models submodule is not initialized";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));

    const bool hasEmissive = std::any_of(
        model.materials.begin(),
        model.materials.end(),
        [](const mukki::GltfMaterial& material) { return material.emissiveTexture >= 0; });
    EXPECT_TRUE(hasEmissive);

    for (const mukki::GltfMaterial& material : model.materials)
    {
        EXPECT_GE(material.emissiveFactor.r, 0.0f);
        EXPECT_GE(material.emissiveFactor.g, 0.0f);
        EXPECT_GE(material.emissiveFactor.b, 0.0f);
    }
}

TEST(GltfLoader, AppliesEmissiveStrength)
{
    const std::filesystem::path modelPath =
        SampleModelsRoot() / "EmissiveStrengthTest/glTF/EmissiveStrengthTest.gltf";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "glTF sample models submodule is not initialized";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));
    ASSERT_FALSE(model.materials.empty());

    // The first material scales (0.1, 0.5, 0.9) by an emissive strength of 4.
    EXPECT_NEAR(model.materials[0].emissiveFactor.r, 0.4f, 1e-4f);
    EXPECT_NEAR(model.materials[0].emissiveFactor.g, 2.0f, 1e-4f);
    EXPECT_NEAR(model.materials[0].emissiveFactor.b, 3.6f, 1e-4f);
}

TEST(GltfLoader, ParsesSheenMaterials)
{
    const std::filesystem::path modelPath =
        SampleModelsRoot() / "SheenChair/glTF/SheenChair.gltf";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "glTF sample models submodule is not initialized";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));

    const bool hasSheen = std::any_of(
        model.materials.begin(),
        model.materials.end(),
        [](const mukki::GltfMaterial& material) {
            return material.sheenColorFactor.r > 0.0f || material.sheenColorFactor.g > 0.0f ||
                   material.sheenColorFactor.b > 0.0f;
        });
    EXPECT_TRUE(hasSheen);
}

TEST(GltfLoader, LoadsNonAsciiPath)
{
    const std::filesystem::path modelsRoot = SampleModelsRoot();
    if (!std::filesystem::exists(modelsRoot))
    {
        GTEST_SKIP() << "glTF sample models submodule is not initialized";
    }

    std::filesystem::path nonAsciiGlb{};
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(modelsRoot))
    {
        if (!entry.is_regular_file() || entry.path().extension() != ".glb")
        {
            continue;
        }

        const std::string name = mukki::PathToUtf8(entry.path().filename());
        const bool hasNonAscii = std::any_of(name.begin(), name.end(), [](char character) {
            return static_cast<unsigned char>(character) > 127;
        });
        if (hasNonAscii)
        {
            nonAsciiGlb = entry.path();
            break;
        }
    }

    if (nonAsciiGlb.empty())
    {
        GTEST_SKIP() << "no non-ASCII sample model found";
    }

    EXPECT_FALSE(mukki::PathToUtf8(nonAsciiGlb).empty());

    mukki::GltfModel model{};
    EXPECT_TRUE(mukki::LoadModel(nonAsciiGlb, model));
    EXPECT_GT(model.vertexCount, 0u);
}

TEST(GltfLoader, ParsesSkinsAndAnimations)
{
    const std::filesystem::path modelPath =
        SampleModelsRoot() / "RiggedSimple/glTF/RiggedSimple.gltf";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "glTF sample models submodule is not initialized";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));

    ASSERT_FALSE(model.skins.empty());
    ASSERT_FALSE(model.animations.empty());

    // RiggedSimple's clip is anonymous; the loader assigns an indexed fallback name so the
    // empty string stays reserved as the "no clip" sentinel in the animation API.
    EXPECT_EQ(model.animations.front().name, "Clip 0");

    const mukki::GltfSkin& skin = model.skins.front();
    EXPECT_EQ(skin.joints.size(), skin.inverseBindMatrices.size());
    EXPECT_GT(skin.joints.size(), 0u);
    for (const int joint : skin.joints)
    {
        EXPECT_GE(joint, 0);
        EXPECT_LT(joint, static_cast<int>(model.nodes.size()));
    }

    const mukki::GltfAnimation& animation = model.animations.front();
    EXPECT_FALSE(animation.channels.empty());
    EXPECT_FALSE(animation.samplers.empty());
    EXPECT_GT(animation.duration, 0.0f);
    for (const mukki::GltfAnimationChannel& channel : animation.channels)
    {
        EXPECT_GE(channel.node, 0);
        EXPECT_LT(channel.node, static_cast<int>(model.nodes.size()));
        EXPECT_GE(channel.sampler, 0);
        EXPECT_LT(channel.sampler, static_cast<int>(animation.samplers.size()));
    }

    bool foundSkinned = false;
    for (const mukki::GltfPrimitive& primitive : model.primitives)
    {
        if (primitive.skinIndex < 0)
        {
            continue;
        }
        foundSkinned = true;
        for (const mukki::GltfVertex& vertex : primitive.vertices)
        {
            const unsigned weightSum = vertex.weights[0] + vertex.weights[1] +
                                       vertex.weights[2] + vertex.weights[3];
            EXPECT_GT(weightSum, 0u);
        }
    }
    EXPECT_TRUE(foundSkinned);

    // The hierarchy is retained: roots reference the scene and parents/children link.
    EXPECT_FALSE(model.rootNodes.empty());
    bool linked = false;
    for (const mukki::GltfNode& node : model.nodes)
    {
        if (node.parent >= 0 || !node.children.empty())
        {
            linked = true;
        }
    }
    EXPECT_TRUE(linked);
}

TEST(GltfLoader, KeepsTrsChannelsWhenMorphSamplersArePresent)
{
    // A morph (weights) sampler legally carries keyframe * morphTargetCount values; the loader
    // must not reject it as a count mismatch and must keep the TRS channels of the same clip.
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "mukki_gltf_loader_tests";
    std::error_code directoryError{};
    std::filesystem::create_directories(directory, directoryError);
    ASSERT_FALSE(directoryError);
    const std::filesystem::path jsonPath = directory / "mixed_animation.gltf";
    const std::filesystem::path binPath = directory / "mixed_animation.bin";

    // Buffer layout (little endian): positions (3 x vec3), indices (3 x u16), two morph target
    // position sets (3 x vec3 each), translation keys (2 x vec3), keyframe times (2 x f32) and
    // morph weights (2 keys x 2 morph targets).
    std::vector<std::uint8_t> bytes(164, 0);
    const auto putFloat = [&bytes](std::size_t offset, float value) {
        std::memcpy(bytes.data() + offset, &value, sizeof(value));
    };
    const auto putU16 = [&bytes](std::size_t offset, std::uint16_t value) {
        std::memcpy(bytes.data() + offset, &value, sizeof(value));
    };
    putFloat(0, 0.0f); putFloat(4, 0.0f); putFloat(8, 0.0f);
    putFloat(12, 1.0f); putFloat(16, 0.0f); putFloat(20, 0.0f);
    putFloat(24, 0.0f); putFloat(28, 1.0f); putFloat(32, 0.0f);
    putU16(36, 0u); putU16(38, 1u); putU16(40, 2u);
    putFloat(44, 0.1f);
    putFloat(80, 0.2f);
    putFloat(116, 0.0f); putFloat(120, 0.0f); putFloat(124, 0.0f);
    putFloat(128, 2.0f); putFloat(132, 0.0f); putFloat(136, 0.0f);
    putFloat(140, 0.0f); putFloat(144, 1.0f);
    putFloat(148, 0.0f); putFloat(152, 0.0f);
    putFloat(156, 1.0f); putFloat(160, 1.0f);
    {
        std::ofstream bin(binPath, std::ios::binary);
        ASSERT_TRUE(bin.good());
        bin.write(
            reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    }

    const std::string json = R"({
      "asset": {"version": "2.0"},
      "buffers": [{"uri": "mixed_animation.bin", "byteLength": 164}],
      "bufferViews": [
        {"buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962},
        {"buffer": 0, "byteOffset": 36, "byteLength": 6, "target": 34963},
        {"buffer": 0, "byteOffset": 44, "byteLength": 36, "target": 34962},
        {"buffer": 0, "byteOffset": 80, "byteLength": 36, "target": 34962},
        {"buffer": 0, "byteOffset": 116, "byteLength": 24},
        {"buffer": 0, "byteOffset": 140, "byteLength": 8},
        {"buffer": 0, "byteOffset": 148, "byteLength": 16}
      ],
      "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
         "min": [0.0, 0.0, 0.0], "max": [1.0, 1.0, 0.0]},
        {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"},
        {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC3"},
        {"bufferView": 3, "componentType": 5126, "count": 3, "type": "VEC3"},
        {"bufferView": 4, "componentType": 5126, "count": 2, "type": "VEC3"},
        {"bufferView": 5, "componentType": 5126, "count": 2, "type": "SCALAR"},
        {"bufferView": 6, "componentType": 5126, "count": 4, "type": "SCALAR"}
      ],
      "meshes": [{
        "primitives": [{
          "attributes": {"POSITION": 0},
          "indices": 1,
          "targets": [{"POSITION": 2}, {"POSITION": 3}]
        }]
      }],
      "nodes": [{"mesh": 0, "name": "Morphing"}],
      "scenes": [{"nodes": [0]}],
      "scene": 0,
      "animations": [{
        "name": "Mixed",
        "samplers": [
          {"input": 5, "output": 4, "interpolation": "LINEAR"},
          {"input": 5, "output": 6, "interpolation": "LINEAR"}
        ],
        "channels": [
          {"sampler": 0, "target": {"node": 0, "path": "translation"}},
          {"sampler": 1, "target": {"node": 0, "path": "weights"}}
        ]
      }]
    })";
    {
        std::ofstream jsonFile(jsonPath);
        ASSERT_TRUE(jsonFile.good());
        jsonFile << json;
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(jsonPath, model));

    std::filesystem::remove(jsonPath);
    std::filesystem::remove(binPath);

    // The clip survives with both channels: the morph sampler is valid (2 keys x 2 targets) and
    // the translation channel is intact.
    ASSERT_EQ(model.animations.size(), 1u);
    const mukki::GltfAnimation& clip = model.animations[0];
    EXPECT_EQ(clip.name, "Mixed");
    ASSERT_EQ(clip.channels.size(), 2u);
    EXPECT_EQ(clip.channels[0].path, mukki::GltfAnimationPath::Translation);
    EXPECT_EQ(clip.channels[0].sampler, 0);
    EXPECT_EQ(clip.channels[1].path, mukki::GltfAnimationPath::Weights);
    EXPECT_EQ(clip.channels[1].sampler, 1);
    EXPECT_EQ(clip.channels[1].weightCount, 2);
    ASSERT_EQ(clip.samplers.size(), 2u);
    EXPECT_EQ(clip.samplers[0].times.size(), 2u);
    EXPECT_EQ(clip.samplers[0].values.size(), 2u);
    EXPECT_EQ(clip.samplers[1].times.size(), 2u);
    ASSERT_EQ(clip.samplers[1].weights.size(), 4u);
    EXPECT_FLOAT_EQ(clip.samplers[1].weights[2], 1.0f);
    EXPECT_FLOAT_EQ(clip.samplers[1].weights[3], 1.0f);
    EXPECT_FLOAT_EQ(clip.duration, 1.0f);
}

TEST(GltfLoader, MorphClipsParseWithWeightSamplers)
{
    const std::filesystem::path modelPath =
        SampleModelsRoot() / "AnimatedMorphCube/glTF/AnimatedMorphCube.gltf";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "glTF sample models submodule is not initialized";
    }

    // The cube morphs between two states: 127 keys driving 2 morph targets per key (254 scalar
    // outputs). The clip must parse with its weights channel and the target deltas must load.
    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));

    ASSERT_EQ(model.animations.size(), 1u);
    const mukki::GltfAnimation& clip = model.animations[0];
    ASSERT_EQ(clip.channels.size(), 1u);
    EXPECT_EQ(clip.channels[0].path, mukki::GltfAnimationPath::Weights);
    EXPECT_EQ(clip.channels[0].weightCount, 2);
    ASSERT_EQ(clip.samplers.size(), 1u);
    EXPECT_EQ(clip.samplers[0].times.size(), 127u);
    EXPECT_EQ(clip.samplers[0].weights.size(), 254u);

    ASSERT_FALSE(model.primitives.empty());
    const mukki::GltfPrimitive& primitive = model.primitives[0];
    ASSERT_EQ(primitive.morphTargets.size(), 2u);
    for (const mukki::GltfMorphTarget& target : primitive.morphTargets)
    {
        EXPECT_EQ(target.positionDeltas.size(), primitive.vertices.size());
        EXPECT_EQ(target.normalDeltas.size(), primitive.vertices.size());
    }
    // The cube authors explicit zero defaults.
    ASSERT_EQ(primitive.defaultWeights.size(), 2u);
    EXPECT_FLOAT_EQ(primitive.defaultWeights[0], 0.0f);
    EXPECT_FLOAT_EQ(primitive.defaultWeights[1], 0.0f);
    EXPECT_GT(model.vertexCount, 0u);
}

TEST(GltfLoader, LoadsDracoCompressedBoomBox)
{
    const std::filesystem::path modelPath =
        SampleModelsRoot() / "BoomBox/glTF-Draco/BoomBox.gltf";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "glTF sample models submodule is not initialized";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));
    EXPECT_GT(model.vertexCount, 3000u);
    EXPECT_GT(model.triangleCount, 5000u);
    ASSERT_FALSE(model.materials.empty());
    const glm::vec3 size = model.maxBounds - model.minBounds;
    EXPECT_GT(size.x, 0.0f);
    EXPECT_GT(size.y, 0.0f);
    EXPECT_GT(size.z, 0.0f);

    // The Draco stream decodes to the same mesh as the uncompressed sample.
    const std::filesystem::path plainPath =
        SampleModelsRoot() / "BoomBox/glTF/BoomBox.gltf";
    if (std::filesystem::exists(plainPath))
    {
        mukki::GltfModel plain{};
        ASSERT_TRUE(mukki::LoadModel(plainPath, plain));
        EXPECT_EQ(model.vertexCount, plain.vertexCount);
        EXPECT_EQ(model.triangleCount, plain.triangleCount);
    }
}

TEST(GltfLoader, LoadsMeshoptCompressedBrainStem)
{
    const std::filesystem::path modelPath =
        SampleModelsRoot() / "BrainStem/glTF-Meshopt/BrainStem.gltf";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "glTF sample models submodule is not initialized";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));
    EXPECT_GT(model.vertexCount, 10000u);
    EXPECT_GT(model.triangleCount, 10000u);
    ASSERT_FALSE(model.materials.empty());
    // Decoded quantized geometry keeps finite, non-degenerate bounds.
    const glm::vec3 size = model.maxBounds - model.minBounds;
    EXPECT_GT(size.x, 0.0f);
    EXPECT_GT(size.y, 0.0f);
    EXPECT_GT(size.z, 0.0f);
}

TEST(GltfLoader, LoadsQuantizedDuckWithTextureTransform)
{
    const std::filesystem::path modelPath =
        SampleModelsRoot() / "Duck/glTF-Quantized/Duck.gltf";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "glTF sample models submodule is not initialized";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));
    EXPECT_GT(model.vertexCount, 1000u);
    EXPECT_GT(model.triangleCount, 1000u);
    ASSERT_FALSE(model.materials.empty());
    // KHR_mesh_quantization stores positions as normalized bytes; the decoded bounds must be the
    // scaled [-1, 1] range of the normalized accessor rather than raw integer values.
    const glm::vec3 size = model.maxBounds - model.minBounds;
    EXPECT_LT(size.x, 100.0f);
    EXPECT_GT(size.x, 0.1f);
    // KHR_texture_transform on the base color texture.
    const mukki::GltfTextureTransform& transform = model.materials[0].baseColorTransform;
    EXPECT_NEAR(transform.offset.x, 0.026409f, 1.0e-4f);
    EXPECT_NEAR(transform.offset.y, 0.019963f, 1.0e-4f);
    EXPECT_NEAR(transform.scale.x, 0.000233684f, 1.0e-6f);
    EXPECT_NEAR(transform.scale.y, 0.000234450f, 1.0e-6f);
}

TEST(GltfLoader, ParsesTextureTransformMaterials)
{
    const std::filesystem::path modelPath =
        SampleModelsRoot() / "TextureTransformTest/glTF/TextureTransformTest.gltf";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "glTF sample models submodule is not initialized";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(modelPath, model));
    ASSERT_GE(model.materials.size(), 6u);
    EXPECT_NEAR(model.materials[0].baseColorTransform.offset.x, 0.5f, 1.0e-4f);
    EXPECT_NEAR(model.materials[0].baseColorTransform.offset.y, 0.0f, 1.0e-4f);
    EXPECT_NEAR(model.materials[3].baseColorTransform.rotation, 0.39269908f, 1.0e-4f);
    EXPECT_NEAR(model.materials[4].baseColorTransform.scale.x, 1.5f, 1.0e-4f);
    const mukki::GltfTextureTransform& all = model.materials[5].baseColorTransform;
    EXPECT_NEAR(all.offset.x, -0.2f, 1.0e-4f);
    EXPECT_NEAR(all.offset.y, -0.1f, 1.0e-4f);
    EXPECT_NEAR(all.rotation, 0.3f, 1.0e-4f);
    EXPECT_NEAR(all.scale.x, 1.5f, 1.0e-4f);
    EXPECT_NEAR(all.scale.y, 1.5f, 1.0e-4f);
}

// Writes a two-node glTF: a translated "Container" parent with a mesh child "Keep" and a mesh
// sibling "Drop". Returns the .gltf path.
std::filesystem::path WriteFilterTestGltf(const std::filesystem::path& directory)
{
    std::error_code createError{};
    std::filesystem::create_directories(directory, createError);
    const std::filesystem::path gltfPath = directory / "filter.gltf";
    const std::filesystem::path binPath = directory / "filter.bin";

    // One triangle per mesh (position only), then their index lists.
    std::vector<float> floats{};
    for (int mesh = 0; mesh < 2; ++mesh)
    {
        const float offset = static_cast<float>(mesh) * 10.0f;
        floats.insert(floats.end(), {
            offset, 0.0f, 0.0f,
            offset + 1.0f, 0.0f, 0.0f,
            offset, 0.0f, 1.0f});
    }
    const std::size_t floatBytes = floats.size() * sizeof(float);
    const std::uint32_t indices[6] = {0u, 1u, 2u, 0u, 1u, 2u};
    std::vector<std::byte> bin(floatBytes + sizeof(indices));
    std::memcpy(bin.data(), floats.data(), floatBytes);
    std::memcpy(bin.data() + floatBytes, indices, sizeof(indices));
    {
        std::ofstream stream{binPath, std::ios::binary | std::ios::trunc};
        stream.write(reinterpret_cast<const char*>(bin.data()), static_cast<std::streamsize>(bin.size()));
    }

    const std::string json =
        std::string{"{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"} +
        "\"scenes\":[{\"nodes\":[0]}]," +
        // The container carries a translation the kept child must inherit.
        "\"nodes\":[{\"name\":\"Container\",\"translation\":[5,6,7],\"children\":[1,2]}," +
        "{\"name\":\"Keep\",\"mesh\":0},{\"name\":\"Drop\",\"mesh\":1}]," +
        "\"meshes\":[" +
        "{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":3}]}," +
        "{\"primitives\":[{\"attributes\":{\"POSITION\":1},\"indices\":3}]}]," +
        "\"bufferViews\":[" +
        "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36}," +
        "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":36}," +
        "{\"buffer\":0,\"byteOffset\":" + std::to_string(floatBytes) + ",\"byteLength\":24}]," +
        "\"accessors\":[" +
        "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"}," +
        "{\"bufferView\":1,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"}," +
        "{\"bufferView\":2,\"componentType\":5125,\"count\":6,\"type\":\"SCALAR\"}," +
        "{\"bufferView\":2,\"componentType\":5125,\"count\":3,\"type\":\"SCALAR\"}]," +
        "\"buffers\":[{\"uri\":\"filter.bin\",\"byteLength\":" + std::to_string(bin.size()) + "}]}";

    std::ofstream stream{gltfPath, std::ios::trunc};
    stream << json;
    return gltfPath;
}

TEST(GltfLoader, NodeFilterKeepsSubtreesAndPrunesPrimitives)
{
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "mukki_gltf_filter_test";
    const std::filesystem::path gltfPath = WriteFilterTestGltf(directory);

    mukki::GltfLoadOptions options{};
    options.nodeFilter = {"Keep"};
    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(gltfPath, model, options));

    // Only the kept child survives (the container is dropped, but its transform is baked in).
    ASSERT_EQ(model.nodes.size(), 1u);
    EXPECT_EQ(model.nodes[0].name, "Keep");
    EXPECT_EQ(model.nodes[0].parent, -1);
    ASSERT_EQ(model.rootNodes.size(), 1u);
    EXPECT_EQ(model.rootNodes[0], 0);
    EXPECT_EQ(model.nodes[0].meshIndex, 0);
    EXPECT_FLOAT_EQ(model.nodes[0].worldTransform[3].x, 5.0f);
    EXPECT_FLOAT_EQ(model.nodes[0].worldTransform[3].y, 6.0f);
    EXPECT_FLOAT_EQ(model.nodes[0].worldTransform[3].z, 7.0f);

    // The dropped sibling's primitive is removed and the mesh list remapped.
    ASSERT_EQ(model.primitives.size(), 1u);
    ASSERT_EQ(model.meshPrimitives.size(), 2u);
    EXPECT_EQ(model.meshPrimitives[1].size(), 0u);
    EXPECT_EQ(model.vertexCount, 3u);
    EXPECT_EQ(model.triangleCount, 1u);

    // The bounds follow the kept geometry (translated by the dropped container).
    EXPECT_FLOAT_EQ(model.minBounds.x, 5.0f);
    EXPECT_FLOAT_EQ(model.maxBounds.x, 6.0f);

    std::error_code removeError{};
    std::filesystem::remove_all(directory, removeError);
}

TEST(GltfLoader, MergeStaticPrimitivesCollapsesNodes)
{
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "mukki_gltf_merge_test";
    const std::filesystem::path gltfPath = WriteFilterTestGltf(directory);

    mukki::GltfLoadOptions options{};
    options.mergeStaticPrimitives = true;
    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(gltfPath, model, options));

    // Both triangles share the default material, so they merge into one primitive under one
    // identity node with the container translation baked into the vertices.
    ASSERT_EQ(model.primitives.size(), 1u);
    ASSERT_EQ(model.nodes.size(), 1u);
    EXPECT_EQ(model.nodes[0].meshIndex, 0);
    ASSERT_EQ(model.meshPrimitives.size(), 1u);
    EXPECT_EQ(model.meshPrimitives[0].size(), 1u);
    EXPECT_EQ(model.vertexCount, 6u);
    EXPECT_EQ(model.triangleCount, 2u);
    EXPECT_FLOAT_EQ(model.minBounds.x, 5.0f);
    // The dropped sibling mesh sits at x = 10..11 in the container's space, so 15..16 world.
    EXPECT_FLOAT_EQ(model.maxBounds.x, 16.0f);
    EXPECT_FLOAT_EQ(model.maxBounds.y, 6.0f);
    EXPECT_FLOAT_EQ(model.maxBounds.z, 8.0f);

    std::error_code removeError{};
    std::filesystem::remove_all(directory, removeError);
}

TEST(GltfLoader, NodeFilterKeepingNothingFails)
{
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "mukki_gltf_filter_test_empty";
    const std::filesystem::path gltfPath = WriteFilterTestGltf(directory);

    mukki::GltfLoadOptions options{};
    options.nodeFilter = {"DoesNotExist"};
    mukki::GltfModel model{};
    EXPECT_FALSE(mukki::LoadModel(gltfPath, model, options));

    std::error_code removeError{};
    std::filesystem::remove_all(directory, removeError);
}

// Writes a one-triangle mesh on a node that carries EXT_mesh_gpu_instancing with `instanceCount`
// translations spaced `stride` apart along X. Returns the .gltf path.
std::filesystem::path WriteInstancingTestGltf(
    const std::filesystem::path& directory,
    std::size_t instanceCount,
    float stride)
{
    std::error_code createError{};
    std::filesystem::create_directories(directory, createError);
    const std::filesystem::path gltfPath = directory / "instancing.gltf";
    const std::filesystem::path binPath = directory / "instancing.bin";

    const std::size_t positionBytes = 3u * 3u * sizeof(float);
    const std::size_t indexBytes = 3u * sizeof(std::uint32_t);
    const std::size_t translationBytes = instanceCount * 3u * sizeof(float);
    std::vector<std::byte> bin(positionBytes + indexBytes + translationBytes);
    const float positions[9] = {
        0.0f, 0.0f, 0.0f,
        1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f};
    std::memcpy(bin.data(), positions, positionBytes);
    const std::uint32_t indices[3] = {0u, 1u, 2u};
    std::memcpy(bin.data() + positionBytes, indices, indexBytes);
    std::vector<float> translations(instanceCount * 3u, 0.0f);
    for (std::size_t index = 0; index < instanceCount; ++index)
    {
        translations[index * 3u] = static_cast<float>(index) * stride;
    }
    std::memcpy(bin.data() + positionBytes + indexBytes, translations.data(), translationBytes);
    {
        std::ofstream stream{binPath, std::ios::binary | std::ios::trunc};
        stream.write(
            reinterpret_cast<const char*>(bin.data()),
            static_cast<std::streamsize>(bin.size()));
    }

    const std::string json =
        std::string{"{\"asset\":{\"version\":\"2.0\"},\"extensionsUsed\":[\"EXT_mesh_gpu_instancing\"],"} +
        "\"scene\":0,\"scenes\":[{\"nodes\":[0]}]," +
        "\"nodes\":[{\"name\":\"Scatter\",\"mesh\":0,\"extensions\":{" +
        "\"EXT_mesh_gpu_instancing\":{\"attributes\":{\"TRANSLATION\":2}}}}]," +
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1}]}]," +
        "\"bufferViews\":[" +
        "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":" + std::to_string(positionBytes) + "}," +
        "{\"buffer\":0,\"byteOffset\":" + std::to_string(positionBytes) + ",\"byteLength\":" +
        std::to_string(indexBytes) + "}," +
        "{\"buffer\":0,\"byteOffset\":" + std::to_string(positionBytes + indexBytes) +
        ",\"byteLength\":" + std::to_string(translationBytes) + "}]," +
        "\"accessors\":[" +
        "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"}," +
        "{\"bufferView\":1,\"componentType\":5125,\"count\":3,\"type\":\"SCALAR\"}," +
        "{\"bufferView\":2,\"componentType\":5126,\"count\":" + std::to_string(instanceCount) +
        ",\"type\":\"VEC3\"}]," +
        "\"buffers\":[{\"uri\":\"instancing.bin\",\"byteLength\":" + std::to_string(bin.size()) + "}]}";

    std::ofstream stream{gltfPath, std::ios::trunc};
    stream << json;
    return gltfPath;
}

TEST(GltfLoader, ExpandsSparseMeshInstancingIntoNodes)
{
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "mukki_gltf_instancing_sparse_test";
    const std::filesystem::path gltfPath = WriteInstancingTestGltf(directory, 3u, 10.0f);

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(gltfPath, model));

    // Below the dense threshold every instance becomes its own node; the source node is emptied.
    ASSERT_EQ(model.nodes.size(), 4u);
    EXPECT_EQ(model.nodes[0].meshIndex, -1);
    EXPECT_EQ(model.nodes[1].meshIndex, 0);
    EXPECT_FLOAT_EQ(model.nodes[1].worldTransform[3].x, 0.0f);
    EXPECT_FLOAT_EQ(model.nodes[2].worldTransform[3].x, 10.0f);
    EXPECT_FLOAT_EQ(model.nodes[3].worldTransform[3].x, 20.0f);
    // The clones share the source primitive, so the mesh counts stay at one triangle.
    EXPECT_EQ(model.triangleCount, 1u);
    EXPECT_FLOAT_EQ(model.minBounds.x, 0.0f);
    EXPECT_FLOAT_EQ(model.maxBounds.x, 21.0f);

    std::error_code removeError{};
    std::filesystem::remove_all(directory, removeError);
}

TEST(GltfLoader, BakesDenseMeshInstancingIntoMergedPrimitive)
{
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "mukki_gltf_instancing_dense_test";
    const std::filesystem::path gltfPath = WriteInstancingTestGltf(directory, 128u, 2.0f);

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(gltfPath, model));

    // Dense scatter bakes into one world-space merged mesh under the original node.
    ASSERT_EQ(model.nodes.size(), 1u);
    EXPECT_GE(model.nodes[0].meshIndex, 0);
    EXPECT_EQ(model.triangleCount, 128u);
    EXPECT_FLOAT_EQ(model.minBounds.x, 0.0f);
    EXPECT_FLOAT_EQ(model.maxBounds.x, 127.0f * 2.0f + 1.0f);

    std::error_code removeError{};
    std::filesystem::remove_all(directory, removeError);
}

TEST(GltfLoader, KeepsGlTFUvConvention)
{
    // glTF UVs have a top-left origin. assimp flips V to its OpenGL (bottom-left) convention on
    // import, so the assimp backend flips it back for the engine's glTF-style texture sampling
    // (the tinygltf backend already keeps the glTF convention).
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "mukki_gltf_uv_test";
    std::error_code directoryError{};
    std::filesystem::create_directories(directory, directoryError);
    ASSERT_FALSE(directoryError);
    const std::filesystem::path binPath = directory / "uv.bin";
    const std::filesystem::path jsonPath = directory / "uv.gltf";

    // Positions (3 x vec3 = 36 bytes), UVs (3 x vec2 = 24 bytes), indices (3 x u16 = 6 bytes).
    std::vector<std::uint8_t> bytes(66, 0);
    const auto putFloat = [&bytes](std::size_t offset, float value) {
        std::memcpy(bytes.data() + offset, &value, sizeof(value));
    };
    const auto putU16 = [&bytes](std::size_t offset, std::uint16_t value) {
        std::memcpy(bytes.data() + offset, &value, sizeof(value));
    };
    putFloat(0, 0.0f); putFloat(4, 0.0f); putFloat(8, 0.0f);
    putFloat(12, 1.0f); putFloat(16, 0.0f); putFloat(20, 0.0f);
    putFloat(24, 0.0f); putFloat(28, 1.0f); putFloat(32, 0.0f);
    putFloat(36, 0.0f); putFloat(40, 0.25f);
    putFloat(44, 1.0f); putFloat(48, 0.5f);
    putFloat(52, 0.0f); putFloat(56, 0.75f);
    putU16(60, 0u); putU16(62, 1u); putU16(64, 2u);
    {
        std::ofstream bin(binPath, std::ios::binary);
        ASSERT_TRUE(bin.good());
        bin.write(
            reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    }

    const std::string json = R"({
      "asset": {"version": "2.0"},
      "buffers": [{"uri": "uv.bin", "byteLength": 66}],
      "bufferViews": [
        {"buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962},
        {"buffer": 0, "byteOffset": 36, "byteLength": 24, "target": 34962},
        {"buffer": 0, "byteOffset": 60, "byteLength": 6, "target": 34963}
      ],
      "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
         "min": [0.0, 0.0, 0.0], "max": [1.0, 1.0, 0.0]},
        {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC2"},
        {"bufferView": 2, "componentType": 5123, "count": 3, "type": "SCALAR"}
      ],
      "meshes": [{
        "primitives": [{
          "attributes": {"POSITION": 0, "TEXCOORD_0": 1},
          "indices": 2
        }]
      }],
      "nodes": [{"mesh": 0}],
      "scenes": [{"nodes": [0]}],
      "scene": 0
    })";
    {
        std::ofstream jsonFile(jsonPath);
        ASSERT_TRUE(jsonFile.good());
        jsonFile << json;
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(jsonPath, model));
    std::error_code removeError{};
    std::filesystem::remove_all(directory, removeError);

    ASSERT_EQ(model.primitives.size(), 1u);
    const mukki::GltfPrimitive& primitive = model.primitives[0];
    ASSERT_EQ(primitive.vertices.size(), 3u);
    for (const mukki::GltfVertex& vertex : primitive.vertices)
    {
        // Authored UVs are (0,0.25), (1,0.5), (0,0.75) in glTF's top-left convention and must
        // survive the assimp round trip unchanged.
        if (vertex.position.x > 0.5f)
        {
            EXPECT_FLOAT_EQ(vertex.uv.x, 1.0f);
            EXPECT_FLOAT_EQ(vertex.uv.y, 0.5f);
        }
        else if (vertex.position.y > 0.5f)
        {
            EXPECT_FLOAT_EQ(vertex.uv.x, 0.0f);
            EXPECT_FLOAT_EQ(vertex.uv.y, 0.75f);
        }
        else
        {
            EXPECT_FLOAT_EQ(vertex.uv.x, 0.0f);
            EXPECT_FLOAT_EQ(vertex.uv.y, 0.25f);
        }
    }
}

TEST(GltfLoader, ResolvesLegacyDiffuseTexture)
{
    // FBX/OBJ materials store their colour map in the legacy diffuse slot; the loader must map it
    // to the glTF base colour texture.
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "mukki_obj_texture_test";
    std::error_code directoryError{};
    std::filesystem::create_directories(directory, directoryError);
    ASSERT_FALSE(directoryError);
    const std::filesystem::path objPath = directory / "quad.obj";
    const std::filesystem::path mtlPath = directory / "quad.mtl";
    const std::filesystem::path bmpPath = directory / "quad.bmp";

    // Minimal 1x1 24-bit BMP.
    std::vector<std::uint8_t> bmp(58, 0);
    bmp[0] = 'B';
    bmp[1] = 'M';
    const auto putU32 = [&bmp](std::size_t offset, std::uint32_t value) {
        std::memcpy(bmp.data() + offset, &value, sizeof(value));
    };
    const auto putBmpU16 = [&bmp](std::size_t offset, std::uint16_t value) {
        std::memcpy(bmp.data() + offset, &value, sizeof(value));
    };
    putU32(2, 58u);
    putU32(10, 54u);
    putU32(14, 40u);
    putU32(18, 1u);
    putU32(22, 1u);
    putBmpU16(26, 1u);
    putBmpU16(28, 24u);
    putU32(34, 4u);
    bmp[54] = 0x40;
    bmp[55] = 0x80;
    bmp[56] = 0xC0;
    {
        std::ofstream bmpFile(bmpPath, std::ios::binary);
        ASSERT_TRUE(bmpFile.good());
        bmpFile.write(
            reinterpret_cast<const char*>(bmp.data()),
            static_cast<std::streamsize>(bmp.size()));
    }
    {
        std::ofstream mtlFile(mtlPath);
        ASSERT_TRUE(mtlFile.good());
        mtlFile << "newmtl TestMat\nKd 0.8 0.8 0.8\nmap_Kd quad.bmp\n";
    }
    {
        std::ofstream objFile(objPath);
        ASSERT_TRUE(objFile.good());
        objFile << "mtllib quad.mtl\n"
                   "v 0 0 0\n"
                   "v 1 0 0\n"
                   "v 0 1 0\n"
                   "vt 0 0.25\n"
                   "vt 1 0.75\n"
                   "vt 0 0.5\n"
                   "vn 0 0 1\n"
                   "usemtl TestMat\n"
                   "f 1/1/1 2/2/1 3/3/1\n";
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(objPath, model));
    std::error_code removeError{};
    std::filesystem::remove_all(directory, removeError);

    ASSERT_EQ(model.primitives.size(), 1u);
    const int materialIndex = model.primitives[0].materialIndex;
    ASSERT_GE(materialIndex, 0);
    ASSERT_LT(materialIndex, static_cast<int>(model.materials.size()));
    const int textureIndex = model.materials[static_cast<std::size_t>(materialIndex)].baseColorTexture;
    ASSERT_GE(textureIndex, 0);
    ASSERT_LT(textureIndex, static_cast<int>(model.textures.size()));
    const int imageIndex = model.textures[static_cast<std::size_t>(textureIndex)].imageIndex;
    ASSERT_GE(imageIndex, 0);
    ASSERT_LT(imageIndex, static_cast<int>(model.images.size()));
    EXPECT_EQ(model.images[static_cast<std::size_t>(imageIndex)].width, 1u);
    EXPECT_EQ(model.images[static_cast<std::size_t>(imageIndex)].height, 1u);

    // OBJ UVs are authored bottom-left, so they are flipped to the engine's top-left convention.
    ASSERT_EQ(model.primitives.size(), 1u);
    for (const mukki::GltfVertex& vertex : model.primitives[0].vertices)
    {
        if (vertex.position.x > 0.5f)
        {
            EXPECT_FLOAT_EQ(vertex.uv.x, 1.0f);
            EXPECT_FLOAT_EQ(vertex.uv.y, 0.25f);
        }
        else if (vertex.position.y > 0.5f)
        {
            EXPECT_FLOAT_EQ(vertex.uv.x, 0.0f);
            EXPECT_FLOAT_EQ(vertex.uv.y, 0.5f);
        }
        else
        {
            EXPECT_FLOAT_EQ(vertex.uv.x, 0.0f);
            EXPECT_FLOAT_EQ(vertex.uv.y, 0.75f);
        }
    }
}

// Writes the shared one-triangle buffer used by the synthetic extension tests: 3 float3 positions
// followed by 3 uint32 indices (48 bytes).
void WriteMinimalTriangleBin(const std::filesystem::path& directory)
{
    std::error_code createError{};
    std::filesystem::create_directories(directory, createError);
    const std::filesystem::path binPath = directory / "minimal.bin";
    std::ofstream stream{binPath, std::ios::binary | std::ios::trunc};
    const float positions[9] = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    const std::uint32_t indices[3] = {0u, 1u, 2u};
    stream.write(reinterpret_cast<const char*>(positions), sizeof(positions));
    stream.write(reinterpret_cast<const char*>(indices), sizeof(indices));
}

// The shared geometry arrays for the synthetic single-triangle glTF documents below.
const char* kMinimalGeometryJson =
    R"("buffers":[{"uri":"minimal.bin","byteLength":48}],
       "bufferViews":[
         {"buffer":0,"byteOffset":0,"byteLength":36},
         {"buffer":0,"byteOffset":36,"byteLength":12}],
       "accessors":[
         {"bufferView":0,"componentType":5126,"count":3,"type":"VEC3",
          "min":[0.0,0.0,0.0],"max":[1.0,0.0,1.0]},
         {"bufferView":1,"componentType":5125,"count":3,"type":"SCALAR"}]
    )";

TEST(GltfLoader, ConvertsPbrSpecularGlossinessMaterials)
{
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "mukki_gltf_specgloss_test";
    WriteMinimalTriangleBin(directory);
    const std::filesystem::path gltfPath = directory / "specgloss.gltf";
    const std::string json =
        std::string{"{\"asset\":{\"version\":\"2.0\"},"} +
        "\"extensionsUsed\":[\"KHR_materials_pbrSpecularGlossiness\"]," +
        kMinimalGeometryJson + "," +
        R"("materials":[{"pbrMetallicRoughness":{"metallicFactor":1.0,"roughnessFactor":0.2},
          "extensions":{"KHR_materials_pbrSpecularGlossiness":{
            "diffuseFactor":[0.8,0.6,0.4,0.9],
            "specularFactor":[0.5,0.25,0.1],
            "glossinessFactor":0.25}}}],
          "meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]}],
          "nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0})";
    {
        std::ofstream stream{gltfPath, std::ios::trunc};
        stream << json;
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(gltfPath, model));
    ASSERT_EQ(model.materials.size(), 1u);
    const mukki::GltfMaterial& material = model.materials[0];
    EXPECT_TRUE(material.specularGlossiness);
    EXPECT_FLOAT_EQ(material.baseColorFactor.r, 0.8f);
    EXPECT_FLOAT_EQ(material.baseColorFactor.g, 0.6f);
    EXPECT_FLOAT_EQ(material.baseColorFactor.b, 0.4f);
    EXPECT_FLOAT_EQ(material.baseColorFactor.a, 0.9f);
    EXPECT_FLOAT_EQ(material.metallicFactor, 0.0f);
    EXPECT_FLOAT_EQ(material.roughnessFactor, 0.75f);
    // The specular color is pre-divided by the ior-1.5 dielectric F0 (0.04) so the G-buffer
    // recovers the authored F0.
    EXPECT_FLOAT_EQ(material.specularFactor, 1.0f);
    EXPECT_NEAR(material.specularColorFactor.r, 12.5f, 1.0e-3f);
    EXPECT_NEAR(material.specularColorFactor.g, 6.25f, 1.0e-3f);
    EXPECT_NEAR(material.specularColorFactor.b, 2.5f, 1.0e-3f);
    EXPECT_EQ(material.metallicRoughnessTexture, -1);
    EXPECT_EQ(material.baseColorTexture, -1);

    std::error_code removeError{};
    std::filesystem::remove_all(directory, removeError);
}

TEST(GltfLoader, DerivesRoughnessTextureFromSpecularGlossiness)
{
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "mukki_gltf_specgloss_texture_test";
    WriteMinimalTriangleBin(directory);
    const std::filesystem::path gltfPath = directory / "specgloss_textured.gltf";
    // 1x1 RGBA PNG with pixel (0x30, 0x20, 0x10, 0x80): glossiness 0x80 in alpha.
    const std::string pngUri =
        "data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGMwUBBoAAABxQDhJHXPcAAAAABJRU5ErkJggg==";
    const std::string json =
        std::string{"{\"asset\":{\"version\":\"2.0\"},"} +
        "\"extensionsUsed\":[\"KHR_materials_pbrSpecularGlossiness\",\"KHR_texture_transform\"]," +
        kMinimalGeometryJson + "," +
        "\"images\":[{\"uri\":\"" + pngUri + "\"}]," +
        "\"textures\":[{\"source\":0}]," +
        R"("materials":[{"extensions":{"KHR_materials_pbrSpecularGlossiness":{
            "diffuseTexture":{"index":0,"extensions":{"KHR_texture_transform":{
              "offset":[0.1,0.2],"scale":[2.0,3.0]}}},
            "specularFactor":[0.2,0.2,0.2],
            "glossinessFactor":0.5,
            "specularGlossinessTexture":{"index":0,"extensions":{"KHR_texture_transform":{
              "offset":[0.3,0.4],"rotation":0.5,"scale":[4.0,5.0]}}}}}}],
          "meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]}],
          "nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0})";
    {
        std::ofstream stream{gltfPath, std::ios::trunc};
        stream << json;
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(gltfPath, model));
    ASSERT_EQ(model.materials.size(), 1u);
    const mukki::GltfMaterial& material = model.materials[0];
    EXPECT_TRUE(material.specularGlossiness);
    EXPECT_EQ(material.baseColorTexture, 0);
    EXPECT_EQ(material.specularColorTexture, 0);
    EXPECT_NEAR(material.baseColorTransform.offset.x, 0.1f, 1.0e-4f);
    EXPECT_NEAR(material.baseColorTransform.offset.y, 0.2f, 1.0e-4f);
    EXPECT_NEAR(material.baseColorTransform.scale.x, 2.0f, 1.0e-4f);
    EXPECT_NEAR(material.baseColorTransform.scale.y, 3.0f, 1.0e-4f);
    EXPECT_NEAR(material.specularColorTransform.offset.x, 0.3f, 1.0e-4f);
    EXPECT_NEAR(material.specularColorTransform.offset.y, 0.4f, 1.0e-4f);
    EXPECT_NEAR(material.specularColorTransform.rotation, 0.5f, 1.0e-4f);
    EXPECT_NEAR(material.specularColorTransform.scale.x, 4.0f, 1.0e-4f);
    EXPECT_NEAR(material.specularColorTransform.scale.y, 5.0f, 1.0e-4f);

    // The derived roughness/metalness texture is appended after the authored texture.
    ASSERT_EQ(model.images.size(), 2u);
    ASSERT_EQ(model.textures.size(), 2u);
    EXPECT_EQ(model.materials[0].metallicRoughnessTexture, 1);
    EXPECT_NEAR(material.metallicRoughnessTransform.offset.x, 0.3f, 1.0e-4f);
    EXPECT_NEAR(material.metallicRoughnessTransform.rotation, 0.5f, 1.0e-4f);
    const int derivedImageIndex = model.textures[1].imageIndex;
    ASSERT_GE(derivedImageIndex, 0);
    ASSERT_LT(derivedImageIndex, static_cast<int>(model.images.size()));
    const mukki::GltfImage& derived = model.images[static_cast<std::size_t>(derivedImageIndex)];
    ASSERT_EQ(derived.width, 1u);
    ASSERT_EQ(derived.height, 1u);
    ASSERT_EQ(derived.pixels.size(), 4u);
    // Roughness = 1 - glossiness (0xFF - 0x80 = 0x7F), metalness = 0.
    EXPECT_EQ(derived.pixels[0], 0u);
    EXPECT_EQ(derived.pixels[1], 127u);
    EXPECT_EQ(derived.pixels[2], 0u);
    EXPECT_EQ(derived.pixels[3], 255u);
    // The original specular color image is left intact for specularColorTexture sampling.
    const mukki::GltfImage& original = model.images[0];
    ASSERT_EQ(original.pixels.size(), 4u);
    EXPECT_EQ(original.pixels[0], 0x30u);
    EXPECT_EQ(original.pixels[1], 0x20u);
    EXPECT_EQ(original.pixels[2], 0x10u);
    EXPECT_EQ(original.pixels[3], 0x80u);

    std::error_code removeError{};
    std::filesystem::remove_all(directory, removeError);
}

TEST(GltfLoader, ParsesPunctualLights)
{
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "mukki_gltf_lights_test";
    WriteMinimalTriangleBin(directory);
    const std::filesystem::path gltfPath = directory / "lights.gltf";
    const std::string json =
        std::string{"{\"asset\":{\"version\":\"2.0\"},"} +
        "\"extensionsUsed\":[\"KHR_lights_punctual\"]," +
        kMinimalGeometryJson + "," +
        R"("extensions":{"KHR_lights_punctual":{"lights":[
            {"type":"directional","intensity":0.0,"name":"Sun"},
            {"type":"point","color":[10.0,2.0,3.0],"intensity":2.5,"range":7.5,"name":"Bulb"},
            {"type":"spot","color":[1.0,0.5,0.25],"intensity":1.0,"range":12.0,
             "spot":{"innerConeAngle":0.2,"outerConeAngle":0.6},"name":"Spot"}]}},
          "meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],
          "nodes":[
            {"name":"SunNode","translation":[1.0,2.0,3.0],
             "rotation":[0.0,0.70710678,0.0,0.70710678],
             "extensions":{"KHR_lights_punctual":{"light":0}}},
            {"name":"BulbNode","translation":[4.0,5.0,6.0],"scale":[2.0,2.0,2.0],
             "extensions":{"KHR_lights_punctual":{"light":1}}},
            {"name":"SpotNode","mesh":0,"translation":[-1.0,-2.0,-3.0],
             "extensions":{"KHR_lights_punctual":{"light":2}}}],
          "scenes":[{"nodes":[0,1,2]}],"scene":0})";
    {
        std::ofstream stream{gltfPath, std::ios::trunc};
        stream << json;
    }

    mukki::GltfModel model{};
    ASSERT_TRUE(mukki::LoadModel(gltfPath, model));
    ASSERT_EQ(model.lights.size(), 3u);

    const mukki::GltfLight& sun = model.lights[0];
    EXPECT_EQ(sun.type, mukki::GltfLightType::Directional);
    EXPECT_EQ(sun.name, "Sun");
    EXPECT_NEAR(sun.position.x, 1.0f, 1.0e-4f);
    EXPECT_NEAR(sun.position.y, 2.0f, 1.0e-4f);
    EXPECT_NEAR(sun.position.z, 3.0f, 1.0e-4f);
    // A +90 degree Y rotation turns the local -Z light direction toward -X.
    EXPECT_NEAR(sun.direction.x, -1.0f, 1.0e-4f);
    EXPECT_NEAR(sun.direction.y, 0.0f, 1.0e-4f);
    EXPECT_NEAR(sun.direction.z, 0.0f, 1.0e-4f);
    EXPECT_FLOAT_EQ(sun.intensity, 0.0f);
    EXPECT_FLOAT_EQ(sun.color.r, 1.0f);

    const mukki::GltfLight& bulb = model.lights[1];
    EXPECT_EQ(bulb.type, mukki::GltfLightType::Point);
    EXPECT_EQ(bulb.name, "Bulb");
    EXPECT_NEAR(bulb.position.x, 4.0f, 1.0e-4f);
    EXPECT_NEAR(bulb.position.y, 5.0f, 1.0e-4f);
    EXPECT_NEAR(bulb.position.z, 6.0f, 1.0e-4f);
    EXPECT_FLOAT_EQ(bulb.color.r, 10.0f);
    EXPECT_FLOAT_EQ(bulb.color.g, 2.0f);
    EXPECT_FLOAT_EQ(bulb.color.b, 3.0f);
    EXPECT_FLOAT_EQ(bulb.intensity, 2.5f);
    // The node's 2x scale scales the influence range.
    EXPECT_FLOAT_EQ(bulb.range, 15.0f);

    const mukki::GltfLight& spot = model.lights[2];
    EXPECT_EQ(spot.type, mukki::GltfLightType::Spot);
    EXPECT_NEAR(spot.position.x, -1.0f, 1.0e-4f);
    EXPECT_NEAR(spot.position.y, -2.0f, 1.0e-4f);
    EXPECT_NEAR(spot.position.z, -3.0f, 1.0e-4f);
    EXPECT_NEAR(spot.innerConeAngle, 0.2f, 1.0e-4f);
    EXPECT_NEAR(spot.outerConeAngle, 0.6f, 1.0e-4f);
    EXPECT_NEAR(spot.direction.z, -1.0f, 1.0e-4f);

    std::error_code removeError{};
    std::filesystem::remove_all(directory, removeError);
}

} // namespace
