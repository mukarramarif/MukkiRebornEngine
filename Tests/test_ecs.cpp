#include "ECS/Ecs.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace ecs_test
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
    int value = 0;
};

struct Tag
{
};

struct Big
{
    std::array<std::byte, 256> padding{};
    std::uint32_t value = 0;
};

struct Tracked
{
    inline static int liveCount = 0;

    std::string label{};

    Tracked()
    {
        ++liveCount;
    }

    explicit Tracked(std::string value)
        : label(std::move(value))
    {
        ++liveCount;
    }

    Tracked(const Tracked& other)
        : label(other.label)
    {
        ++liveCount;
    }

    Tracked(Tracked&& other) noexcept
        : label(std::move(other.label))
    {
        ++liveCount;
    }

    Tracked& operator=(const Tracked&) = default;
    Tracked& operator=(Tracked&&) noexcept = default;

    ~Tracked()
    {
        --liveCount;
    }
};

struct MoveOnly
{
    std::unique_ptr<int> value{};

    MoveOnly() = default;

    explicit MoveOnly(int initial)
        : value(std::make_unique<int>(initial))
    {
    }

    MoveOnly(const MoveOnly&) = delete;
    MoveOnly& operator=(const MoveOnly&) = delete;
    MoveOnly(MoveOnly&&) noexcept = default;
    MoveOnly& operator=(MoveOnly&&) noexcept = default;
};

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324) // alignment padding is intentional for the over-aligned test
#endif
struct alignas(64) OverAligned
{
    std::uint32_t value = 0;
};
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

} // namespace ecs_test

MRE_COMPONENT_TYPE(ecs_test::Position, "Test.Position")
MRE_COMPONENT_TYPE(ecs_test::Velocity, "Test.Velocity")
MRE_COMPONENT_TYPE(ecs_test::Health, "Test.Health")
MRE_COMPONENT_TYPE(ecs_test::Tag, "Test.Tag")
MRE_COMPONENT_TYPE(ecs_test::Big, "Test.Big")
MRE_COMPONENT_TYPE(ecs_test::Tracked, "Test.Tracked")
MRE_COMPONENT_TYPE(ecs_test::MoveOnly, "Test.MoveOnly")
MRE_COMPONENT_TYPE(ecs_test::OverAligned, "Test.OverAligned")

