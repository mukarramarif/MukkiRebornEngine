#include "PCG/PcgParser.h"
#include "PCG/PcgRewriter.h"
#include "PCG/PcgValidator.h"

#include "Terrain/TerrainErosion.h"

#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include <glm/geometric.hpp>

namespace mukki
{
namespace
{

// Builds a heightfield from a per-vertex height/biome function (same helper as the terrain graph
// tests, so the rewriter tests exercise the same synthetic landscapes).
TerrainHeightfield MakeHeightfield(
    std::uint32_t resolution,
    float sizeMeters,
    float waterLevelMeters,
    const std::function<float(std::uint32_t, std::uint32_t)>& heightAt,
    const std::function<TerrainBiome(std::uint32_t, std::uint32_t)>& biomeAt)
{
    TerrainHeightfield heightfield{};
    heightfield.settings.sizeMeters = sizeMeters;
    heightfield.settings.maxHeightMeters = 100.0f;
    heightfield.resolution = resolution;
    heightfield.cellSizeMeters = sizeMeters / static_cast<float>(resolution);
    heightfield.waterLevelMeters = waterLevelMeters;

    const std::size_t vertexCount =
        static_cast<std::size_t>(resolution + 1u) * (resolution + 1u);
    heightfield.heights.reserve(vertexCount);
    heightfield.biomes.reserve(vertexCount);
    heightfield.moisture.assign(vertexCount, 0.5f);
    for (std::uint32_t z = 0; z <= resolution; ++z)
    {
        for (std::uint32_t x = 0; x <= resolution; ++x)
        {
            heightfield.heights.push_back(heightAt(x, z));
            heightfield.biomes.push_back(biomeAt(x, z));
        }
    }
    ComputeTerrainNormals(
        heightfield.heights,
        resolution,
        heightfield.cellSizeMeters,
        heightfield.normals);
    return heightfield;
}

PcgCatalog MakeCatalog()
{
    PcgCatalog catalog{};
    catalog.version = 1;

    PcgAsset grass{};
    grass.id = "grass_clumps";
    grass.name = "Grass Clumps";
    grass.role = "groundcover";
    grass.boundsMin = glm::vec3{-0.4f, -0.1f, -0.4f};
    grass.boundsMax = glm::vec3{0.4f, 0.3f, 0.4f};
    grass.variants = {PcgAssetVariant{"VarA", {"SM_rbdoo_VarA"}}};
    catalog.assets.push_back(std::move(grass));

    PcgAsset rock{};
    rock.id = "mossy_rock_formation";
    rock.name = "Mossy Rock Formation";
    rock.role = "prop";
    rock.boundsMin = glm::vec3{-1.0f, -0.3f, -1.0f};
    rock.boundsMax = glm::vec3{1.0f, 1.2f, 1.0f};
    rock.variants = {PcgAssetVariant{"default", {"plFhY_LOD0_TIER2_000"}}};
    catalog.assets.push_back(std::move(rock));
    return catalog;
}

bool ParseAndValidate(std::string_view source, const PcgCatalog& catalog, PcgAst& ast)
{
    std::string error{};
    if (!ParsePcgProgram(source, ast, error))
    {
        return false;
    }
    return ValidatePcgProgram(ast, catalog, error);
}

// A flat, dry grassland terrain: one root leaf, no boundaries.
TerrainHeightfield MakeFlatTerrain()
{
    return MakeHeightfield(
        16u,
        512.0f,
        1.0f,
        [](std::uint32_t, std::uint32_t) { return 12.0f; },
        [](std::uint32_t, std::uint32_t) { return TerrainBiome::Grassland; });
}

// Half water (x < 0, 5 m), half dry grassland (40 m): a vertical shelf at x = 0.
TerrainHeightfield MakeShoreTerrain()
{
    constexpr std::uint32_t kResolution = 16u;
    constexpr float kSize = 512.0f;
    return MakeHeightfield(
        kResolution,
        kSize,
        30.0f,
        [](std::uint32_t x, std::uint32_t) { return x < kResolution / 2u ? 5.0f : 40.0f; },
        [](std::uint32_t x, std::uint32_t) {
            return x < kResolution / 2u ? TerrainBiome::Water : TerrainBiome::Grassland;
        });
}

constexpr std::string_view kGrassProgram = R"(
catalog "c"
rule Grass : patch {
  match { host: patch }
  replace {
    g: scatter(host, density = 0.001 / m2)
    a: asset(grass_clumps, source = g, sink = 0.1 m)
    edge g -spawns-> a
  }
}
)";

constexpr std::string_view kShoreProgram = R"(
catalog "c"
rule Shore : boundary {
  match {
    host: boundary
    guard host.patchA.water == true
    guard host.patchB.water == false
  }
  replace {
    s: scatter(along host, spacing = 7 m)
    a: asset(grass_clumps, source = s)
    edge s -spawns-> a
  }
  embed { host.adjacent -> s }
}
)";

