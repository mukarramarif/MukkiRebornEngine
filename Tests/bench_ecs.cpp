#include "ECS/Ecs.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <vector>

namespace ecs_bench
{

struct Position
{
    float x = 0.0f;
    float y = 0.0f;
};

struct Velocity
{
    float x = 0.0f;
    float y = 0.0f;
};

struct Health
{
    int value = 100;
};

} // namespace ecs_bench

MRE_COMPONENT_TYPE(ecs_bench::Position, "Bench.Position")
MRE_COMPONENT_TYPE(ecs_bench::Velocity, "Bench.Velocity")
MRE_COMPONENT_TYPE(ecs_bench::Health, "Bench.Health")

namespace
{

using namespace ecs_bench;

template <typename Function>
double MeasureMilliseconds(Function&& function)
{
    const auto start = std::chrono::steady_clock::now();
    function();
    const auto end = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(end - start).count();
}

double ConsumeQuery(mukki::Query<mukki::Read<Velocity>, mukki::Write<Position>>& query)
{
    double checksum = 0.0;
    for (auto chunk : query.Each())
    {
        const auto velocities = chunk.Read<Velocity>();
        auto positions = chunk.Write<Position>();
        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            positions[i].x += velocities[i].x;
            positions[i].y += velocities[i].y;
            checksum += positions[i].x + positions[i].y;
        }
    }
    return checksum;
}

} // namespace

int main()
{
    constexpr std::size_t kEntities = 100000;
    constexpr int kWarmIterations = 100;

    double checksum = 0.0;

    // Entity create/destroy and component-bearing spawn cost.
    mukki::World entityWorld{};
    std::vector<mukki::Entity> entities(kEntities);
    const double createMs = MeasureMilliseconds(
        [&]()
        {
            for (std::size_t i = 0; i < kEntities; ++i)
            {
                entities[i] = entityWorld.Create();
            }
        });
    const double destroyMs = MeasureMilliseconds(
        [&]()
        {
            for (const mukki::Entity entity : entities)
            {
                entityWorld.Destroy(entity);
            }
        });

    entityWorld.RegisterComponent<Position>();
    entityWorld.RegisterComponent<Velocity>();
    entityWorld.RegisterComponent<Health>();
    const double spawnThreeComponentsMs = MeasureMilliseconds(
        [&]()
        {
            for (std::size_t i = 0; i < kEntities; ++i)
            {
                const mukki::Entity entity = entityWorld.Create();
                entityWorld.Emplace<Position>(entity, Position{static_cast<float>(i), 0.0f});
                entityWorld.Emplace<Velocity>(entity, Velocity{1.0f, 0.0f});
                entityWorld.Emplace<Health>(entity, Health{100});
                entities[i] = entity;
            }
        });

    // Archetype transition cost: add a component to every entity, then remove it again.
    mukki::World transitionWorld{};
    transitionWorld.RegisterComponent<Position>();
    transitionWorld.RegisterComponent<Velocity>();
    transitionWorld.RegisterComponent<Health>();
    std::vector<mukki::Entity> transitionEntities(kEntities);
    for (std::size_t i = 0; i < kEntities; ++i)
    {
        const mukki::Entity entity = transitionWorld.Create();
        transitionWorld.Emplace<Position>(entity, Position{static_cast<float>(i), 0.0f});
        transitionWorld.Emplace<Health>(entity, Health{100});
        transitionEntities[i] = entity;
    }
    const double addComponentMs = MeasureMilliseconds(
        [&]()
        {
            for (const mukki::Entity entity : transitionEntities)
            {
                transitionWorld.Emplace<Velocity>(entity, Velocity{1.0f, 2.0f});
            }
        });
    const double removeComponentMs = MeasureMilliseconds(
        [&]()
        {
            for (const mukki::Entity entity : transitionEntities)
            {
                (void)transitionWorld.Remove<Velocity>(entity);
            }
        });

    // Cold first iteration (plan + chunk cache build) vs cached steady-state iteration.
    mukki::World queryWorld{};
    queryWorld.RegisterComponent<Position>();
    queryWorld.RegisterComponent<Velocity>();
    for (std::size_t i = 0; i < kEntities; ++i)
    {
        const mukki::Entity entity = queryWorld.Create();
        queryWorld.Emplace<Position>(entity, Position{static_cast<float>(i) * 0.001f, 0.0f});
        queryWorld.Emplace<Velocity>(entity, Velocity{1.0f, 0.5f});
    }

    mukki::Query<mukki::Read<Velocity>, mukki::Write<Position>> query{queryWorld};
    const double coldQueryMs = MeasureMilliseconds([&]() { checksum += ConsumeQuery(query); });
    const std::uint64_t coldChunkBuilds = query.GetChunkCacheBuildCount();
    const std::uint64_t coldMatchBuilds = query.GetMatchListBuildCount();

    const double warmQueryMs = MeasureMilliseconds(
        [&]()
        {
            for (int iteration = 0; iteration < kWarmIterations; ++iteration)
            {
                checksum += ConsumeQuery(query);
            }
        });
    const double warmNsPerEntity =
        warmQueryMs * 1000000.0 / (static_cast<double>(kEntities) * kWarmIterations);

    std::cout << std::fixed << std::setprecision(3);
    std::cout << "mukki_ecs_bench entities=" << kEntities << " warm_iterations=" << kWarmIterations << '\n';
    std::cout << "create_entity_ms=" << createMs << " ns_per_entity=" << createMs * 1000000.0 / kEntities << '\n';
    std::cout << "destroy_entity_ms=" << destroyMs << " ns_per_entity=" << destroyMs * 1000000.0 / kEntities << '\n';
    std::cout << "spawn_3_components_ms=" << spawnThreeComponentsMs
              << " ns_per_entity=" << spawnThreeComponentsMs * 1000000.0 / kEntities << '\n';
    std::cout << "add_component_ms=" << addComponentMs
              << " ns_per_entity=" << addComponentMs * 1000000.0 / kEntities << '\n';
    std::cout << "remove_component_ms=" << removeComponentMs
              << " ns_per_entity=" << removeComponentMs * 1000000.0 / kEntities << '\n';
    std::cout << "cold_query_ms=" << coldQueryMs << " ns_per_entity=" << coldQueryMs * 1000000.0 / kEntities << '\n';
    std::cout << "warm_query_ms=" << warmQueryMs << " ns_per_entity=" << warmNsPerEntity << '\n';
    std::cout << "cold_chunk_cache_builds=" << coldChunkBuilds
              << " cold_match_list_builds=" << coldMatchBuilds << '\n';
    std::cout << "warm_chunk_cache_builds=" << query.GetChunkCacheBuildCount()
              << " warm_match_list_builds=" << query.GetMatchListBuildCount() << '\n';
    std::cout << "checksum=" << checksum << '\n';
    return 0;
}