namespace
{

using namespace ecs_test;

template <typename... Access>
std::size_t CountQueryEntities(mukki::Query<Access...>& query)
{
    std::size_t count = 0;
    for (auto chunk : query.Each())
    {
        count += chunk.Count();
    }
    return count;
}

TEST(EcsEntity, DefaultHandleIsInvalid)
{
    const mukki::Entity entity{};
    EXPECT_FALSE(mukki::IsValid(entity));
    EXPECT_EQ(entity, mukki::kInvalidEntity);
}

TEST(EcsEntity, SlotAndGenerationBothParticipateInIdentity)
{
    const mukki::Entity first{1u, 1u};
    const mukki::Entity same{1u, 1u};
    const mukki::Entity otherSlot{2u, 1u};
    const mukki::Entity otherGeneration{1u, 2u};

    EXPECT_TRUE(mukki::IsValid(first));
    EXPECT_EQ(first, same);
    EXPECT_NE(first, otherSlot);
    EXPECT_NE(first, otherGeneration);
}

TEST(EcsEntity, HandleIsAnEightByteTriviallyCopyableValue)
{
    EXPECT_EQ(sizeof(mukki::Entity), 8u);
    EXPECT_TRUE(std::is_trivially_copyable_v<mukki::Entity>);
}

TEST(EcsWorld, CreateAndDestroyRecyclesSlotsWithNewGenerations)
{
    mukki::World world{};
    const mukki::Entity first = world.Create();
    const mukki::Entity second = world.Create();

    EXPECT_EQ(first.index, 0u);
    EXPECT_EQ(first.generation, 1u);
    EXPECT_EQ(second.index, 1u);
    EXPECT_TRUE(world.IsAlive(first));
    EXPECT_TRUE(world.IsAlive(second));
    EXPECT_EQ(world.GetEntityCount(), 2u);

    world.Destroy(first);
    EXPECT_FALSE(world.IsAlive(first));
    EXPECT_TRUE(world.IsAlive(second));
    EXPECT_FALSE(world.IsAlive(mukki::kInvalidEntity));
    EXPECT_EQ(world.GetEntityCount(), 1u);

    const mukki::Entity recycled = world.Create();
    EXPECT_EQ(recycled.index, first.index);
    EXPECT_NE(recycled.generation, first.generation);
    EXPECT_TRUE(world.IsAlive(recycled));
    EXPECT_FALSE(world.IsAlive(first));
    EXPECT_EQ(world.GetEntityCount(), 2u);
}

TEST(EcsWorld, ComponentsSurviveAddRemoveAndArchetypeMoves)
{
    mukki::World world{};
    world.RegisterComponent<Position>();
    world.RegisterComponent<Velocity>();
    world.RegisterComponent<Health>();

    const mukki::Entity entity = world.Create();
    world.Emplace<Position>(entity, Position{1.0f, 2.0f});
    EXPECT_TRUE(world.Has<Position>(entity));
    EXPECT_FALSE(world.Has<Velocity>(entity));

    world.Emplace<Velocity>(entity, Velocity{3.0f, 4.0f});
    EXPECT_TRUE(world.Has<Velocity>(entity));
    EXPECT_EQ(world.Get<Position>(entity).x, 1.0f);
    EXPECT_EQ(world.Get<Position>(entity).y, 2.0f);
    EXPECT_EQ(world.Get<Velocity>(entity).x, 3.0f);

    const mukki::Entity other = world.Create();
    world.Emplace<Position>(other, Position{5.0f, 6.0f});
    world.Emplace<Velocity>(other, Velocity{7.0f, 8.0f});
    world.Emplace<Health>(other, Health{10});

    world.Set<Velocity>(entity, Velocity{9.0f, 10.0f});
    EXPECT_EQ(world.Get<Velocity>(entity).x, 9.0f);
    EXPECT_TRUE(world.Remove<Position>(entity));
    EXPECT_FALSE(world.Has<Position>(entity));
    EXPECT_TRUE(world.Has<Velocity>(entity));
    EXPECT_EQ(world.Get<Velocity>(entity).y, 10.0f);
    EXPECT_FALSE(world.Remove<Health>(entity));
    EXPECT_EQ(world.Get<Health>(other).value, 10);

    world.Destroy(entity);
    EXPECT_FALSE(world.IsAlive(entity));
    EXPECT_TRUE(world.IsAlive(other));
    EXPECT_EQ(world.Get<Position>(other).x, 5.0f);
    EXPECT_EQ(world.Get<Velocity>(other).y, 8.0f);
}

TEST(EcsWorld, NonTrivialMoveOnlyAndOverAlignedComponentsRelocateSafely)
{
    Tracked::liveCount = 0;
    {
        mukki::World world{};
        world.RegisterComponent<Position>();
        world.RegisterComponent<Tracked>();
        world.RegisterComponent<MoveOnly>();
        world.RegisterComponent<OverAligned>();

        const mukki::Entity first = world.Create();
        world.Emplace<Tracked>(first, std::string{"first"});
        EXPECT_EQ(Tracked::liveCount, 1);
        world.Emplace<Position>(first, Position{1.0f, 2.0f});
        EXPECT_EQ(Tracked::liveCount, 1);
        EXPECT_EQ(world.Get<Tracked>(first).label, "first");

        const mukki::Entity second = world.Create();
        world.Emplace<Tracked>(second, std::string{"second"});
        EXPECT_EQ(Tracked::liveCount, 2);
        world.Emplace<MoveOnly>(second, MoveOnly{42});
        world.Emplace<OverAligned>(second, OverAligned{7u});
        EXPECT_EQ(Tracked::liveCount, 2);
        EXPECT_EQ(world.Get<Tracked>(second).label, "second");
        ASSERT_NE(world.Get<MoveOnly>(second).value, nullptr);
        EXPECT_EQ(*world.Get<MoveOnly>(second).value, 42);
        EXPECT_EQ(reinterpret_cast<std::uintptr_t>(&world.Get<OverAligned>(second)) % 64u, 0u);

        EXPECT_TRUE(world.Remove<Tracked>(second));
        EXPECT_EQ(Tracked::liveCount, 1);
        world.Destroy(first);
        EXPECT_EQ(Tracked::liveCount, 0);
        EXPECT_EQ(*world.Get<MoveOnly>(second).value, 42);
    }
    EXPECT_EQ(Tracked::liveCount, 0);
}

TEST(EcsWorld, ChunkAllocationIsConfigurableAndQueriesCrossChunkBoundaries)
{
    mukki::World world{256};
    EXPECT_EQ(world.GetChunkTargetBytes(), 256u);
    world.RegisterComponent<Position>();
    world.RegisterComponent<Velocity>();

    constexpr std::size_t kEntityCount = 200;
    std::vector<mukki::Entity> entities{};
    entities.reserve(kEntityCount);
    for (std::size_t i = 0; i < kEntityCount; ++i)
    {
        const mukki::Entity entity = world.Create();
        const float value = static_cast<float>(i);
        world.Emplace<Position>(entity, Position{value, 0.0f});
        world.Emplace<Velocity>(entity, Velocity{value, 0.0f});
        entities.push_back(entity);
    }

    mukki::Query<mukki::Read<Velocity>, mukki::Write<Position>> query{world};
    std::size_t chunkCount = 0;
    std::size_t visited = 0;
    for (auto chunk : query.Each())
    {
        ++chunkCount;
        const auto velocities = chunk.Read<Velocity>();
        auto positions = chunk.Write<Position>();
        ASSERT_EQ(velocities.size(), chunk.Count());
        ASSERT_EQ(positions.size(), chunk.Count());
        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            positions[i].x += velocities[i].x;
        }
        visited += chunk.Count();
    }

