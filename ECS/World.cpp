#include "ECS/World.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mukki
{

namespace detail
{

// One dense storage block of an archetype. Column allocations are aligned for their component type
// and referenced through stable heap pointers, so cached query chunk accesses never observe a
// reallocation of the owning Archetype's chunk list.
class Chunk
{
public:
    Chunk(const std::vector<ComponentTypeInfo>& columnTypes, std::uint32_t capacity)
        : m_capacity(capacity)
        , m_entities(capacity)
    {
        m_types.reserve(columnTypes.size());
        m_columns.reserve(columnTypes.size());

        for (const ComponentTypeInfo& type : columnTypes)
        {
            MRE_ASSERT(type.size > 0 && type.alignment > 0, "Invalid component type layout");
            const std::size_t bytes = static_cast<std::size_t>(capacity) * type.size;
            void* memory = ::operator new(bytes, std::align_val_t{type.alignment});
            m_types.push_back(&type);
            m_columns.push_back(static_cast<std::byte*>(memory));
        }
    }

    ~Chunk()
    {
        for (std::size_t column = 0; column < m_columns.size(); ++column)
        {
            std::byte* base = m_columns[column];
            if (base == nullptr)
            {
                continue;
            }

            const ComponentTypeInfo& type = *m_types[column];
            for (std::uint32_t row = 0; row < m_count; ++row)
            {
                if (type.destroy != nullptr)
                {
                    type.destroy(base + static_cast<std::size_t>(row) * type.size);
                }
            }
            ::operator delete(base, std::align_val_t{type.alignment});
            m_columns[column] = nullptr;
        }
    }

    Chunk(const Chunk&) = delete;
    Chunk& operator=(const Chunk&) = delete;
    Chunk(Chunk&&) = delete;
    Chunk& operator=(Chunk&&) = delete;

    [[nodiscard]] std::uint32_t Count() const noexcept { return m_count; }
    [[nodiscard]] std::uint32_t Capacity() const noexcept { return m_capacity; }
    void SetCount(std::uint32_t count) noexcept
    {
        MRE_ASSERT(count <= m_capacity, "Chunk row count exceeds capacity");
        m_count = count;
    }

    [[nodiscard]] Entity* Entities() noexcept { return m_entities.data(); }
    [[nodiscard]] const Entity* Entities() const noexcept { return m_entities.data(); }

    [[nodiscard]] std::byte* ColumnBase(std::uint32_t column) noexcept
    {
        MRE_ASSERT(column < m_columns.size(), "Chunk column index out of range");
        return m_columns[column];
    }

    [[nodiscard]] const std::byte* ColumnBase(std::uint32_t column) const noexcept
    {
        MRE_ASSERT(column < m_columns.size(), "Chunk column index out of range");
        return m_columns[column];
    }

private:
    std::vector<const ComponentTypeInfo*> m_types{};
    std::vector<Entity> m_entities{};
    std::vector<std::byte*> m_columns{};
    std::uint32_t m_capacity = 0;
    std::uint32_t m_count = 0;
};

struct Archetype
{
    Archetype(std::vector<ComponentId> ids, const ComponentRegistry& registry, std::size_t chunkTargetBytes)
        : componentIds(std::move(ids))
    {
        std::size_t bytesPerEntity = sizeof(Entity);
        columnTypes.reserve(componentIds.size());
        for (const ComponentId id : componentIds)
        {
            const ComponentTypeInfo* info = registry.Find(id);
            if (info == nullptr)
            {
                MRE_ASSERT(false, "Archetype component is not registered in the World registry");
                std::abort();
            }
            columnTypes.push_back(*info);
            bytesPerEntity += info->size;
        }

        const std::size_t safeBytesPerEntity = std::max<std::size_t>(bytesPerEntity, 1);
        const std::size_t rawCapacity =
            std::max<std::size_t>(1, chunkTargetBytes / safeBytesPerEntity);
        capacityPerChunk = static_cast<std::uint32_t>(
            std::min<std::size_t>(rawCapacity, std::numeric_limits<std::uint32_t>::max()));

        columnIndex.reserve(columnTypes.size());
        for (std::size_t column = 0; column < columnTypes.size(); ++column)
        {
            columnIndex.emplace(componentIds[column], static_cast<std::uint32_t>(column));
        }
    }

    std::vector<ComponentId> componentIds{};
    std::vector<ComponentTypeInfo> columnTypes{};
    std::unordered_map<ComponentId, std::uint32_t> columnIndex{};
    std::uint32_t capacityPerChunk = 0;
    // Declared after columnTypes: chunks are destroyed before columnTypes on World/Archetype teardown.
    std::vector<std::unique_ptr<Chunk>> chunks{};
};

struct QueryMatch
{
    const Archetype* archetype = nullptr;
    std::vector<std::uint32_t> columns{}; // aligned with QueryKey::with
};

struct QueryPlan
{
    QueryKey key{};
    bool built = false;
    std::uint64_t archetypeRevision = 0;
    std::uint64_t rebuildCount = 0;
    std::vector<QueryMatch> matches{};
};

} // namespace detail

struct World::Impl
{
    struct EntityRecord
    {
        std::uint32_t generation = 0;
        bool alive = false;
        std::uint32_t archetype = 0;
        std::uint32_t chunk = 0;
        std::uint32_t row = 0;
    };

    explicit Impl(std::size_t targetBytes)
        : chunkTargetBytes(targetBytes)
    {
        MRE_ASSERT(targetBytes > 0, "World chunk target size must be positive");
    }

    ComponentRegistry* registry = nullptr;
    std::size_t chunkTargetBytes = kDefaultChunkTargetBytes;
    std::vector<EntityRecord> entities{};
    std::vector<std::uint32_t> freeList{};
    std::vector<std::unique_ptr<detail::Archetype>> archetypes{};
    std::map<std::vector<ComponentId>, std::uint32_t> archetypeBySignature{};
    std::map<detail::QueryKey, std::unique_ptr<detail::QueryPlan>> queryPlans{};
    std::uint64_t structuralVersion = 1;
    std::uint64_t archetypeRevision = 1;
    std::uint32_t iterationDepth = 0;
    std::uint32_t aliveCount = 0;

    [[nodiscard]] bool IsAlive(Entity entity) const noexcept
    {
        return IsValid(entity) && entity.index < entities.size() &&
               entities[entity.index].alive && entities[entity.index].generation == entity.generation;
    }

    [[nodiscard]] std::uint32_t GetOrCreateArchetypeIndex(std::vector<ComponentId> signature)
    {
        const auto existing = archetypeBySignature.find(signature);
        if (existing != archetypeBySignature.end())
        {
            return existing->second;
        }

        const std::uint32_t index = static_cast<std::uint32_t>(archetypes.size());
        auto archetype = std::make_unique<detail::Archetype>(signature, *registry, chunkTargetBytes);
        archetypes.push_back(std::move(archetype));
        archetypeBySignature.emplace(std::move(signature), index);
        ++archetypeRevision;
        ++structuralVersion;
        return index;
    }

    [[nodiscard]] std::uint32_t EnsureChunkWithSpace(detail::Archetype& archetype)
    {
        if (archetype.chunks.empty() ||
            archetype.chunks.back()->Count() >= archetype.chunks.back()->Capacity())
        {
            archetype.chunks.push_back(
                std::make_unique<detail::Chunk>(archetype.columnTypes, archetype.capacityPerChunk));
        }
        return static_cast<std::uint32_t>(archetype.chunks.size() - 1);
    }

    void RemoveRow(detail::Archetype& archetype, std::uint32_t chunkIndex, std::uint32_t row)
    {
        MRE_ASSERT(chunkIndex < archetype.chunks.size(), "Chunk index out of range");
        detail::Chunk& chunk = *archetype.chunks[chunkIndex];
        MRE_ASSERT(row < chunk.Count(), "Row index out of range");

        const std::uint32_t lastRow = chunk.Count() - 1;
        if (row != lastRow)
        {
            for (std::size_t column = 0; column < archetype.columnTypes.size(); ++column)
            {
                const ComponentTypeInfo& type = archetype.columnTypes[column];
                std::byte* base = chunk.ColumnBase(static_cast<std::uint32_t>(column));
                std::byte* destination = base + static_cast<std::size_t>(row) * type.size;
                std::byte* source = base + static_cast<std::size_t>(lastRow) * type.size;

                type.destroy(destination);
                type.moveConstruct(destination, source);
                type.destroy(source);
            }

            const Entity movedEntity = chunk.Entities()[lastRow];
            chunk.Entities()[row] = movedEntity;
            EntityRecord& movedRecord = entities[movedEntity.index];
            MRE_ASSERT(movedRecord.alive && movedRecord.chunk == chunkIndex && movedRecord.row == lastRow,
                       "Chunk swap-remove moved an entity with an unexpected location");
            movedRecord.row = row;
        }
        else
        {
            for (std::size_t column = 0; column < archetype.columnTypes.size(); ++column)
            {
                const ComponentTypeInfo& type = archetype.columnTypes[column];
                std::byte* base = chunk.ColumnBase(static_cast<std::uint32_t>(column));
                type.destroy(base + static_cast<std::size_t>(row) * type.size);
            }
        }

        chunk.SetCount(lastRow);
    }

    [[nodiscard]] static bool MatchesArchetype(
        const detail::Archetype& archetype,
        const detail::QueryKey& key)
    {
        for (const ComponentId id : key.with)
        {
            if (!std::binary_search(archetype.componentIds.begin(), archetype.componentIds.end(), id))
            {
                return false;
            }
        }
        for (const ComponentId id : key.without)
        {
            if (std::binary_search(archetype.componentIds.begin(), archetype.componentIds.end(), id))
            {
                return false;
            }
        }
        return true;
    }

    void RefreshQueryPlan(detail::QueryPlan& plan)
    {
        if (plan.built && plan.archetypeRevision == archetypeRevision)
        {
            return;
        }

        plan.matches.clear();
        for (const auto& archetypePtr : archetypes)
        {
            const detail::Archetype& archetype = *archetypePtr;
            if (!MatchesArchetype(archetype, plan.key))
            {
                continue;
            }

            detail::QueryMatch match{};
            match.archetype = &archetype;
            match.columns.reserve(plan.key.with.size());
            for (const ComponentId id : plan.key.with)
            {
                const auto column = archetype.columnIndex.find(id);
                MRE_ASSERT(column != archetype.columnIndex.end(), "Matched archetype lacks a required component");
                match.columns.push_back(column->second);
            }
            plan.matches.push_back(std::move(match));
        }

        plan.built = true;
        plan.archetypeRevision = archetypeRevision;
        ++plan.rebuildCount;
    }
};

World::World(std::size_t chunkTargetBytes)
    : m_impl(std::make_unique<Impl>(chunkTargetBytes))
{
    m_impl->registry = &m_registry;
}

World::~World() = default;

bool World::IsAlive(Entity entity) const
{
    return m_impl->IsAlive(entity);
}

std::size_t World::GetEntityCount() const
{
    return m_impl->aliveCount;
}

std::size_t World::GetArchetypeCount() const
{
    return m_impl->archetypes.size();
}

std::uint64_t World::GetStructuralVersion() const noexcept
{
    return m_impl->structuralVersion;
}

std::uint64_t World::GetArchetypeRevision() const noexcept
{
    return m_impl->archetypeRevision;
}

bool World::IsStructureMutable() const noexcept
{
    return m_impl->iterationDepth == 0;
}

std::size_t World::GetChunkTargetBytes() const noexcept
{
    return m_impl->chunkTargetBytes;
}

void World::AssertStructureMutable() const
{
    MRE_ASSERT(m_impl->iterationDepth == 0,
               "World structure cannot be modified while a query range is active; record a CommandBuffer instead");
}

Entity World::Create()
{
    AssertStructureMutable();

    std::uint32_t index = 0;
    if (!m_impl->freeList.empty())
    {
        index = m_impl->freeList.back();
        m_impl->freeList.pop_back();
    }
    else
    {
        index = static_cast<std::uint32_t>(m_impl->entities.size());
        Impl::EntityRecord fresh{};
        fresh.generation = 1;
        m_impl->entities.push_back(fresh);
    }

    Impl::EntityRecord& record = m_impl->entities[index];
    MRE_ASSERT(record.generation != 0 && !record.alive, "Entity slot reuse observed an invalid slot state");

    const Entity entity{index, record.generation};
    const std::uint32_t archetypeIndex = m_impl->GetOrCreateArchetypeIndex({});
    detail::Archetype& archetype = *m_impl->archetypes[archetypeIndex];
    const std::uint32_t chunkIndex = m_impl->EnsureChunkWithSpace(archetype);
    detail::Chunk& chunk = *archetype.chunks[chunkIndex];
    const std::uint32_t row = chunk.Count();
    MRE_ASSERT(row < chunk.Capacity(), "Chunk has no space after EnsureChunkWithSpace");
    chunk.Entities()[row] = entity;
    chunk.SetCount(row + 1);

    record.alive = true;
    record.archetype = archetypeIndex;
    record.chunk = chunkIndex;
    record.row = row;

    ++m_impl->aliveCount;
    ++m_impl->structuralVersion;
    return entity;
}

void World::Destroy(Entity entity)
{
    AssertStructureMutable();
    if (!m_impl->IsAlive(entity))
    {
        MRE_ASSERT(false, "World::Destroy called with an invalid or stale entity handle");
        return;
    }

    Impl::EntityRecord& record = m_impl->entities[entity.index];
    detail::Archetype& archetype = *m_impl->archetypes[record.archetype];
    m_impl->RemoveRow(archetype, record.chunk, record.row);

    record.alive = false;
    std::uint32_t nextGeneration = record.generation + 1;
    if (nextGeneration == 0)
    {
        nextGeneration = 1; // generation 0 is reserved for kInvalidEntity
    }
    record.generation = nextGeneration;
    record.archetype = 0;
    record.chunk = 0;
    record.row = 0;
    m_impl->freeList.push_back(entity.index);

    MRE_ASSERT(m_impl->aliveCount > 0, "Alive entity count underflow");
    --m_impl->aliveCount;
    ++m_impl->structuralVersion;
}

bool World::HasComponent(Entity entity, ComponentId component) const
{
    if (!m_impl->IsAlive(entity))
    {
        MRE_ASSERT(false, "World::Has called with an invalid or stale entity handle");
        return false;
    }

    const Impl::EntityRecord& record = m_impl->entities[entity.index];
    const detail::Archetype& archetype = *m_impl->archetypes[record.archetype];
    return archetype.columnIndex.find(component) != archetype.columnIndex.end();
}

void* World::GetComponentRaw(Entity entity, ComponentId component)
{
    if (!m_impl->IsAlive(entity))
    {
        MRE_ASSERT(false, "World::Get called with an invalid or stale entity handle");
        return nullptr;
    }

    Impl::EntityRecord& record = m_impl->entities[entity.index];
    detail::Archetype& archetype = *m_impl->archetypes[record.archetype];
    const auto column = archetype.columnIndex.find(component);
    if (column == archetype.columnIndex.end())
    {
        MRE_ASSERT(false, "World::Get called for a component the entity does not have");
        return nullptr;
    }

    detail::Chunk& chunk = *archetype.chunks[record.chunk];
    const ComponentTypeInfo& type = archetype.columnTypes[column->second];
    return chunk.ColumnBase(column->second) + static_cast<std::size_t>(record.row) * type.size;
}

const void* World::GetComponentRaw(Entity entity, ComponentId component) const
{
    if (!m_impl->IsAlive(entity))
    {
        MRE_ASSERT(false, "World::Get called with an invalid or stale entity handle");
        return nullptr;
    }

    const Impl::EntityRecord& record = m_impl->entities[entity.index];
    const detail::Archetype& archetype = *m_impl->archetypes[record.archetype];
    const auto column = archetype.columnIndex.find(component);
    if (column == archetype.columnIndex.end())
    {
        MRE_ASSERT(false, "World::Get called for a component the entity does not have");
        return nullptr;
    }

    const detail::Chunk& chunk = *archetype.chunks[record.chunk];
    const ComponentTypeInfo& type = archetype.columnTypes[column->second];
    return chunk.ColumnBase(column->second) + static_cast<std::size_t>(record.row) * type.size;
}

void* World::EmplaceComponentUninitialized(Entity entity, ComponentId component)
{
    AssertStructureMutable();
    if (!m_impl->IsAlive(entity))
    {
        MRE_ASSERT(false, "World::Emplace called with an invalid or stale entity handle");
        return nullptr;
    }

    if (m_registry.Find(component) == nullptr)
    {
        MRE_ASSERT(false, "World::Emplace called for an unregistered component");
        return nullptr;
    }

    Impl::EntityRecord& record = m_impl->entities[entity.index];
    detail::Archetype& oldArchetype = *m_impl->archetypes[record.archetype];
    const auto existingColumn = oldArchetype.columnIndex.find(component);
    if (existingColumn != oldArchetype.columnIndex.end())
    {
        MRE_ASSERT(false, "World::Emplace called for a duplicate component");
        detail::Chunk& oldChunk = *oldArchetype.chunks[record.chunk];
        const ComponentTypeInfo& oldType = oldArchetype.columnTypes[existingColumn->second];
        return oldChunk.ColumnBase(existingColumn->second) + static_cast<std::size_t>(record.row) * oldType.size;
    }

    std::vector<ComponentId> newSignature = oldArchetype.componentIds;
    const auto insertPosition =
        std::lower_bound(newSignature.begin(), newSignature.end(), component);
    newSignature.insert(insertPosition, component);
    const std::uint32_t newArchetypeIndex = m_impl->GetOrCreateArchetypeIndex(std::move(newSignature));
    detail::Archetype& newArchetype = *m_impl->archetypes[newArchetypeIndex];

    detail::Chunk& oldChunk = *oldArchetype.chunks[record.chunk];
    const std::uint32_t oldRow = record.row;
    const std::uint32_t newChunkIndex = m_impl->EnsureChunkWithSpace(newArchetype);
    detail::Chunk& newChunk = *newArchetype.chunks[newChunkIndex];
    const std::uint32_t newRow = newChunk.Count();
    MRE_ASSERT(newRow < newChunk.Capacity(), "Destination chunk has no space");

    newChunk.Entities()[newRow] = entity;
    newChunk.SetCount(newRow + 1);

    for (std::size_t oldColumn = 0; oldColumn < oldArchetype.columnTypes.size(); ++oldColumn)
    {
        const ComponentId id = oldArchetype.componentIds[oldColumn];
        const auto newColumn = newArchetype.columnIndex.find(id);
        MRE_ASSERT(newColumn != newArchetype.columnIndex.end(), "Destination archetype lacks a moved component");
        const ComponentTypeInfo& oldType = oldArchetype.columnTypes[oldColumn];
        const ComponentTypeInfo& newType = newArchetype.columnTypes[newColumn->second];

        newType.moveConstruct(
            newChunk.ColumnBase(newColumn->second) + static_cast<std::size_t>(newRow) * newType.size,
            oldChunk.ColumnBase(static_cast<std::uint32_t>(oldColumn)) +
                static_cast<std::size_t>(oldRow) * oldType.size);
    }

    m_impl->RemoveRow(oldArchetype, record.chunk, oldRow);
    record.archetype = newArchetypeIndex;
    record.chunk = newChunkIndex;
    record.row = newRow;
    ++m_impl->structuralVersion;

    const auto newColumn = newArchetype.columnIndex.find(component);
    MRE_ASSERT(newColumn != newArchetype.columnIndex.end(), "Destination archetype lacks the emplaced component");
    const ComponentTypeInfo& newType = newArchetype.columnTypes[newColumn->second];
    return newChunk.ColumnBase(newColumn->second) + static_cast<std::size_t>(newRow) * newType.size;
}

bool World::RemoveComponentErased(Entity entity, ComponentId component)
{
    AssertStructureMutable();
    if (!m_impl->IsAlive(entity))
    {
        MRE_ASSERT(false, "World::Remove called with an invalid or stale entity handle");
        return false;
    }

    if (m_registry.Find(component) == nullptr)
    {
        MRE_ASSERT(false, "World::Remove called for an unregistered component");
        return false;
    }

    Impl::EntityRecord& record = m_impl->entities[entity.index];
    detail::Archetype& oldArchetype = *m_impl->archetypes[record.archetype];
    const auto removedColumn = oldArchetype.columnIndex.find(component);
    if (removedColumn == oldArchetype.columnIndex.end())
    {
        return false;
    }

    std::vector<ComponentId> newSignature{};
    newSignature.reserve(oldArchetype.componentIds.size() - 1);
    for (const ComponentId id : oldArchetype.componentIds)
    {
        if (id != component)
        {
            newSignature.push_back(id);
        }
    }

    const std::uint32_t newArchetypeIndex = m_impl->GetOrCreateArchetypeIndex(std::move(newSignature));
    detail::Archetype& newArchetype = *m_impl->archetypes[newArchetypeIndex];
    detail::Chunk& oldChunk = *oldArchetype.chunks[record.chunk];
    const std::uint32_t oldRow = record.row;
    const std::uint32_t newChunkIndex = m_impl->EnsureChunkWithSpace(newArchetype);
    detail::Chunk& newChunk = *newArchetype.chunks[newChunkIndex];
    const std::uint32_t newRow = newChunk.Count();
    MRE_ASSERT(newRow < newChunk.Capacity(), "Destination chunk has no space");

    newChunk.Entities()[newRow] = entity;
    newChunk.SetCount(newRow + 1);

    for (std::size_t oldColumn = 0; oldColumn < oldArchetype.columnTypes.size(); ++oldColumn)
    {
        const ComponentId id = oldArchetype.componentIds[oldColumn];
        if (id == component)
        {
            continue;
        }

        const auto newColumn = newArchetype.columnIndex.find(id);
        MRE_ASSERT(newColumn != newArchetype.columnIndex.end(), "Destination archetype lacks a moved component");
        const ComponentTypeInfo& oldType = oldArchetype.columnTypes[oldColumn];
        const ComponentTypeInfo& newType = newArchetype.columnTypes[newColumn->second];
        newType.moveConstruct(
            newChunk.ColumnBase(newColumn->second) + static_cast<std::size_t>(newRow) * newType.size,
            oldChunk.ColumnBase(static_cast<std::uint32_t>(oldColumn)) +
                static_cast<std::size_t>(oldRow) * oldType.size);
    }

    m_impl->RemoveRow(oldArchetype, record.chunk, oldRow);
    record.archetype = newArchetypeIndex;
    record.chunk = newChunkIndex;
    record.row = newRow;
    ++m_impl->structuralVersion;
    return true;
}

detail::QueryPlan* World::GetOrCreateQueryPlan(const detail::QueryKey& key)
{
    const auto existing = m_impl->queryPlans.find(key);
    if (existing != m_impl->queryPlans.end())
    {
        return existing->second.get();
    }

    auto plan = std::make_unique<detail::QueryPlan>();
    plan->key = key;
    detail::QueryPlan* raw = plan.get();
    m_impl->queryPlans.emplace(key, std::move(plan));
    return raw;
}

void World::BuildQueryChunkCache(
    detail::QueryPlan* plan,
    std::span<const std::uint32_t> accessWithSlots,
    std::vector<detail::ChunkAccess>& out)
{
    MRE_ASSERT(plan != nullptr, "Query has no plan");
    MRE_ASSERT(accessWithSlots.size() <= detail::kMaxQueryAccesses, "Query has too many access specifiers");
    if (plan == nullptr)
    {
        out.clear();
        return;
    }

    m_impl->RefreshQueryPlan(*plan);
    out.clear();

    for (const detail::QueryMatch& match : plan->matches)
    {
        for (const auto& chunkPtr : match.archetype->chunks)
        {
            detail::Chunk& chunk = *chunkPtr;
            if (chunk.Count() == 0)
            {
                continue;
            }

            detail::ChunkAccess access{};
            for (std::size_t i = 0; i < accessWithSlots.size(); ++i)
            {
                const std::uint32_t slot = accessWithSlots[i];
                if (slot == detail::kInvalidColumnSlot)
                {
                    continue;
                }
                MRE_ASSERT(slot < match.columns.size(), "Query access slot is out of range");
                access.columnBases[i] = chunk.ColumnBase(match.columns[slot]);
            }
            access.entities = chunk.Entities();
            access.count = chunk.Count();
            out.push_back(access);
        }
    }
}

std::uint64_t World::GetQueryPlanBuildCount(const detail::QueryPlan* plan) const
{
    return plan == nullptr ? 0 : plan->rebuildCount;
}

void World::BeginQueryIteration()
{
    ++m_impl->iterationDepth;
}

void World::EndQueryIteration()
{
    MRE_ASSERT(m_impl->iterationDepth > 0, "Query iteration depth underflow");
    if (m_impl->iterationDepth > 0)
    {
        --m_impl->iterationDepth;
    }
}

} // namespace mukki
