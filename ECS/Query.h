#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "ECS/Component.h"
#include "ECS/QueryCommon.h"
#include "ECS/World.h"
#include "Utilities/Assert.h"

namespace mukki
{

namespace detail
{

template <typename AccessTag>
struct AccessTraits;

template <typename T>
struct AccessTraits<Read<T>>
{
    using Component = T;
    static constexpr bool kIncluded = true;
};

template <typename T>
struct AccessTraits<Write<T>>
{
    using Component = T;
    static constexpr bool kIncluded = true;
};

template <typename T>
struct AccessTraits<With<T>>
{
    using Component = T;
    static constexpr bool kIncluded = true;
};

template <typename T>
struct AccessTraits<Without<T>>
{
    using Component = T;
    static constexpr bool kIncluded = false;
};

template <typename... Access>
constexpr bool ValidateQueryAccess()
{
    constexpr std::size_t count = sizeof...(Access);
    std::array<ComponentId, count> included{};
    std::array<ComponentId, count> excluded{};
    std::size_t includedCount = 0;
    std::size_t excludedCount = 0;

    auto collect = [&](auto tag)
    {
        using Traits = AccessTraits<decltype(tag)>;
        using Component = typename Traits::Component;
        const ComponentId id = ComponentIdOf<Component>();
        if constexpr (Traits::kIncluded)
        {
            included[includedCount++] = id;
        }
        else
        {
            excluded[excludedCount++] = id;
        }
    };
    (collect(Access{}), ...);

    for (std::size_t i = 0; i < includedCount; ++i)
    {
        for (std::size_t j = i + 1; j < includedCount; ++j)
        {
            if (included[i] == included[j])
            {
                return false;
            }
        }
    }
    for (std::size_t i = 0; i < excludedCount; ++i)
    {
        for (std::size_t j = i + 1; j < excludedCount; ++j)
        {
            if (excluded[i] == excluded[j])
            {
                return false;
            }
        }
    }
    for (std::size_t i = 0; i < includedCount; ++i)
    {
        for (std::size_t j = 0; j < excludedCount; ++j)
        {
            if (included[i] == excluded[j])
            {
                return false;
            }
        }
    }
    return true;
}

template <typename... Access>
inline constexpr bool kValidQueryAccess = ValidateQueryAccess<Access...>();

template <typename... Access>
[[nodiscard]] QueryKey BuildQueryKey()
{
    QueryKey key{};
    auto collect = [&](auto tag)
    {
        using Traits = AccessTraits<decltype(tag)>;
        using Component = typename Traits::Component;
        if constexpr (Traits::kIncluded)
        {
            key.with.push_back(ComponentIdOf<Component>());
        }
        else
        {
            key.without.push_back(ComponentIdOf<Component>());
        }
    };
    (collect(Access{}), ...);

    const auto sortUnique = [](std::vector<ComponentId>& ids)
    {
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    };
    sortUnique(key.with);
    sortUnique(key.without);
    return key;
}

inline constexpr std::size_t kNoAccessIndex = static_cast<std::size_t>(-1);

template <typename T, typename... Access>
constexpr std::size_t ReadAccessIndex()
{
    constexpr std::array<bool, sizeof...(Access)> matches{
        (std::is_same_v<Access, Read<T>> || std::is_same_v<Access, With<T>> ||
         std::is_same_v<Access, Write<T>>)...};
    for (std::size_t i = 0; i < matches.size(); ++i)
    {
        if (matches[i])
        {
            return i;
        }
    }
    return kNoAccessIndex;
}

template <typename T, typename... Access>
constexpr std::size_t WriteAccessIndex()
{
    constexpr std::array<bool, sizeof...(Access)> matches{std::is_same_v<Access, Write<T>>...};
    for (std::size_t i = 0; i < matches.size(); ++i)
    {
        if (matches[i])
        {
            return i;
        }
    }
    return kNoAccessIndex;
}

} // namespace detail

// A view over one cached matching chunk. Read/Write return contiguous component spans; the inner
// loop never performs component lookups or hashing.
template <typename... Access>
class ChunkView
{
public:
    explicit ChunkView(const detail::ChunkAccess* access) noexcept
        : m_access(access)
    {
    }

    [[nodiscard]] std::size_t Count() const noexcept
    {
        return m_access == nullptr ? 0 : static_cast<std::size_t>(m_access->count);
    }

