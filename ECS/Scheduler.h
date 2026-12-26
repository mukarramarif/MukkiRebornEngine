#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "ECS/Component.h"

namespace mukki
{

class CommandBuffer;
class World;

enum class SystemPhase : std::uint8_t
{
    Input = 0,
    FixedUpdate,
    Update,
    LateUpdate,
    PostUpdate,
    RenderExtract,
    Cleanup,
    Count,
};

inline constexpr std::size_t kSystemPhaseCount = static_cast<std::size_t>(SystemPhase::Count);

using ResourceId = std::uint64_t;

[[nodiscard]] inline ResourceId MakeResourceId(std::string_view name) noexcept
{
    return HashName(name);
}

// Declarative access description collected from ISystem::Describe. Component types are referenced
// through their stable ComponentId; non-component resources use ResourceId names such as
// "PhysicsWorld" or "RenderSnapshot". Before/After constraints refer to system names and must stay
// within the same phase.
struct SystemDesc
{
    SystemPhase phase = SystemPhase::Update;
    std::vector<ComponentId> reads{};
    std::vector<ComponentId> writes{};
    std::vector<ResourceId> resourceReads{};
    std::vector<ResourceId> resourceWrites{};
    std::vector<std::string> before{};
    std::vector<std::string> after{};
    // Metadata for later parallel batch planning. Recording structural commands does not itself
    // conflict with other systems in the phase: each system owns a CommandBuffer and playback is
    // serialized in compiled system order at the phase boundary.
    bool writesStructure = false;

    template <typename T>
    SystemDesc& Reads()
    {
        reads.push_back(ComponentIdOf<T>());
        return *this;
    }

    template <typename T>
    SystemDesc& Writes()
    {
        writes.push_back(ComponentIdOf<T>());
        return *this;
    }

    SystemDesc& ReadsResource(std::string_view name)
    {
        resourceReads.push_back(MakeResourceId(name));
        return *this;
    }

    SystemDesc& WritesResource(std::string_view name)
    {
        resourceWrites.push_back(MakeResourceId(name));
        return *this;
    }

    SystemDesc& Before(std::string_view name)
    {
        before.emplace_back(name);
        return *this;
    }

    SystemDesc& After(std::string_view name)
    {
        after.emplace_back(name);
        return *this;
    }

    SystemDesc& WritesStructure(bool value = true)
    {
        writesStructure = value;
        return *this;
    }
};

class FrameContext;

class ISystem
{
public:
    virtual ~ISystem() = default;

    [[nodiscard]] virtual std::string_view GetName() const = 0;

    // Declares phase, component/resource access and ordering constraints. Called once when the
    // system is registered with a Scheduler.
    virtual void Describe(SystemDesc& desc) = 0;

    // Called once after a successful Build(), when the system's queries can be bound to the world.
    virtual void OnRegister(World& world) { (void)world; }

    virtual void Execute(FrameContext& frame) = 0;
};

// Per-frame state passed to system Execute. Commands() is only valid during Execute and records
// into that system's CommandBuffer; commands are played back in compiled system order at the end
// of the phase, before the next phase runs.
class FrameContext
{
public:
    FrameContext(World& world, float deltaTime = 0.0f)
        : world(world)
        , deltaTime(deltaTime)
    {
    }

    World& world;
    float deltaTime = 0.0f;
    std::uint64_t frameIndex = 0;

    [[nodiscard]] CommandBuffer& Commands();

private:
    friend class Scheduler;
    CommandBuffer* m_commands = nullptr;
};

// Validates and compiles a deterministic system plan (phase order, topological order inside each
// phase with registration-order tie breaking, read/write conflict detection) and runs it.
// Registration changes mark the plan dirty; Build()/Execute() then recompile, while steady-state
// frames walk the cached plan with no graph work or query construction.
class Scheduler
{
public:
    explicit Scheduler(World& world);
    ~Scheduler();

    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;
    Scheduler(Scheduler&&) = delete;
    Scheduler& operator=(Scheduler&&) = delete;

    [[nodiscard]] bool AddSystem(std::unique_ptr<ISystem> system);
    [[nodiscard]] bool RemoveSystem(std::string_view name);

    // Compiles the cached plan if it is dirty/unbuilt. Returns false and fills GetLastBuildError()
    // on duplicate names, missing/cross-phase constraints, ordering cycles or access conflicts.
    [[nodiscard]] bool Build();

    // Rebuilds automatically if registrations changed, then runs every phase. Returns false if the
    // plan is invalid or the FrameContext does not match the Scheduler's World.
    [[nodiscard]] bool Execute(FrameContext& frame);

    [[nodiscard]] const std::string& GetLastBuildError() const;
    [[nodiscard]] std::uint64_t GetPlanBuildCount() const noexcept;
    [[nodiscard]] std::uint64_t GetFrameIndex() const noexcept;
    [[nodiscard]] bool IsBuilt() const noexcept;
    [[nodiscard]] std::size_t GetSystemCount() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl{};
};

} // namespace mukki
