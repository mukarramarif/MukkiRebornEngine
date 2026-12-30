#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace mukki
{

// A small project manifest tying a loadable game module to its default scene and asset roots:
//   { "name": "...", "gameModule": "mukki_game_flight",
//     "defaultScene": "Scenes/flight.scene.mres", "assetRoots": ["../../AssetLibrary"] }
struct ProjectManifest
{
    std::filesystem::path manifestPath{};
    std::filesystem::path projectDirectory{};
    std::string name{};
    std::string gameModule{};
    std::string defaultScene{};
    std::vector<std::filesystem::path> assetRoots{};

    [[nodiscard]] static bool Load(
        const std::filesystem::path& manifestPath,
        ProjectManifest& out,
        std::string& error);

    // Resolves the game module relative to the manifest/project directory, falling back to the
    // executable directory when only a module base name is authored.
    [[nodiscard]] std::filesystem::path ResolveModulePath(const std::filesystem::path& executableDirectory) const;

    // Resolves the default scene (.mres preferred, falling back to a sibling .json authoring file).
    [[nodiscard]] std::filesystem::path ResolveDefaultScenePath() const;
};

// Resolves an explicit module path or bare module name (applying the platform prefix/suffix) by
// searching the provided directories and the current directory.
[[nodiscard]] std::filesystem::path ResolveGameModulePath(
    const std::string& moduleName,
    const std::vector<std::filesystem::path>& searchDirectories);

} // namespace mukki
