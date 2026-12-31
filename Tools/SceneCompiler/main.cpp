#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "Core/Game/GameModule.h"
#include "Core/Game/ProjectManifest.h"
#include "Scene/SceneBinary.h"
#include "Scene/SceneComponentRegistry.h"
#include "Scene/SceneJson.h"
#include "Utilities/DynamicLibrary.h"
#include "Utilities/Log.h"
#include "Utilities/PathUtils.h"

namespace
{

void PrintUsage()
{
    std::fprintf(
        stderr,
        "usage: mukki_scene_compiler <scene.json> [scene.mres] [--asset-root <directory>]\n"
        "       [--game <module>] [--project <project.json>]\n");
}

bool ValidateComponents(
    const mukki::SceneDescription& scene,
    const mukki::SceneComponentRegistry& registry,
    std::string& error)
{
    for (const mukki::SceneObject& object : scene.objects)
    {
        for (const mukki::SceneComponentData& component : object.components)
        {
            const mukki::SceneComponentRegistry::Entry* entry = registry.FindByName(component.name);
            if (entry == nullptr)
            {
                error = "scene object '" + object.name + "' uses unknown component '" + component.name +
                        "' (load the owning game module with --game <module> or --project <manifest>)";
                return false;
            }
            if (entry->version != component.version)
            {
                error = "scene object '" + object.name + "' component '" + component.name +
                        "' uses schema version " + std::to_string(component.version) +
                        ", but the registered serializer expects version " + std::to_string(entry->version);
                return false;
            }
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    std::filesystem::path input{};
    std::filesystem::path output{};
    std::filesystem::path assetRoot{};
    std::filesystem::path projectPath{};
    std::string gameModuleArg{};

    for (int index = 1; index < argc; ++index)
    {
        if (std::strcmp(argv[index], "--asset-root") == 0 && index + 1 < argc)
        {
            assetRoot = argv[++index];
        }
        else if (std::strcmp(argv[index], "--game") == 0 && index + 1 < argc)
        {
            gameModuleArg = argv[++index];
        }
        else if (std::strcmp(argv[index], "--project") == 0 && index + 1 < argc)
        {
            projectPath = argv[++index];
        }
        else if (std::strcmp(argv[index], "--help") == 0 || std::strcmp(argv[index], "-h") == 0)
        {
            PrintUsage();
            return EXIT_SUCCESS;
        }
        else if (input.empty())
        {
            input = argv[index];
        }
        else if (output.empty())
        {
            output = argv[index];
        }
        else
        {
            std::fprintf(stderr, "unexpected argument: %s\n", argv[index]);
            PrintUsage();
            return EXIT_FAILURE;
        }
    }

    mukki::Log::Init(mukki::LogConfig{});
    int exitCode = EXIT_SUCCESS;

    try
    {
        const std::filesystem::path executableDirectory =
            std::filesystem::absolute(argv[0]).parent_path();
        mukki::ProjectManifest manifest{};
        if (!projectPath.empty())
        {
            std::string error{};
            if (!mukki::ProjectManifest::Load(projectPath, manifest, error))
            {
                MRE_ERROR("{}", error);
                mukki::Log::Shutdown();
                return EXIT_FAILURE;
            }
            if (input.empty())
            {
                input = manifest.ResolveDefaultScenePath();
                if (input.extension() == ".mres")
                {
                    std::filesystem::path jsonPath = input;
                    jsonPath.replace_extension(".json");
                    input = jsonPath;
                }
            }
        }

        if (input.empty())
        {
            PrintUsage();
            mukki::Log::Shutdown();
            return EXIT_FAILURE;
        }
        if (output.empty())
        {
            output = input;
            output.replace_extension(".mres");
        }

        mukki::SceneComponentRegistry registry{};
        mukki::RegisterEngineSceneComponents(registry);
        mukki::DynamicLibrary moduleLibrary{};
        std::unique_ptr<mukki::IGameModule> gameModule{};

        std::filesystem::path modulePath{};
        if (!gameModuleArg.empty())
        {
            modulePath = mukki::ResolveGameModulePath(
                gameModuleArg, {executableDirectory, std::filesystem::current_path()});
        }
        else if (!manifest.gameModule.empty())
        {
            modulePath = manifest.ResolveModulePath(executableDirectory);
        }

        if (!modulePath.empty())
        {
            std::string error{};
            if (!moduleLibrary.Load(modulePath, error))
            {
                MRE_ERROR("{}", error);
                mukki::Log::Shutdown();
                return EXIT_FAILURE;
            }
            void* symbol = moduleLibrary.GetSymbol("MreCreateGameModule", error);
            if (symbol == nullptr)
            {
                MRE_ERROR("{}", error);
                mukki::Log::Shutdown();
                return EXIT_FAILURE;
            }
            const auto createModule = reinterpret_cast<mukki::CreateGameModuleFn>(symbol);
            mukki::IGameModule* rawModule = createModule(mukki::kGameModuleAbiVersion);
            if (rawModule == nullptr)
            {
                MRE_ERROR("game module '{}' rejected engine ABI version {}", mukki::PathToUtf8(modulePath),
                          mukki::kGameModuleAbiVersion);
                mukki::Log::Shutdown();
                return EXIT_FAILURE;
            }
            gameModule.reset(rawModule);
            mukki::GameRegistry gameRegistry{registry};
            gameModule->Register(gameRegistry);
            MRE_INFO("Loaded game module '{}' for scene component validation", mukki::PathToUtf8(modulePath));
        }

        mukki::SceneDescription scene{};
        std::string error{};
        if (!mukki::SceneJson::Load(input, scene, error))
        {
            MRE_ERROR("{}", error);
            mukki::Log::Shutdown();
            return EXIT_FAILURE;
        }
        if (!ValidateComponents(scene, registry, error))
        {
            MRE_ERROR("{}", error);
            mukki::Log::Shutdown();
            return EXIT_FAILURE;
        }

        if (!assetRoot.empty())
        {
            std::error_code pathError{};
            const std::filesystem::path canonical = std::filesystem::weakly_canonical(assetRoot, pathError);
            scene.assetRoot = pathError ? assetRoot : canonical;
        }

        // Validate the PCG decorations block against its catalog and embed the program source
        // into the binary so the engine never reads the .pcgg file at runtime.
        if (!mukki::PrepareSceneDecorations(scene, error))
        {
            MRE_ERROR("{}", error);
            mukki::Log::Shutdown();
            return EXIT_FAILURE;
        }
        if (scene.decorations.enabled)
        {
            MRE_INFO(
                "Embedded the decorations program '{}'",
                scene.decorations.programPath.empty()
                    ? std::string{"<inline>"}
                    : mukki::PathToUtf8(scene.decorations.programPath));
        }

        if (!mukki::SceneBinary::Write(output, scene, error))
        {
            MRE_ERROR("{}", error);
            mukki::Log::Shutdown();
            return EXIT_FAILURE;
        }

        MRE_INFO(
            "Compiled '{}' -> '{}' ({} objects, {} lights)",
            mukki::PathToUtf8(input),
            mukki::PathToUtf8(output),
            scene.objects.size(),
            scene.lights.size());
    }
    catch (const std::exception& exception)
    {
        MRE_CRITICAL("Unhandled exception: {}", exception.what());
        exitCode = EXIT_FAILURE;
    }

    mukki::Log::Shutdown();
    return exitCode;
}
