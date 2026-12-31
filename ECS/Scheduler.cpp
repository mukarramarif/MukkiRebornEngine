#include "ECS/Scheduler.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <queue>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "ECS/CommandBuffer.h"
#include "ECS/World.h"
#include "Utilities/Assert.h"
#include "Utilities/Profiling.h"

namespace mukki
{

namespace
{

inline constexpr std::size_t kNoIndex = static_cast<std::size_t>(-1);

template <typename T>
void SortUnique(std::vector<T>& values)
{
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
}

template <typename T>
bool FindIntersection(const std::vector<T>& lhs, const std::vector<T>& rhs, T& outValue)
{
    auto left = lhs.begin();
    auto right = rhs.begin();
    while (left != lhs.end() && right != rhs.end())
    {
        if (*left < *right)
        {
            ++left;
        }
        else if (*right < *left)
        {
            ++right;
        }
        else
        {
            outValue = *left;
            return true;
        }
    }
    return false;
}

std::string_view PhaseName(SystemPhase phase)
{
    switch (phase)
    {
    case SystemPhase::Input:
        return "Input";
    case SystemPhase::FixedUpdate:
        return "FixedUpdate";
    case SystemPhase::Update:
        return "Update";
    case SystemPhase::LateUpdate:
        return "LateUpdate";
    case SystemPhase::PostUpdate:
        return "PostUpdate";
    case SystemPhase::RenderExtract:
        return "RenderExtract";
    case SystemPhase::Cleanup:
        return "Cleanup";
    case SystemPhase::Count:
        break;
    }
    return "Unknown";
}

std::string ComponentDisplayName(const ComponentRegistry& registry, ComponentId id)
{
    const ComponentTypeInfo* info = registry.Find(id);
    return info != nullptr ? info->name : std::format("0x{:016x}", id);
}

std::string ResourceDisplayName(ResourceId id)
{
    return std::format("resource 0x{:016x}", id);
}

} // namespace

struct Scheduler::Impl
{
    struct Entry
    {
        std::unique_ptr<ISystem> system{};
        std::string name{};
        SystemPhase phase = SystemPhase::Update;
        std::vector<ComponentId> reads{};
        std::vector<ComponentId> writes{};
        std::vector<ResourceId> resourceReads{};
        std::vector<ResourceId> resourceWrites{};
        std::vector<std::string> before{};
        std::vector<std::string> after{};
        bool writesStructure = false;
        CommandBuffer commands{};
        bool registered = false;
    };

