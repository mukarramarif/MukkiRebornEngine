#include "Renderer/Water/WaterSurface.h"

#include "Scene/SceneBinary.h"
#include "Scene/SceneJson.h"
#include "Terrain/TerrainTypes.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>

#include <glm/geometric.hpp>

#include <gtest/gtest.h>

namespace
{

mukki::TerrainHeightfield MakeHeightfield(float sizeMeters, float waterLevelMeters)
{
    mukki::TerrainHeightfield heightfield{};
    heightfield.settings.sizeMeters = sizeMeters;
    heightfield.waterLevelMeters = waterLevelMeters;
    heightfield.resolution = 16;
    return heightfield;
}

mukki::WaterSettings MakeSettings()
{
    mukki::WaterSettings settings{};
    settings.enabled = true;
    settings.useTerrainWaterLevel = false;
    settings.levelMeters = 12.0f;
    settings.windDirectionDegrees = 30.0f;
    settings.windSpeed = 3.0f;
    settings.waveScale = 0.15f;
    settings.waveAmplitude = 0.4f;
    return settings;
}

TEST(WaterSurface, UsesHeightfieldWaterLevelByDefault)
{
    const mukki::TerrainHeightfield heightfield = MakeHeightfield(1024.0f, 8.5f);
    mukki::WaterSettings settings{};
    settings.useTerrainWaterLevel = true;
    settings.levelMeters = 99.0f;
    settings.surfaceOffsetMeters = 0.0f;
    EXPECT_FLOAT_EQ(mukki::TerrainWaterLevel(heightfield, settings), 8.5f);
}

TEST(WaterSurface, AppliesSurfaceOffsetAboveTerrainBed)
{
    const mukki::TerrainHeightfield heightfield = MakeHeightfield(1024.0f, 8.5f);
    mukki::WaterSettings settings{};
    settings.useTerrainWaterLevel = true;
    settings.surfaceOffsetMeters = 1.5f;
    EXPECT_FLOAT_EQ(mukki::TerrainWaterLevel(heightfield, settings), 10.0f);
}

TEST(WaterSurface, UsesExplicitLevelOverride)
{
    const mukki::TerrainHeightfield heightfield = MakeHeightfield(1024.0f, 8.5f);
    mukki::WaterSettings settings{};
    settings.useTerrainWaterLevel = false;
    settings.levelMeters = 12.0f;
    EXPECT_FLOAT_EQ(mukki::TerrainWaterLevel(heightfield, settings), 12.0f);
}

TEST(WaterSurface, BoundsCoverTheTerrainFootprint)
{
    const mukki::TerrainHeightfield heightfield = MakeHeightfield(800.0f, 2.0f);
    glm::vec2 min{};
    glm::vec2 max{};
    mukki::TerrainWaterBounds(heightfield, min, max);
    EXPECT_FLOAT_EQ(min.x, -400.0f);
    EXPECT_FLOAT_EQ(min.y, -400.0f);
    EXPECT_FLOAT_EQ(max.x, 400.0f);
    EXPECT_FLOAT_EQ(max.y, 400.0f);
}

TEST(WaterSurface, WaveHeightIsDeterministic)
{
    const mukki::WaterSettings settings = MakeSettings();
    const glm::vec2 position{13.0f, -7.0f};
    const float first = mukki::EvaluateWaterWaveHeight(position, 2.5f, settings);
    const float second = mukki::EvaluateWaterWaveHeight(position, 2.5f, settings);
    EXPECT_FLOAT_EQ(first, second);
}

TEST(WaterSurface, WaveHeightAnimates)
{
    const mukki::WaterSettings settings = MakeSettings();
    const glm::vec2 position{-2.0f, 11.0f};
    const float atZero = mukki::EvaluateWaterWaveHeight(position, 0.0f, settings);
    const float atOne = mukki::EvaluateWaterWaveHeight(position, 1.0f, settings);
    EXPECT_GT(std::abs(atOne - atZero), 1e-4f);
}

TEST(WaterSurface, WaveNormalIsUnitLengthAndPointsUp)
{
    const mukki::WaterSettings settings = MakeSettings();
    const glm::vec2 positions[] = {
        {0.0f, 0.0f}, {4.0f, -3.0f}, {-11.0f, 9.0f}, {100.0f, 42.0f}};
    for (const glm::vec2& position : positions)
    {
        const glm::vec3 normal = mukki::EvaluateWaterWaveNormal(position, 1.0f, settings);
        EXPECT_NEAR(glm::length(normal), 1.0f, 1e-4f);
        EXPECT_GT(normal.y, 0.0f);
    }
}

TEST(WaterSurface, ChoppinessSteepensCrests)
{
    mukki::WaterSettings calm = MakeSettings();
    calm.waveChoppiness = 0.0f;
    mukki::WaterSettings choppy = MakeSettings();
    choppy.waveChoppiness = 1.0f;

    float maxDifference = 0.0f;
    for (int z = -5; z <= 5; ++z)
    {
        for (int x = -5; x <= 5; ++x)
        {
            const glm::vec2 position{static_cast<float>(x) * 1.7f, static_cast<float>(z) * 1.3f};
            const glm::vec3 calmNormal = mukki::EvaluateWaterWaveNormal(position, 0.7f, calm);
            const glm::vec3 choppyNormal = mukki::EvaluateWaterWaveNormal(position, 0.7f, choppy);
            EXPECT_NEAR(glm::length(choppyNormal), 1.0f, 1e-4f);
            EXPECT_GT(choppyNormal.y, 0.0f);
            maxDifference = std::max(maxDifference, glm::length(choppyNormal - calmNormal));
        }
    }
    EXPECT_GT(maxDifference, 1e-3f);
}

TEST(WaterSurface, BreakingIsZeroOnCalmWater)
{
    mukki::WaterSettings settings = MakeSettings();
    settings.waveChoppiness = 0.0f;
    for (int z = -4; z <= 4; ++z)
    {
        for (int x = -4; x <= 4; ++x)
        {
            const glm::vec2 position{static_cast<float>(x) * 2.3f, static_cast<float>(z) * 1.9f};
            EXPECT_FLOAT_EQ(mukki::EvaluateWaterWaveBreaking(position, 1.3f, settings), 0.0f);
        }
    }
}

TEST(WaterSurface, ChoppyWavesBreakOnTallCrests)
{
    mukki::WaterSettings settings = MakeSettings();
    settings.waveChoppiness = 0.8f;
    settings.waveAmplitude = 0.5f;
    float maxBreaking = 0.0f;
    for (int step = 0; step < 200; ++step)
    {
        const float x = static_cast<float>(step) * 0.73f;
        const float z = static_cast<float>(step) * -0.41f;
        const float t = static_cast<float>(step) * 0.11f;
        const float breaking =
            mukki::EvaluateWaterWaveBreaking(glm::vec2{x, z}, t, settings);
        EXPECT_GE(breaking, 0.0f);
        EXPECT_LE(breaking, 1.0f);
        maxBreaking = std::max(maxBreaking, breaking);
    }
    EXPECT_GT(maxBreaking, 0.1f);
}

TEST(WaterSurface, RefractionBendsTowardTheNormal)
{
    const glm::vec3 normal{0.0f, 1.0f, 0.0f};
    const glm::vec3 incident = glm::normalize(glm::vec3{0.4f, -1.0f, 0.0f});
    const glm::vec3 refracted = mukki::RefractDirection(incident, normal, 1.0f / 1.333f);
    // Entering a denser medium pulls the ray toward the normal (more vertical).
    EXPECT_LT(refracted.y, incident.y);
    EXPECT_LT(std::abs(refracted.x), std::abs(incident.x));
    EXPECT_NEAR(glm::length(refracted), 1.0f, 1e-4f);
}

TEST(WaterSurface, RefractionReflectsOnTotalInternalReflection)
{
    const glm::vec3 normal{0.0f, 1.0f, 0.0f};
    const glm::vec3 incident = glm::normalize(glm::vec3{0.99f, 0.1f, 0.0f});
    const glm::vec3 refracted = mukki::RefractDirection(incident, normal, 1.333f);
    // The grazing ray from below cannot leave the water and reflects back down.
    EXPECT_LT(refracted.y, 0.0f);
    EXPECT_NEAR(glm::length(refracted), 1.0f, 1e-4f);
}

TEST(WaterScene, JsonRoundTrip)
{
    mukki::SceneDescription scene{};
    scene.water.settings = MakeSettings();
    scene.water.settings.surfaceColor = glm::vec3{0.1f, 0.2f, 0.3f};
    scene.water.settings.causticStrength = 1.7f;
    scene.water.settings.surfaceOffsetMeters = 2.5f;
    scene.water.settings.surfaceOpacity = 0.4f;
    scene.water.settings.underwaterFogDensity = 1.8f;
    scene.water.settings.spectralWavesEnabled = false;

    const std::string text = mukki::SceneJson::Serialize(scene);
    mukki::SceneDescription parsed{};
    std::string error{};
    ASSERT_TRUE(mukki::SceneJson::Parse(text, std::filesystem::current_path(), parsed, error))
        << error;

    const mukki::WaterSettings& water = parsed.water.settings;
    EXPECT_TRUE(water.enabled);
    EXPECT_FALSE(water.useTerrainWaterLevel);
    EXPECT_FLOAT_EQ(water.levelMeters, 12.0f);
    EXPECT_FLOAT_EQ(water.surfaceOffsetMeters, 2.5f);
    EXPECT_FLOAT_EQ(water.surfaceColor.x, 0.1f);
    EXPECT_FLOAT_EQ(water.surfaceColor.y, 0.2f);
    EXPECT_FLOAT_EQ(water.surfaceColor.z, 0.3f);
    EXPECT_FLOAT_EQ(water.windDirectionDegrees, 30.0f);
    EXPECT_FLOAT_EQ(water.causticStrength, 1.7f);
    EXPECT_FLOAT_EQ(water.surfaceOpacity, 0.4f);
    EXPECT_FLOAT_EQ(water.underwaterFogDensity, 1.8f);
    EXPECT_FALSE(water.spectralWavesEnabled);
}

TEST(WaterScene, BinaryRoundTrip)
{
    mukki::SceneDescription scene{};
    scene.water.settings = MakeSettings();
    scene.water.settings.absorptionColor = glm::vec3{0.2f, 0.4f, 0.6f};
    scene.water.settings.surfaceOffsetMeters = 3.25f;
    scene.water.settings.surfaceOpacity = 0.55f;
    scene.water.settings.underwaterFogDensity = 2.25f;
    scene.water.settings.spectralWavesEnabled = false;

    const std::vector<std::byte> data = mukki::SceneBinary::Encode(scene);
    mukki::SceneDescription parsed{};
    std::string error{};
    ASSERT_TRUE(mukki::SceneBinary::Decode(data, parsed, error)) << error;

    const mukki::WaterSettings& water = parsed.water.settings;
    EXPECT_TRUE(water.enabled);
    EXPECT_FALSE(water.useTerrainWaterLevel);
    EXPECT_FLOAT_EQ(water.levelMeters, 12.0f);
    EXPECT_FLOAT_EQ(water.surfaceOffsetMeters, 3.25f);
    EXPECT_FLOAT_EQ(water.absorptionColor.x, 0.2f);
    EXPECT_FLOAT_EQ(water.absorptionColor.y, 0.4f);
    EXPECT_FLOAT_EQ(water.absorptionColor.z, 0.6f);
    EXPECT_FLOAT_EQ(water.ior, 1.333f);
    EXPECT_FLOAT_EQ(water.surfaceOpacity, 0.55f);
    EXPECT_FLOAT_EQ(water.underwaterFogDensity, 2.25f);
    EXPECT_FALSE(water.spectralWavesEnabled);
}

TEST(WaterScene, AbsentWaterBlockDefaultsToDisabled)
{
    const std::string text = R"({
      "name": "No Water",
      "objects": []
    })";
    mukki::SceneDescription scene{};
    std::string error{};
    ASSERT_TRUE(mukki::SceneJson::Parse(text, std::filesystem::current_path(), scene, error))
        << error;
    EXPECT_FALSE(scene.water.settings.enabled);
}

} // namespace