    EXPECT_GT(chunkCount, 1u);
    EXPECT_EQ(visited, kEntityCount);
    EXPECT_GE(chunkCount, (kEntityCount + 15u) / 16u); // 256-byte chunks hold at most 16 rows

    world.Destroy(entities[5]);
    visited = 0;
    for (auto chunk : query.Each())
    {
        const auto entitiesInChunk = chunk.Entities();
        const auto velocities = chunk.Read<Velocity>();
        const auto positions = chunk.Read<Position>();
        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            EXPECT_TRUE(world.IsAlive(entitiesInChunk[i]));
            EXPECT_EQ(positions[i].x, velocities[i].x * 2.0f);
            ++visited;
        }
    }
    EXPECT_EQ(visited, kEntityCount - 1);
}

TEST(EcsQuery, MatchesIncludeExcludeAndWithSpecifiers)
{
    mukki::World world{};
    world.RegisterComponent<Position>();
    world.RegisterComponent<Velocity>();
    world.RegisterComponent<Health>();
    world.RegisterComponent<Tag>();

    const mukki::Entity a = world.Create();
    world.Emplace<Position>(a, Position{0.0f, 0.0f});
    world.Emplace<Velocity>(a, Velocity{1.0f, 0.0f});

    const mukki::Entity b = world.Create();
    world.Emplace<Position>(b, Position{10.0f, 0.0f});
    world.Emplace<Velocity>(b, Velocity{0.0f, 2.0f});

    const mukki::Entity c = world.Create();
    world.Emplace<Position>(c, Position{5.0f, 5.0f});
    world.Emplace<Velocity>(c, Velocity{1.0f, 1.0f});
    world.Emplace<Health>(c, Health{100});

    const mukki::Entity d = world.Create();
    world.Emplace<Position>(d, Position{1.0f, 1.0f});
    world.Emplace<Tag>(d);

    const mukki::Entity e = world.Create();
    world.Emplace<Position>(e, Position{2.0f, 2.0f});
    world.Emplace<Velocity>(e, Velocity{0.5f, 0.5f});
    world.Emplace<Tag>(e);

    mukki::Query<mukki::Read<Velocity>, mukki::Write<Position>> moving{world};
    std::size_t movingCount = 0;
    for (auto chunk : moving.Each())
    {
        const auto velocities = chunk.Read<Velocity>();
        auto positions = chunk.Write<Position>();
        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            positions[i].x += velocities[i].x * 2.0f;
            positions[i].y += velocities[i].y * 2.0f;
            ++movingCount;
        }
    }
    EXPECT_EQ(movingCount, 4u);
    EXPECT_FLOAT_EQ(world.Get<Position>(a).x, 2.0f);
    EXPECT_FLOAT_EQ(world.Get<Position>(b).y, 4.0f);
    EXPECT_FLOAT_EQ(world.Get<Position>(c).x, 7.0f);
    EXPECT_FLOAT_EQ(world.Get<Position>(d).x, 1.0f);
    EXPECT_FLOAT_EQ(world.Get<Position>(e).y, 3.0f);

    mukki::Query<mukki::Read<Position>, mukki::Without<Tag>> noTag{world};
    EXPECT_EQ(CountQueryEntities(noTag), 3u);

    mukki::Query<mukki::Read<Position>, mukki::With<Health>> healthy{world};
    EXPECT_EQ(CountQueryEntities(healthy), 1u);

    mukki::Query<mukki::Read<Position>, mukki::With<Tag>, mukki::Without<Health>> tagged{world};
    EXPECT_EQ(CountQueryEntities(tagged), 2u);

    mukki::Query<mukki::With<Tag>> tagsOnly{world};
    std::size_t tagCount = 0;
    for (auto chunk : tagsOnly.Each())
    {
        const auto tagEntities = chunk.Entities();
        ASSERT_EQ(tagEntities.size(), chunk.Count());
        for (const mukki::Entity entity : tagEntities)
        {
            EXPECT_TRUE(world.Has<Tag>(entity));
            ++tagCount;
        }
    }
    EXPECT_EQ(tagCount, 2u);
}

