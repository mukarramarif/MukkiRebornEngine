#include "ECS/Ecs.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ecs_sched_test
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

} // namespace ecs_sched_test

MRE_COMPONENT_TYPE(ecs_sched_test::Position, "Sched.Position")
MRE_COMPONENT_TYPE(ecs_sched_test::Velocity, "Sched.Velocity")
MRE_COMPONENT_TYPE(ecs_sched_test::Health, "Sched.Health")

namespace
{

using namespace ecs_sched_test;

using mukki::CommandBuffer;
using mukki::FrameContext;
using mukki::ISystem;
using mukki::Scheduler;
using mukki::SystemDesc;
using mukki::SystemPhase;
using mukki::World;

class FunctionSystem final : public ISystem
{
public:
    using DescribeFn = std::function<void(SystemDesc&)>;
    using ExecuteFn = std::function<void(FrameContext&)>;
    using RegisterFn = std::function<void(World&)>;

    FunctionSystem(std::string name, DescribeFn describe, ExecuteFn execute, RegisterFn onRegister = {})
        : m_name(std::move(name))
        , m_describe(std::move(describe))
        , m_execute(std::move(execute))
        , m_onRegister(std::move(onRegister))
    {
    }

    [[nodiscard]] std::string_view GetName() const override { return m_name; }

    void Describe(SystemDesc& desc) override
    {
        if (m_describe)
        {
            m_describe(desc);
        }
    }

    void OnRegister(World& world) override
    {
        if (m_onRegister)
        {
            m_onRegister(world);
        }
    }

    void Execute(FrameContext& frame) override
    {
        if (m_execute)
        {
            m_execute(frame);
        }
    }

private:
    std::string m_name{};
    DescribeFn m_describe{};
    ExecuteFn m_execute{};
    RegisterFn m_onRegister{};
};

class MovementSystem final : public ISystem
{
public:
    [[nodiscard]] std::string_view GetName() const override { return "Movement"; }

    void Describe(SystemDesc& desc) override
    {
        desc.phase = SystemPhase::Update;
        desc.Reads<Velocity>();
        desc.Writes<Position>();
    }

    void OnRegister(World& world) override
    {
        m_query.Bind(world);
    }

    void Execute(FrameContext& frame) override
    {
        (void)frame;
        ++m_executeCount;
        for (auto chunk : m_query.Each())
        {
            const auto velocities = chunk.Read<Velocity>();
            auto positions = chunk.Write<Position>();
            for (std::size_t i = 0; i < chunk.Count(); ++i)
            {
                positions[i].x += velocities[i].x;
                positions[i].y += velocities[i].y;
            }
        }
    }

    [[nodiscard]] int GetExecuteCount() const noexcept { return m_executeCount; }
    [[nodiscard]] const mukki::Query<mukki::Read<Velocity>, mukki::Write<Position>>& GetQuery() const noexcept
    {
        return m_query;
    }

private:
    mukki::Query<mukki::Read<Velocity>, mukki::Write<Position>> m_query{};
    int m_executeCount = 0;
};

std::size_t CountPositions(World& world)
{
    mukki::Query<mukki::Read<Position>> query{world};
    std::size_t count = 0;
    for (auto chunk : query.Each())
    {
        count += chunk.Count();
    }
    return count;
}

TEST(EcsScheduler, RunsPhasesInOrderAndRespectsRegistrationOrder)
{
    World world{};
    auto order = std::make_shared<std::vector<std::string>>();
    Scheduler scheduler{world};

    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "InputA", [](SystemDesc& desc) { desc.phase = SystemPhase::Input; },
        [order](FrameContext&) { order->push_back("InputA"); })));
    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "UpdateA", [](SystemDesc& desc) { desc.phase = SystemPhase::Update; },
        [order](FrameContext&) { order->push_back("UpdateA"); })));
    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "UpdateB", [](SystemDesc& desc) { desc.phase = SystemPhase::Update; },
        [order](FrameContext&) { order->push_back("UpdateB"); })));
    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "LateA", [](SystemDesc& desc) { desc.phase = SystemPhase::LateUpdate; },
        [order](FrameContext&) { order->push_back("LateA"); })));
    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "CleanupA", [](SystemDesc& desc) { desc.phase = SystemPhase::Cleanup; },
        [order](FrameContext&) { order->push_back("CleanupA"); })));

    EXPECT_TRUE(scheduler.Build());
    EXPECT_TRUE(scheduler.IsBuilt());
    EXPECT_EQ(scheduler.GetPlanBuildCount(), 1u);
    EXPECT_EQ(scheduler.GetSystemCount(), 5u);

    FrameContext firstFrame{world, 0.016f};
    EXPECT_TRUE(scheduler.Execute(firstFrame));
    const std::vector<std::string> expected{"InputA", "UpdateA", "UpdateB", "LateA", "CleanupA"};
    EXPECT_EQ(*order, expected);
    EXPECT_EQ(firstFrame.frameIndex, 0u);
    EXPECT_EQ(scheduler.GetFrameIndex(), 1u);

    order->clear();
    FrameContext secondFrame{world, 0.016f};
    EXPECT_TRUE(scheduler.Execute(secondFrame));
    EXPECT_EQ(*order, expected);
    EXPECT_EQ(secondFrame.frameIndex, 1u);
    EXPECT_EQ(scheduler.GetPlanBuildCount(), 1u);
}