    [[nodiscard]] std::span<const Entity> Entities() const noexcept
    {
        return m_access == nullptr ? std::span<const Entity>{}
                                   : std::span<const Entity>{m_access->entities, m_access->count};
    }

    template <typename T>
    [[nodiscard]] std::span<const T> Read() const
    {
        constexpr std::size_t index = detail::ReadAccessIndex<T, Access...>();
        static_assert(index != detail::kNoAccessIndex,
                      "ChunkView::Read<T> requires Query<Read<T>>, Query<With<T>> or Query<Write<T>>");
        if constexpr (index != detail::kNoAccessIndex)
        {
            return std::span<const T>{
                reinterpret_cast<const T*>(m_access->columnBases[index]), m_access->count};
        }
        else
        {
            return {};
        }
    }

    template <typename T>
    [[nodiscard]] std::span<T> Write() const
    {
        constexpr std::size_t index = detail::WriteAccessIndex<T, Access...>();
        static_assert(index != detail::kNoAccessIndex, "ChunkView::Write<T> requires Query<Write<T>>");
        if constexpr (index != detail::kNoAccessIndex)
        {
            return std::span<T>{reinterpret_cast<T*>(m_access->columnBases[index]), m_access->count};
        }
        else
        {
            return {};
        }
    }

private:
    const detail::ChunkAccess* m_access = nullptr;
};

template <typename... Access>
class QueryRange
{
public:
    class Iterator
    {
    public:
        using value_type = ChunkView<Access...>;
        using difference_type = std::ptrdiff_t;
        using iterator_category = std::forward_iterator_tag;
        using pointer = void;
        using reference = value_type;

        Iterator() = default;

        explicit Iterator(const detail::ChunkAccess* access) noexcept
            : m_access(access)
        {
        }

        [[nodiscard]] value_type operator*() const noexcept { return value_type{m_access}; }

        Iterator& operator++() noexcept
        {
            ++m_access;
            return *this;
        }

        Iterator operator++(int) noexcept
        {
            Iterator copy = *this;
            ++m_access;
            return copy;
        }

        friend bool operator==(const Iterator& lhs, const Iterator& rhs) noexcept
        {
            return lhs.m_access == rhs.m_access;
        }

        friend bool operator!=(const Iterator& lhs, const Iterator& rhs) noexcept
        {
            return !(lhs == rhs);
        }

    private:
        const detail::ChunkAccess* m_access = nullptr;
    };

    QueryRange(World& world, const std::vector<detail::ChunkAccess>& chunks) noexcept
        : m_world(&world)
        , m_chunks(&chunks)
    {
        m_world->BeginQueryIteration();
    }

    ~QueryRange()
    {
        if (m_world != nullptr)
        {
            m_world->EndQueryIteration();
        }
    }

    QueryRange(const QueryRange&) = delete;
    QueryRange& operator=(const QueryRange&) = delete;

    QueryRange(QueryRange&& other) noexcept
        : m_world(other.m_world)
        , m_chunks(other.m_chunks)
    {
        other.m_world = nullptr;
        other.m_chunks = nullptr;
    }

    QueryRange& operator=(QueryRange&& other) noexcept
    {
        if (this != &other)
        {
            if (m_world != nullptr)
            {
                m_world->EndQueryIteration();
            }
            m_world = other.m_world;
            m_chunks = other.m_chunks;
            other.m_world = nullptr;
            other.m_chunks = nullptr;
        }
        return *this;
    }

    [[nodiscard]] Iterator begin() const noexcept
    {
        return m_chunks == nullptr ? Iterator{} : Iterator{m_chunks->data()};
    }

    [[nodiscard]] Iterator end() const noexcept
    {
        return m_chunks == nullptr ? Iterator{} : Iterator{m_chunks->data() + m_chunks->size()};
    }

private:
    World* m_world = nullptr;
    const std::vector<detail::ChunkAccess>* m_chunks = nullptr;
};

// Cached query. Construction/Bind resolves and caches a QueryPlan in the World (query-key lookup
// happens once); Each() refreshes the match list only when the archetype set changes and rebuilds
// its flat chunk access list only when the structural version changes. Steady-state frames iterate
// the cached ChunkAccess vector directly.
template <typename... Access>
class Query
{
    static_assert(sizeof...(Access) > 0, "Query requires at least one access specifier");
    static_assert(sizeof...(Access) <= detail::kMaxQueryAccesses, "Query has too many access specifiers");
    static_assert(detail::kValidQueryAccess<Access...>,
                  "Query access specifiers contain duplicate or conflicting components");

public:
    Query() = default;

