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

    PcgCatalog catalog{};
    std::string error{};
    ASSERT_TRUE(ImportPcgCatalog(assetRoot, catalog, error)) << error;
    // 11 metadata-driven Poly Haven assets (the original 7 plus the added tree pack) plus the two
    // plain scene.gltf exports (tree, tree2).
    ASSERT_EQ(catalog.assets.size(), 13u);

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