TEST(EcsScheduler, BeforeAfterConstraintsOrderWithinPhase)
{
    World world{};
    auto order = std::make_shared<std::vector<std::string>>();
    Scheduler scheduler{world};

    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "A", [](SystemDesc& desc) { desc.phase = SystemPhase::Update; },
        [order](FrameContext&) { order->push_back("A"); })));
    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "B",
        [](SystemDesc& desc)
        {
            desc.phase = SystemPhase::Update;
            desc.After("A");
        },
        [order](FrameContext&) { order->push_back("B"); })));
    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "C",
        [](SystemDesc& desc)
        {
            desc.phase = SystemPhase::Update;
            desc.Before("A");
        },
        [order](FrameContext&) { order->push_back("C"); })));
    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "D",
        [](SystemDesc& desc)
        {
            desc.phase = SystemPhase::Update;
            desc.After("B");
        },
        [order](FrameContext&) { order->push_back("D"); })));

    EXPECT_TRUE(scheduler.Build());
    FrameContext frame{world};
    EXPECT_TRUE(scheduler.Execute(frame));
    const std::vector<std::string> expected{"C", "A", "B", "D"};
    EXPECT_EQ(*order, expected);
}

TEST(EcsScheduler, DetectsOrderingCyclesAndMissingOrCrossPhaseConstraints)
{
    World world{};

    Scheduler cycleScheduler{world};
    EXPECT_TRUE(cycleScheduler.AddSystem(std::make_unique<FunctionSystem>(
        "A", [](SystemDesc& desc) { desc.Before("B"); }, [](FrameContext&) {})));
    EXPECT_TRUE(cycleScheduler.AddSystem(std::make_unique<FunctionSystem>(
        "B", [](SystemDesc& desc) { desc.Before("A"); }, [](FrameContext&) {})));
    EXPECT_FALSE(cycleScheduler.Build());
    EXPECT_FALSE(cycleScheduler.IsBuilt());
    EXPECT_NE(cycleScheduler.GetLastBuildError().find("cycle"), std::string::npos);
    EXPECT_EQ(cycleScheduler.GetPlanBuildCount(), 0u);

    Scheduler missingScheduler{world};
    EXPECT_TRUE(missingScheduler.AddSystem(std::make_unique<FunctionSystem>(
        "A", [](SystemDesc& desc) { desc.Before("Missing"); }, [](FrameContext&) {})));
    EXPECT_FALSE(missingScheduler.Build());
    EXPECT_NE(missingScheduler.GetLastBuildError().find("no such system"), std::string::npos);

    Scheduler crossPhaseScheduler{world};
    EXPECT_TRUE(crossPhaseScheduler.AddSystem(std::make_unique<FunctionSystem>(
        "Early", [](SystemDesc& desc) { desc.phase = SystemPhase::Update; }, [](FrameContext&) {})));
    EXPECT_TRUE(crossPhaseScheduler.AddSystem(std::make_unique<FunctionSystem>(
        "Late",
        [](SystemDesc& desc)
        {
            desc.phase = SystemPhase::LateUpdate;
            desc.After("Early");
        },
        [](FrameContext&) {})));
    EXPECT_FALSE(crossPhaseScheduler.Build());
    EXPECT_NE(crossPhaseScheduler.GetLastBuildError().find("crosses phases"), std::string::npos);
}

