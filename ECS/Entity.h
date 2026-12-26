#pragma once

#include <cstdint>

namespace mukki
{

// Opaque 64-bit ECS entity handle: slot index plus generation. Generation zero is reserved for
// the invalid handle, so a value-initialised Entity is never considered valid. Slots are allocated
// and recycled by World; stale handles keep the old generation and fail World::IsAlive.
struct Entity
{
    std::uint32_t index = 0;
    std::uint32_t generation = 0;

    friend constexpr bool operator==(const Entity& lhs, const Entity& rhs) noexcept = default;
};

inline constexpr Entity kInvalidEntity{};

[[nodiscard]] bool IsValid(Entity entity) noexcept;

static_assert(sizeof(Entity) == 8, "Entity must remain an 8-byte handle");

} // namespace mukki