    explicit Query(World& world)
    {
        Bind(world);
    }

    ~Query() = default;

    Query(const Query&) = delete;
    Query& operator=(const Query&) = delete;
    Query(Query&&) = delete;
    Query& operator=(Query&&) = delete;

    void Bind(World& world)
    {
        if (m_world == &world)
        {
            return;
        }
        MRE_ASSERT(m_world == nullptr, "Query is already bound to a different World");
        if (m_world != nullptr)
        {
            return;
        }

        const detail::QueryKey key = detail::BuildQueryKey<Access...>();
        m_plan = world.GetOrCreateQueryPlan(key);
        m_accessWithSlots.fill(detail::kInvalidColumnSlot);
        SetAccessSlots(key, std::index_sequence_for<Access...>{});
        m_world = &world;
        m_chunks.clear();
        m_seenArchetypeRevision = 0;
        m_seenStructuralVersion = 0;
        m_chunkCacheBuilds = 0;
        m_initialized = false;
    }

    [[nodiscard]] QueryRange<Access...> Each(World& world)
    {
        if (m_world == nullptr)
        {
            Bind(world);
        }
        MRE_ASSERT(m_world == &world, "Query::Each called with a different World than the query is bound to");
        if (m_world != &world)
        {
            return QueryRange<Access...>(world, m_chunks);
        }

        const std::uint64_t archetypeRevision = world.GetArchetypeRevision();
        const std::uint64_t structuralVersion = world.GetStructuralVersion();
        if (!m_initialized || archetypeRevision != m_seenArchetypeRevision ||
            structuralVersion != m_seenStructuralVersion)
        {
            world.BuildQueryChunkCache(m_plan, m_accessWithSlots, m_chunks);
            m_seenArchetypeRevision = world.GetArchetypeRevision();
            m_seenStructuralVersion = world.GetStructuralVersion();
            m_initialized = true;
            ++m_chunkCacheBuilds;
        }

        return QueryRange<Access...>(world, m_chunks);
    }

    [[nodiscard]] QueryRange<Access...> Each()
    {
        MRE_ASSERT(m_world != nullptr, "Query::Each() called before the query is bound to a World");
        return Each(*m_world);
    }

    [[nodiscard]] bool IsBound() const noexcept { return m_world != nullptr; }

    // Diagnostics used by tests and benchmarks to confirm cache reuse.
    [[nodiscard]] std::uint64_t GetChunkCacheBuildCount() const noexcept { return m_chunkCacheBuilds; }

    [[nodiscard]] std::uint64_t GetMatchListBuildCount() const noexcept
    {
        return m_plan != nullptr && m_world != nullptr ? m_world->GetQueryPlanBuildCount(m_plan) : 0;
    }

private:
    template <std::size_t Index, typename Tag>
    void SetAccessSlot(const detail::QueryKey& key, Tag)
    {
        using Traits = detail::AccessTraits<Tag>;
        if constexpr (Traits::kIncluded)
        {
            const ComponentId id = ComponentIdOf<typename Traits::Component>();
            const auto it = std::lower_bound(key.with.begin(), key.with.end(), id);
            MRE_ASSERT(it != key.with.end() && *it == id, "Query access component is missing from its key");
            if (it != key.with.end() && *it == id)
            {
                m_accessWithSlots[Index] = static_cast<std::uint32_t>(it - key.with.begin());
            }
        }
    }

    template <std::size_t... Indices>
    void SetAccessSlots(const detail::QueryKey& key, std::index_sequence<Indices...>)
    {
        (SetAccessSlot<Indices>(key, Access{}), ...);
    }

    World* m_world = nullptr;
    detail::QueryPlan* m_plan = nullptr;
    std::array<std::uint32_t, sizeof...(Access)> m_accessWithSlots{};
    std::vector<detail::ChunkAccess> m_chunks{};
    std::uint64_t m_seenArchetypeRevision = 0;
    std::uint64_t m_seenStructuralVersion = 0;
    std::uint64_t m_chunkCacheBuilds = 0;
    bool m_initialized = false;
};

} // namespace mukki