TEST(EcsScheduler, DetectsComponentAndResourceConflictsWithinAPhase)
{
    World world{};
    world.RegisterComponent<Position>();
    world.RegisterComponent<Velocity>();

    Scheduler componentConflict{world};
    EXPECT_TRUE(componentConflict.AddSystem(std::make_unique<FunctionSystem>(
        "WritePosition",
        [](SystemDesc& desc)
        {
            desc.phase = SystemPhase::Update;
            desc.Writes<Position>();
        },
        [](FrameContext&) {})));
    EXPECT_TRUE(componentConflict.AddSystem(std::make_unique<FunctionSystem>(
        "ReadPosition",
        [](SystemDesc& desc)
        {
            desc.phase = SystemPhase::Update;
            desc.Reads<Position>();
        },
        [](FrameContext&) {})));
    EXPECT_FALSE(componentConflict.Build());
    EXPECT_NE(componentConflict.GetLastBuildError().find("conflict"), std::string::npos);
    EXPECT_NE(componentConflict.GetLastBuildError().find("WritePosition"), std::string::npos);
    EXPECT_NE(componentConflict.GetLastBuildError().find("ReadPosition"), std::string::npos);

    Scheduler resourceConflict{world};
    EXPECT_TRUE(resourceConflict.AddSystem(std::make_unique<FunctionSystem>(
        "WritePhysics",
        [](SystemDesc& desc)
        {
            desc.phase = SystemPhase::Update;
            desc.WritesResource("PhysicsWorld");
        },
        [](FrameContext&) {})));
    EXPECT_TRUE(resourceConflict.AddSystem(std::make_unique<FunctionSystem>(
        "ReadPhysics",
        [](SystemDesc& desc)
        {
            desc.phase = SystemPhase::Update;
            desc.ReadsResource("PhysicsWorld");
        },
        [](FrameContext&) {})));
    EXPECT_FALSE(resourceConflict.Build());
    EXPECT_NE(resourceConflict.GetLastBuildError().find("conflict"), std::string::npos);
    EXPECT_NE(resourceConflict.GetLastBuildError().find("resource"), std::string::npos);

    Scheduler selfConflict{world};
    EXPECT_TRUE(selfConflict.AddSystem(std::make_unique<FunctionSystem>(
        "Self",
        [](SystemDesc& desc)
        {
            desc.Reads<Position>();
            desc.Writes<Position>();
        },
        [](FrameContext&) {})));
    EXPECT_FALSE(selfConflict.Build());
    EXPECT_NE(selfConflict.GetLastBuildError().find("both reads and writes"), std::string::npos);

    Scheduler compatible{world};
    EXPECT_TRUE(compatible.AddSystem(std::make_unique<FunctionSystem>(
        "UpdateWriter",
        [](SystemDesc& desc)
        {
            desc.phase = SystemPhase::Update;
            desc.Writes<Position>();
        },
        [](FrameContext&) {})));
    EXPECT_TRUE(compatible.AddSystem(std::make_unique<FunctionSystem>(
        "LateReader",
        [](SystemDesc& desc)
        {
            desc.phase = SystemPhase::LateUpdate;
            desc.Reads<Position>();
        },
        [](FrameContext&) {})));
    EXPECT_TRUE(compatible.AddSystem(std::make_unique<FunctionSystem>(
        "UpdateReader",
        [](SystemDesc& desc)
        {
            desc.phase = SystemPhase::Update;
            desc.Reads<Velocity>();
        },
        [](FrameContext&) {})));
    EXPECT_TRUE(compatible.Build());
}

TEST(EcsScheduler, RegistrationChangesRebuildThePlanOnceAndSteadyFramesDoNot)
{
    World world{};
    auto order = std::make_shared<std::vector<std::string>>();
    Scheduler scheduler{world};

    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "A", [](SystemDesc& desc) { desc.phase = SystemPhase::Update; },
        [order](FrameContext&) { order->push_back("A"); })));
    EXPECT_TRUE(scheduler.Build());
    EXPECT_EQ(scheduler.GetPlanBuildCount(), 1u);

    for (int frame = 0; frame < 3; ++frame)
    {
        FrameContext context{world};
        EXPECT_TRUE(scheduler.Execute(context));
    }
    EXPECT_EQ(scheduler.GetPlanBuildCount(), 1u);
    EXPECT_EQ(order->size(), 3u);

    order->clear();
    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "B", [](SystemDesc& desc) { desc.phase = SystemPhase::Update; },
        [order](FrameContext&) { order->push_back("B"); })));

    // Execute rebuilds automatically because the registration set changed.
    FrameContext rebuiltFrame{world};
    EXPECT_TRUE(scheduler.Execute(rebuiltFrame));
    EXPECT_EQ(scheduler.GetPlanBuildCount(), 2u);
    const std::vector<std::string> expected{"A", "B"};
    EXPECT_EQ(*order, expected);

    order->clear();
    FrameContext steadyFrame{world};
    EXPECT_TRUE(scheduler.Execute(steadyFrame));
    EXPECT_EQ(scheduler.GetPlanBuildCount(), 2u);
    EXPECT_EQ(*order, expected);

    EXPECT_TRUE(scheduler.RemoveSystem("A"));
    order->clear();
    FrameContext removedFrame{world};
    EXPECT_TRUE(scheduler.Execute(removedFrame));
    EXPECT_EQ(scheduler.GetPlanBuildCount(), 3u);
    const std::vector<std::string> onlyB{"B"};
    EXPECT_EQ(*order, onlyB);
}

