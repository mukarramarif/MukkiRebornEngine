#pragma once

#include <cstdint>

#include "ECS/Query.h"
#include "ECS/Scheduler.h"
#include "Scene/RenderSnapshot.h"
#include "Scene/SceneComponents.h"

namespace mukki
{

// Engine system: copies LocalTransform into WorldTransform in LateUpdate (after gameplay/physics).
class TransformPropagationSystem final : public ISystem
{
public:
    [[nodiscard]] std::string_view GetName() const override { return "TransformPropagation"; }
    void Describe(SystemDesc& desc) override;
    void OnRegister(World& world) override;
    void Execute(FrameContext& frame) override;

private:
    Query<Read<LocalTransform>, Write<WorldTransform>> m_query{};
};

// Engine system: extracts mesh instances, lights, GI probes and gameplay tracer lines from the ECS
// world into a RenderSnapshot in the RenderExtract phase.
class RenderExtractSystem final : public ISystem
{
public:
    RenderExtractSystem();

    [[nodiscard]] std::string_view GetName() const override { return "RenderExtract"; }
    void Describe(SystemDesc& desc) override;
    void OnRegister(World& world) override;
    void Execute(FrameContext& frame) override;

    [[nodiscard]] const RenderSnapshot& GetSnapshot() const noexcept { return m_snapshot; }
    [[nodiscard]] RenderSnapshot& GetSnapshot() noexcept { return m_snapshot; }

private:
    static constexpr std::uint64_t kFirstDynamicObjectId = 0x400000000ull;
    static constexpr std::uint64_t kFirstLightObjectId = 0x100000000ull;
    static constexpr std::uint64_t kFirstProbeObjectId = 0x200000000ull;

    Query<Read<WorldTransform>, Read<MeshRenderer>, Write<RenderObjectId>> m_meshQuery{};
    Query<Read<LightComponent>> m_lightQuery{};
    Query<Read<GiProbeComponent>> m_probeQuery{};
    Query<Read<TracerLine>> m_tracerQuery{};
    RenderSnapshot m_snapshot{};
    std::uint64_t m_nextDynamicObjectId = kFirstDynamicObjectId;
};

} // namespace mukki