TEST(PcgRewriter, PlacesGrassOnFlatPatches)
{
    const TerrainHeightfield heightfield = MakeFlatTerrain();
    const PcgTerrainGraph graph = BuildTerrainGraph(heightfield, PcgQuadtreeSettings{});
    const PcgCatalog catalog = MakeCatalog();

    PcgAst ast{};
    ASSERT_TRUE(ParseAndValidate(kGrassProgram, catalog, ast));

    PcgDecorationResult result{};
    std::string error{};
    ASSERT_TRUE(RunPcgDecorations(ast, catalog, graph, heightfield, {}, result, error)) << error;

    ASSERT_EQ(result.stats.rules.size(), 1u);
    EXPECT_EQ(result.stats.rewrites, 1u);
    EXPECT_EQ(result.stats.hostsWithoutRule, 0u);
    EXPECT_EQ(result.stats.rules[0].applications, 1u);
    EXPECT_GT(result.stats.rules[0].instancesEmitted, 0u);
    EXPECT_EQ(result.stats.rules[0].rejectedWater, 0u);
    EXPECT_EQ(result.stats.rules[0].rejectedSlope, 0u);
    EXPECT_EQ(result.stats.rules[0].rejectedSpacing, 0u);
    EXPECT_EQ(result.stats.rules[0].rejectedOutside, 0u);
    EXPECT_FALSE(result.stats.budgetExhausted);

    // Every instance sits on the flat surface minus the 0.1 m sink.
    ASSERT_EQ(result.instances.size(), result.stats.rules[0].instancesEmitted);
    for (const DecorationInstance& instance : result.instances)
    {
        EXPECT_EQ(instance.assetId, "grass_clumps");
        EXPECT_NEAR(instance.position.y, 12.0f - 0.1f, 1.0e-3f);
        EXPECT_FLOAT_EQ(instance.scale, 1.0f);
    }
}

TEST(PcgRewriter, FirstMatchingRuleWins)
{
    const TerrainHeightfield heightfield = MakeFlatTerrain();
    const PcgTerrainGraph graph = BuildTerrainGraph(heightfield, PcgQuadtreeSettings{});
    const PcgCatalog catalog = MakeCatalog();

    constexpr std::string_view kTwoRules = R"(
catalog "c"
rule Grass : patch {
  match { host: patch }
  replace { x: skip() }
}
rule Rocks : patch {
  match { host: patch }
  replace {
    c: cluster(host, count = 1)
    a: asset(mossy_rock_formation, source = c)
  }
}
)";

    PcgAst ast{};
    ASSERT_TRUE(ParseAndValidate(kTwoRules, catalog, ast));

    PcgDecorationResult result{};
    std::string error{};
    ASSERT_TRUE(RunPcgDecorations(ast, catalog, graph, heightfield, {}, result, error)) << error;

    ASSERT_EQ(result.stats.rules.size(), 2u);
    EXPECT_EQ(result.stats.rules[0].applications, 1u);
    EXPECT_EQ(result.stats.rules[1].applications, 0u);
    EXPECT_EQ(result.stats.rules[1].hostsEvaluated, 0u);
    EXPECT_EQ(result.stats.rules[1].instancesEmitted, 0u);
}

TEST(PcgRewriter, BoundaryRulesApplyOncePerBoundary)
{
    const TerrainHeightfield heightfield = MakeShoreTerrain();
    PcgQuadtreeSettings settings{};
    settings.slopeStdDevThresholdDegrees = 1000.0f; // the shelf is not a slope split signal

    const PcgTerrainGraph graph = BuildTerrainGraph(heightfield, settings);
    const PcgCatalog catalog = MakeCatalog();

    PcgAst ast{};
    ASSERT_TRUE(ParseAndValidate(kShoreProgram, catalog, ast));

    PcgDecorationResult result{};
    std::string error{};
    ASSERT_TRUE(RunPcgDecorations(ast, catalog, graph, heightfield, {}, result, error)) << error;

    ASSERT_EQ(result.stats.rules.size(), 1u);
    // The shore shelf produces four root boundaries (a cross at x = 0 / z = 0); exactly the two
    // wet/dry ones match the asymmetric guard, each evaluated once. The four patches and the
    // remaining two boundaries match no rule.
    EXPECT_EQ(graph.boundaries.size(), 4u);
    EXPECT_EQ(result.stats.rules[0].applications, 2u);
    EXPECT_EQ(result.stats.hostsWithoutRule, 6u);

    // Anchors on the wet side sample water and are rejected; the dry side (x >= 0) emits. Corner
    // anchors shared by two embedded segments violate the spacing.
    EXPECT_GT(result.stats.rules[0].rejectedWater, 0u);
    EXPECT_GE(result.stats.rules[0].rejectedSpacing, 1u);
    EXPECT_GT(result.stats.rules[0].instancesEmitted, 0u);
    bool sawDrySide = false;
    for (const DecorationInstance& instance : result.instances)
    {
        EXPECT_GE(instance.position.x, 0.0f);
        sawDrySide = sawDrySide || instance.position.x > 0.0f;
        EXPECT_EQ(instance.assetId, "grass_clumps");
    }
    EXPECT_TRUE(sawDrySide);
}

