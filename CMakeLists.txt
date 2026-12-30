cmake_minimum_required(VERSION 3.25)

project(MukkiRebornEngine
    VERSION 0.1.0
    DESCRIPTION "Vendor-agnostic game engine with a Vulkan RHI and a deferred renderer"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/W4 /permissive- /utf-8 /Zc:preprocessor /FS)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

option(MRE_BUILD_EDITOR "Build the generic editor executable" ON)
option(MRE_BUILD_SANDBOX "Build the transitional sandbox executable (alias copy of the editor)" ON)
option(MRE_BUILD_RUNTIME "Build the generic runtime executable" ON)
option(MRE_BUILD_GAMES "Build loadable game modules" ON)
option(MRE_BUILD_TESTS "Build the unit tests" ON)
option(MRE_ENABLE_TRACY "Enable Tracy profiler instrumentation" OFF)

find_package(Vulkan REQUIRED)
find_package(box3d CONFIG REQUIRED)
find_package(draco CONFIG REQUIRED)
find_package(glfw3 CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(VulkanMemoryAllocator CONFIG REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(unofficial-spirv-reflect CONFIG REQUIRED)
find_package(meshoptimizer CONFIG REQUIRED)
find_package(assimp CONFIG REQUIRED)
find_package(Threads REQUIRED)

find_path(MRE_MINIAUDIO_INCLUDE_DIR NAMES miniaudio.h)
if(NOT MRE_MINIAUDIO_INCLUDE_DIR)
    message(FATAL_ERROR "miniaudio.h not found; add the miniaudio vcpkg port to vcpkg.json")
endif()

if(MRE_ENABLE_TRACY)
    find_package(Tracy CONFIG REQUIRED)
endif()

# vcpkg places TracyClient.dll in an extra per-config subdirectory
# (debug/bin/Debug), which the app-local deployment step does not scan, so the
# executables that link the engine would fail to start. Copy it next to them.
function(mre_copy_tracy_runtime target)
    if(NOT WIN32 OR NOT MRE_ENABLE_TRACY)
        return()
    endif()
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:Tracy::TracyClient>"
            "$<TARGET_FILE_DIR:${target}>"
        VERBATIM
    )
endfunction()

# Copies the shared engine/core/game-module DLLs next to an executable. MSVC puts target outputs in
# a per-configuration directory; test and tool executables live in their own subdirectories and the
# Windows loader must find the DLLs next to the entry point.
function(mre_copy_shared_runtime target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:mukki_core>"
            "$<TARGET_FILE_DIR:${target}>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:mukki_engine>"
            "$<TARGET_FILE_DIR:${target}>"
        VERBATIM
    )
    if(TARGET mukki_game_flight)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:mukki_game_flight>"
                "$<TARGET_FILE_DIR:${target}>"
            VERBATIM
        )
    endif()
    mre_copy_tracy_runtime(${target})
endfunction()

find_path(MRE_STB_INCLUDE_DIR NAMES stb_image.h REQUIRED)
find_path(MRE_TINYGLTF_INCLUDE_DIR NAMES tiny_gltf.h REQUIRED)

find_program(MRE_SLANGC_EXECUTABLE
    NAMES slangc
    HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin"
    DOC "Slang compiler used to build .slang shaders at build time"
)