TEST(EcsQuery, CachesMatchListsAndChunkViewsBetweenChanges)
{
    mukki::World world{};
    world.RegisterComponent<Position>();
    world.RegisterComponent<Velocity>();

    const mukki::Entity first = world.Create();
    world.Emplace<Position>(first, Position{1.0f, 1.0f});

    mukki::Query<mukki::Read<Position>> query{world};
    EXPECT_EQ(CountQueryEntities(query), 1u);
    EXPECT_EQ(query.GetMatchListBuildCount(), 1u);
    EXPECT_EQ(query.GetChunkCacheBuildCount(), 1u);

    // Spawning into an existing matching archetype changes structure but not the archetype set.
    const mukki::Entity second = world.Create();
    world.Emplace<Position>(second, Position{2.0f, 2.0f});
    EXPECT_EQ(CountQueryEntities(query), 2u);
    EXPECT_EQ(query.GetMatchListBuildCount(), 1u);
    EXPECT_EQ(query.GetChunkCacheBuildCount(), 2u);

    // Steady state reuses both the match list and the flat chunk-access cache.
    EXPECT_EQ(CountQueryEntities(query), 2u);
    EXPECT_EQ(query.GetMatchListBuildCount(), 1u);
    EXPECT_EQ(query.GetChunkCacheBuildCount(), 2u);

    // A new matching archetype forces the cached match list to rebuild.
    const mukki::Entity third = world.Create();
    world.Emplace<Position>(third, Position{3.0f, 3.0f});
    world.Emplace<Velocity>(third, Velocity{1.0f, 1.0f});
    EXPECT_EQ(CountQueryEntities(query), 3u);
    EXPECT_EQ(query.GetMatchListBuildCount(), 2u);
    EXPECT_EQ(query.GetChunkCacheBuildCount(), 3u);

    const mukki::Entity fourth = world.Create();
    world.Emplace<Position>(fourth, Position{4.0f, 4.0f});
    world.Emplace<Velocity>(fourth, Velocity{1.0f, 1.0f});
    EXPECT_EQ(CountQueryEntities(query), 4u);
    EXPECT_EQ(query.GetMatchListBuildCount(), 2u);
    EXPECT_EQ(query.GetChunkCacheBuildCount(), 4u);
}