TEST(EcsScheduler, SystemQueriesStayBoundAndCachedAcrossFrames)
{
    World world{};
    world.RegisterComponent<Position>();
    world.RegisterComponent<Velocity>();
    world.RegisterComponent<Health>();
    const mukki::Entity first = world.Create();
    world.Emplace<Position>(first, Position{0.0f, 0.0f});
    world.Emplace<Velocity>(first, Velocity{2.0f, 1.0f});

    Scheduler scheduler{world};
    auto movement = std::make_unique<MovementSystem>();
    MovementSystem* movementPtr = movement.get();
    EXPECT_TRUE(scheduler.AddSystem(std::move(movement)));
    EXPECT_TRUE(scheduler.Build());
    EXPECT_EQ(movementPtr->GetExecuteCount(), 0);

    for (int frame = 0; frame < 4; ++frame)
    {
        FrameContext context{world, 0.016f};
        EXPECT_TRUE(scheduler.Execute(context));
    }

    EXPECT_EQ(movementPtr->GetExecuteCount(), 4);
    EXPECT_EQ(world.Get<Position>(first).x, 8.0f);
    EXPECT_EQ(world.Get<Position>(first).y, 4.0f);
    EXPECT_EQ(scheduler.GetPlanBuildCount(), 1u);
    EXPECT_EQ(movementPtr->GetQuery().GetChunkCacheBuildCount(), 1u);
    EXPECT_EQ(movementPtr->GetQuery().GetMatchListBuildCount(), 1u);

    const mukki::Entity second = world.Create();
    world.Emplace<Position>(second, Position{0.0f, 0.0f});
    world.Emplace<Velocity>(second, Velocity{3.0f, 0.0f});
    FrameContext structuralFrame{world};
    EXPECT_TRUE(scheduler.Execute(structuralFrame));
    EXPECT_EQ(world.Get<Position>(first).x, 10.0f);
    EXPECT_EQ(world.Get<Position>(second).x, 3.0f);
    EXPECT_EQ(movementPtr->GetQuery().GetChunkCacheBuildCount(), 2u);
    EXPECT_EQ(movementPtr->GetQuery().GetMatchListBuildCount(), 1u);
    EXPECT_EQ(scheduler.GetPlanBuildCount(), 1u);

    const mukki::Entity healthy = world.Create();
    world.Emplace<Position>(healthy, Position{0.0f, 0.0f});
    world.Emplace<Velocity>(healthy, Velocity{4.0f, 0.0f});
    world.Emplace<Health>(healthy, Health{100});
    FrameContext newArchetypeFrame{world};
    EXPECT_TRUE(scheduler.Execute(newArchetypeFrame));
    EXPECT_EQ(movementPtr->GetQuery().GetChunkCacheBuildCount(), 3u);
    EXPECT_EQ(movementPtr->GetQuery().GetMatchListBuildCount(), 2u);
    EXPECT_EQ(world.Get<Position>(healthy).x, 4.0f);
}

