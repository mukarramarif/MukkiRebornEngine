#include "Core/Game/ProjectManifest.h"
#include "Runtime/RuntimeHost.h"
#include "Utilities/DynamicLibrary.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace
{

using namespace mukki;

TEST(DynamicLibrary, ReportsMissingModule)
{
    DynamicLibrary library{};
    std::string error{};
    EXPECT_FALSE(library.Load(std::filesystem::path{"definitely_missing_game_module.dll"}, error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(library.IsLoaded());
}

TEST(DynamicLibrary, FormatsPlatformModuleName)
{
    const std::string formatted = DynamicLibrary::FormatModuleName("mukki_game_flight");
    EXPECT_FALSE(formatted.empty());
#ifdef _WIN32
    EXPECT_EQ(formatted, "mukki_game_flight.dll");
#else
    EXPECT_NE(formatted.find("mukki_game_flight"), std::string::npos);
#endif
    EXPECT_EQ(DynamicLibrary::FormatModuleName("custom.so"), "custom.so");
}

TEST(ProjectManifest, LoadsFlightProjectAndResolvesScene)
{
    const std::filesystem::path manifestPath =
        std::filesystem::path{MRE_SOURCE_DIR} / "Games/Flight/flight.project.json";
    ProjectManifest manifest{};
    std::string error{};
    ASSERT_TRUE(ProjectManifest::Load(manifestPath, manifest, error)) << error;
    EXPECT_EQ(manifest.name, "Flight Fighter");
    EXPECT_EQ(manifest.gameModule, "mukki_game_flight");
    EXPECT_FALSE(manifest.assetRoots.empty());

    const std::filesystem::path scenePath = manifest.ResolveDefaultScenePath();
    EXPECT_TRUE(std::filesystem::exists(scenePath)) << scenePath.string();
    EXPECT_TRUE(scenePath.filename() == "flight.scene.json" || scenePath.filename() == "flight.scene.mres");
}

TEST(ProjectManifest, RejectsMissingAndInvalidManifests)
{
    ProjectManifest manifest{};
    std::string error{};
    EXPECT_FALSE(ProjectManifest::Load(std::filesystem::path{"missing.project.json"}, manifest, error));
    EXPECT_FALSE(error.empty());

    const std::filesystem::path invalidPath =
        std::filesystem::temp_directory_path() / "mukki_invalid_project_manifest_test.json";
    {
        std::ofstream stream{invalidPath, std::ios::binary};
        stream << "{ \"name\": \"Broken\" }";
    }
    error.clear();
    EXPECT_FALSE(ProjectManifest::Load(invalidPath, manifest, error));
    EXPECT_NE(error.find("gameModule"), std::string::npos);
    std::error_code removeError{};
    std::filesystem::remove(invalidPath, removeError);
}

#ifdef MRE_GAME_MODULE_DIR
TEST(RuntimeHost, LoadsFlightModuleThroughDynamicBoundary)
{
    const std::filesystem::path modulePath =
        std::filesystem::path{MRE_GAME_MODULE_DIR} / DynamicLibrary::FormatModuleName("mukki_game_flight");
    ASSERT_TRUE(std::filesystem::exists(modulePath)) << modulePath.string();

    RuntimeHost host{};
    EXPECT_FALSE(host.HasModule());
    std::string error{};
    ASSERT_TRUE(host.LoadModule(modulePath, error)) << error;
    EXPECT_TRUE(host.HasModule());
    EXPECT_EQ(host.GetModuleInfo().name, "Flight Fighter");
    EXPECT_FALSE(host.HasSession());

    host.UnloadModule();
    EXPECT_FALSE(host.HasModule());

    // Reloading after unload rebuilds the registry from the module and still works.
    ASSERT_TRUE(host.LoadModule(modulePath, error)) << error;
    EXPECT_TRUE(host.HasModule());
}
#endif

} // namespace