# Compiles the given .slang files (relative to the calling source dir) to SPIR-V
# and attaches the resulting custom target to `target`.
function(mre_add_slang_shaders target)
    if(NOT MRE_SLANGC_EXECUTABLE)
        message(WARNING "slangc was not found, shader compilation is disabled for '${target}'")
        return()
    endif()

    set(output_dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    set(spirv_outputs "")

    # Slang include dependencies are not tracked by the compiler invocation, so every shader
    # depends on all shaders in the directory. Without this, editing a shared include such as
    # gi_structs.slang leaves other shaders compiled against a stale struct layout, which reads
    # garbage indices and faults the GPU.
    if(ARGN)
        list(GET ARGN 0 mre_first_shader)
        get_filename_component(mre_shader_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/${mre_first_shader}" DIRECTORY)
        file(GLOB shader_sources "${mre_shader_directory}/*.slang")
    endif()

    foreach(shader IN LISTS ARGN)
        get_filename_component(shader_file_name "${shader}" NAME)
        string(REGEX REPLACE "\\.slang$" "" shader_name "${shader_file_name}")
        set(spirv "${output_dir}/${shader_name}.spv")
        add_custom_command(
            OUTPUT "${spirv}"
            COMMAND "${MRE_SLANGC_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/${shader}"
                -target spirv
                -matrix-layout-column-major
                -fvk-use-entrypoint-name
                -o "${spirv}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${shader}" ${shader_sources}
            COMMENT "Compiling Slang shader ${shader}"
            VERBATIM
        )
        list(APPEND spirv_outputs "${spirv}")
    endforeach()

    add_custom_target(${target}_shaders DEPENDS ${spirv_outputs})
    add_dependencies(${target} ${target}_shaders)
    set_target_properties(${target} PROPERTIES MRE_SHADER_OUTPUT_DIRECTORY "${output_dir}")

    add_custom_command(
        TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${output_dir}" "$<TARGET_FILE_DIR:${target}>/shaders"
        COMMENT "Copying compiled shaders next to ${target}"
        VERBATIM
    )
endfunction()

set(MRE_SHADERS
    Renderer/Shaders/gbuffer.vert.slang
    Renderer/Shaders/gbuffer.mesh.slang
    Renderer/Shaders/meshlet_cull.comp.slang
    Renderer/Shaders/gbuffer.frag.slang
    Renderer/Shaders/transparent.frag.slang
    Renderer/Shaders/lighting.vert.slang
    Renderer/Shaders/lighting.frag.slang
    Renderer/Shaders/cluster_culling.comp.slang
    Renderer/Shaders/shadow.vert.slang
    Renderer/Shaders/shadow.mesh.slang
    Renderer/Shaders/shadow_cull.comp.slang
    Renderer/Shaders/shadow.frag.slang
    Renderer/Shaders/gi_trace.comp.slang
    Renderer/Shaders/gi_temporal.comp.slang
    Renderer/Shaders/gi_atrous.comp.slang
    Renderer/Shaders/gi_upsample.comp.slang
    Renderer/Shaders/gi_probes.comp.slang
    Renderer/Shaders/rt_reflections.comp.slang
    Renderer/Shaders/reflection_temporal.comp.slang
    Renderer/Shaders/reflection_upsample.comp.slang
    Renderer/Shaders/rt_shadows.comp.slang
    Renderer/Shaders/clouds.comp.slang
    Renderer/Shaders/cloud_shadows.comp.slang
    Renderer/Shaders/cloud_reproject.comp.slang
    Renderer/Shaders/cloud_godrays.comp.slang
    Renderer/Shaders/cloud_upsample.comp.slang
    Renderer/Shaders/debug_line.vert.slang
    Renderer/Shaders/debug_line.frag.slang
    Renderer/Shaders/sss_blur.comp.slang
    Renderer/Shaders/water.comp.slang
    Renderer/Shaders/composite.frag.slang
    Renderer/Shaders/grass_cull.comp.slang
    Renderer/Shaders/grass.mesh.slang
    Renderer/Shaders/grass.frag.slang
    Renderer/Shaders/jet_exhaust.vert.slang
    Renderer/Shaders/jet_exhaust.frag.slang
)

# ---------------------------------------------------------------------------------------------
# mukki_core (shared): ECS, scene schema/MRES, CPU asset metadata, physics, pure data layers.
# Shared between the host executables and loadable game modules so registry/allocator/scene
# services have one implementation.

add_library(mukki_core SHARED
    Animation/PoseEvaluator.cpp
    Assets/AssimpModelLoader.cpp
    Assets/AsyncGltfLoader.cpp
    Assets/GltfLoader.cpp
    Assets/HdrLoader.cpp
    Assets/ModelAssetInfo.cpp
    Assets/ModelLoader.cpp
    Assets/ModelLod.cpp
    Core/Engine.cpp
    Core/JobSystem.cpp
    Core/Time.cpp
    Core/Game/GameModule.cpp
    Core/Game/ProjectManifest.cpp
    ECS/CommandBuffer.cpp
    ECS/Component.cpp
    ECS/Entity.cpp
    ECS/Scheduler.cpp
    ECS/World.cpp
    PCG/PcgBatching.cpp
    PCG/PcgCatalog.cpp
    PCG/PcgLexer.cpp
    PCG/PcgParser.cpp
    PCG/PcgRewriter.cpp
    PCG/PcgTerrainGraph.cpp
    PCG/PcgValidator.cpp
    Physics/PhysicsSystem.cpp
    Physics/PhysicsWorld.cpp
    Renderer/Debug/DebugLines.cpp
    Renderer/Lighting/Light.cpp
    Scene/SceneBinary.cpp
    Scene/SceneComponents.cpp
    Scene/SceneComponentRegistry.cpp
    Scene/SceneDescription.cpp
    Scene/SceneJson.cpp
    Scene/SceneLoader.cpp
    Scene/SceneSystems.cpp
    Terrain/TerrainErosion.cpp
    Terrain/TerrainGenerator.cpp
    Terrain/TerrainMesh.cpp
    Terrain/TerrainNoise.cpp
    Terrain/TerrainTypes.cpp
    Utilities/Assert.cpp
    Utilities/DynamicLibrary.cpp
    Utilities/Log.cpp
    Utilities/PathUtils.cpp
)
add_library(mukki::core ALIAS mukki_core)
set_target_properties(mukki_core PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
target_include_directories(mukki_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(mukki_core SYSTEM PRIVATE
    "${MRE_STB_INCLUDE_DIR}"
    "${MRE_TINYGLTF_INCLUDE_DIR}"
)
target_compile_features(mukki_core PUBLIC cxx_std_20)
target_compile_definitions(mukki_core PUBLIC
    MRE_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    MRE_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    MRE_VERSION_PATCH=${PROJECT_VERSION_PATCH}
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    MRE_CORE_IMPORTS
)
target_compile_definitions(mukki_core PRIVATE MRE_CORE_EXPORTS)
target_link_libraries(mukki_core
    PUBLIC
        glm::glm
        Threads::Threads
    PRIVATE
        nlohmann_json::nlohmann_json
        box3d::box3d
        draco::draco
        meshoptimizer::meshoptimizer
        assimp::assimp
)
if(NOT WIN32)
    target_link_libraries(mukki_core PRIVATE ${CMAKE_DL_LIBS})
endif()
if(MRE_ENABLE_TRACY)
    target_compile_definitions(mukki_core PUBLIC MRE_ENABLE_TRACY)
    target_link_libraries(mukki_core PUBLIC Tracy::TracyClient)
endif()

# Compatibility interface target for existing tests/benchmarks that link mukki::ecs.
add_library(mukki_ecs INTERFACE)
add_library(mukki::ecs ALIAS mukki_ecs)
target_link_libraries(mukki_ecs INTERFACE mukki::core)

# ---------------------------------------------------------------------------------------------
# mukki_engine (shared): window/input, audio, RHI/Vulkan, renderer, ImGui layer, application.

add_library(mukki_engine SHARED
    Application/Application.cpp
    Application/Camera.cpp
    Application/Input.cpp
    Application/Keybinds.cpp
    Application/UI/UiStyles.cpp
    Application/Window.cpp
    Audio/Backend/Miniaudio/MiniaudioBackend.cpp
    Audio/Backend/Miniaudio/MiniaudioImplementation.cpp
    Renderer/BufferManager.cpp
    Renderer/Clouds/CloudNoise.cpp
    Renderer/Deferred/DeferredRenderer.cpp
    Renderer/Deferred/Frustum.cpp
    Renderer/Deferred/GBuffer.cpp
    Renderer/Deferred/RendererSceneAdapter.cpp
    Renderer/GlobalIllumination/GiAtrousSchedule.cpp
    Renderer/Lighting/ClusterGrid.cpp
    Renderer/Lighting/Environment.cpp
    Renderer/Lighting/ShadowCascade.cpp
    Renderer/Lighting/Subsurface.cpp
    Renderer/Meshlets/MeshletBuilder.cpp
    Renderer/RHI/Resources.cpp
    Renderer/Water/OceanSimulation.cpp
    Renderer/Water/WaterSurface.cpp
    Renderer/Vulkan/Core/FrameSync.cpp
    Renderer/Vulkan/Core/VkCommandList.cpp
    Renderer/Vulkan/Core/VkConversions.cpp
    Renderer/Vulkan/Core/VkDevice.cpp
    Renderer/Vulkan/Core/VkInstance.cpp
    Renderer/Vulkan/Core/VkPipeline.cpp
    Renderer/Vulkan/Core/VkRayTracingDispatch.cpp
    Renderer/Vulkan/Core/VkShader.cpp
    Renderer/Vulkan/Core/VkSwapchain.cpp
    Renderer/Vulkan/Resources/AccelerationStructure.cpp
    Renderer/Vulkan/Resources/Buffer.cpp
    Renderer/Vulkan/Resources/DescriptorSet.cpp
    Renderer/Vulkan/Resources/ResourceAllocator.cpp
    Renderer/Vulkan/Resources/Sampler.cpp
    Renderer/Vulkan/Resources/Texture.cpp
    Renderer/Vulkan/UiLayer.cpp
    Renderer/Vulkan/VmaImplementation.cpp
)
add_library(mukki::engine ALIAS mukki_engine)
set_target_properties(mukki_engine PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
target_include_directories(mukki_engine PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(mukki_engine SYSTEM PRIVATE
    "${MRE_STB_INCLUDE_DIR}"
    "${MRE_TINYGLTF_INCLUDE_DIR}"
    "${MRE_MINIAUDIO_INCLUDE_DIR}"
)
target_compile_features(mukki_engine PUBLIC cxx_std_20)
target_compile_definitions(mukki_engine PUBLIC
    MRE_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    MRE_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    MRE_VERSION_PATCH=${PROJECT_VERSION_PATCH}
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    MRE_CORE_IMPORTS
    MRE_ENGINE_IMPORTS
)
target_compile_definitions(mukki_engine PRIVATE
    MRE_ENGINE_EXPORTS
    VMA_STATIC_VULKAN_FUNCTIONS=1
    VMA_DYNAMIC_VULKAN_FUNCTIONS=0
)
if(WIN32)
    target_link_libraries(mukki_engine PRIVATE ole32 winmm)
else()
    target_link_libraries(mukki_engine PRIVATE ${CMAKE_DL_LIBS})
endif()
target_link_libraries(mukki_engine
    PUBLIC
        mukki::core
        Vulkan::Vulkan
        GPUOpen::VulkanMemoryAllocator
        glfw
        glm::glm
        imgui::imgui
        Threads::Threads
    PRIVATE
        unofficial::spirv-reflect
        meshoptimizer::meshoptimizer
)
if(MRE_ENABLE_TRACY)
    target_compile_definitions(mukki_engine PUBLIC MRE_ENABLE_TRACY)
    target_link_libraries(mukki_engine PUBLIC Tracy::TracyClient)
endif()

# ---------------------------------------------------------------------------------------------
# Loadable game modules (shared). The host executables never link these targets at build time.

add_library(mukki_game_flight SHARED
    Games/Flight/FlightGame.cpp
    Games/Flight/FlightHud.cpp
    Games/Flight/FlightModule.cpp
    Games/Flight/FlightSerialization.cpp
    Games/Flight/FlightSystems.cpp
)
add_library(mukki::game_flight ALIAS mukki_game_flight)
set_target_properties(mukki_game_flight PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
target_compile_definitions(mukki_game_flight PRIVATE MRE_GAME_EXPORTS MRE_CORE_IMPORTS)
target_link_libraries(mukki_game_flight
    PUBLIC
        mukki::core
    PRIVATE
        nlohmann_json::nlohmann_json
)
target_compile_features(mukki_game_flight PUBLIC cxx_std_20)

# ---------------------------------------------------------------------------------------------
# Host runtime library (shared by mukki_runtime and the editor/PIE host)

add_library(mukki_runtime_lib STATIC
    Runtime/GameAudioHost.cpp
    Runtime/GameUiOverlay.cpp
    Runtime/RuntimeHost.cpp
)
add_library(mukki::runtime_lib ALIAS mukki_runtime_lib)
target_compile_definitions(mukki_runtime_lib PUBLIC MRE_CORE_IMPORTS MRE_ENGINE_IMPORTS)
target_link_libraries(mukki_runtime_lib
    PUBLIC
        mukki::engine
    PRIVATE
        nlohmann_json::nlohmann_json
)

# ---------------------------------------------------------------------------------------------
# Executables

if(MRE_BUILD_RUNTIME)
    add_executable(mukki_runtime
        Runtime/main.cpp
    )
    target_compile_definitions(mukki_runtime PRIVATE MRE_CORE_IMPORTS MRE_ENGINE_IMPORTS)
    target_link_libraries(mukki_runtime PRIVATE mukki::runtime_lib)
    mre_copy_shared_runtime(mukki_runtime)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/AssetLibrary")
        target_compile_definitions(mukki_runtime PRIVATE
            MRE_ASSET_LIBRARY_DIR="${CMAKE_CURRENT_SOURCE_DIR}/AssetLibrary")
    endif()
    mre_add_slang_shaders(mukki_runtime ${MRE_SHADERS})
endif()

function(mre_configure_editor_app target)
    target_compile_definitions(${target} PRIVATE MRE_CORE_IMPORTS MRE_ENGINE_IMPORTS)
    target_link_libraries(${target} PRIVATE mukki::runtime_lib)
    mre_copy_shared_runtime(${target})

    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Sandbox/Scenes")
        target_compile_definitions(${target} PRIVATE
            MRE_SCENES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Sandbox/Scenes")
    endif()

    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/AssetLibrary")
        target_compile_definitions(${target} PRIVATE
            MRE_ASSET_LIBRARY_DIR="${CMAKE_CURRENT_SOURCE_DIR}/AssetLibrary")
    endif()

    mre_add_slang_shaders(${target} ${MRE_SHADERS})
endfunction()

if(MRE_BUILD_EDITOR)
    add_executable(mukki_editor
        Sandbox/main.cpp
    )
    mre_configure_editor_app(mukki_editor)

    # Transitional compatibility: the editor shell is the old sandbox host after game-module
    # separation. Expose a copy under the legacy executable name and a build target for scripts.
    if(MRE_BUILD_SANDBOX)
        add_custom_command(TARGET mukki_editor POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:mukki_editor>"
                "$<TARGET_FILE_DIR:mukki_editor>/mukki_sandbox${CMAKE_EXECUTABLE_SUFFIX}"
            VERBATIM
        )
        add_custom_target(mukki_sandbox DEPENDS mukki_editor)
    endif()
elseif(MRE_BUILD_SANDBOX)
    add_executable(mukki_sandbox
        Sandbox/main.cpp
    )
    mre_configure_editor_app(mukki_sandbox)
endif()

add_executable(mukki_scene_compiler
    Tools/SceneCompiler/main.cpp
)
target_compile_definitions(mukki_scene_compiler PRIVATE MRE_CORE_IMPORTS)
target_link_libraries(mukki_scene_compiler PRIVATE mukki::core)
mre_copy_shared_runtime(mukki_scene_compiler)

add_executable(mukki_pcg_catalog
    Tools/PcgCatalog/main.cpp
)
target_compile_definitions(mukki_pcg_catalog PRIVATE MRE_CORE_IMPORTS)
target_link_libraries(mukki_pcg_catalog PRIVATE mukki::core)
mre_copy_shared_runtime(mukki_pcg_catalog)

# Link-boundary guard: host executables and tools must never link a loadable game module target.
function(mre_target_uses_game_module target visited out_result)
    if(NOT TARGET ${target})
        return()
    endif()
    if("${target}" IN_LIST visited)
        return()
    endif()
    list(APPEND visited "${target}")
    set(visited "${visited}" PARENT_SCOPE)
    if("${target}" MATCHES "^mukki_game_")
        set(out_result TRUE PARENT_SCOPE)
        return()
    endif()
    get_target_property(link_libs ${target} LINK_LIBRARIES)
    if(NOT link_libs)
        set(link_libs "")
    endif()
    get_target_property(interface_libs ${target} INTERFACE_LINK_LIBRARIES)
    if(NOT interface_libs)
        set(interface_libs "")
    endif()
    foreach(lib IN LISTS link_libs interface_libs)
        if(TARGET "${lib}")
            mre_target_uses_game_module("${lib}" "${visited}" found)
            set(visited "${visited}" PARENT_SCOPE)
            if(found)
                set(out_result TRUE PARENT_SCOPE)
                return()
            endif()
        elseif("${lib}" MATCHES "^mukki_game_")
            set(out_result TRUE PARENT_SCOPE)
            return()
        endif()
    endforeach()
endfunction()

set(MRE_NO_GAME_LINK_TARGETS mukki_scene_compiler)
if(TARGET mukki_runtime)
    list(APPEND MRE_NO_GAME_LINK_TARGETS mukki_runtime)
endif()
if(TARGET mukki_editor)
    list(APPEND MRE_NO_GAME_LINK_TARGETS mukki_editor)
elseif(TARGET mukki_sandbox)
    list(APPEND MRE_NO_GAME_LINK_TARGETS mukki_sandbox)
endif()
foreach(host_target IN LISTS MRE_NO_GAME_LINK_TARGETS)
    set(visited "")
    set(found FALSE)
    mre_target_uses_game_module("${host_target}" "${visited}" found)
    if(found)
        message(FATAL_ERROR "Link boundary violated: '${host_target}' links a mukki_game_* module")
    endif()
endforeach()

if(MRE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(Tests)
endif()
