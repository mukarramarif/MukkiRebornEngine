#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <vector>

#include "ECS/Component.h"
#include "ECS/Entity.h"

namespace mukki::detail
{

inline constexpr std::size_t kMaxQueryAccesses = 8;
inline constexpr std::uint32_t kInvalidColumnSlot = 0xFFFFFFFFu;

// Canonical query signature: sorted, unique required and excluded component ids.
struct QueryKey
{
    std::vector<ComponentId> with{};
    std::vector<ComponentId> without{};

    friend bool operator<(const QueryKey& lhs, const QueryKey& rhs) noexcept
    {
        return std::tie(lhs.with, lhs.without) < std::tie(rhs.with, rhs.without);
    }
};

// Owned by World; only defined in World.cpp. Query objects hold a stable pointer to one plan.
struct QueryPlan;

// One cached matching chunk with its typed-access column bases. Rebuilt only when the world's
// structural version changes; steady-state query iteration reuses this flat list directly.
struct ChunkAccess
{
    std::array<std::byte*, kMaxQueryAccesses> columnBases{};
    const Entity* entities = nullptr;
    std::uint32_t count = 0;
};

} // namespace mukki::detail

namespace mukki
{

template <typename... Access>
class Query;

template <typename... Access>
class QueryRange;

} // namespace mukki
