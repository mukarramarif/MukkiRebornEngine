#include "PcgCatalog.h"

#include "Assets/ModelLoader.h"
#include "Utilities/Log.h"
#include "Utilities/PathUtils.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>

#include <nlohmann/json.hpp>

namespace mukki
{
namespace
{

using Json = nlohmann::json;

// Maps Poly Haven / Quixel environment tags onto the engine's terrain biomes. Unknown tags are
// ignored so adding new source assets never invalidates existing programs.
void AppendBiomesForEnvironment(const std::string& environment, std::vector<std::string>& biomes)
{
    const auto appendUnique = [&biomes](const char* biome) {
        if (std::find(biomes.begin(), biomes.end(), biome) == biomes.end())
        {
            biomes.emplace_back(biome);
        }
    };

    if (environment == "grassland biome")
    {
        appendUnique("grassland");
    }
    else if (environment == "forest biome" || environment == "rainforest biome")
    {
        appendUnique("forest");
    }
    else if (environment == "taiga biome")
    {
        appendUnique("forest");
        appendUnique("rock");
    }
    else if (environment == "tundra biome")
    {
        appendUnique("rock");
        appendUnique("snow");
    }
    else if (environment == "desert biome")
    {
        appendUnique("grassland");
        appendUnique("rock");
    }
    else if (environment == "rural")
    {
        appendUnique("grassland");
    }
}

// Splits an extracted glTF node name into a variant id and a LOD index:
//   "SM_rbdoo_VarA"       -> variant "VarA", lod 0
//   "SM_rbdoo_VarA_LOD1"  -> variant "VarA", lod 1
//   "vdspdazqa_LOD0_TIER2_000" -> variant "default", lod 0
bool ParseNodeName(
    std::string_view assetId,
    std::string_view nodeName,
    std::string& outVariant,
    std::uint32_t& outLod)
{
    std::string base{nodeName};
    std::uint32_t lod = 0;

    const std::size_t lodPos = base.find("_LOD");
    if (lodPos != std::string::npos)
    {
        const std::size_t digitStart = lodPos + 4;
        std::size_t digitEnd = digitStart;
        while (digitEnd < base.size() && std::isdigit(static_cast<unsigned char>(base[digitEnd])))
        {
            ++digitEnd;
        }
        if (digitEnd > digitStart)
        {
            lod = static_cast<std::uint32_t>(std::stoul(base.substr(digitStart, digitEnd - digitStart)));
        }
        base.resize(lodPos);
    }

    // The model loader splits multi-primitive mesh nodes into "<name>" plus "<name>_meshN"
    // children; both belong to the same variant/LOD group, and the node filter keeps the main
    // node's subtree so the split geometry travels with it.
    const std::size_t meshPos = base.rfind("_mesh");
    if (meshPos != std::string::npos && meshPos + 5u < base.size())
    {
        bool digits = true;
        for (std::size_t index = meshPos + 5u; index < base.size(); ++index)
        {
            if (!std::isdigit(static_cast<unsigned char>(base[index])))
            {
                digits = false;
                break;
            }
        }
        if (digits)
        {
            base.resize(meshPos);
        }
    }

    const std::size_t varPos = base.find("_Var");
    if (varPos != std::string::npos && varPos + 4 < base.size())
    {
        outVariant = base.substr(varPos + 1); // "VarA"
    }
    else if (base == assetId)
    {
        outVariant = "default";
    }
    else if (base.rfind(assetId, 0) == 0)
    {
        // Poly Haven multi-shape packs name their nodes `<id>_a`, `<id>_b`, `<id>_rock01`, ...;
        // keep the suffix as the variant id so every shape in the pack is selectable.
        std::string suffix = base.substr(assetId.size());
        while (!suffix.empty() && (suffix.front() == '_' || suffix.front() == '-'))
        {
            suffix.erase(suffix.begin());
        }
        outVariant = suffix.empty() ? "default" : std::move(suffix);
    }
    else
    {
        outVariant = std::move(base);
    }

    outLod = lod;
    return true;
}

} // namespace

const PcgAsset* FindPcgAsset(const PcgCatalog& catalog, std::string_view id)
{
    for (const PcgAsset& asset : catalog.assets)
    {
        if (asset.id == id)
        {
            return &asset;
        }
    }
    return nullptr;
}

bool LoadPcgCatalog(
    const std::filesystem::path& catalogPath,
    PcgCatalog& catalog,
    std::string& error)
{
    std::ifstream stream{catalogPath};
    if (!stream)
    {
        error = "failed to open catalog '" + PathToUtf8(catalogPath) + "'";
        return false;
    }

    Json root{};
    stream >> root;
    if (!root.is_object())
    {
        error = "catalog '" + PathToUtf8(catalogPath) + "' must be a JSON object";
        return false;
    }

    catalog = PcgCatalog{};
    catalog.version = root.value("version", 0u);
    catalog.root = catalogPath.parent_path().lexically_normal();
    if (catalog.root.empty())
    {
        catalog.root = ".";
    }

    const Json assets = root.value("assets", Json::array());
    if (!assets.is_array())
    {
        error = "catalog 'assets' must be an array";
        return false;
    }

    catalog.assets.reserve(assets.size());
    for (const Json& node : assets)
    {
        if (!node.is_object())
        {
            error = "catalog asset entries must be objects";
            return false;
        }

        PcgAsset asset{};
        asset.id = node.value("id", std::string{});
        asset.name = node.value("name", asset.id);
        asset.source = PathFromUtf8(node.value("source", std::string{}));
        asset.role = node.value("role", std::string{"prop"});
        if (const Json biomes = node.value("biomes", Json::array()); biomes.is_array())
        {
            for (const Json& biome : biomes)
            {
                if (biome.is_string())
                {
                    asset.biomes.push_back(biome.get<std::string>());
                }
            }
        }
        asset.alphaMode = node.value("alphaMode", std::string{"opaque"});
        asset.collision = node.value("collision", true);
        asset.castShadows = node.value("castShadows", true);
        asset.gi = node.value("gi", true);

        const Json bounds = node.value("bounds", Json::object());
        const auto readVector = [&bounds](const char* key, glm::vec3& out) {
            if (const Json value = bounds.value(key, Json::array());
                value.is_array() && value.size() == 3u)
            {
                out = glm::vec3{
                    value[0].get<float>(),
                    value[1].get<float>(),
                    value[2].get<float>()};
            }
        };
        readVector("min", asset.boundsMin);
        readVector("max", asset.boundsMax);

        const Json variants = node.value("variants", Json::array());
        for (const Json& variant : variants)
        {
            PcgAssetVariant converted{};
            converted.id = variant.value("id", std::string{});
            if (const Json lods = variant.value("lodNodes", Json::array()); lods.is_array())
            {
                for (const Json& lodNode : lods)
                {
                    if (lodNode.is_string())
                    {
                        converted.lodNodes.push_back(lodNode.get<std::string>());
                    }
                }
            }
            if (const Json filter = variant.value("nodeFilter", Json::array()); filter.is_array())
            {
                for (const Json& nodeName : filter)
                {
                    if (nodeName.is_string())
                    {
                        converted.nodeFilter.push_back(nodeName.get<std::string>());
                    }
                }
            }
            asset.variants.push_back(std::move(converted));
        }

        if (const Json lodDistances = node.value("lodDistances", Json::array()); lodDistances.is_array())
        {
            for (const Json& distance : lodDistances)
            {
                if (distance.is_number())
                {
                    asset.lodDistances.push_back(distance.get<float>());
                }
            }
        }

        if (asset.id.empty() || asset.source.empty() || asset.variants.empty())
        {
            error = "catalog asset '" + asset.id + "' is missing its id, source or variants";
            return false;
        }

        catalog.assets.push_back(std::move(asset));
    }

    std::sort(
        catalog.assets.begin(),
        catalog.assets.end(),
        [](const PcgAsset& left, const PcgAsset& right) { return left.id < right.id; });
    return true;
}

bool SavePcgCatalog(
    const std::filesystem::path& catalogPath,
    const PcgCatalog& catalog,
    std::string& error)
{
    const auto vectorToJson = [](const glm::vec3& value) {
        return Json::array({value.x, value.y, value.z});
    };

    Json assets = Json::array();
    for (const PcgAsset& asset : catalog.assets)
    {
        Json variants = Json::array();
        for (const PcgAssetVariant& variant : asset.variants)
        {
            variants.push_back(Json{
                {"id", variant.id},
                {"lodNodes", Json(variant.lodNodes)},
                {"nodeFilter", Json(variant.nodeFilter)}});
        }

        assets.push_back(Json{
            {"id", asset.id},
            {"name", asset.name},
            {"source", PathToUtf8(asset.source.generic_string())},
            {"role", asset.role},
            {"biomes", Json(asset.biomes)},
            {"alphaMode", asset.alphaMode},
            {"collision", asset.collision},
            {"castShadows", asset.castShadows},
            {"gi", asset.gi},
            {"bounds",
             Json{{"min", vectorToJson(asset.boundsMin)}, {"max", vectorToJson(asset.boundsMax)}}},
            {"variants", std::move(variants)},
            {"lodDistances", Json(asset.lodDistances)}});
    }

    const Json root = Json{{"version", catalog.version}, {"assets", std::move(assets)}};

    std::ofstream stream{catalogPath, std::ios::trunc};
    if (!stream)
    {
        error = "failed to open catalog '" + PathToUtf8(catalogPath) + "' for writing";
        return false;
    }
    stream << root.dump(2) << "\n";
    return true;
}

bool ImportPcgCatalog(
    const std::filesystem::path& assetRoot,
    PcgCatalog& catalog,
    std::string& error)
{
    catalog = PcgCatalog{};
    catalog.version = 1;

    std::error_code pathError{};
    catalog.root = std::filesystem::weakly_canonical(assetRoot, pathError);
    if (pathError)
    {
        catalog.root = std::filesystem::absolute(assetRoot).lexically_normal();
    }

    if (!std::filesystem::is_directory(catalog.root, pathError))
    {
        error = "asset root '" + PathToUtf8(assetRoot) + "' is not a directory";
        return false;
    }

    const auto relativePath = [&catalog](const std::filesystem::path& absolute) {
        return std::filesystem::relative(absolute, catalog.root).lexically_normal();
    };

    // Find every Poly Haven metadata JSON under <root>/<asset>/gltf/...; the extracted glTF files
    // live in the same directory.
    std::vector<std::filesystem::path> metadataPaths{};
    for (const std::filesystem::directory_entry& entry :
         std::filesystem::directory_iterator{catalog.root})
    {
        if (!entry.is_directory())
        {
            continue;
        }
        const std::filesystem::path gltfDir = entry.path() / "gltf";
        if (!std::filesystem::is_directory(gltfDir))
        {
            continue;
        }
        for (const std::filesystem::directory_entry& nested :
             std::filesystem::recursive_directory_iterator{gltfDir})
        {
            if (nested.is_regular_file() && nested.path().extension() == ".json")
            {
                metadataPaths.push_back(nested.path());
            }
        }
    }
    std::sort(metadataPaths.begin(), metadataPaths.end());

    std::size_t skipped = 0;
    for (const std::filesystem::path& metadataPath : metadataPaths)
    {
        std::ifstream metadataStream{metadataPath};
        if (!metadataStream)
        {
            MRE_WARN("Failed to open PCG metadata '{}'", PathToUtf8(metadataPath));
            ++skipped;
            continue;
        }

        Json metadata{};
        metadataStream >> metadata;
        const std::string id = metadata.value("id", std::string{});
        const std::string name = metadata.value("name", std::string{});
        if (id.empty())
        {
            MRE_WARN("PCG metadata '{}' has no asset id", PathToUtf8(metadataPath));
            ++skipped;
            continue;
        }

        // Pick the extracted glTF: prefer the highest `<id>_tier_<n>.gltf` in the same folder and
        // fall back to the standard (non-UE) export.
        std::filesystem::path gltfPath{};
        {
            std::uint32_t bestTier = 0;
            bool foundTiered = false;
            for (const std::filesystem::directory_entry& entry :
                 std::filesystem::directory_iterator{metadataPath.parent_path()})
            {
                if (!entry.is_regular_file() || entry.path().extension() != ".gltf")
                {
                    continue;
                }
                const std::string filename = PathToUtf8(entry.path().stem());
                if (filename.rfind(id + "_tier_", 0) != 0)
                {
                    continue;
                }
                const std::string suffix = filename.substr(id.size() + std::string{"_tier_"}.size());
                std::uint32_t tier = 0;
                try
                {
                    tier = static_cast<std::uint32_t>(std::stoul(suffix));
                }
                catch (...)
                {
                    continue;
                }
                if (!foundTiered || tier > bestTier)
                {
                    bestTier = tier;
                    gltfPath = entry.path();
                    foundTiered = true;
                }
            }

            if (!foundTiered)
            {
                const std::filesystem::path standardDir = metadataPath.parent_path() / "standard";
                std::error_code standardError{};
                if (std::filesystem::is_directory(standardDir, standardError))
                {
                    for (const std::filesystem::directory_entry& entry :
                         std::filesystem::directory_iterator{standardDir})
                    {
                        if (entry.is_regular_file() && entry.path().extension() == ".gltf")
                        {
                            gltfPath = entry.path();
                            break;
                        }
                    }
                }
            }
        }

        if (gltfPath.empty())
        {
            MRE_WARN("PCG asset '{}' has no extracted glTF file", id);
            ++skipped;
            continue;
        }

        GltfModel model{};
        const GltfLoadOptions loadOptions{.skipImageDecode = true};
        if (!LoadModel(gltfPath, model, loadOptions))
        {
            MRE_WARN("Failed to load PCG asset '{}' from '{}'", id, PathToUtf8(gltfPath));
            ++skipped;
            continue;
        }

        // Group mesh nodes into variants ordered by their LOD suffix.
        std::vector<PcgAssetVariant> variants{};
        std::unordered_map<std::string, std::size_t> variantLookup{};
        for (const GltfNode& node : model.nodes)
        {
            if (node.meshIndex < 0 || node.boundsMin.x > node.boundsMax.x)
            {
                continue;
            }

            std::string variantId{};
            std::uint32_t lod = 0;
            ParseNodeName(id, node.name, variantId, lod);

            const auto existing = variantLookup.find(variantId);
            std::size_t variantIndex = 0;
            if (existing == variantLookup.end())
            {
                variantIndex = variants.size();
                variantLookup.emplace(variantId, variantIndex);
                variants.push_back(PcgAssetVariant{variantId, {}});
            }
            else
            {
                variantIndex = existing->second;
            }

            std::vector<std::string>& lodNodes = variants[variantIndex].lodNodes;
            if (lodNodes.size() <= lod)
            {
                lodNodes.resize(lod + 1u);
            }
            // Prefer the main node over its split "_meshN" children (shorter name wins).
            if (lodNodes[lod].empty() || node.name.size() < lodNodes[lod].size())
            {
                lodNodes[lod] = node.name;
            }
        }

        for (PcgAssetVariant& variant : variants)
        {
            variant.lodNodes.erase(
                std::remove(variant.lodNodes.begin(), variant.lodNodes.end(), std::string{}),
                variant.lodNodes.end());
        }
        variants.erase(
            std::remove_if(
                variants.begin(),
                variants.end(),
                [](const PcgAssetVariant& variant) { return variant.lodNodes.empty(); }),
            variants.end());

        if (variants.empty())
        {
            MRE_WARN("PCG asset '{}' has no mesh nodes", id);
            ++skipped;
            continue;
        }

        PcgAsset asset{};
        asset.id = id;
        asset.name = name;
        asset.source = relativePath(gltfPath);
        asset.boundsMin = glm::vec3{std::numeric_limits<float>::max()};
        asset.boundsMax = glm::vec3{std::numeric_limits<float>::lowest()};

        // Material alpha mode from the first LOD 0 primitive.
        for (const GltfNode& node : model.nodes)
        {
            if (node.meshIndex < 0 || node.boundsMin.x > node.boundsMax.x)
            {
                continue;
            }
            asset.boundsMin = glm::min(asset.boundsMin, node.boundsMin);
            asset.boundsMax = glm::max(asset.boundsMax, node.boundsMax);
        }
        if (!model.primitives.empty() && !model.materials.empty())
        {
            const GltfMaterial& material = model.materials[0];
            asset.alphaMode =
                material.alphaBlend ? "blend" : (material.alphaMask ? "mask" : "opaque");
        }

        const Json semanticTags = metadata.value("semanticTags", Json::object());
        if (const Json environments = semanticTags.value("environment", Json::array());
            environments.is_array())
        {
            for (const Json& environment : environments)
            {
                if (environment.is_string())
                {
                    AppendBiomesForEnvironment(environment.get<std::string>(), asset.biomes);
                }
            }
        }

        const float maxSizeMeters = semanticTags.value("maxSize", 0.0f);
        const Json categories = metadata.value("categories", Json::array());
        const bool isPlant = [&categories, &id]() {
            bool tree = id.find("tree") != std::string::npos || id.find("pine") != std::string::npos ||
                        id.find("fir") != std::string::npos;
            for (const Json& category : categories)
            {
                if (!category.is_string())
                {
                    continue;
                }
                const std::string text = category.get<std::string>();
                if (text.find("tree") != std::string::npos)
                {
                    tree = true;
                }
            }
            if (tree)
            {
                return false; // trees are landmarks/props even when tagged as plants
            }
            for (const Json& category : categories)
            {
                if (!category.is_string())
                {
                    continue;
                }
                const std::string text = category.get<std::string>();
                if (text.find("plant") != std::string::npos || text.find("grass") != std::string::npos)
                {
                    return true;
                }
            }
            return id.find("grass") != std::string::npos;
        }();
        asset.role = isPlant ? "groundcover" : (maxSizeMeters >= 8.0f ? "landmark" : "prop");
        // Props/landmarks load one variant at a time: keep the variant's LOD 0 subtree when the
        // source glTF packs several variants into one file (Poly Haven tree packs).
        if (asset.role != "groundcover")
        {
            for (PcgAssetVariant& variant : variants)
            {
                if (variant.nodeFilter.empty() && !variant.lodNodes.empty())
                {
                    variant.nodeFilter.push_back(variant.lodNodes.front());
                }
            }
        }
        asset.collision = asset.role != "groundcover";
        asset.castShadows = asset.role != "groundcover";
        asset.gi = asset.role != "groundcover";
        asset.variants = std::move(variants);

        catalog.assets.push_back(std::move(asset));
        const PcgAsset& imported = catalog.assets.back();
        MRE_INFO(
            "PCG catalog: imported '{}' ({}, {} variants, {} m)",
            imported.id,
            imported.role,
            imported.variants.size(),
            imported.Size().x);
    }

    // Plain `<folder>/scene.gltf` exports without Poly Haven metadata (hand-placed assets like
    // tree/ and tree2/). Ids come from the folder names; the role is derived from the authored
    // bounds. Assets exported with overlapping LOD copies or multi-tree kits list the node
    // subtrees to keep per variant in `plainVariants` (all other nodes are dropped when the
    // variant loads). The first variant is the default used when a rule does not pick one.
    struct PlainVariantSpec
    {
        std::string id{};
        std::vector<std::string> nodeFilter{};
    };
    static const std::unordered_map<std::string, std::vector<PlainVariantSpec>> plainVariants = {
        // tree2 (sugar maple) keeps the stems AND the leaf cards, dropping only the SketchUp
        // groundcover meshes. Keeping just the branch levels left the trees leafless.
        {"tree2", {{"default", {"stems", "leaves"}}}},
        // tree/ is the EZTree kit: seven distinct trees/bushes laid out in one export. The whole
        // kit stays as the default forest ribbon; the extra variants isolate each tree shape so
        // ornaments can scatter individual trees.
        {"tree",
         {
             {"default", {}},
             {"Large", {"Tree EZTree0.Large"}},
             {"Medium010", {"Tree EZTree0.Medium010"}},
             {"Medium011", {"Tree EZTree0.Medium011"}},
             {"Bush006", {"Tree EZTree1.Bush006"}},
             {"Large001", {"Tree EZTree1.Large001"}},
             {"Large009", {"Tree EZTree1.Large009"}},
             {"Medium002", {"Tree EZTree1.Medium002"}},
         }},
    };
    for (const std::filesystem::directory_entry& entry :
         std::filesystem::directory_iterator{catalog.root})
    {
        if (!entry.is_directory())
        {
            continue;
        }
        const std::string id = PathToUtf8(entry.path().filename());
        if (FindPcgAsset(catalog, id) != nullptr)
        {
            continue; // already imported through its metadata JSON
        }
        const std::filesystem::path gltfPath = entry.path() / "scene.gltf";
        std::error_code gltfError{};
        if (!std::filesystem::is_regular_file(gltfPath, gltfError))
        {
            continue;
        }

        GltfModel model{};
        const GltfLoadOptions loadOptions{.skipImageDecode = true};
        if (!LoadModel(gltfPath, model, loadOptions))
        {
            MRE_WARN("Failed to load PCG asset '{}' from '{}'", id, PathToUtf8(gltfPath));
            ++skipped;
            continue;
        }

        PcgAsset asset{};
        asset.id = id;
        asset.name = id;
        asset.source = relativePath(gltfPath);
        asset.boundsMin = glm::vec3{std::numeric_limits<float>::max()};
        asset.boundsMax = glm::vec3{std::numeric_limits<float>::lowest()};
        for (const GltfNode& node : model.nodes)
        {
            if (node.meshIndex < 0 || node.boundsMin.x > node.boundsMax.x)
            {
                continue;
            }
            asset.boundsMin = glm::min(asset.boundsMin, node.boundsMin);
            asset.boundsMax = glm::max(asset.boundsMax, node.boundsMax);
        }
        if (asset.boundsMin.x > asset.boundsMax.x)
        {
            MRE_WARN("PCG asset '{}' has no mesh nodes", id);
            ++skipped;
            continue;
        }
        for (const GltfMaterial& material : model.materials)
        {
            if (material.alphaBlend)
            {
                asset.alphaMode = "blend";
                break;
            }
            if (material.alphaMask)
            {
                asset.alphaMode = "mask";
            }
        }

        const glm::vec3 size = asset.Size();
        const float maxExtent = std::max({size.x, size.y, size.z});
        asset.role = maxExtent <= 5.0f ? "prop" : "landmark";
        asset.collision = true;
        asset.castShadows = true;
        asset.gi = true;
        if (id.find("tree") != std::string::npos)
        {
            asset.biomes.push_back("forest");
        }

        if (const auto specs = plainVariants.find(id); specs != plainVariants.end())
        {
            for (const PlainVariantSpec& spec : specs->second)
            {
                PcgAssetVariant variant{};
                variant.id = spec.id;
                variant.nodeFilter = spec.nodeFilter;
                asset.variants.push_back(std::move(variant));
            }
        }
        else
        {
            PcgAssetVariant variant{};
            variant.id = "default";
            asset.variants.push_back(std::move(variant));
        }

        catalog.assets.push_back(std::move(asset));
        const PcgAsset& imported = catalog.assets.back();
        MRE_INFO(
            "PCG catalog: imported plain asset '{}' ({}, {} m)",
            imported.id,
            imported.role,
            imported.Size().x);
    }

    // Loose world-scale tree glTFs exported straight into the asset root (Poly Haven treegen
    // downloads): self-contained 20-35 MB files with a species root node plus `bark` / `leaf`
    // children. Their metadata is listed manually rather than loading the glTFs during import
    // (parsing the embedded buffers/textures took seconds per tree); the bounds are the authored
    // world-space mesh-node bounds and the single `default` variant filters to the species root
    // subtree so both bark and leaf are kept. The exports are authored in metres, so the landmark
    // role keeps the world scale (no 2.5-unit prop fit) and enables static LODs.
    struct ManualTreeSpec
    {
        const char* id = "";
        const char* name = "";
        const char* source = "";
        const char* rootNode = "";
        std::vector<const char*> biomes{};
        glm::vec3 boundsMin{0.0f};
        glm::vec3 boundsMax{0.0f};
    };
    const std::array<ManualTreeSpec, 8> manualTrees{{
        {"atlas_cedar",
         "Atlas Cedar",
         "atlas-cedar-332.gltf",
         "Atlas Cedar",
         {"forest"},
         {-5.787525177001953f, 0.0f, -7.3355817794799805f},
         {9.801860809326172f, 17.405908584594727f, 6.1308417320251465f}},
        {"big_sagebrush",
         "Big Sagebrush",
         "big-sagebrush-32820.gltf",
         "Big Sagebrush",
         {"grassland", "rock"},
         {-1.0539040565490723f, -0.0017346853855997324f, -1.0411107540130615f},
         {0.9654923677444458f, 1.5870195627212524f, 1.0101077556610107f}},
        {"coast_redwood",
         "Coast Redwood",
         "coast-redwood-2091.gltf",
         "Coast Redwood",
         {"forest"},
         {-4.257051467895508f, 0.0f, -5.269786834716797f},
         {6.872186183929443f, 32.09475326538086f, 5.542391777038574f}},
        {"deodar_cedar",
         "Deodar Cedar",
         "deodar-cedar-2558.gltf",
         "Deodar Cedar",
         {"forest"},
         {-5.273308277130127f, 0.0f, -9.220926284790039f},
         {10.561671257019043f, 24.584766387939453f, 8.757574081420898f}},
        {"norfolk_island_pine",
         "Norfolk Island Pine",
         "norfolk-island-pine-5183.gltf",
         "Norfolk Island Pine",
         {"forest"},
         {-8.332357406616211f, 0.0f, -9.177796363830566f},
         {9.755244255065918f, 26.501583099365234f, 9.200600624084473f}},
        {"norway_spruce",
         "Norway Spruce",
         "norway-spruce-2203.gltf",
         "Norway Spruce",
         {"forest"},
         {-8.739103317260742f, 0.0f, -10.284684181213379f},
         {11.418387413024902f, 32.52993392944336f, 10.799657821655273f}},
        {"rosemary",
         "Rosemary",
         "rosemary-32641.gltf",
         "Rosemary",
         {"grassland", "rock"},
         {-0.8511311411857605f, -0.002876199083402753f, -0.7816144227981567f},
         {0.830014169216156f, 1.7748216390609741f, 0.8142293691635132f}},
        {"western_redcedar",
         "Western Redcedar",
         "western-redcedar-921004.gltf",
         "Western Redcedar",
         {"forest"},
         {-10.286035537719727f, -0.834631085395813f, -8.378620147705078f},
         {10.057637214660645f, 27.738210678100586f, 9.83407211303711f}},
    }};
    for (const ManualTreeSpec& spec : manualTrees)
    {
        if (FindPcgAsset(catalog, spec.id) != nullptr)
        {
            continue;
        }
        const std::filesystem::path sourcePath = catalog.root / spec.source;
        std::error_code sourceError{};
        if (!std::filesystem::is_regular_file(sourcePath, sourceError))
        {
            MRE_WARN("PCG loose tree '{}' is missing '{}'", spec.id, spec.source);
            ++skipped;
            continue;
        }
        PcgAsset asset{};
        asset.id = spec.id;
        asset.name = spec.name;
        asset.source = relativePath(sourcePath);
        asset.role = "landmark";
        asset.alphaMode = "mask";
        asset.collision = true;
        asset.castShadows = true;
        asset.gi = true;
        asset.boundsMin = spec.boundsMin;
        asset.boundsMax = spec.boundsMax;
        for (const char* biome : spec.biomes)
        {
            asset.biomes.emplace_back(biome);
        }
        PcgAssetVariant variant{};
        variant.id = "default";
        variant.lodNodes.emplace_back(spec.rootNode);
        variant.nodeFilter.emplace_back(spec.rootNode);
        asset.variants.push_back(std::move(variant));
        catalog.assets.push_back(std::move(asset));
        const PcgAsset& imported = catalog.assets.back();
        MRE_INFO(
            "PCG catalog: registered loose tree '{}' ({}, {} m)",
            imported.id,
            imported.role,
            imported.Size().y);
    }

    std::sort(
        catalog.assets.begin(),
        catalog.assets.end(),
        [](const PcgAsset& left, const PcgAsset& right) { return left.id < right.id; });

    if (catalog.assets.empty())
    {
        error = "no PCG assets could be imported from '" + PathToUtf8(assetRoot) +
                "' (skipped " + std::to_string(skipped) + ")";
        return false;
    }
    if (skipped > 0)
    {
        MRE_WARN("PCG catalog import skipped {} asset(s)", skipped);
    }
    return true;
}

} // namespace mukki