TEST(EcsQuery, DefaultConstructedQueryBindsOnceAndCanBeReused)
{
    mukki::World world{};
    world.RegisterComponent<Position>();
    for (int i = 0; i < 3; ++i)
    {
        const mukki::Entity entity = world.Create();
        world.Emplace<Position>(entity, Position{static_cast<float>(i), 0.0f});
    }

    mukki::Query<mukki::Read<Position>> query{};
    EXPECT_FALSE(query.IsBound());
    std::size_t count = 0;
    for (auto chunk : query.Each(world))
    {
        count += chunk.Count();
    }
    EXPECT_EQ(count, 3u);
    EXPECT_TRUE(query.IsBound());
    EXPECT_EQ(CountQueryEntities(query), 3u);
    EXPECT_EQ(query.GetChunkCacheBuildCount(), 1u);
}

TEST(EcsCommandBuffer, DefersStructuralChangesAndResolvesTokensAfterPlayback)
{
    Tracked::liveCount = 0;
    {
        mukki::World world{};
        world.RegisterComponent<Position>();
        world.RegisterComponent<Velocity>();
        world.RegisterComponent<Tracked>();

        const mukki::Entity existing = world.Create();
        world.Emplace<Position>(existing, Position{1.0f, 1.0f});

        mukki::CommandBuffer commands{};
        const auto token = commands.Create();
        commands.Add<Position>(token, Position{10.0f, 20.0f});
        commands.Add<Velocity>(token, Velocity{3.0f, 4.0f});
        commands.Set<Position>(token, Position{30.0f, 40.0f});
        commands.Add<Tracked>(token, Tracked{std::string{"deferred"}});

        EXPECT_EQ(world.GetEntityCount(), 1u);
        EXPECT_EQ(commands.GetCommandCount(), 5u);
        EXPECT_FALSE(commands.IsEmpty());
        EXPECT_EQ(Tracked::liveCount, 1); // pending payload lives in the command arena

        commands.Playback(world);
        EXPECT_TRUE(commands.IsEmpty());
        EXPECT_EQ(world.GetEntityCount(), 2u);
        const mukki::Entity spawned = commands.Resolve(token);
        EXPECT_TRUE(world.IsAlive(spawned));
        EXPECT_EQ(world.Get<Position>(spawned).x, 30.0f);
        EXPECT_EQ(world.Get<Position>(spawned).y, 40.0f);
        EXPECT_EQ(world.Get<Velocity>(spawned).x, 3.0f);
        EXPECT_EQ(world.Get<Tracked>(spawned).label, "deferred");
        EXPECT_EQ(Tracked::liveCount, 1); // moved into the world; pending payload destroyed

        // Resolved tokens stay valid until Clear().
        EXPECT_EQ(commands.Resolve(token), spawned);
        commands.Clear();
        EXPECT_EQ(commands.GetCommandCount(), 0u);

        const auto secondToken = commands.Create();
        commands.Add<Position>(secondToken, Position{7.0f, 0.0f});
        commands.Playback(world);
        EXPECT_EQ(commands.Resolve(secondToken).index, 2u);
        commands.Clear();
    }
    EXPECT_EQ(Tracked::liveCount, 0);
}

