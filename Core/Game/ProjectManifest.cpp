#include "Core/Game/ProjectManifest.h"

#include <fstream>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include "Utilities/DynamicLibrary.h"
#include "Utilities/PathUtils.h"

namespace mukki
{

namespace
{

bool PathExists(const std::filesystem::path& path)
{
    std::error_code error{};
    return std::filesystem::exists(path, error);
}

std::filesystem::path AbsoluteIfPossible(const std::filesystem::path& path)
{
    std::error_code error{};
    const std::filesystem::path canonical = std::filesystem::weakly_canonical(path, error);
    return error ? path.lexically_normal() : canonical;
}

} // namespace

bool ProjectManifest::Load(const std::filesystem::path& manifestPath, ProjectManifest& out, std::string& error)
{
    error.clear();
    out = ProjectManifest{};

    std::ifstream stream{manifestPath, std::ios::binary};
    if (!stream)
    {
        error = "project manifest not found: " + PathToUtf8(manifestPath);
        return false;
    }

    nlohmann::json root;
    try
    {
        stream >> root;
    }
    catch (const std::exception& exception)
    {
        error = "project manifest '" + PathToUtf8(manifestPath) + "' is not valid JSON: " + exception.what();
        return false;
    }
    if (!root.is_object())
    {
        error = "project manifest must be a JSON object";
        return false;
    }

    out.manifestPath = AbsoluteIfPossible(manifestPath);
    out.projectDirectory = out.manifestPath.parent_path();
    out.name = root.value("name", std::string{});
    out.gameModule = root.value("gameModule", std::string{});
    out.defaultScene = root.value("defaultScene", std::string{});

    if (root.contains("assetRoots") && root["assetRoots"].is_array())
    {
        for (const nlohmann::json& entry : root["assetRoots"])
        {
            if (!entry.is_string())
            {
                continue;
            }
            std::filesystem::path rootPath = PathFromUtf8(entry.get<std::string>());
            if (rootPath.is_relative())
            {
                rootPath = out.projectDirectory / rootPath;
            }
            out.assetRoots.push_back(AbsoluteIfPossible(rootPath));
        }
    }

    if (out.gameModule.empty())
    {
        error = "project manifest is missing 'gameModule'";
        return false;
    }
    return true;
}

std::filesystem::path ProjectManifest::ResolveModulePath(const std::filesystem::path& executableDirectory) const
{
    std::vector<std::filesystem::path> directories{};
    if (!projectDirectory.empty())
    {
        directories.push_back(projectDirectory);
        directories.push_back(projectDirectory / "bin");
    }
    if (!executableDirectory.empty())
    {
        directories.push_back(executableDirectory);
    }
    return ResolveGameModulePath(gameModule, directories);
}

std::filesystem::path ProjectManifest::ResolveDefaultScenePath() const
{
    if (defaultScene.empty())
    {
        return {};
    }
    std::filesystem::path scenePath = PathFromUtf8(defaultScene);
    if (scenePath.is_relative())
    {
        scenePath = projectDirectory / scenePath;
    }
    if (PathExists(scenePath))
    {
        return AbsoluteIfPossible(scenePath);
    }
    if (scenePath.extension() == ".mres")
    {
        std::filesystem::path jsonPath = scenePath;
        jsonPath.replace_extension(".json");
        if (PathExists(jsonPath))
        {
            return AbsoluteIfPossible(jsonPath);
        }
    }
    if (scenePath.extension() == ".json")
    {
        std::filesystem::path binaryPath = scenePath;
        binaryPath.replace_extension(".mres");
        if (PathExists(binaryPath))
        {
            return AbsoluteIfPossible(binaryPath);
        }
    }
    return AbsoluteIfPossible(scenePath);
}

std::filesystem::path ResolveGameModulePath(
    const std::string& moduleName,
    const std::vector<std::filesystem::path>& searchDirectories)
{
    if (moduleName.empty())
    {
        return {};
    }

    const std::filesystem::path requested = PathFromUtf8(moduleName);
    if (requested.is_absolute())
    {
        const std::filesystem::path withExtension =
            requested.has_extension() ? requested : std::filesystem::path{DynamicLibrary::FormatModuleName(moduleName)};
        if (!requested.has_extension())
        {
            const std::filesystem::path parent = requested.parent_path();
            return AbsoluteIfPossible(parent / DynamicLibrary::FormatModuleName(PathToUtf8(requested.filename())));
        }
        return AbsoluteIfPossible(withExtension);
    }

    const std::string formatted = requested.has_extension() ? moduleName : DynamicLibrary::FormatModuleName(moduleName);
    for (const std::filesystem::path& directory : searchDirectories)
    {
        if (directory.empty())
        {
            continue;
        }
        const std::filesystem::path candidate = directory / PathFromUtf8(moduleName);
        if (PathExists(candidate))
        {
            return AbsoluteIfPossible(candidate);
        }
        const std::filesystem::path formattedCandidate = directory / PathFromUtf8(formatted);
        if (PathExists(formattedCandidate))
        {
            return AbsoluteIfPossible(formattedCandidate);
        }
    }
    return AbsoluteIfPossible(searchDirectories.empty() ? PathFromUtf8(formatted) : searchDirectories.front() / PathFromUtf8(formatted));
}

} // namespace mukki
