#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>

#include "Utilities/Assert.h"

namespace mukki
{

using ComponentId = std::uint64_t;
inline constexpr ComponentId kInvalidComponentId = 0;

// Stable 64-bit hash for component/resource names. It must not depend on typeid, addresses or
// registration order so host, dynamic game modules, tools and scene binaries agree on IDs.
[[nodiscard]] constexpr std::uint64_t HashName(std::string_view name) noexcept
{
    std::uint64_t hash = 14695981039346656037ull;
    for (const char character : name)
    {
        hash ^= static_cast<std::uint64_t>(static_cast<unsigned char>(character));
        hash *= 1099511628211ull;
    }
    return hash == 0 ? 1 : hash;
}

// Specialise per component type with a namespaced, stable kName:
//   template <> struct ComponentTraits<Position> { static constexpr std::string_view kName = "Engine.Position"; };
template <typename T>
struct ComponentTraits;

template <typename T>
[[nodiscard]] constexpr ComponentId ComponentIdOf() noexcept
{
    static_assert(!std::string_view{ComponentTraits<T>::kName}.empty(),
                  "ComponentTraits<T>::kName must be a non-empty, stable namespaced name");
    return HashName(ComponentTraits<T>::kName);
}

// Convenience macro for declaring ComponentTraits for a type. `Type` may be qualified.
#define MRE_COMPONENT_TYPE(Type, Name) \
    namespace mukki \
    { \
    template <> \
    struct ComponentTraits<Type> \
    { \
        static constexpr std::string_view kName = Name; \
    }; \
    }

// Type-erased operations stored once per registered component type.
struct ComponentTypeInfo
{
    ComponentId id = kInvalidComponentId;
    std::string name{};
    std::size_t size = 0;
    std::size_t alignment = 0;
    bool triviallyCopyable = false;
    void (*moveConstruct)(void* destination, void* source) = nullptr;
    void (*moveAssign)(void* destination, void* source) = nullptr;
    void (*destroy)(void* value) = nullptr;
};

namespace detail
{

template <typename T>
void MoveConstructComponent(void* destination, void* source)
{
    std::construct_at(static_cast<T*>(destination), std::move(*static_cast<T*>(source)));
}

template <typename T>
void MoveAssignComponent(void* destination, void* source)
{
    *static_cast<T*>(destination) = std::move(*static_cast<T*>(source));
}

template <typename T>
void DestroyComponent(void* value)
{
    std::destroy_at(static_cast<T*>(value));
}

} // namespace detail

// Maps stable ComponentIds to type-erased metadata. Registration is idempotent for the same type
// name; a hash collision with a different name/size/alignment fails the assert.
class ComponentRegistry
{
public:
    ComponentRegistry() = default;

    template <typename T>
    const ComponentTypeInfo& Register();

    [[nodiscard]] const ComponentTypeInfo* Find(ComponentId id) const;
    [[nodiscard]] bool IsRegistered(ComponentId id) const;
    [[nodiscard]] std::size_t GetTypeCount() const noexcept { return m_types.size(); }

private:
    std::unordered_map<ComponentId, ComponentTypeInfo> m_types{};
};

template <typename T>
const ComponentTypeInfo& ComponentRegistry::Register()
{
    static_assert(!std::is_const_v<T> && !std::is_reference_v<T>, "Components must be value types");
    static_assert(std::is_move_constructible_v<T> && std::is_move_assignable_v<T>,
                  "Components must be move constructible and move assignable");
    static_assert(!std::string_view{ComponentTraits<T>::kName}.empty(),
                  "ComponentTraits<T>::kName must be a non-empty, stable namespaced name");

    constexpr ComponentId id = ComponentIdOf<T>();
    constexpr std::string_view name = ComponentTraits<T>::kName;

    auto existing = m_types.find(id);
    if (existing != m_types.end())
    {
        MRE_ASSERT(existing->second.name == name, "Component ID hash collision between '{}' and '{}'",
                   existing->second.name, name);
        MRE_ASSERT(existing->second.size == sizeof(T) && existing->second.alignment == alignof(T),
                   "Component '{}' was registered with a different type layout", name);
        return existing->second;
    }

    ComponentTypeInfo info{};
    info.id = id;
    info.name = std::string(name);
    info.size = sizeof(T);
    info.alignment = alignof(T);
    info.triviallyCopyable = std::is_trivially_copyable_v<T>;
    info.moveConstruct = &detail::MoveConstructComponent<T>;
    info.moveAssign = &detail::MoveAssignComponent<T>;
    info.destroy = &detail::DestroyComponent<T>;
    return m_types.emplace(id, std::move(info)).first->second;
}

// Query access specifiers.
template <typename T>
struct Read
{
    using Component = T;
};

template <typename T>
struct Write
{
    using Component = T;
};

template <typename T>
struct With
{
    using Component = T;
};

template <typename T>
struct Without
{
    using Component = T;
};

} // namespace mukki
