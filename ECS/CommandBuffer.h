#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

#include "ECS/Component.h"
#include "ECS/Entity.h"
#include "ECS/World.h"
#include "Utilities/Assert.h"

namespace mukki
{

// Records structural/component changes while a system is iterating a World. Commands are stored in
// a compact vector plus a block arena for component payloads (no per-command heap allocation) and
// are applied in recording order by Playback(World&). Tokens returned by Create() resolve after
// playback and can be used by later commands in the same buffer.
class CommandBuffer
{
public:
    inline static constexpr std::uint32_t kInvalidIndex = std::numeric_limits<std::uint32_t>::max();

    struct DeferredEntity
    {
        std::uint32_t index = kInvalidIndex;

        [[nodiscard]] bool IsValid() const noexcept { return index != kInvalidIndex; }
    };

    CommandBuffer() = default;
    ~CommandBuffer();

    CommandBuffer(const CommandBuffer&) = delete;
    CommandBuffer& operator=(const CommandBuffer&) = delete;
    CommandBuffer(CommandBuffer&& other) noexcept;
    CommandBuffer& operator=(CommandBuffer&& other) noexcept;

    [[nodiscard]] DeferredEntity Create();
    void Destroy(Entity entity);
    void Destroy(DeferredEntity target);

    template <typename T>
    void Add(Entity entity, T value = {})
    {
        RecordComponent<T>(CommandKind::Add, entity, DeferredEntity{}, std::move(value));
    }

    template <typename T>
    void Add(DeferredEntity target, T value = {})
    {
        MRE_ASSERT(target.IsValid(), "CommandBuffer::Add requires a valid deferred entity");
        RecordComponent<T>(CommandKind::Add, kInvalidEntity, target, std::move(value));
    }

    template <typename T>
    void Remove(Entity entity)
    {
        RecordRemove<T>(entity, DeferredEntity{});
    }

    template <typename T>
    void Remove(DeferredEntity target)
    {
        MRE_ASSERT(target.IsValid(), "CommandBuffer::Remove requires a valid deferred entity");
        RecordRemove<T>(kInvalidEntity, target);
    }

    template <typename T>
    void Set(Entity entity, T value = {})
    {
        RecordComponent<T>(CommandKind::Set, entity, DeferredEntity{}, std::move(value));
    }

    template <typename T>
    void Set(DeferredEntity target, T value = {})
    {
        MRE_ASSERT(target.IsValid(), "CommandBuffer::Set requires a valid deferred entity");
        RecordComponent<T>(CommandKind::Set, kInvalidEntity, target, std::move(value));
    }

    // Executes every recorded command in order. Payload objects are destroyed and the command
    // stream is cleared; resolved entity tokens remain available via Resolve() until Clear().
    void Playback(World& world);

    // Destroys pending payloads, clears commands, releases tokens and reuses payload blocks.
    void Clear();

    [[nodiscard]] bool IsEmpty() const noexcept { return m_commands.empty(); }
    [[nodiscard]] std::size_t GetCommandCount() const noexcept { return m_commands.size(); }

    [[nodiscard]] Entity Resolve(DeferredEntity token) const;

private:
    enum class CommandKind : std::uint8_t
    {
        Create,
        Destroy,
        Add,
        Remove,
        Set,
    };

    struct Command
    {
        CommandKind kind = CommandKind::Create;
        void (*execute)(World& world, Entity target, void* payload) = nullptr;
        void (*destroyPayload)(void* payload) = nullptr;
        void* payload = nullptr;
        Entity target = kInvalidEntity;
        std::uint32_t deferredIndex = kInvalidIndex;
    };

    struct PayloadBlock
    {
        std::byte* data = nullptr;
        std::size_t capacity = 0;
        std::size_t used = 0;
        std::size_t alignment = 0;

        PayloadBlock() = default;
        ~PayloadBlock();

        PayloadBlock(const PayloadBlock&) = delete;
        PayloadBlock& operator=(const PayloadBlock&) = delete;
        PayloadBlock(PayloadBlock&& other) noexcept;
        PayloadBlock& operator=(PayloadBlock&& other) noexcept;
    };

    template <typename T>
    static void ExecuteAdd(World& world, Entity entity, void* payload)
    {
        world.Emplace<T>(entity, std::move(*static_cast<T*>(payload)));
    }

    template <typename T>
    static void ExecuteSet(World& world, Entity entity, void* payload)
    {
        world.Set<T>(entity, std::move(*static_cast<T*>(payload)));
    }

    template <typename T>
    static void ExecuteRemove(World& world, Entity entity, void* /*payload*/)
    {
        world.Remove<T>(entity);
    }

    template <typename T>
    static void DestroyPayload(void* payload)
    {
        std::destroy_at(static_cast<T*>(payload));
    }

    template <typename T>
    void RecordComponent(CommandKind kind, Entity target, DeferredEntity deferred, T value)
    {
        MRE_ASSERT(kind == CommandKind::Add || kind == CommandKind::Set, "Invalid component command kind");
        void* memory = AllocatePayload(sizeof(T), alignof(T));
        T* object = std::construct_at(static_cast<T*>(memory), std::move(value));

        Command command{};
        command.kind = kind;
        command.execute = kind == CommandKind::Add ? &ExecuteAdd<T> : &ExecuteSet<T>;
        command.destroyPayload = &DestroyPayload<T>;
        command.payload = object;
        command.target = deferred.IsValid() ? kInvalidEntity : target;
        command.deferredIndex = deferred.IsValid() ? deferred.index : kInvalidIndex;
        m_commands.push_back(command);
    }

    template <typename T>
    void RecordRemove(Entity target, DeferredEntity deferred)
    {
        Command command{};
        command.kind = CommandKind::Remove;
        command.execute = &ExecuteRemove<T>;
        command.target = deferred.IsValid() ? kInvalidEntity : target;
        command.deferredIndex = deferred.IsValid() ? deferred.index : kInvalidIndex;
        m_commands.push_back(command);
    }

    [[nodiscard]] void* AllocatePayload(std::size_t size, std::size_t alignment);
    void DestroyPayloads() noexcept;
    void ResetBlocks() noexcept;

    std::vector<Command> m_commands{};
    std::vector<PayloadBlock> m_blocks{};
    std::vector<Entity> m_resolved{};
};

} // namespace mukki
