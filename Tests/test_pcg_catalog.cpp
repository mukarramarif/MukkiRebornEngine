#include "PCG/PcgCatalog.h"

#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>

namespace mukki
{
namespace
{

std::filesystem::path TempCatalogPath()
{
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "mukki_test_pcg_catalog.json";
    std::error_code error{};
    std::filesystem::remove(path, error);
    return path;
}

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

PcgCatalog MakeCatalog()
{
    PcgCatalog catalog{};
    catalog.version = 1;

    PcgAsset rock{};
    rock.id = "mossy_rock_formation";
    rock.name = "Mossy Rock Formation";
    rock.source = std::filesystem::path{"Mossy_Rock_Formation-3acf7891/gltf/mid/mossy_rock_formation_plf_extracted/plFhY_tier_2.gltf"};
    rock.role = "prop";
    rock.biomes = {"grassland", "forest", "rock"};
    rock.boundsMin = glm::vec3{-1.66f, -0.59f, -1.15f};
    rock.boundsMax = glm::vec3{1.62f, 1.04f, 0.26f};
    rock.alphaMode = "opaque";
    rock.collision = true;
    rock.castShadows = true;
    rock.gi = true;
    rock.variants.push_back(PcgAssetVariant{"default", {"plFhY_LOD0_TIER2_000"}});
    catalog.assets.push_back(rock);

    PcgAsset grass{};
    grass.id = "grass_clumps";
    grass.name = "Grass Clumps";
    grass.source = std::filesystem::path{"Grass_Clumps-d22b2fc3/gltf/high/grass_clumps_rbdoo_ue_hi_extracted/rbdoo_tier_1.gltf"};
    grass.role = "groundcover";
    grass.biomes = {"grassland", "forest"};
    grass.boundsMin = glm::vec3{-0.32f, -0.36f, -0.23f};
    grass.boundsMax = glm::vec3{0.35f, 0.29f, 0.03f};
    grass.alphaMode = "blend";
    grass.collision = false;
    grass.castShadows = false;
    grass.gi = false;
    grass.variants.push_back(PcgAssetVariant{
        "VarA",
        {"SM_rbdoo_VarA", "SM_rbdoo_VarA_LOD1", "SM_rbdoo_VarA_LOD2"}});
    grass.lodDistances = {35.0f, 90.0f};
    catalog.assets.push_back(grass);

    return catalog;
}

TEST(PcgCatalog, SavesAndLoadsRoundTrip)
{
    const std::filesystem::path path = TempCatalogPath();
    const PcgCatalog catalog = MakeCatalog();

    std::string error{};
    ASSERT_TRUE(SavePcgCatalog(path, catalog, error)) << error;

    PcgCatalog loaded{};
    ASSERT_TRUE(LoadPcgCatalog(path, loaded, error)) << error;
    EXPECT_EQ(loaded.version, catalog.version);
    EXPECT_EQ(loaded.root, path.parent_path());
    ASSERT_EQ(loaded.assets.size(), catalog.assets.size());

    const PcgAsset* grass = FindPcgAsset(loaded, "grass_clumps");
    ASSERT_NE(grass, nullptr);
    EXPECT_EQ(grass->role, "groundcover");
    EXPECT_EQ(grass->alphaMode, "blend");
    EXPECT_FALSE(grass->collision);
    EXPECT_FALSE(grass->gi);
    EXPECT_EQ(grass->biomes.size(), 2u);
    ASSERT_EQ(grass->variants.size(), 1u);
    ASSERT_EQ(grass->variants[0].lodNodes.size(), 3u);
    EXPECT_EQ(grass->variants[0].lodNodes[1], "SM_rbdoo_VarA_LOD1");
    EXPECT_FLOAT_EQ(grass->lodDistances[0], 35.0f);
    EXPECT_NEAR(grass->Size().x, 0.67f, 1e-4f);

    const PcgAsset* rock = FindPcgAsset(loaded, "mossy_rock_formation");
    ASSERT_NE(rock, nullptr);
    EXPECT_TRUE(rock->collision);
    EXPECT_TRUE(rock->castShadows);
    EXPECT_TRUE(rock->gi);
    EXPECT_EQ(FindPcgAsset(loaded, "missing"), nullptr);

    std::error_code removeError{};
    std::filesystem::remove(path, removeError);
}

TEST(PcgCatalog, RejectsMalformedCatalog)
{
    const std::filesystem::path path = TempCatalogPath();
    {
        std::ofstream stream{path};
        stream << R"({"version": 1, "assets": [{"id": "x"}]})";
    }

    PcgCatalog catalog{};
    std::string error{};
    EXPECT_FALSE(LoadPcgCatalog(path, catalog, error));
    EXPECT_FALSE(error.empty());

    std::error_code removeError{};
    std::filesystem::remove(path, removeError);
}

TEST(PcgCatalog, ImportsTheAssetLibrary)
{
    const std::filesystem::path assetRoot =
        std::filesystem::path{MRE_SOURCE_DIR} / "AssetLibrary/PCG";
    if (!std::filesystem::exists(assetRoot / "Grass_Clumps-d22b2fc3"))
    {
        GTEST_SKIP() << "AssetLibrary/PCG is not checked out";
    }
    if (IsGitLfsPointer(
            assetRoot / "Grass_Clumps-d22b2fc3/gltf/high/grass_clumps_rbdoo_ue_hi_extracted/rbdoo_tier_1.gltf"))
    {
        GTEST_SKIP() << "AssetLibrary/PCG model contents are not checked out (Git LFS pointers)";
    }

    PcgCatalog catalog{};
    std::string error{};
    ASSERT_TRUE(ImportPcgCatalog(assetRoot, catalog, error)) << error;
    // 31 metadata-driven Poly Haven/Quixel assets (the original 11, the tree pack, the added
    // trees/rocks and the two snow items), the two plain scene.gltf exports (tree, tree2) and
    // the eight loose top-level tree glTFs.
    ASSERT_EQ(catalog.assets.size(), 41u);

    const PcgAsset* treeRibbon = FindPcgAsset(catalog, "tree");
    ASSERT_NE(treeRibbon, nullptr);
    EXPECT_EQ(treeRibbon->role, "landmark");
    // The leaf materials were converted to alpha MASK so cutout foliage renders through the
    // opaque G-buffer and shadow path.
    EXPECT_EQ(treeRibbon->alphaMode, "mask");
    // The first variant keeps the whole forest ribbon; the remaining variants isolate the
    // EZTree kit's individual trees/bushes for scattering.
    ASSERT_EQ(treeRibbon->variants.size(), 8u);
    EXPECT_EQ(treeRibbon->variants[0].id, "default");
    EXPECT_TRUE(treeRibbon->variants[0].nodeFilter.empty());
    EXPECT_EQ(treeRibbon->variants[1].id, "Large");
    ASSERT_EQ(treeRibbon->variants[1].nodeFilter.size(), 1u);
    EXPECT_EQ(treeRibbon->variants[1].nodeFilter[0], "Tree EZTree0.Large");
    EXPECT_EQ(treeRibbon->variants[4].id, "Bush006");

    const PcgAsset* maple = FindPcgAsset(catalog, "tree2");
    ASSERT_NE(maple, nullptr);
    // Both tree exports are authored in centimetres, so in engine units they are world-scale
    // landmarks (no 2.5-unit fit); the grammar scales them down to tree size.
    EXPECT_EQ(maple->role, "landmark");
    ASSERT_EQ(maple->variants.size(), 1u);
    // The maple keeps its stems and leaf cards; only the SketchUp groundcover meshes are dropped.
    ASSERT_EQ(maple->variants[0].nodeFilter.size(), 2u);
    EXPECT_EQ(maple->variants[0].nodeFilter[0], "stems");
    EXPECT_EQ(maple->variants[0].nodeFilter[1], "leaves");

    const PcgAsset* grass = FindPcgAsset(catalog, "rbdoo");
    ASSERT_NE(grass, nullptr);
    EXPECT_EQ(grass->role, "groundcover");
    EXPECT_EQ(grass->alphaMode, "blend");
    EXPECT_FALSE(grass->collision);
    ASSERT_EQ(grass->variants.size(), 3u);
    for (const PcgAssetVariant& variant : grass->variants)
    {
        ASSERT_EQ(variant.lodNodes.size(), 3u) << variant.id;
    }
    EXPECT_GT(grass->Size().x, 0.0f);
    EXPECT_GT(grass->Size().y, 0.0f);

    // Poly Haven tree pack: multi-variant exports keep each variant's subtree through nodeFilter
    // (the loader's split `_meshN` children belong to the same variant).
    const PcgAsset* pine = FindPcgAsset(catalog, "pine_sapling_small");
    ASSERT_NE(pine, nullptr);
    EXPECT_EQ(pine->role, "landmark");
    ASSERT_EQ(pine->variants.size(), 3u);
    for (const PcgAssetVariant& variant : pine->variants)
    {
        ASSERT_EQ(variant.lodNodes.size(), 1u) << variant.id;
        ASSERT_EQ(variant.nodeFilter.size(), 1u) << variant.id;
        EXPECT_EQ(variant.nodeFilter[0], variant.lodNodes[0]) << variant.id;
    }
    const PcgAsset* quiver = FindPcgAsset(catalog, "quiver_tree_01");
    ASSERT_NE(quiver, nullptr);
    EXPECT_EQ(quiver->role, "landmark");
    ASSERT_EQ(quiver->variants.size(), 1u);
    ASSERT_EQ(quiver->variants[0].nodeFilter.size(), 1u);
    EXPECT_EQ(quiver->variants[0].nodeFilter[0], "quiver_tree_01");
    const PcgAsset* deadTrunk = FindPcgAsset(catalog, "dead_tree_trunk_02");
    ASSERT_NE(deadTrunk, nullptr);
    EXPECT_EQ(deadTrunk->role, "prop");

    // Added Poly Haven packs: multi-shape assets name their nodes `<id>_a`, `<id>_rock01`, ...
    // and keep each suffix as a selectable variant; single-node rocks/cliffs stay one variant.
    const PcgAsset* othonna = FindPcgAsset(catalog, "othonna_cerarioides");
    ASSERT_NE(othonna, nullptr);
    EXPECT_EQ(othonna->role, "landmark");
    ASSERT_EQ(othonna->variants.size(), 7u);
    EXPECT_EQ(othonna->variants[0].id, "a");
    ASSERT_EQ(othonna->variants[0].nodeFilter.size(), 1u);
    EXPECT_EQ(othonna->variants[0].nodeFilter[0], "othonna_cerarioides_a");
    const PcgAsset* searsia = FindPcgAsset(catalog, "searsia_lucida");
    ASSERT_NE(searsia, nullptr);
    ASSERT_EQ(searsia->variants.size(), 7u);
    EXPECT_EQ(searsia->variants[0].id, "a");
    EXPECT_EQ(searsia->variants[0].nodeFilter[0], "searsia_lucida_a_LOD0");
    const PcgAsset* shrub = FindPcgAsset(catalog, "shrub_02");
    ASSERT_NE(shrub, nullptr);
    EXPECT_EQ(shrub->role, "landmark");
    ASSERT_EQ(shrub->variants.size(), 4u);
    EXPECT_EQ(shrub->variants[0].id, "a");

    const PcgAsset* mossRocks = FindPcgAsset(catalog, "rock_moss_set_01");
    ASSERT_NE(mossRocks, nullptr);
    EXPECT_EQ(mossRocks->role, "prop");
    ASSERT_EQ(mossRocks->variants.size(), 6u);
    EXPECT_EQ(mossRocks->variants[0].id, "rock01");
    EXPECT_EQ(mossRocks->variants[0].nodeFilter[0], "rock_moss_set_01_rock01");
    const PcgAsset* boulder = FindPcgAsset(catalog, "boulder_01");
    ASSERT_NE(boulder, nullptr);
    EXPECT_EQ(boulder->role, "prop");
    const PcgAsset* cliff = FindPcgAsset(catalog, "namaqualand_cliff_02");
    ASSERT_NE(cliff, nullptr);
    EXPECT_EQ(cliff->role, "landmark");

    // Snow items (Quixel/Fab conversions): the snow pile file also carries the older pile node
    // as a second variant; the new pile is the default variant.
    const PcgAsset* snowPile = FindPcgAsset(catalog, "xfsgaggab");
    ASSERT_NE(snowPile, nullptr);
    EXPECT_EQ(snowPile->role, "prop");
    ASSERT_EQ(snowPile->variants.size(), 2u);
    EXPECT_EQ(snowPile->variants[0].id, "default");
    EXPECT_EQ(snowPile->variants[0].nodeFilter[0], "xfsgaggab_LOD0_TIER1_000_MatID_1_0");
    const PcgAsset* snowBank = FindPcgAsset(catalog, "vcyiedgfa");
    ASSERT_NE(snowBank, nullptr);
    EXPECT_EQ(snowBank->role, "prop");
    ASSERT_EQ(snowBank->variants.size(), 1u);

    // Loose world-scale tree glTFs exported at the catalog root: one default variant filtered to
    // the species root node (keeping bark and leaf), cutout-foliage alpha mode and the landmark
    // role so the authored metre scale is preserved.
    const char* const looseTreeIds[] = {
        "atlas_cedar",
        "big_sagebrush",
        "coast_redwood",
        "deodar_cedar",
        "norfolk_island_pine",
        "norway_spruce",
        "rosemary",
        "western_redcedar",
    };
    for (const char* id : looseTreeIds)
    {
        const PcgAsset* tree = FindPcgAsset(catalog, id);
        ASSERT_NE(tree, nullptr) << id;
        EXPECT_EQ(tree->role, "landmark") << id;
        EXPECT_EQ(tree->alphaMode, "mask") << id;
        ASSERT_EQ(tree->variants.size(), 1u) << id;
        EXPECT_EQ(tree->variants[0].id, "default") << id;
        ASSERT_EQ(tree->variants[0].nodeFilter.size(), 1u) << id;
        EXPECT_FALSE(tree->variants[0].nodeFilter[0].empty()) << id;
    }
    const PcgAsset* redwood = FindPcgAsset(catalog, "coast_redwood");
    ASSERT_NE(redwood, nullptr);
    EXPECT_GT(redwood->Size().y, 20.0f);
    EXPECT_EQ(redwood->variants[0].nodeFilter[0], "Coast Redwood");

    for (const PcgAsset& asset : catalog.assets)
    {
        EXPECT_FALSE(asset.source.empty());
        EXPECT_TRUE(std::filesystem::exists(catalog.root / asset.source))
            << asset.id << " -> " << asset.source;
        EXPECT_GT(asset.boundsMax.x, asset.boundsMin.x) << asset.id;
        EXPECT_GT(asset.boundsMax.y, asset.boundsMin.y) << asset.id;
        EXPECT_FALSE(asset.variants.empty());
        // Groundcover assets need a LOD chain; props/landmarks may load the whole model.
        if (asset.role == "groundcover")
        {
            EXPECT_FALSE(asset.variants[0].lodNodes.empty()) << asset.id;
        }
    }
}

} // namespace
} // namespace mukki
