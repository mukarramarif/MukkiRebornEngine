#include "Scene/SceneSystems.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

#include "ECS/CommandBuffer.h"
#include "ECS/World.h"

namespace mukki
{

void TransformPropagationSystem::Describe(SystemDesc& desc)
{
    desc.phase = SystemPhase::LateUpdate;
    desc.Reads<LocalTransform>();
    desc.Writes<WorldTransform>();
}

void TransformPropagationSystem::OnRegister(World& world)
{
    m_query.Bind(world);
}

void TransformPropagationSystem::Execute(FrameContext& frame)
{
    for (auto chunk : m_query.Each(frame.world))
    {
        const auto locals = chunk.Read<LocalTransform>();
        auto worlds = chunk.Write<WorldTransform>();
        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            worlds[i].matrix = locals[i].ToMatrix();
        }
    }
}

RenderExtractSystem::RenderExtractSystem() = default;

void RenderExtractSystem::Describe(SystemDesc& desc)
{
    desc.phase = SystemPhase::RenderExtract;
    desc.Reads<WorldTransform>();
    desc.Reads<MeshRenderer>();
    desc.Reads<LightComponent>();
    desc.Reads<GiProbeComponent>();
    desc.Reads<TracerLine>();
    desc.Writes<RenderObjectId>();
}

void RenderExtractSystem::OnRegister(World& world)
{
    m_meshQuery.Bind(world);
    m_lightQuery.Bind(world);
    m_probeQuery.Bind(world);
    m_tracerQuery.Bind(world);
}

void RenderExtractSystem::Execute(FrameContext& frame)
{
    m_snapshot.meshes.clear();
    m_snapshot.lights.clear();
    m_snapshot.probes.clear();
    m_snapshot.lines.clear();

    for (auto chunk : m_meshQuery.Each(frame.world))
    {
        const auto worlds = chunk.Read<WorldTransform>();
        const auto renderers = chunk.Read<MeshRenderer>();
        auto objectIds = chunk.Write<RenderObjectId>();
        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            if (objectIds[i].value == 0)
            {
                objectIds[i].value = m_nextDynamicObjectId++;
            }
            RenderMeshInstance mesh{};
            mesh.objectId = objectIds[i].value;
            mesh.modelPath = renderers[i].modelPath;
            mesh.transform = worlds[i].matrix;
            mesh.visible = renderers[i].visible;
            m_snapshot.meshes.push_back(std::move(mesh));
        }
    }

    std::uint64_t lightIndex = 0;
    for (auto chunk : m_lightQuery.Each(frame.world))
    {
        const auto lights = chunk.Read<LightComponent>();
        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            m_snapshot.lights.push_back(RenderLightInstance{kFirstLightObjectId + lightIndex++, lights[i].light});
        }
    }

    std::uint64_t probeIndex = 0;
    for (auto chunk : m_probeQuery.Each(frame.world))
    {
        const auto probes = chunk.Read<GiProbeComponent>();
        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            m_snapshot.probes.push_back(RenderProbeInstance{
                kFirstProbeObjectId + probeIndex++, probes[i].position, probes[i].radius, probes[i].enabled});
        }
    }

    for (auto chunk : m_tracerQuery.Each(frame.world))
    {
        const auto tracers = chunk.Read<TracerLine>();
        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            m_snapshot.lines.push_back(RenderLine{tracers[i].from, tracers[i].to, tracers[i].color});
        }
    }

    ++m_snapshot.revision;
}

} // namespace mukki
