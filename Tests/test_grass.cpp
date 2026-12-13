#include "Renderer/Grass/GrassPatches.h"

#include <gtest/gtest.h>

#include <algorithm>

namespace mukki
{
namespace
{

TerrainHeightfield MakeHeightfield(TerrainBiome biome, glm::vec3 normal, float waterLevelMeters)
{
    TerrainHeightfield field{};
    field.settings.sizeMeters = 200.0f;
    field.settings.maxHeightMeters = 10.0f;
    field.resolution = 32;
    field.cellSizeMeters = field.settings.sizeMeters / static_cast<float>(field.resolution);
    field.waterLevelMeters = waterLevelMeters;
    const std::uint32_t side = field.SideVertices();
    const std::size_t count = static_cast<std::size_t>(side) * side;
    field.heights.assign(count, 1.0f);
    field.normals.assign(count, normal);
    field.biomes.assign(count, biome);
    return field;
}

GrassSettings MakeSettings()
{
    GrassSettings settings{};
    settings.coverageRadiusMeters = 50.0f;
    settings.patchSpacingMeters = 10.0f;
    settings.patchRadiusMeters = 7.0f;
    settings.bladeHeightMeters = 1.0f;
    settings.slopeLimitDegrees = 40.0f;
    settings.seed = 7u;
    return settings;
}

} // namespace

TEST(GrassPatches, FillsTheCoverageGridOnAFlatMeadow)
{
    const TerrainHeightfield field =
        MakeHeightfield(TerrainBiome::Grassland, glm::vec3{0.0f, 1.0f, 0.0f}, 0.0f);
    const GrassSettings settings = MakeSettings();

    std::vector<GpuGrassPatch> patches{};
    const std::size_t count = BuildGrassPatches(field, settings, patches);

    // coverage 50 / spacing 10 -> 11x11 grid.
    ASSERT_EQ(count, 121u);
    ASSERT_EQ(patches.size(), count);
    for (const GpuGrassPatch& patch : patches)
    {
        EXPECT_LE(std::abs(patch.positionHeight.x), 50.0f + settings.patchSpacingMeters * 0.25f);
        EXPECT_LE(std::abs(patch.positionHeight.z), 50.0f + settings.patchSpacingMeters * 0.25f);
        EXPECT_NEAR(patch.positionHeight.y, 1.0f, 1.0e-4f);
        EXPECT_GT(patch.positionHeight.w, 0.0f);
        EXPECT_NEAR(patch.normalRadius.x, 0.0f, 1.0e-5f);
        EXPECT_NEAR(patch.normalRadius.y, 1.0f, 1.0e-5f);
        EXPECT_NEAR(patch.normalRadius.z, 0.0f, 1.0e-5f);
        EXPECT_NEAR(patch.normalRadius.w, settings.patchRadiusMeters, 1.0e-5f);
        EXPECT_GE(patch.directionSeed.y, 0.0f);
        EXPECT_LT(patch.directionSeed.y, 1.0f);
    }
}

TEST(GrassPatches, SkipsWaterSlopesAndNonMeadowBiomes)
{
    const GrassSettings settings = MakeSettings();
    std::vector<GpuGrassPatch> patches{};

    const TerrainHeightfield water =
        MakeHeightfield(TerrainBiome::Grassland, glm::vec3{0.0f, 1.0f, 0.0f}, 5.0f);
    EXPECT_EQ(BuildGrassPatches(water, settings, patches), 0u);

    const TerrainHeightfield cliff =
        MakeHeightfield(TerrainBiome::Grassland, glm::vec3{0.0f, 0.0f, 1.0f}, 0.0f);
    EXPECT_EQ(BuildGrassPatches(cliff, settings, patches), 0u);

    const TerrainHeightfield rock =
        MakeHeightfield(TerrainBiome::Rock, glm::vec3{0.0f, 1.0f, 0.0f}, 0.0f);
    EXPECT_EQ(BuildGrassPatches(rock, settings, patches), 0u);

    const TerrainHeightfield forest =
        MakeHeightfield(TerrainBiome::Forest, glm::vec3{0.0f, 1.0f, 0.0f}, 0.0f);
    EXPECT_EQ(BuildGrassPatches(forest, settings, patches), 121u);
}

TEST(GrassPatches, IsDeterministicPerSeed)
{
    const TerrainHeightfield field =
        MakeHeightfield(TerrainBiome::Grassland, glm::vec3{0.0f, 1.0f, 0.0f}, 0.0f);
    GrassSettings settings = MakeSettings();

    std::vector<GpuGrassPatch> first{};
    std::vector<GpuGrassPatch> second{};
    BuildGrassPatches(field, settings, first);
    BuildGrassPatches(field, settings, second);
    ASSERT_EQ(first.size(), second.size());
    for (std::size_t index = 0; index < first.size(); ++index)
    {
        EXPECT_EQ(first[index].positionHeight, second[index].positionHeight);
        EXPECT_EQ(first[index].directionSeed, second[index].directionSeed);
    }

    settings.seed += 1u;
    std::vector<GpuGrassPatch> different{};
    BuildGrassPatches(field, settings, different);
    ASSERT_EQ(different.size(), first.size());
    bool anyDifferent = false;
    for (std::size_t index = 0; index < first.size(); ++index)
    {
        anyDifferent = anyDifferent || first[index].positionHeight != different[index].positionHeight;
    }
    EXPECT_TRUE(anyDifferent);
}

TEST(GrassPatches, EmptyHeightfieldProducesNoPatches)
{
    TerrainHeightfield empty{};
    std::vector<GpuGrassPatch> patches{};
    EXPECT_EQ(BuildGrassPatches(empty, MakeSettings(), patches), 0u);
    EXPECT_TRUE(patches.empty());
}

} // namespace mukki