TEST(PcgRewriter, RejectsSteepCliffAnchors)
{
    // A 125 m vertical wall at x = 0 (one 32 m cell wide). ComputeTerrainNormals weights the
    // horizontal difference against 2x the cell size, so the wall normals exceed 60 degrees.
    constexpr std::uint32_t kResolution = 16u;
    constexpr float kSize = 512.0f;
    const TerrainHeightfield heightfield = MakeHeightfield(
        kResolution,
        kSize,
        30.0f,
        [](std::uint32_t x, std::uint32_t) { return x < kResolution / 2u ? 5.0f : 130.0f; },
        [](std::uint32_t x, std::uint32_t) {
            return x < kResolution / 2u ? TerrainBiome::Water : TerrainBiome::Grassland;
        });

    PcgQuadtreeSettings settings{};
    settings.slopeStdDevThresholdDegrees = 1000.0f;  // the wall is not a slope split signal
    settings.heightRangeThresholdMeters = 1000.0f;   // nor a height-range split signal

    const PcgTerrainGraph graph = BuildTerrainGraph(heightfield, settings);
    const PcgCatalog catalog = MakeCatalog();

    constexpr std::string_view kGrassAnyPatch = R"(
catalog "c"
rule Grass : patch {
  match { host: patch guard host.biome == grassland }
  replace {
    g: scatter(host, density = 0.001 / m2)
    a: asset(grass_clumps, source = g)
  }
}
)";

    PcgAst ast{};
    ASSERT_TRUE(ParseAndValidate(kGrassAnyPatch, catalog, ast));

    PcgDecorationResult result{};
    std::string error{};
    ASSERT_TRUE(RunPcgDecorations(ast, catalog, graph, heightfield, {}, result, error)) << error;

    // The first anchor column of a dry leaf sits on the cliff face next to the shelf.
    ASSERT_EQ(result.stats.rules.size(), 1u);
    EXPECT_GT(result.stats.rules[0].applications, 0u);
    EXPECT_GE(result.stats.rules[0].rejectedSlope, 1u);
    EXPECT_GT(result.stats.rules[0].instancesEmitted, 0u);
    for (const DecorationInstance& instance : result.instances)
    {
        EXPECT_GT(instance.position.x, 0.0f);
    }
}

TEST(PcgRewriter, InstanceBudgetsCapEmission)
{
    const TerrainHeightfield heightfield = MakeFlatTerrain();
    const PcgTerrainGraph graph = BuildTerrainGraph(heightfield, PcgQuadtreeSettings{});
    const PcgCatalog catalog = MakeCatalog();

    constexpr std::string_view kDenseGrass = R"(
catalog "c"
rule Grass : patch {
  match { host: patch }
  replace {
    g: scatter(host, density = 1.0 / m2)
    a: asset(grass_clumps, source = g)
  }
}
)";

    PcgAst ast{};
    ASSERT_TRUE(ParseAndValidate(kDenseGrass, catalog, ast));

    PcgDecorationSettings settings{};
    settings.budgets.maxInstances = 100u;
    settings.budgets.maxAnchorsPerNode = 16384u;

    PcgDecorationResult result{};
    std::string error{};
    ASSERT_TRUE(RunPcgDecorations(ast, catalog, graph, heightfield, settings, result, error))
        << error;

    EXPECT_TRUE(result.stats.budgetExhausted);
    EXPECT_EQ(result.instances.size(), 100u);
    EXPECT_EQ(result.stats.totalInstances, 100u);
    EXPECT_GE(result.stats.rules[0].rejectedBudget, 1u);
}

