find_package(GTest CONFIG REQUIRED)

add_executable(mukki_tests
    test_animation.cpp
    test_async_gltf_loader.cpp
    test_audio.cpp
    test_camera.cpp
    test_cloud_noise.cpp
    test_cluster_grid.cpp
    test_ecs.cpp
    test_ecs_scene.cpp
    test_ecs_scheduler.cpp
    test_engine.cpp
    test_environment.cpp
    test_frustum.cpp
    test_gi_atrous_schedule.cpp
    test_grass.cpp
    test_gi_probes.cpp
    test_gltf_loader.cpp
    test_hdr_loader.cpp
    test_job_system.cpp
    test_keybinds.cpp
    test_light_selection.cpp
    test_log.cpp
    test_meshlet_builder.cpp
    test_model_lod.cpp
    test_ocean.cpp
    test_path_utils.cpp
    test_pcg_catalog.cpp
    test_pcg_batching.cpp
    test_pcg_parser.cpp
    test_pcg_rewriter.cpp
    test_pcg_terrain_graph.cpp
    test_physics.cpp
    test_resources.cpp
    test_runtime_host.cpp
    test_scene_binary.cpp
    test_scene_description.cpp
    test_scene_json.cpp
    test_shader_reflection.cpp
    test_shadow_cascades.cpp
    test_subsurface.cpp
    test_terrain.cpp
    test_vk_conversions.cpp
    test_water.cpp
)
target_compile_definitions(mukki_tests PRIVATE
    MRE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/.."
    MRE_GAME_MODULE_DIR="$<TARGET_FILE_DIR:mukki_game_flight>"
)
target_link_libraries(mukki_tests PRIVATE mukki::runtime_lib mukki::engine mukki::core nlohmann_json::nlohmann_json GTest::gtest_main)
mre_copy_shared_runtime(mukki_tests)

include(GoogleTest)
gtest_discover_tests(mukki_tests)

add_test(
    NAME layer_boundaries
    COMMAND "${CMAKE_COMMAND}"
        "-DMRE_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
        -P "${CMAKE_SOURCE_DIR}/Tools/CheckLayerBoundaries.cmake"
)

add_executable(mukki_ecs_bench bench_ecs.cpp)
target_link_libraries(mukki_ecs_bench PRIVATE mukki::core mukki::engine)
mre_copy_shared_runtime(mukki_ecs_bench)

add_executable(mukki_game_flight_tests
    "${CMAKE_SOURCE_DIR}/Games/Flight/Tests/test_flight_game.cpp"
)
target_link_libraries(mukki_game_flight_tests PRIVATE mukki::game_flight GTest::gtest_main)
mre_copy_shared_runtime(mukki_game_flight_tests)
gtest_discover_tests(mukki_game_flight_tests)
