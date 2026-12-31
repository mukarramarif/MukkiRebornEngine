#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "ECS/Component.h"
#include "ECS/World.h"

namespace mukki
{

// JSON codec for a component type. Engine and game modules specialise this template next to their
// component declarations (payload text is canonical JSON, versioned per component type).
template <typename T>
struct ComponentJsonTraits
{
    static constexpr std::uint32_t kVersion = 1;

    static std::string ToJson(const T& value);
    static bool FromJson(std::string_view json, T& value, std::string& error);
};

// Registry of scene-serialisable components. It owns no ECS storage; entries carry the
// type-erased parse/move/destroy/dump hooks and a callback that registers the component type in a
// World. Stable ComponentIds come from ComponentTraits<T>::kName.
class SceneComponentRegistry
{
public:
    struct Entry
    {
        ComponentId id = kInvalidComponentId;
        std::string name{};
        std::uint32_t version = 1;
        std::size_t size = 0;
        std::size_t alignment = 0;
        // Constructs T at `storage` from the JSON payload; returns false without constructing on error.
        bool (*fromJson)(std::string_view json, void* storage, std::string& error) = nullptr;
        void (*moveConstruct)(void* destination, void* source) = nullptr;
        void (*destroy)(void* value) = nullptr;
        std::string (*toJson)(const void* value) = nullptr;
        void (*registerWorld)(World& world) = nullptr;
    };

    SceneComponentRegistry() = default;

    template <typename T>
    void Register();

    [[nodiscard]] const Entry* Find(ComponentId id) const;
    [[nodiscard]] const Entry* FindByName(std::string_view name) const;
    [[nodiscard]] std::size_t GetCount() const noexcept { return m_entries.size(); }

    void Clear() noexcept
    {
        m_entries.clear();
        m_idsByName.clear();
    }

    void RegisterAllInWorld(World& world) const;

private:
    std::unordered_map<ComponentId, Entry> m_entries{};
    std::unordered_map<std::string, ComponentId> m_idsByName{};
};

// Registers the engine-owned scene components (Name, LocalTransform, MeshRenderer, Light, GiProbe,
// RigidBody, Collider) with JSON codecs.
void RegisterEngineSceneComponents(SceneComponentRegistry& registry);

template <typename T>
void SceneComponentRegistry::Register()
{
    static_assert(std::is_default_constructible_v<T>, "Scene components must be default constructible");
    static_assert(std::is_move_constructible_v<T>, "Scene components must be move constructible");
    static_assert(std::is_move_assignable_v<T>, "Scene components must be move assignable");

    constexpr ComponentId id = ComponentIdOf<T>();
    const std::string name(ComponentTraits<T>::kName);
    const auto existingByName = m_idsByName.find(name);
    if (existingByName != m_idsByName.end())
    {
        MRE_ASSERT(existingByName->second == id, "Scene component '{}' changed its ComponentId", name);
        return;
    }
    const auto existingById = m_entries.find(id);
    if (existingById != m_entries.end())
    {
        MRE_ASSERT(existingById->second.name == name, "Scene component hash collision for '{}'", name);
        return;
    }

    Entry entry{};
    entry.id = id;
    entry.name = name;
    entry.version = ComponentJsonTraits<T>::kVersion;
    entry.size = sizeof(T);
    entry.alignment = alignof(T);
    entry.fromJson = [](std::string_view json, void* storage, std::string& error) -> bool
    {
        T value{};
        if (!ComponentJsonTraits<T>::FromJson(json, value, error))
        {
            return false;
        }
        std::construct_at(static_cast<T*>(storage), std::move(value));
        return true;
    };
    entry.moveConstruct = [](void* destination, void* source)
    {
        std::construct_at(static_cast<T*>(destination), std::move(*static_cast<T*>(source)));
    };
    entry.destroy = [](void* value) { std::destroy_at(static_cast<T*>(value)); };
    entry.toJson = [](const void* value) -> std::string
    {
        return ComponentJsonTraits<T>::ToJson(*static_cast<const T*>(value));
    };
    entry.registerWorld = [](World& world) { world.RegisterComponent<T>(); };

    m_entries.emplace(id, std::move(entry));
    m_idsByName.emplace(name, id);
}

} // namespace mukki
