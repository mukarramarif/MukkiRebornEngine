#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "ECS/Component.h"
#include "ECS/Entity.h"
#include "ECS/QueryCommon.h"
#include "Utilities/Assert.h"

namespace mukki
{

inline constexpr std::size_t kDefaultChunkTargetBytes = 16 * 1024;

// Entity/component storage. Entities with the same component set share an archetype made of dense
// chunks; component columns are contiguous typed arrays. All structural operations are immediate
// and must happen outside active query iteration (use CommandBuffer from systems instead).
//
// World is non-copyable and non-movable: cached Query plans and iteration guards keep pointers to
// it, so queries must not outlive their World.
class World
{
public:
    explicit World(std::size_t chunkTargetBytes = kDefaultChunkTargetBytes);
    ~World();

    World(const World&) = delete;
    World& operator=(const World&) = delete;
    World(World&&) = delete;
    World& operator=(World&&) = delete;

    template <typename T>
    const ComponentTypeInfo& RegisterComponent()
    {
        return m_registry.Register<T>();
    }

    [[nodiscard]] ComponentRegistry& GetRegistry() noexcept { return m_registry; }
    [[nodiscard]] const ComponentRegistry& GetRegistry() const noexcept { return m_registry; }

    [[nodiscard]] Entity Create();
    void Destroy(Entity entity);
    [[nodiscard]] bool IsAlive(Entity entity) const;
    [[nodiscard]] std::size_t GetEntityCount() const;
    [[nodiscard]] std::size_t GetArchetypeCount() const;

    template <typename T>
    [[nodiscard]] bool Has(Entity entity) const
    {
        return HasComponent(entity, ComponentIdOf<T>());
    }

    template <typename T, typename... Args>
    T& Emplace(Entity entity, Args&&... args)
    {
        const ComponentId id = ComponentIdOf<T>();
        if (HasComponent(entity, id))
        {
            MRE_ASSERT(false, "World::Emplace: entity already has component '{}'", ComponentTraits<T>::kName);
            return *static_cast<T*>(GetComponentRaw(entity, id));
        }

        void* storage = EmplaceComponentUninitialized(entity, id);
        return *std::construct_at(static_cast<T*>(storage), std::forward<Args>(args)...);
    }

    template <typename T>
    T& Add(Entity entity, T value = {})
    {
        return Emplace<T>(entity, std::move(value));
    }

    template <typename T>
    bool Remove(Entity entity)
    {
        return RemoveComponentErased(entity, ComponentIdOf<T>());
    }

    template <typename T>
    [[nodiscard]] T& Get(Entity entity)
    {
        return *static_cast<T*>(GetComponentRaw(entity, ComponentIdOf<T>()));
    }

    template <typename T>
    [[nodiscard]] const T& Get(Entity entity) const
    {
        return *static_cast<const T*>(GetComponentRaw(entity, ComponentIdOf<T>()));
    }

    template <typename T>
    void Set(Entity entity, T value)
    {
        Get<T>(entity) = std::move(value);
    }

    template <typename... Access>
    [[nodiscard]] Query<Access...> CreateQuery()
    {
        return Query<Access...>(*this);
    }

    // Low-level type-erased slot for scene serialization: moves the entity to the archetype that
    // includes `component` and returns uninitialized storage for that component. The caller must
    // construct the component (or move one in) before any other access. Prefer Emplace<T>().
    [[nodiscard]] void* EmplaceUninitialized(Entity entity, ComponentId component)
    {
        return EmplaceComponentUninitialized(entity, component);
    }

    [[nodiscard]] std::uint64_t GetStructuralVersion() const noexcept;
    [[nodiscard]] std::uint64_t GetArchetypeRevision() const noexcept;
    [[nodiscard]] bool IsStructureMutable() const noexcept;
    [[nodiscard]] std::size_t GetChunkTargetBytes() const noexcept;

private:
    struct Impl;

    void AssertStructureMutable() const;
    void* EmplaceComponentUninitialized(Entity entity, ComponentId component);
    bool RemoveComponentErased(Entity entity, ComponentId component);
    [[nodiscard]] bool HasComponent(Entity entity, ComponentId component) const;
    [[nodiscard]] void* GetComponentRaw(Entity entity, ComponentId component);
    [[nodiscard]] const void* GetComponentRaw(Entity entity, ComponentId component) const;

    [[nodiscard]] detail::QueryPlan* GetOrCreateQueryPlan(const detail::QueryKey& key);
    void BuildQueryChunkCache(
        detail::QueryPlan* plan,
        std::span<const std::uint32_t> accessWithSlots,
        std::vector<detail::ChunkAccess>& out);
    [[nodiscard]] std::uint64_t GetQueryPlanBuildCount(const detail::QueryPlan* plan) const;
    void BeginQueryIteration();
    void EndQueryIteration();

    template <typename... Access>
    friend class Query;

    template <typename... Access>
    friend class QueryRange;

    ComponentRegistry m_registry{};
    std::unique_ptr<Impl> m_impl{};
};

} // namespace mukki