    World* world = nullptr;
    std::vector<Entry> entries{};
    std::array<std::vector<std::size_t>, kSystemPhaseCount> compiled{};
    std::string error{};
    std::uint64_t planBuilds = 0;
    std::uint64_t frameIndex = 0;
    bool dirty = true;
    bool valid = false;
    bool executing = false;
};

Scheduler::Scheduler(World& world)
    : m_impl(std::make_unique<Impl>())
{
    m_impl->world = &world;
}

Scheduler::~Scheduler() = default;

CommandBuffer& FrameContext::Commands()
{
    MRE_ASSERT(m_commands != nullptr, "FrameContext::Commands() is only valid while a system is executing");
    return *m_commands;
}

bool Scheduler::AddSystem(std::unique_ptr<ISystem> system)
{
    Impl& impl = *m_impl;
    if (impl.executing)
    {
        impl.error = "Scheduler::AddSystem cannot be called while Execute() is running";
        MRE_ASSERT(false, "{}", impl.error);
        return false;
    }
    if (system == nullptr)
    {
        impl.error = "Scheduler::AddSystem requires a non-null system";
        return false;
    }

    std::string name{system->GetName()};
    if (name.empty())
    {
        impl.error = "Scheduler::AddSystem requires a non-empty system name";
        return false;
    }
    for (const Impl::Entry& entry : impl.entries)
    {
        if (entry.name == name)
        {
            impl.error = std::format("Duplicate system name '{}'", name);
            return false;
        }
    }

    SystemDesc desc{};
    system->Describe(desc);
    if (desc.phase < SystemPhase::Input || desc.phase >= SystemPhase::Count)
    {
        impl.error = std::format("System '{}' declared an invalid phase", name);
        return false;
    }

    Impl::Entry entry{};
    entry.system = std::move(system);
    entry.name = std::move(name);
    entry.phase = desc.phase;
    entry.reads = std::move(desc.reads);
    entry.writes = std::move(desc.writes);
    entry.resourceReads = std::move(desc.resourceReads);
    entry.resourceWrites = std::move(desc.resourceWrites);
    entry.before = std::move(desc.before);
    entry.after = std::move(desc.after);
    entry.writesStructure = desc.writesStructure;

    impl.entries.push_back(std::move(entry));
    impl.dirty = true;
    impl.valid = false;
    return true;
}

bool Scheduler::RemoveSystem(std::string_view name)
{
    Impl& impl = *m_impl;
    if (impl.executing)
    {
        impl.error = "Scheduler::RemoveSystem cannot be called while Execute() is running";
        MRE_ASSERT(false, "{}", impl.error);
        return false;
    }

    const auto existing = std::find_if(
        impl.entries.begin(), impl.entries.end(),
        [name](const Impl::Entry& entry) { return entry.name == name; });
    if (existing == impl.entries.end())
    {
        impl.error = std::format("Scheduler::RemoveSystem: unknown system '{}'", name);
        return false;
    }

    impl.entries.erase(existing);
    impl.dirty = true;
    impl.valid = false;
    return true;
}

bool Scheduler::Build()
{
    Impl& impl = *m_impl;
    if (!impl.dirty && impl.valid)
    {
        return true;
    }
    if (impl.executing)
    {
        impl.error = "Scheduler::Build cannot run while Execute() is running";
        return false;
    }

    const auto fail = [&impl](std::string message)
    {
        impl.error = std::move(message);
        impl.valid = false;
        impl.dirty = true;
        return false;
    };

    std::unordered_map<std::string, std::size_t> byName{};
    byName.reserve(impl.entries.size());
    for (std::size_t i = 0; i < impl.entries.size(); ++i)
    {
        Impl::Entry& entry = impl.entries[i];
        if (entry.name.empty())
        {
            return fail("System name must not be empty");
        }
        if (!byName.emplace(entry.name, i).second)
        {
            return fail(std::format("Duplicate system name '{}'", entry.name));
        }

        SortUnique(entry.reads);
        SortUnique(entry.writes);
        SortUnique(entry.resourceReads);
        SortUnique(entry.resourceWrites);

        ComponentId componentId = kInvalidComponentId;
        if (FindIntersection(entry.reads, entry.writes, componentId))
        {
            return fail(std::format("System '{}' both reads and writes component '{}'", entry.name,
                                    ComponentDisplayName(impl.world->GetRegistry(), componentId)));
        }

        ResourceId resourceId = 0;
        if (FindIntersection(entry.resourceReads, entry.resourceWrites, resourceId))
        {
            return fail(std::format(
                "System '{}' both reads and writes {}", entry.name, ResourceDisplayName(resourceId)));
        }
    }

    std::array<std::vector<std::size_t>, kSystemPhaseCount> compiled{};
    for (std::size_t phaseIndex = 0; phaseIndex < kSystemPhaseCount; ++phaseIndex)
    {
        const SystemPhase phase = static_cast<SystemPhase>(phaseIndex);
        std::vector<std::size_t> nodes{};
        for (std::size_t i = 0; i < impl.entries.size(); ++i)
        {
            if (impl.entries[i].phase == phase)
            {
                nodes.push_back(i);
            }
        }
        if (nodes.empty())
        {
            continue;
        }

        std::vector<std::size_t> localOf(impl.entries.size(), kNoIndex);
        for (std::size_t local = 0; local < nodes.size(); ++local)
        {
            localOf[nodes[local]] = local;
        }

        std::vector<std::vector<std::size_t>> adjacency(nodes.size());
        std::vector<std::size_t> indegree(nodes.size(), 0);
        const auto addEdge = [&](std::size_t fromGlobal, std::size_t toGlobal)
        {
            const std::size_t from = localOf[fromGlobal];
            const std::size_t to = localOf[toGlobal];
            adjacency[from].push_back(to);
            ++indegree[to];
        };

        for (std::size_t local = 0; local < nodes.size(); ++local)
        {
            const Impl::Entry& entry = impl.entries[nodes[local]];
            for (const std::string& targetName : entry.before)
            {
                const auto target = byName.find(targetName);
                if (target == byName.end())
                {
                    return fail(std::format("System '{}' declares Before('{}'), but no such system exists",
                                            entry.name, targetName));
                }
                const Impl::Entry& targetEntry = impl.entries[target->second];
                if (targetEntry.phase != phase)
                {
                    return fail(std::format(
                        "System '{}' Before '{}' crosses phases ({} -> {}); "
                        "Before/After constraints must stay within one phase",
                        entry.name, targetName, PhaseName(entry.phase), PhaseName(targetEntry.phase)));
                }
                addEdge(nodes[local], target->second);
            }
            for (const std::string& targetName : entry.after)
            {
                const auto target = byName.find(targetName);
                if (target == byName.end())
                {
                    return fail(std::format("System '{}' declares After('{}'), but no such system exists",
                                            entry.name, targetName));
                }
                const Impl::Entry& targetEntry = impl.entries[target->second];
                if (targetEntry.phase != phase)
                {
                    return fail(std::format(
                        "System '{}' After '{}' crosses phases ({} -> {}); "
                        "Before/After constraints must stay within one phase",
                        entry.name, targetName, PhaseName(entry.phase), PhaseName(targetEntry.phase)));
                }
                addEdge(target->second, nodes[local]);
            }
        }

        // Kahn's algorithm with a min-heap keyed by local index: nodes were collected in
        // registration order, so unconstrained systems keep registration order deterministically.
        std::priority_queue<std::size_t, std::vector<std::size_t>, std::greater<std::size_t>> ready{};
        for (std::size_t local = 0; local < nodes.size(); ++local)
        {
            if (indegree[local] == 0)
            {
                ready.push(local);
            }
        }

        std::vector<std::size_t> order{};
        order.reserve(nodes.size());
        while (!ready.empty())
        {
            const std::size_t local = ready.top();
            ready.pop();
            order.push_back(nodes[local]);
            for (const std::size_t next : adjacency[local])
            {
                if (--indegree[next] == 0)
                {
                    ready.push(next);
                }
            }
        }

        if (order.size() != nodes.size())
        {
            std::string involved{};
            for (std::size_t local = 0; local < nodes.size(); ++local)
            {
                if (indegree[local] != 0)
                {
                    if (!involved.empty())
                    {
                        involved += ", ";
                    }
                    involved += impl.entries[nodes[local]].name;
                }
            }
            return fail(std::format("Scheduler cycle detected in phase {} involving systems: {}",
                                    PhaseName(phase), involved));
        }

        for (std::size_t i = 0; i < nodes.size(); ++i)
        {
            const Impl::Entry& first = impl.entries[nodes[i]];
            for (std::size_t j = i + 1; j < nodes.size(); ++j)
            {
                const Impl::Entry& second = impl.entries[nodes[j]];
                ComponentId componentId = kInvalidComponentId;
                const Impl::Entry* writer = nullptr;
                const Impl::Entry* other = nullptr;
                if (FindIntersection(first.writes, second.reads, componentId))
                {
                    writer = &first;
                    other = &second;
                }
                else if (FindIntersection(first.writes, second.writes, componentId))
                {
                    writer = &first;
                    other = &second;
                }
                else if (FindIntersection(second.writes, first.reads, componentId))
                {
                    writer = &second;
                    other = &first;
                }
                if (writer != nullptr)
                {
                    return fail(std::format(
                        "Scheduler conflict in phase {}: system '{}' writes component '{}' "
                        "which system '{}' also accesses",
                        PhaseName(phase), writer->name,
                        ComponentDisplayName(impl.world->GetRegistry(), componentId), other->name));
                }

                ResourceId resourceId = 0;
                writer = nullptr;
                other = nullptr;
                if (FindIntersection(first.resourceWrites, second.resourceReads, resourceId))
                {
                    writer = &first;
                    other = &second;
                }
                else if (FindIntersection(first.resourceWrites, second.resourceWrites, resourceId))
                {
                    writer = &first;
                    other = &second;
                }
                else if (FindIntersection(second.resourceWrites, first.resourceReads, resourceId))
                {
                    writer = &second;
                    other = &first;
                }
                if (writer != nullptr)
                {
                    return fail(std::format(
                        "Scheduler conflict in phase {}: system '{}' writes {} which system '{}' also accesses",
                        PhaseName(phase), writer->name, ResourceDisplayName(resourceId), other->name));
                }
            }
        }

        compiled[phaseIndex] = std::move(order);
    }

    impl.compiled = std::move(compiled);
    impl.error.clear();
    impl.dirty = false;
    impl.valid = true;
    ++impl.planBuilds;

    for (Impl::Entry& entry : impl.entries)
    {
        if (!entry.registered)
        {
            entry.system->OnRegister(*impl.world);
            entry.registered = true;
        }
    }
    return true;
}

bool Scheduler::Execute(FrameContext& frame)
{
    Impl& impl = *m_impl;
    if (impl.executing)
    {
        impl.error = "Scheduler::Execute is not reentrant";
        MRE_ASSERT(false, "{}", impl.error);
        return false;
    }
    if (impl.world != &frame.world)
    {
        impl.error = "FrameContext world does not match the Scheduler world";
        MRE_ASSERT(false, "{}", impl.error);
        return false;
    }
    if (impl.dirty || !impl.valid)
    {
        if (!Build())
        {
            return false;
        }
    }

    impl.executing = true;
    frame.frameIndex = impl.frameIndex;

    for (std::size_t phaseIndex = 0; phaseIndex < kSystemPhaseCount; ++phaseIndex)
    {
        for (const std::size_t index : impl.compiled[phaseIndex])
        {
            Impl::Entry& entry = impl.entries[index];
            entry.commands.Clear();
            frame.m_commands = &entry.commands;
            {
                MRE_PROFILE_ZONE_DYNAMIC(entry.name.c_str());
                entry.system->Execute(frame);
            }
            frame.m_commands = nullptr;
        }

        // Deferred commands apply at the phase boundary in compiled system order. All systems in
        // this phase observe the same pre-phase structure; the next phase observes the commands.
        for (const std::size_t index : impl.compiled[phaseIndex])
        {
            Impl::Entry& entry = impl.entries[index];
            if (!entry.commands.IsEmpty())
            {
                entry.commands.Playback(*impl.world);
            }
        }
    }

    frame.m_commands = nullptr;
    ++impl.frameIndex;
    impl.executing = false;
    return true;
}

const std::string& Scheduler::GetLastBuildError() const
{
    return m_impl->error;
}

std::uint64_t Scheduler::GetPlanBuildCount() const noexcept
{
    return m_impl->planBuilds;
}

std::uint64_t Scheduler::GetFrameIndex() const noexcept
{
    return m_impl->frameIndex;
}

bool Scheduler::IsBuilt() const noexcept
{
    return m_impl->valid && !m_impl->dirty;
}

std::size_t Scheduler::GetSystemCount() const noexcept
{
    return m_impl->entries.size();
}

} // namespace mukki