TEST(PcgRewriter, RegionRulesAreUnsupported)
{
    const TerrainHeightfield heightfield = MakeFlatTerrain();
    const PcgTerrainGraph graph = BuildTerrainGraph(heightfield, PcgQuadtreeSettings{});
    const PcgCatalog catalog = MakeCatalog();

    constexpr std::string_view kRegionProgram = R"(
catalog "c"
rule Split : region {
  match { host: region }
  replace { x: skip() }
}
)";

    PcgAst ast{};
    ASSERT_TRUE(ParseAndValidate(kRegionProgram, catalog, ast));

    PcgDecorationResult result{};
    std::string error{};
    EXPECT_FALSE(RunPcgDecorations(ast, catalog, graph, heightfield, {}, result, error));
    EXPECT_NE(error.find("region"), std::string::npos);
    EXPECT_TRUE(result.instances.empty());
}

TEST(PcgRewriter, AssetLimitsSpreadAcrossHosts)
{
    const TerrainHeightfield heightfield = MakeShoreTerrain();
    PcgQuadtreeSettings settings{};
    settings.slopeStdDevThresholdDegrees = 1000.0f;

    const PcgTerrainGraph graph = BuildTerrainGraph(heightfield, settings);
    const PcgCatalog catalog = MakeCatalog();

    constexpr std::string_view kLimitedGrass = R"(
catalog "c"
rule Grass : patch {
  match { host: patch guard host.biome == grassland }
  replace {
    g: scatter(host, density = 1.0 / m2)
    a: asset(grass_clumps, source = g, limit = 8)
  }
}
)";

    PcgAst ast{};
    ASSERT_TRUE(ParseAndValidate(kLimitedGrass, catalog, ast));

    PcgDecorationResult result{};
    std::string error{};
    ASSERT_TRUE(RunPcgDecorations(ast, catalog, graph, heightfield, {}, result, error)) << error;

    // Two dry grassland leaves match (SW and SE); the limit of 8 splits evenly between them
    // instead of saturating the first leaf.
    ASSERT_EQ(result.stats.rules.size(), 1u);
    EXPECT_EQ(result.stats.rules[0].applications, 2u);
    EXPECT_EQ(result.instances.size(), 8u);
    std::size_t firstLeaf = 0;
    std::size_t secondLeaf = 0;
    for (const DecorationInstance& instance : result.instances)
    {
        if (instance.regionId == result.instances.front().regionId)
        {
            ++firstLeaf;
        }
        else
        {
            ++secondLeaf;
        }
    }
    EXPECT_EQ(firstLeaf, 4u);
    EXPECT_EQ(secondLeaf, 4u);
    // The per-application quota rejects the excess anchors.
    EXPECT_GE(result.stats.rules[0].rejectedBudget, 1u);
}

TEST(PcgRewriter, ClusterMembersFormClumps)
{
    const TerrainHeightfield heightfield = MakeFlatTerrain();
    const PcgTerrainGraph graph = BuildTerrainGraph(heightfield, PcgQuadtreeSettings{});
    const PcgCatalog catalog = MakeCatalog();

    constexpr std::string_view kClumps = R"(
catalog "c"
rule Grass : patch {
  match { host: patch }
  replace {
    c: cluster(host, radius = 2 m, count = 2, members = 3)
    a: asset(grass_clumps, source = c)
  }
}
)";

    PcgAst ast{};
    ASSERT_TRUE(ParseAndValidate(kClumps, catalog, ast));

    PcgDecorationResult result{};
    std::string error{};
    ASSERT_TRUE(RunPcgDecorations(ast, catalog, graph, heightfield, {}, result, error)) << error;

    // Two clumps of three tufts: 6 instances that group into exactly two connected components
    // (tufts within a clump are inside the 2 m radius, so 4 m links them; the two random clump
    // centres on a 512 m patch are far apart).
    ASSERT_EQ(result.instances.size(), 6u);
    std::vector<int> component(result.instances.size(), -1);
    int componentCount = 0;
    for (std::size_t index = 0; index < result.instances.size(); ++index)
    {
        if (component[index] >= 0)
        {
            continue;
        }
        component[index] = componentCount++;
        for (bool changed = true; changed;)
        {
            changed = false;
            for (std::size_t a = 0; a < result.instances.size(); ++a)
            {
                if (component[a] != component[index])
                {
                    continue;
                }
                for (std::size_t b = 0; b < result.instances.size(); ++b)
                {
                    if (component[b] >= 0)
                    {
                        continue;
                    }
                    const glm::vec2 delta =
                        glm::vec2{result.instances[a].position.x, result.instances[a].position.z} -
                        glm::vec2{result.instances[b].position.x, result.instances[b].position.z};
                    if (glm::dot(delta, delta) < 4.0f * 4.0f)
                    {
                        component[b] = component[index];
                        changed = true;
                    }
                }
            }
        }
    }
    EXPECT_EQ(componentCount, 2);
    std::size_t firstClump = 0;
    std::size_t secondClump = 0;
    for (const int label : component)
    {
        if (label == component[0])
        {
            ++firstClump;
        }
        else
        {
            ++secondClump;
        }
    }
    EXPECT_EQ(firstClump, 3u);
    EXPECT_EQ(secondClump, 3u);
}

