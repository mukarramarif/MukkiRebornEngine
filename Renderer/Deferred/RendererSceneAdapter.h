#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

#include "Scene/RenderSnapshot.h"

namespace mukki
{

class DeferredRenderer;

// Migration bridge between ECS RenderSnapshot and the current DeferredRenderer scene instance API
// (Phase 7 replaces this with DeferredRenderer::SyncScene). Scene objects with ids 1..N can be
// updated when explicitly marked ECS-controlled; other scene objects remain owned by the existing
// renderer/editor/physics paths. Mesh instances with ids outside 1..N are spawned as dynamic model
// instances and hidden again when they disappear from the snapshot.
class RendererSceneAdapter
{
public:
    void Reset(DeferredRenderer& renderer, std::size_t sceneMeshCount);
    void SetSceneObjectControlled(std::uint64_t objectId, bool controlled);
    void Sync(const RenderSnapshot& snapshot);

    // Hides and forgets all dynamically spawned mesh instances (leaving flight mode).
    void DespawnDynamicInstances();

private:
    DeferredRenderer* m_renderer = nullptr;
    std::size_t m_sceneMeshCount = 0;
    std::unordered_set<std::uint64_t> m_controlledSceneIds{};
    std::unordered_map<std::uint64_t, std::size_t> m_dynamicInstances{};
    std::unordered_set<std::uint64_t> m_seenDynamic{};
};

} // namespace mukki
