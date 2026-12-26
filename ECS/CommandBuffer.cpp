#include "ECS/CommandBuffer.h"

#include <algorithm>
#include <cstdint>
#include <new>
#include <utility>

namespace mukki
{

CommandBuffer::PayloadBlock::~PayloadBlock()
{
    if (data != nullptr)
    {
        ::operator delete(data, std::align_val_t{alignment});
    }
}

CommandBuffer::PayloadBlock::PayloadBlock(PayloadBlock&& other) noexcept
    : data(other.data)
    , capacity(other.capacity)
    , used(other.used)
    , alignment(other.alignment)
{
    other.data = nullptr;
    other.capacity = 0;
    other.used = 0;
    other.alignment = 0;
}

CommandBuffer::PayloadBlock& CommandBuffer::PayloadBlock::operator=(PayloadBlock&& other) noexcept
{
    if (this != &other)
    {
        if (data != nullptr)
        {
            ::operator delete(data, std::align_val_t{alignment});
        }
        data = other.data;
        capacity = other.capacity;
        used = other.used;
        alignment = other.alignment;
        other.data = nullptr;
        other.capacity = 0;
        other.used = 0;
        other.alignment = 0;
    }
    return *this;
}

CommandBuffer::~CommandBuffer()
{
    Clear();
}

CommandBuffer::CommandBuffer(CommandBuffer&& other) noexcept
    : m_commands(std::move(other.m_commands))
    , m_blocks(std::move(other.m_blocks))
    , m_resolved(std::move(other.m_resolved))
{
    other.m_commands.clear();
    other.m_blocks.clear();
    other.m_resolved.clear();
}

CommandBuffer& CommandBuffer::operator=(CommandBuffer&& other) noexcept
{
    if (this != &other)
    {
        Clear();
        m_commands = std::move(other.m_commands);
        m_blocks = std::move(other.m_blocks);
        m_resolved = std::move(other.m_resolved);
        other.m_commands.clear();
        other.m_blocks.clear();
        other.m_resolved.clear();
    }
    return *this;
}

CommandBuffer::DeferredEntity CommandBuffer::Create()
{
    DeferredEntity token{static_cast<std::uint32_t>(m_resolved.size())};
    m_resolved.push_back(kInvalidEntity);

    Command command{};
    command.kind = CommandKind::Create;
    command.deferredIndex = token.index;
    m_commands.push_back(command);
    return token;
}

void CommandBuffer::Destroy(Entity entity)
{
    Command command{};
    command.kind = CommandKind::Destroy;
    command.target = entity;
    m_commands.push_back(command);
}

void CommandBuffer::Destroy(DeferredEntity target)
{
    MRE_ASSERT(target.IsValid(), "CommandBuffer::Destroy requires a valid deferred entity");
    Command command{};
    command.kind = CommandKind::Destroy;
    command.target = kInvalidEntity;
    command.deferredIndex = target.index;
    m_commands.push_back(command);
}

void* CommandBuffer::AllocatePayload(std::size_t size, std::size_t alignment)
{
    MRE_ASSERT(size > 0 && alignment > 0, "Invalid component payload layout");

    if (!m_blocks.empty())
    {
        PayloadBlock& block = m_blocks.back();
        if (block.alignment >= alignment)
        {
            const auto address = reinterpret_cast<std::uintptr_t>(block.data + block.used);
            const auto aligned = (address + alignment - 1) & ~(alignment - 1);
            const std::size_t prefix = static_cast<std::size_t>(aligned - address);
            const std::size_t remaining = block.capacity - block.used;
            if (prefix <= remaining && size <= remaining - prefix)
            {
                block.used += prefix + size;
                return block.data + block.used - size;
            }
        }
    }

    constexpr std::size_t kDefaultBlockBytes = 4096;
    const std::size_t blockAlignment = std::max<std::size_t>(64, alignment);
    const std::size_t blockBytes = std::max(kDefaultBlockBytes, size);

    PayloadBlock block{};
    block.alignment = blockAlignment;
    block.capacity = blockBytes;
    block.data = static_cast<std::byte*>(::operator new(block.capacity, std::align_val_t{block.alignment}));
    block.used = size;
    m_blocks.push_back(std::move(block));

    // A fresh block is aligned to blockAlignment >= alignment, so the payload starts at offset 0.
    return m_blocks.back().data;
}

void CommandBuffer::DestroyPayloads() noexcept
{
    for (Command& command : m_commands)
    {
        if (command.destroyPayload != nullptr && command.payload != nullptr)
        {
            command.destroyPayload(command.payload);
            command.payload = nullptr;
        }
    }
}

void CommandBuffer::ResetBlocks() noexcept
{
    for (PayloadBlock& block : m_blocks)
    {
        block.used = 0;
    }
}

void CommandBuffer::Playback(World& world)
{
    for (Command& command : m_commands)
    {
        if (command.kind == CommandKind::Create)
        {
            MRE_ASSERT(command.deferredIndex < m_resolved.size(), "Deferred entity token out of range");
            m_resolved[command.deferredIndex] = world.Create();
            continue;
        }

        Entity target = command.target;
        if (command.deferredIndex != kInvalidIndex)
        {
            MRE_ASSERT(command.deferredIndex < m_resolved.size(), "Deferred entity token out of range");
            target = m_resolved[command.deferredIndex];
        }

        if (command.kind == CommandKind::Destroy)
        {
            world.Destroy(target);
        }
        else
        {
            MRE_ASSERT(command.execute != nullptr, "CommandBuffer command has no execute function");
            if (command.execute != nullptr)
            {
                command.execute(world, target, command.payload);
            }
        }
    }

    DestroyPayloads();
    m_commands.clear();
    ResetBlocks();
}

void CommandBuffer::Clear()
{
    DestroyPayloads();
    m_commands.clear();
    ResetBlocks();
    m_resolved.clear();
}

Entity CommandBuffer::Resolve(DeferredEntity token) const
{
    MRE_ASSERT(token.index < m_resolved.size(), "Deferred entity token is out of range");
    if (token.index >= m_resolved.size())
    {
        return kInvalidEntity;
    }
    return m_resolved[token.index];
}

} // namespace mukki