TEST(PcgRewriter, ClearanceKeepsAssetsApart)
{
    const TerrainHeightfield heightfield = MakeFlatTerrain();
    const PcgTerrainGraph graph = BuildTerrainGraph(heightfield, PcgQuadtreeSettings{});
    const PcgCatalog catalog = MakeCatalog();

    constexpr std::string_view program = R"(
    catalog "c"
    rule Trees : patch {
      match { host: patch }
      replace {
        a: scatter(host, spacing = 16 m)
        first: asset(grass_clumps, source = a, limit = 100, clearance = 8 m)
        b: scatter(host, spacing = 16 m)
        second: asset(mossy_rock_formation, source = b, limit = 100, clearance = 8 m)
        edge a -spawns-> first
        edge b -spawns-> second
      }
    }
    )";
    PcgAst ast{};
    ASSERT_TRUE(ParseAndValidate(program, catalog, ast));

    PcgDecorationResult result{};
    std::string error{};
    ASSERT_TRUE(RunPcgDecorations(ast, catalog, graph, heightfield, {}, result, error)) << error;

    // Both scatter nodes produce the same grid anchors; clearance keeps the first node and rejects
    // every second-node anchor that would stack on top of it.
    EXPECT_GT(result.instances.size(), 0u);
    EXPECT_GE(result.stats.rules[0].rejectedSpacing, 1u);
    for (std::size_t a = 0; a < result.instances.size(); ++a)
    {
        for (std::size_t b = a + 1u; b < result.instances.size(); ++b)
        {
            const glm::vec2 delta =
                glm::vec2{result.instances[a].position.x, result.instances[a].position.z} -
                glm::vec2{result.instances[b].position.x, result.instances[b].position.z};
            EXPECT_GE(glm::dot(delta, delta), 8.0f * 8.0f - 1.0e-3f);
        }
    }
}

TEST(PcgRewriter, IsDeterministic)
{
    const TerrainHeightfield heightfield = MakeShoreTerrain();
    PcgQuadtreeSettings settings{};
    settings.slopeStdDevThresholdDegrees = 1000.0f;

    const PcgTerrainGraph graph = BuildTerrainGraph(heightfield, settings);
    const PcgCatalog catalog = MakeCatalog();

    PcgAst ast{};
    ASSERT_TRUE(ParseAndValidate(kShoreProgram, catalog, ast));

    PcgDecorationSettings decorationSettings{};
    decorationSettings.seed = 424242ull;

    PcgDecorationResult first{};
    PcgDecorationResult second{};
    std::string error{};
    ASSERT_TRUE(RunPcgDecorations(ast, catalog, graph, heightfield, decorationSettings, first, error));
    ASSERT_TRUE(RunPcgDecorations(ast, catalog, graph, heightfield, decorationSettings, second, error));

    ASSERT_EQ(first.instances.size(), second.instances.size());
    for (std::size_t index = 0; index < first.instances.size(); ++index)
    {
        const DecorationInstance& a = first.instances[index];
        const DecorationInstance& b = second.instances[index];
        EXPECT_EQ(a.assetId, b.assetId);
        EXPECT_EQ(a.variantId, b.variantId);
        EXPECT_FLOAT_EQ(a.position.x, b.position.x);
        EXPECT_FLOAT_EQ(a.position.y, b.position.y);
        EXPECT_FLOAT_EQ(a.position.z, b.position.z);
        EXPECT_FLOAT_EQ(a.yawRadians, b.yawRadians);
        EXPECT_FLOAT_EQ(a.scale, b.scale);
        EXPECT_EQ(a.ruleIndex, b.ruleIndex);
        EXPECT_EQ(a.regionId, b.regionId);
        EXPECT_EQ(a.boundaryIndex, b.boundaryIndex);
    }
    EXPECT_EQ(first.stats.totalInstances, second.stats.totalInstances);
    EXPECT_EQ(first.stats.rewrites, second.stats.rewrites);
}

} // namespace
} // namespace mukki
