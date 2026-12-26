#include "Renderer/Deferred/RendererSceneAdapter.h"

#include <filesystem>
#include <utility>

#include "Renderer/Deferred/DeferredRenderer.h"
#include "Utilities/Log.h"

namespace mukki
{

void RendererSceneAdapter::Reset(DeferredRenderer& renderer, std::size_t sceneMeshCount)
{
    m_renderer = &renderer;
    m_sceneMeshCount = sceneMeshCount;
    m_controlledSceneIds.clear();
    m_dynamicInstances.clear();
    m_seenDynamic.clear();
}

void RendererSceneAdapter::SetSceneObjectControlled(std::uint64_t objectId, bool controlled)
{
    if (controlled)
    {
        m_controlledSceneIds.insert(objectId);
    }
    else
    {
        m_controlledSceneIds.erase(objectId);
    }
}

void RendererSceneAdapter::DespawnDynamicInstances()
{
    if (m_renderer != nullptr)
    {
        for (const auto& [objectId, rendererIndex] : m_dynamicInstances)
        {
            (void)objectId;
            m_renderer->HideDynamicModelInstance(rendererIndex);
        }
    }
    m_dynamicInstances.clear();
    m_seenDynamic.clear();
}

void RendererSceneAdapter::Sync(const RenderSnapshot& snapshot)
{
    if (m_renderer == nullptr)
    {
        return;
    }

    m_seenDynamic.clear();
    for (const RenderMeshInstance& mesh : snapshot.meshes)
    {
        if (mesh.objectId == 0)
        {
            continue;
        }

        if (mesh.objectId <= m_sceneMeshCount)
        {
            if (m_controlledSceneIds.find(mesh.objectId) != m_controlledSceneIds.end())
            {
                m_renderer->UpdateSceneObjectTransform(
                    static_cast<std::size_t>(mesh.objectId - 1u), mesh.transform);
            }
            continue;
        }

        auto existing = m_dynamicInstances.find(mesh.objectId);
        if (existing == m_dynamicInstances.end())
        {
            const std::optional<std::size_t> rendererIndex =
                m_renderer->SpawnDynamicModelInstance(std::filesystem::path{mesh.modelPath}, mesh.transform);
            if (!rendererIndex.has_value())
            {
                MRE_WARN("RendererSceneAdapter: failed to spawn dynamic model '{}'", mesh.modelPath);
                continue;
            }
            existing = m_dynamicInstances.emplace(mesh.objectId, *rendererIndex).first;
        }
        else
        {
            m_renderer->UpdateSceneObjectTransform(existing->second, mesh.transform);
        }
        m_seenDynamic.insert(mesh.objectId);
        if (!mesh.visible)
        {
            m_renderer->HideDynamicModelInstance(existing->second);
        }
    }

    for (auto it = m_dynamicInstances.begin(); it != m_dynamicInstances.end();)
    {
        if (m_seenDynamic.find(it->first) == m_seenDynamic.end())
        {
            m_renderer->HideDynamicModelInstance(it->second);
            it = m_dynamicInstances.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

} // namespace mukki