TEST(EcsScheduler, PerSystemCommandsApplyAtTheEndOfThePhaseInSystemOrder)
{
    World world{};
    world.RegisterComponent<Position>();
    auto midSeen = std::make_shared<std::vector<std::size_t>>();
    auto lateSeen = std::make_shared<std::vector<std::size_t>>();
    auto created = std::make_shared<int>(0);

    Scheduler scheduler{world};
    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "Creator",
        [](SystemDesc& desc)
        {
            desc.phase = SystemPhase::Update;
            desc.WritesStructure();
        },
        [created](FrameContext& frame)
        {
            const auto token = frame.Commands().Create();
            frame.Commands().Add<Position>(token, Position{1.0f, 2.0f});
            ++(*created);
        })));
    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "Mid",
        [](SystemDesc& desc)
        {
            desc.phase = SystemPhase::Update;
            desc.Reads<Position>();
        },
        [midSeen](FrameContext& frame)
        {
            // Commands from Creator are still pending while Update systems run.
            midSeen->push_back(CountPositions(frame.world));
        })));
    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "Observer",
        [](SystemDesc& desc)
        {
            desc.phase = SystemPhase::LateUpdate;
            desc.Reads<Position>();
        },
        [lateSeen](FrameContext& frame) { lateSeen->push_back(CountPositions(frame.world)); })));

    EXPECT_TRUE(scheduler.Build());

    FrameContext firstFrame{world};
    EXPECT_TRUE(scheduler.Execute(firstFrame));
    EXPECT_EQ(world.GetEntityCount(), 1u);
    ASSERT_EQ(midSeen->size(), 1u);
    ASSERT_EQ(lateSeen->size(), 1u);
    EXPECT_EQ((*midSeen)[0], 0u);
    EXPECT_EQ((*lateSeen)[0], 1u);

    FrameContext secondFrame{world};
    EXPECT_TRUE(scheduler.Execute(secondFrame));
    EXPECT_EQ(world.GetEntityCount(), 2u);
    ASSERT_EQ(midSeen->size(), 2u);
    ASSERT_EQ(lateSeen->size(), 2u);
    EXPECT_EQ((*midSeen)[1], 1u); // entity created at the end of the previous Update phase
    EXPECT_EQ((*lateSeen)[1], 2u); // entity created at the end of this Update phase
    EXPECT_EQ(*created, 2);
}

TEST(EcsScheduler, OnRegisterIsCalledOncePerSuccessfullyBuiltSystem)
{
    World world{};
    auto registrations = std::make_shared<std::array<int, 2>>();
    (*registrations)[0] = 0;
    (*registrations)[1] = 0;
    Scheduler scheduler{world};

    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "A", [](SystemDesc& desc) { desc.phase = SystemPhase::Update; }, [](FrameContext&) {},
        [registrations](World&) { ++(*registrations)[0]; })));
    EXPECT_TRUE(scheduler.Build());
    FrameContext firstFrame{world};
    EXPECT_TRUE(scheduler.Execute(firstFrame));
    FrameContext secondFrame{world};
    EXPECT_TRUE(scheduler.Execute(secondFrame));
    EXPECT_EQ((*registrations)[0], 1);
    EXPECT_EQ((*registrations)[1], 0);

    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "B", [](SystemDesc& desc) { desc.phase = SystemPhase::Update; }, [](FrameContext&) {},
        [registrations](World&) { ++(*registrations)[1]; })));
    FrameContext frame{world};
    EXPECT_TRUE(scheduler.Execute(frame));
    EXPECT_EQ(scheduler.GetPlanBuildCount(), 2u);
    EXPECT_EQ((*registrations)[0], 1);
    EXPECT_EQ((*registrations)[1], 1);

    FrameContext nextFrame{world};
    EXPECT_TRUE(scheduler.Execute(nextFrame));
    EXPECT_EQ((*registrations)[0], 1);
    EXPECT_EQ((*registrations)[1], 1);
}

TEST(EcsScheduler, RejectsDuplicateNamesAndNullSystems)
{
    World world{};
    Scheduler scheduler{world};
    EXPECT_FALSE(scheduler.AddSystem(nullptr));
    EXPECT_TRUE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "A", [](SystemDesc& desc) { desc.phase = SystemPhase::Update; }, [](FrameContext&) {})));
    EXPECT_FALSE(scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "A", [](SystemDesc& desc) { desc.phase = SystemPhase::Update; }, [](FrameContext&) {})));
    EXPECT_NE(scheduler.GetLastBuildError().find("Duplicate"), std::string::npos);
    EXPECT_EQ(scheduler.GetSystemCount(), 1u);
}

#if !defined(NDEBUG) && !defined(MRE_DISABLE_ASSERTS)

namespace
{

void RunMutatingSystem(World& world)
{
    Scheduler scheduler{world};
    (void)scheduler.AddSystem(std::make_unique<FunctionSystem>(
        "Mutator",
        [](SystemDesc& desc)
        {
            desc.phase = SystemPhase::Update;
            desc.Reads<Position>();
        },
        [](FrameContext& frame)
        {
            mukki::Query<mukki::Read<Position>> query{frame.world};
            for (auto chunk : query.Each())
            {
                (void)chunk.Count();
                (void)frame.world.Create();
            }
        }));
    FrameContext context{world};
    (void)scheduler.Execute(context);
}

} // namespace

TEST(EcsDeath, DirectStructuralMutationInsideASystemAsserts)
{
    World world{};
    world.RegisterComponent<Position>();
    const mukki::Entity entity = world.Create();
    world.Emplace<Position>(entity, Position{1.0f, 1.0f});

    EXPECT_DEATH(RunMutatingSystem(world), ".*");
}

#endif

} // namespace
