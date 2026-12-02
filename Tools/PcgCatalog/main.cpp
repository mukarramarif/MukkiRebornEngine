// mukki_pcg_catalog: builds AssetLibrary/PCG/catalog.json from the extracted source assets,
// previews the adaptive quadtree patch graph of a scene's terrain and runs decoration grammars.
//
//   mukki_pcg_catalog [<assetRoot>] [<catalogPath>]
//   mukki_pcg_catalog --graph <scene.json> [--out-graph <graph.json>] [options]
//   mukki_pcg_catalog --decorate <scene.json> --program <program.pcgg> [options]

#include "PCG/PcgAst.h"
#include "PCG/PcgCatalog.h"
#include "PCG/PcgParser.h"
#include "PCG/PcgRewriter.h"
#include "PCG/PcgTerrainGraph.h"
#include "PCG/PcgValidator.h"
#include "Scene/SceneJson.h"
#include "Terrain/TerrainGenerator.h"
#include "Utilities/Log.h"
#include "Utilities/PathUtils.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <string>

#include <nlohmann/json.hpp>

namespace
{

using mukki::PathToUtf8;

void PrintUsage()
{
    std::printf(
        "usage:\n"
        "  mukki_pcg_catalog [<assetRoot>] [<catalogPath>]\n"
        "  mukki_pcg_catalog --check <program.pcgg> [--catalog <catalog.json>]\n"
        "  mukki_pcg_catalog --graph <scene.json> [--out-graph <graph.json>] [--verbose]\n"
        "                    [--max-depth N] [--min-size M] [--entropy E]\n"
        "                    [--height-range H] [--slope-stddev S] [--samples N]\n"
        "  mukki_pcg_catalog --decorate <scene.json> --program <program.pcgg>\n"
        "                    [--catalog <catalog.json>] [--seed N] [--max-instances N]\n"
        "                    [--out-instances <instances.json>]\n");
}

bool ImportAndSave(const std::string& assetRoot, const std::string& catalogPath)
{
    mukki::PcgCatalog catalog{};
    std::string error{};
    if (!mukki::ImportPcgCatalog(mukki::PathFromUtf8(assetRoot), catalog, error))
    {
        MRE_ERROR("{}", error);
        return false;
    }
    if (!mukki::SavePcgCatalog(mukki::PathFromUtf8(catalogPath), catalog, error))
    {
        MRE_ERROR("{}", error);
        return false;
    }

    std::printf("PCG catalog written to '%s' (%zu assets)\n\n", catalogPath.c_str(), catalog.assets.size());
    for (const mukki::PcgAsset& asset : catalog.assets)
    {
        std::printf(
            "  %-24s %-11s %6.2fx%4.2fx%6.2f m  %zu variant(s)  %s\n",
            asset.id.c_str(),
            asset.role.c_str(),
            static_cast<double>(asset.Size().x),
            static_cast<double>(asset.Size().y),
            static_cast<double>(asset.Size().z),
            asset.variants.size(),
            PathToUtf8(asset.source).c_str());
    }
    return true;
}

bool CheckProgram(const std::string& programPath, const std::string& catalogPath)
{
    std::ifstream stream{programPath};
    if (!stream)
    {
        MRE_ERROR("failed to open program '{}'", programPath);
        return false;
    }
    const std::string source{
        std::istreambuf_iterator<char>{stream},
        std::istreambuf_iterator<char>{}};

    mukki::PcgAst ast{};
    std::string error{};
    if (!mukki::ParsePcgProgram(source, ast, error))
    {
        MRE_ERROR("{}", error);
        return false;
    }

    mukki::PcgCatalog catalog{};
    if (!mukki::LoadPcgCatalog(mukki::PathFromUtf8(catalogPath), catalog, error))
    {
        MRE_ERROR("{}", error);
        return false;
    }

    if (!mukki::ValidatePcgProgram(ast, catalog, error))
    {
        MRE_ERROR("{}", error);
        return false;
    }

    std::printf(
        "program '%s' is valid (%zu rules, catalog '%s')\n",
        programPath.c_str(),
        ast.rules.size(),
        catalogPath.c_str());
    for (const mukki::PcgRule& rule : ast.rules)
    {
        std::uint32_t assetCount = 0;
        for (const mukki::PcgNodeSpec& node : rule.nodes)
        {
            assetCount += node.type == "asset" ? 1u : 0u;
        }
        std::printf(
            "  %-24s host=%-8s guards=%2zu nodes=%2zu assets=%u embeds=%zu\n",
            rule.name.c_str(),
            rule.match.hostType.c_str(),
            rule.match.guards.size(),
            rule.nodes.size(),
            assetCount,
            rule.embeds.size());
    }
    return true;
}

bool DecorateScene(
    const std::string& scenePath,
    const std::string& programPath,
    const std::string& catalogPath,
    std::uint64_t seed,
    std::uint32_t maxInstances,
    const std::string& outInstancesPath)
{
    mukki::SceneDescription scene{};
    std::string error{};
    if (!mukki::SceneJson::Load(mukki::PathFromUtf8(scenePath), scene, error))
    {
        MRE_ERROR("scene: {}", error);
        return false;
    }
    if (!scene.terrain.enabled)
    {
        MRE_ERROR("scene '{}' does not author a terrain block", scenePath);
        return false;
    }

    std::ifstream programStream{programPath};
    if (!programStream)
    {
        MRE_ERROR("failed to open program '{}'", programPath);
        return false;
    }
    const std::string programSource{
        std::istreambuf_iterator<char>{programStream},
        std::istreambuf_iterator<char>{}};

    mukki::PcgAst ast{};
    if (!mukki::ParsePcgProgram(programSource, ast, error))
    {
        MRE_ERROR("program: {}", error);
        return false;
    }
    mukki::PcgCatalog catalog{};
    if (!mukki::LoadPcgCatalog(mukki::PathFromUtf8(catalogPath), catalog, error))
    {
        MRE_ERROR("catalog: {}", error);
        return false;
    }
    if (!mukki::ValidatePcgProgram(ast, catalog, error))
    {
        MRE_ERROR("program: {}", error);
        return false;
    }

    const mukki::TerrainHeightfield heightfield = mukki::GenerateTerrain(scene.terrain.settings);
    if (heightfield.Empty())
    {
        MRE_ERROR("failed to generate the terrain for scene '{}'", scenePath);
        return false;
    }
    const mukki::PcgTerrainGraph graph = mukki::BuildTerrainGraph(heightfield, mukki::PcgQuadtreeSettings{});
    if (graph.regions.empty())
    {
        MRE_ERROR("the terrain graph is empty");
        return false;
    }

    mukki::PcgDecorationSettings settings{};
    settings.seed = seed;
    settings.budgets.maxInstances = maxInstances;

    mukki::PcgDecorationResult result{};
    if (!mukki::RunPcgDecorations(ast, catalog, graph, heightfield, settings, result, error))
    {
        MRE_ERROR("{}", error);
        return false;
    }

    std::printf(
        "scene: %s\nterrain: %ux%u, %.0f m, seed %u\n",
        scene.name.c_str(),
        heightfield.resolution,
        heightfield.resolution,
        static_cast<double>(heightfield.settings.sizeMeters),
        heightfield.settings.seed);
    std::printf(
        "graph: %zu regions, %zu leaves, %zu boundaries\n",
        graph.regions.size(),
        graph.leaves.size(),
        graph.boundaries.size());
    std::printf(
        "decorations: %llu instances in %.2f s (%llu rewrites, %llu hosts without a rule%s)\n\n",
        static_cast<unsigned long long>(result.stats.totalInstances),
        result.stats.seconds,
        static_cast<unsigned long long>(result.stats.rewrites),
        static_cast<unsigned long long>(result.stats.hostsWithoutRule),
        result.stats.budgetExhausted ? ", budgets exhausted" : "");
    for (const mukki::PcgRuleStats& rule : result.stats.rules)
    {
        std::printf(
            "  %-24s hosts=%4llu applied=%4llu anchors=%6llu emitted=%6llu\n",
            rule.ruleName.c_str(),
            static_cast<unsigned long long>(rule.hostsEvaluated),
            static_cast<unsigned long long>(rule.applications),
            static_cast<unsigned long long>(rule.anchorsGenerated),
            static_cast<unsigned long long>(rule.instancesEmitted));
        std::printf(
            "                           rejected: outside=%llu water=%llu slope=%llu spacing=%llu budget=%llu\n",
            static_cast<unsigned long long>(rule.rejectedOutside),
            static_cast<unsigned long long>(rule.rejectedWater),
            static_cast<unsigned long long>(rule.rejectedSlope),
            static_cast<unsigned long long>(rule.rejectedSpacing),
            static_cast<unsigned long long>(rule.rejectedBudget));
    }

    if (!outInstancesPath.empty())
    {
        nlohmann::json instances = nlohmann::json::array();
        for (const mukki::DecorationInstance& instance : result.instances)
        {
            instances.push_back({
                {"asset", instance.assetId},
                {"variant", instance.variantId},
                {"position", {instance.position.x, instance.position.y, instance.position.z}},
                {"yawRadians", instance.yawRadians},
                {"scale", instance.scale},
                {"align", instance.align},
                {"collision", instance.collision},
                {"castShadows", instance.castShadows},
                {"gi", instance.gi},
                {"regionId", instance.regionId},
                {"boundaryIndex", instance.boundaryIndex},
                {"ruleIndex", instance.ruleIndex},
            });
        }
        std::ofstream stream{outInstancesPath, std::ios::trunc};
        if (!stream)
        {
            MRE_ERROR("failed to open '{}' for writing", outInstancesPath);
            return false;
        }
        stream << instances.dump(2) << "\n";
        std::printf("\ninstances written to '%s'\n", outInstancesPath.c_str());
    }
    return true;
}

bool PreviewGraph(
    const std::string& scenePath,
    const std::string& outGraphPath,
    bool verbose,
    const mukki::PcgQuadtreeSettings& settings)
{
    mukki::SceneDescription scene{};
    std::string error{};
    if (!mukki::SceneJson::Load(mukki::PathFromUtf8(scenePath), scene, error))
    {
        MRE_ERROR("{}", error);
        return false;
    }
    if (!scene.terrain.enabled)
    {
        MRE_ERROR("scene '{}' does not author a terrain block", scenePath);
        return false;
    }

    const mukki::TerrainHeightfield heightfield = mukki::GenerateTerrain(scene.terrain.settings);
    if (heightfield.Empty())
    {
        MRE_ERROR("failed to generate the terrain for scene '{}'", scenePath);
        return false;
    }

    const mukki::PcgTerrainGraph graph = mukki::BuildTerrainGraph(heightfield, settings);
    if (graph.regions.empty())
    {
        MRE_ERROR("the terrain graph is empty");
        return false;
    }

    std::map<std::uint32_t, std::uint32_t> depthHistogram{};
    for (const mukki::PcgRegion& region : graph.regions)
    {
        ++depthHistogram[region.depth];
    }

    std::printf(
        "scene: %s\nterrain: %ux%u, %.0f m, seed %u\n",
        scene.name.c_str(),
        heightfield.resolution,
        heightfield.resolution,
        static_cast<double>(heightfield.settings.sizeMeters),
        heightfield.settings.seed);
    std::printf(
        "quadtree: %zu regions, %zu leaves, %zu boundaries\n",
        graph.regions.size(),
        graph.leaves.size(),
        graph.boundaries.size());
    std::printf("depth histogram:");
    for (const auto& entry : depthHistogram)
    {
        std::printf(" d%u:%u", entry.first, entry.second);
    }
    std::printf("\n\n");

    float totalWaterArea = 0.0f;
    for (const std::uint32_t leafId : graph.leaves)
    {
        const mukki::PcgRegion& leaf = graph.regions[leafId];
        const float side = leaf.halfSizeMeters * 2.0f;
        totalWaterArea += leaf.stats.waterFraction * side * side;
    }

    if (verbose || graph.leaves.size() <= 200)
    {
        std::printf("leaves:\n");
        std::printf(
            "  %5s %5s %8s %-10s %7s %7s %6s %7s\n",
            "id",
            "depth",
            "size(m)",
            "biome",
            "slopeC",
            "slopeMax",
            "water",
            "height");
        for (const std::uint32_t leafId : graph.leaves)
        {
            const mukki::PcgRegion& leaf = graph.regions[leafId];
            std::printf(
                "  %5u %5u %8.0f %-10s %7.1f %7.1f %6.2f %6.0f-%0.f\n",
                leaf.id,
                leaf.depth,
                static_cast<double>(leaf.halfSizeMeters * 2.0f),
                mukki::TerrainBiomeName(leaf.stats.dominantBiome),
                static_cast<double>(leaf.stats.slopeMeanDegrees),
                static_cast<double>(leaf.stats.slopeMaxDegrees),
                static_cast<double>(leaf.stats.waterFraction),
                static_cast<double>(leaf.stats.heightMinMeters),
                static_cast<double>(leaf.stats.heightMaxMeters));
        }
    }
    else
    {
        // Compact summary: per-depth leaf counts, side spans and the dominant biome mix.
        std::map<std::uint32_t, std::uint32_t> leafDepthHistogram{};
        for (const std::uint32_t leafId : graph.leaves)
        {
            ++leafDepthHistogram[graph.regions[leafId].depth];
        }
        std::printf("leaf summary by depth (pass --verbose for the full table):\n");
        for (const auto& entry : leafDepthHistogram)
        {
            std::map<std::string, std::uint32_t> biomeCounts{};
            float minSide = std::numeric_limits<float>::max();
            float maxSide = 0.0f;
            for (const std::uint32_t leafId : graph.leaves)
            {
                const mukki::PcgRegion& leaf = graph.regions[leafId];
                if (leaf.depth != entry.first)
                {
                    continue;
                }
                ++biomeCounts[mukki::TerrainBiomeName(leaf.stats.dominantBiome)];
                minSide = std::min(minSide, leaf.halfSizeMeters * 2.0f);
                maxSide = std::max(maxSide, leaf.halfSizeMeters * 2.0f);
            }
            std::printf(
                "  d%u: %u leaves, side %.0f-%.0f m: ",
                entry.first,
                entry.second,
                static_cast<double>(minSide),
                static_cast<double>(maxSide));
            bool first = true;
            for (const auto& biome : biomeCounts)
            {
                std::printf("%s%s:%u", first ? "" : ", ", biome.first.c_str(), biome.second);
                first = false;
            }
            std::printf("\n");
        }
    }

    const float terrainArea =
        heightfield.settings.sizeMeters * heightfield.settings.sizeMeters;
    std::printf(
        "\nwater coverage: %.1f m2 (%.1f %% of the %.0f m2 terrain)\n",
        static_cast<double>(totalWaterArea),
        static_cast<double>(totalWaterArea / terrainArea * 100.0f),
        static_cast<double>(terrainArea));

    if (!outGraphPath.empty())
    {
        nlohmann::json regions = nlohmann::json::array();
        for (const mukki::PcgRegion& region : graph.regions)
        {
            nlohmann::json biomeFractions = nlohmann::json::array();
            for (const float fraction : region.stats.biomeFractions)
            {
                biomeFractions.push_back(fraction);
            }
            regions.push_back({
                {"id", region.id},
                {"depth", region.depth},
                {"center", {region.center.x, region.center.y}},
                {"halfSizeMeters", region.halfSizeMeters},
                {"leaf", region.IsLeaf()},
                {"dominantBiome", mukki::TerrainBiomeName(region.stats.dominantBiome)},
                {"biomeFractions", std::move(biomeFractions)},
                {"biomeEntropy", region.stats.biomeEntropy},
                {"heightMinMeters", region.stats.heightMinMeters},
                {"heightMaxMeters", region.stats.heightMaxMeters},
                {"slopeMeanDegrees", region.stats.slopeMeanDegrees},
                {"slopeMaxDegrees", region.stats.slopeMaxDegrees},
                {"waterFraction", region.stats.waterFraction},
            });
        }
        nlohmann::json boundaries = nlohmann::json::array();
        for (const mukki::PcgBoundary& boundary : graph.boundaries)
        {
            boundaries.push_back({
                {"regionA", boundary.regionA},
                {"regionB", boundary.regionB},
                {"from", {boundary.from.x, boundary.from.y}},
                {"to", {boundary.to.x, boundary.to.y}},
                {"lengthMeters", boundary.lengthMeters},
            });
        }
        nlohmann::json root{
            {"halfSizeMeters", graph.halfSizeMeters},
            {"regions", std::move(regions)},
            {"boundaries", std::move(boundaries)},
        };
        std::ofstream stream{outGraphPath, std::ios::trunc};
        if (!stream)
        {
            MRE_ERROR("failed to open '{}' for writing", outGraphPath);
            return false;
        }
        stream << root.dump(2) << "\n";
        std::printf("graph written to '%s'\n", outGraphPath.c_str());
    }
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    mukki::Log::Init(mukki::LogConfig{});

    if (argc > 1 && std::strcmp(argv[1], "--check") == 0)
    {
        std::string programPath{};
        std::string catalogPath = "AssetLibrary/PCG/catalog.json";
        for (int index = 2; index < argc; ++index)
        {
            if (std::strcmp(argv[index], "--catalog") == 0 && index + 1 < argc)
            {
                catalogPath = argv[++index];
            }
            else if (programPath.empty())
            {
                programPath = argv[index];
            }
        }
        if (programPath.empty())
        {
            PrintUsage();
            return 1;
        }
        return CheckProgram(programPath, catalogPath) ? 0 : 1;
    }

    if (argc > 1 && std::strcmp(argv[1], "--decorate") == 0)
    {
        std::string scenePath{};
        std::string programPath{};
        std::string catalogPath = "AssetLibrary/PCG/catalog.json";
        std::string outInstancesPath{};
        std::uint64_t seed = 1337ull;
        std::uint32_t maxInstances = 200000u;
        for (int index = 2; index < argc; ++index)
        {
            if (std::strcmp(argv[index], "--program") == 0 && index + 1 < argc)
            {
                programPath = argv[++index];
            }
            else if (std::strcmp(argv[index], "--catalog") == 0 && index + 1 < argc)
            {
                catalogPath = argv[++index];
            }
            else if (std::strcmp(argv[index], "--seed") == 0 && index + 1 < argc)
            {
                seed = static_cast<std::uint64_t>(std::atoll(argv[++index]));
            }
            else if (std::strcmp(argv[index], "--max-instances") == 0 && index + 1 < argc)
            {
                maxInstances = static_cast<std::uint32_t>(std::atoi(argv[++index]));
            }
            else if (std::strcmp(argv[index], "--out-instances") == 0 && index + 1 < argc)
            {
                outInstancesPath = argv[++index];
            }
            else if (scenePath.empty())
            {
                scenePath = argv[index];
            }
        }
        if (scenePath.empty() || programPath.empty())
        {
            PrintUsage();
            return 1;
        }
        return DecorateScene(
                   scenePath,
                   programPath,
                   catalogPath,
                   seed,
                   maxInstances,
                   outInstancesPath)
                   ? 0
                   : 1;
    }

    if (argc > 1 && std::strcmp(argv[1], "--graph") == 0)
    {
        std::string scenePath{};
        std::string outGraphPath{};
        bool verbose = false;
        mukki::PcgQuadtreeSettings settings{};
        for (int index = 2; index < argc; ++index)
        {
            if (std::strcmp(argv[index], "--out-graph") == 0 && index + 1 < argc)
            {
                outGraphPath = argv[++index];
            }
            else if (std::strcmp(argv[index], "--verbose") == 0)
            {
                verbose = true;
            }
            else if (std::strcmp(argv[index], "--max-depth") == 0 && index + 1 < argc)
            {
                settings.maxDepth = static_cast<std::uint32_t>(std::atoi(argv[++index]));
            }
            else if (std::strcmp(argv[index], "--min-size") == 0 && index + 1 < argc)
            {
                settings.minSizeMeters = static_cast<float>(std::atof(argv[++index]));
            }
            else if (std::strcmp(argv[index], "--entropy") == 0 && index + 1 < argc)
            {
                settings.biomeEntropyThreshold = static_cast<float>(std::atof(argv[++index]));
            }
            else if (std::strcmp(argv[index], "--height-range") == 0 && index + 1 < argc)
            {
                settings.heightRangeThresholdMeters = static_cast<float>(std::atof(argv[++index]));
            }
            else if (std::strcmp(argv[index], "--slope-stddev") == 0 && index + 1 < argc)
            {
                settings.slopeStdDevThresholdDegrees = static_cast<float>(std::atof(argv[++index]));
            }
            else if (std::strcmp(argv[index], "--samples") == 0 && index + 1 < argc)
            {
                settings.sampleGrid = static_cast<std::uint32_t>(std::atoi(argv[++index]));
            }
            else if (scenePath.empty())
            {
                scenePath = argv[index];
            }
        }
        if (scenePath.empty())
        {
            PrintUsage();
            return 1;
        }
        return PreviewGraph(scenePath, outGraphPath, verbose, settings) ? 0 : 1;
    }

    const std::string assetRoot =
        argc > 1 ? argv[1] : "AssetLibrary/PCG";
    const std::string catalogPath =
        argc > 2 ? argv[2] : assetRoot + "/catalog.json";
    return ImportAndSave(assetRoot, catalogPath) ? 0 : 1;
}
