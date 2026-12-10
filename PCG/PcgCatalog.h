#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <glm/vec3.hpp>

namespace mukki
{

// One selectable mesh variant of a catalog asset. `lodNodes` lists the glTF node names in LOD
// order (LOD 0 first); the groundcover merge only draws the lowest LOD node. `nodeFilter` lists
// the node subtrees to keep when the variant loads as a prop (empty loads the whole model) so
// exports with overlapping LOD copies can be pruned to one detail level.
struct PcgAssetVariant
{
    std::string id{};
    std::vector<std::string> lodNodes{};
    std::vector<std::string> nodeFilter{};
};

// A decoration asset usable by the PCG grammar. Assets are described by a catalog JSON next to
// their source files so programs reference stable ids instead of the hashed folder layout.
struct PcgAsset
{
    std::string id{};
    std::string name{};
    // glTF path relative to the catalog root (the directory holding catalog.json).
    std::filesystem::path source{};
    // prop | groundcover | landmark
    std::string role = "prop";
    // Engine terrain biomes ("grassland", "forest", "beach", "rock", "snow") the asset is a
    // natural fit for, derived from the source metadata.
    std::vector<std::string> biomes{};
    // World-space Y-up bounds of the LOD 0 meshes in metres.
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
    // opaque | mask | blend, as detected from the source material.
    std::string alphaMode = "opaque";
    bool collision = true;
    bool castShadows = true;
    bool gi = true;
    std::vector<PcgAssetVariant> variants{};
    // Optional per-LOD switch distances in metres (one entry per LOD after the first).
    std::vector<float> lodDistances{};

    [[nodiscard]] glm::vec3 Size() const { return boundsMax - boundsMin; }
};

struct PcgCatalog
{
    std::uint32_t version = 1;
    // Absolute directory holding catalog.json (also the root the asset sources resolve against).
    std::filesystem::path root{};
    std::vector<PcgAsset> assets{};
};

[[nodiscard]] const PcgAsset* FindPcgAsset(const PcgCatalog& catalog, std::string_view id);

// Loads and validates a catalog.json. Returns false with `error` set on malformed input.
[[nodiscard]] bool LoadPcgCatalog(
    const std::filesystem::path& catalogPath,
    PcgCatalog& catalog,
    std::string& error);

// Serializes the catalog to a human readable JSON file.
[[nodiscard]] bool SavePcgCatalog(
    const std::filesystem::path& catalogPath,
    const PcgCatalog& catalog,
    std::string& error);

// Scans an AssetLibrary/PCG style folder (Poly Haven extracted glTF assets with their metadata
// JSON) and builds the catalog in memory. Assets that cannot be imported are skipped with a
// warning; returns false when nothing could be imported.
[[nodiscard]] bool ImportPcgCatalog(
    const std::filesystem::path& assetRoot,
    PcgCatalog& catalog,
    std::string& error);

} // namespace mukki