TEST(EcsCommandBuffer, AppliesCommandsInRecordingOrderAndDestroysPendingPayloads)
{
    Tracked::liveCount = 0;
    {
        mukki::World world{};
        world.RegisterComponent<Position>();
        world.RegisterComponent<Tracked>();

        const mukki::Entity entity = world.Create();
        mukki::CommandBuffer commands{};

        commands.Add<Position>(entity, Position{1.0f, 0.0f});
        commands.Set<Position>(entity, Position{2.0f, 0.0f});
        commands.Set<Position>(entity, Position{3.0f, 0.0f});
        commands.Add<Tracked>(entity, Tracked{std::string{"pending"}});
        EXPECT_EQ(Tracked::liveCount, 1);
        EXPECT_FALSE(world.Has<Position>(entity));

        // Clearing without playback must destroy queued component payloads.
        commands.Clear();
        EXPECT_EQ(Tracked::liveCount, 0);
        EXPECT_FALSE(world.Has<Position>(entity));

        commands.Add<Position>(entity, Position{5.0f, 0.0f});
        commands.Set<Position>(entity, Position{6.0f, 0.0f});
        commands.Remove<Position>(entity);
        commands.Add<Position>(entity, Position{7.0f, 0.0f});
        commands.Playback(world);

        EXPECT_TRUE(world.Has<Position>(entity));
        EXPECT_EQ(world.Get<Position>(entity).x, 7.0f);
        EXPECT_EQ(commands.GetCommandCount(), 0u);
    }
    EXPECT_EQ(Tracked::liveCount, 0);
}

TEST(EcsCommandBuffer, DeferredCreateAndDestroyResolveInOrder)
{
    mukki::World world{};
    world.RegisterComponent<Position>();

    mukki::CommandBuffer commands{};
    const auto first = commands.Create();
    const auto second = commands.Create();
    commands.Add<Position>(first, Position{1.0f, 2.0f});
    commands.Add<Position>(second, Position{3.0f, 4.0f});
    commands.Destroy(first);
    commands.Playback(world);

    const mukki::Entity firstEntity = commands.Resolve(first);
    const mukki::Entity secondEntity = commands.Resolve(second);
    EXPECT_FALSE(world.IsAlive(firstEntity));
    EXPECT_TRUE(world.IsAlive(secondEntity));
    EXPECT_EQ(world.GetEntityCount(), 1u);
    EXPECT_EQ(world.Get<Position>(secondEntity).y, 4.0f);
}

#if !defined(NDEBUG) && !defined(MRE_DISABLE_ASSERTS)

TEST(EcsDeath, DuplicateComponentAddAsserts)
{
    mukki::World world{};
    world.RegisterComponent<Position>();
    const mukki::Entity entity = world.Create();
    world.Emplace<Position>(entity, Position{1.0f, 2.0f});

    EXPECT_DEATH(world.Emplace<Position>(entity, Position{3.0f, 4.0f}), ".*");
}

TEST(EcsDeath, StaleEntityHandleAsserts)
{
    mukki::World world{};
    world.RegisterComponent<Position>();
    const mukki::Entity entity = world.Create();
    world.Emplace<Position>(entity, Position{1.0f, 2.0f});
    world.Destroy(entity);

    EXPECT_DEATH((void)world.Get<Position>(entity), ".*");
}

TEST(EcsDeath, StructuralMutationDuringQueryIterationAsserts)
{
    mukki::World world{};
    world.RegisterComponent<Position>();
    const mukki::Entity entity = world.Create();
    world.Emplace<Position>(entity, Position{1.0f, 2.0f});
    mukki::Query<mukki::Read<Position>> query{world};

    EXPECT_DEATH(
        {
            for (auto chunk : query.Each())
            {
                (void)chunk.Count();
                (void)world.Create();
            }
        },
        ".*");
}

#endif

} // namespace
