#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include "Animation/AnimationData.h"
#include "Animation/PoseEvaluator.h"
#include "Assets/AsyncGltfLoader.h"
#include "PCG/PcgBatching.h"
#include "PCG/PcgRewriter.h"
#include "Renderer/BufferManager.h"
#include "Renderer/Debug/DebugLines.h"
#include "Renderer/Deferred/GBuffer.h"
#include "Renderer/Effects/JetExhaustSettings.h"
#include "Renderer/FrameView.h"
#include "Renderer/Clouds/CloudSettings.h"
#include "Renderer/GlobalIllumination/GiTypes.h"
#include "Renderer/Grass/GrassSettings.h"
#include "Renderer/Lighting/ClusterGrid.h"
#include "Renderer/Lighting/Environment.h"
#include "Renderer/Lighting/Light.h"
#include "Renderer/Lighting/ShadowCascade.h"
#include "Renderer/RHI/CommandList.h"
#include "Renderer/RHI/Resources.h"
#include <glm/vec2.hpp>

#include "Renderer/Water/OceanSimulation.h"
#include "Renderer/Water/WaterSettings.h"
#include "Terrain/TerrainMesh.h"
#include "Terrain/TerrainTypes.h"

namespace mukki
{

class JobSystem;
struct SceneDescription;
struct SceneDecorations;

// How UploadModel normalizes a model's origin before instancing.
enum class ModelFitMode : std::uint8_t
{
    // Geometry stays in authored world space (merged groundcover batches).
    None = 0,
    // Centre XZ, bottom at y = 0 and scale to the 2.5-unit engine convention (scene objects
    // and ordinary decoration props).
    ScaleToFit,
    // Centre XZ and bottom at y = 0 without scaling (world-scale landmarks like the forest
    // ribbon keep their authored size).
    OriginPivot,
};

// One simplified static LOD uploaded alongside a prop model (LOD 1..n). `model` shares the base
// model's material indices (its own materials/images/textures are ignored) and its primitives are
// raster-only, so only LOD 0 enters the ray tracing scene. `distanceMeters` is the camera distance
// at which this LOD becomes active.
struct ModelLodUpload
{
    GltfModel model{};
    float distanceMeters = 0.0f;
};

// How LoadModelResources prepares a static prop model: optional primitive merging (baked node
// transforms, one primitive per material) and static LODs generated with meshoptimizer.
struct ModelLodRequest
{
    bool mergePrimitives = false;
    std::vector<float> ratios{};
    std::vector<float> distancesMeters{};
    std::uint64_t minTriangles = 2000;
    // Simplifies the merged base geometry before upload when the source is heavier than this
    // (0 = no cap). High-resolution scans (Poly Haven trees are 300k-400k triangles) are reduced
    // once at load so LOD 0 itself is renderable across a dense forest.
    std::uint32_t maxBaseTriangles = 0;
};

struct SceneUniform
{
    glm::mat4 viewProjection{1.0f};
    glm::mat4 previousViewProjection{1.0f};
    glm::mat4 view{1.0f};
    glm::mat4 inverseViewProjection{1.0f};
    glm::vec4 cameraPosition{0.0f};
    glm::vec4 ambientColor{0.0f};
    glm::vec4 clusterParams{0.0f}; // x: near, y: far, z: tile size, w: z slice count
    glm::uvec4 clusterGrid{0u};    // x, y, z grid dimensions, w: light count
    glm::vec4 screenSize{0.0f};    // x: width, y: height
    glm::vec4 reflectionParams{0.0f}; // x: ray traced reflection intensity (0 disables)
    glm::vec4 sunDirection{0.0f, -1.0f, 0.0f, 0.0f}; // xyz: direction toward the sun
    glm::vec4 sunColor{0.0f};      // rgb: color * intensity, used by the transparent pass
    glm::vec4 skySh[9]{};          // environment irradiance / pi SH L2
    glm::vec4 skyParams{0.0f};     // x: enabled, y: intensity, z: sun disc, w: unused
    glm::vec4 skyZenith{0.0f};
    glm::vec4 skyHorizon{0.0f};
    glm::vec4 skyGround{0.0f};
    glm::vec4 skyMap{0.0f};        // x: bindless index, y: sampler index, z: has map, w: unused
};

struct ClusterUniform
{
    glm::mat4 inverseView{1.0f};
    glm::vec4 cameraParams{0.0f};  // x: near, y: far, z: tan(fovY / 2), w: aspect ratio
    glm::vec4 clusterParams{0.0f}; // x: tile size, y: z slice count
    glm::uvec4 grid{0u};           // x, y, z grid dimensions, w: light count
    glm::uvec4 screen{0u};         // x: width, y: height
};

struct ObjectPushConstants
{
    glm::mat4 model{1.0f};
    glm::vec4 baseColorFactor{1.0f};
    glm::vec4 params{0.0f};
    glm::uvec2 textureIndices{0u};
    glm::uvec2 samplerIndices{0u};
    std::uint32_t drawIndex = 0;
};

// Per draw item data indexed by ObjectPushConstants::drawIndex.
struct GpuObjectData
{
    glm::mat4 previousModel{1.0f};
    glm::vec4 specular{0.0f};           // x: specularFactor, yzw: specularColorFactor
    glm::uvec4 specularTextureIndices{0u}; // x: specularTexture, y: specularColorTexture
    glm::uvec4 specularSamplerIndices{0u}; // x: specular sampler, y: specular color sampler
    glm::vec4 volume{0.0f};             // x: transmission, y: ior, z: thickness, w: dispersion
    glm::vec4 attenuation{0.0f};        // rgb: attenuation color, a: attenuation distance (0 = none)
    glm::uvec4 volumeTextureIndices{0u}; // x: transmission texture, y: thickness texture
    glm::uvec4 volumeSamplerIndices{0u}; // x: transmission sampler, y: thickness sampler
    glm::vec4 alpha{0.0f};              // x: blend, y: cutoff, z/w: unused
    glm::vec4 sheen{0.0f};              // rgb: sheenColorFactor, a: sheenRoughnessFactor
    glm::uvec4 sheenTextureIndices{0u}; // x: sheenColorTexture, y: sheenRoughnessTexture
    glm::uvec4 sheenSamplerIndices{0u}; // x: sheen color sampler, y: sheen roughness sampler
    glm::vec4 clearcoat{0.0f};          // x: clearcoatFactor, y: clearcoatRoughnessFactor
    glm::uvec4 clearcoatTextureIndices{0u}; // x: clearcoatTexture, y: clearcoatRoughnessTexture
    glm::uvec4 clearcoatSamplerIndices{0u};
    glm::vec4 emissive{0.0f};           // rgb: emissiveFactor (incl. strength)
    glm::uvec4 emissiveTextureIndices{0u}; // x: emissiveTexture
    glm::uvec4 emissiveSamplerIndices{0u}; // x: emissive sampler
    glm::vec4 subsurface{0.0f};            // rgb: diffuseTransmissionColor, a: factor
    glm::uvec4 subsurfaceTextureIndices{0u}; // x: diffuseTransmissionTexture, y: color texture
    glm::uvec4 subsurfaceSamplerIndices{0u};
    // Skinning: x: current joint palette offset, y: previous offset, z: joint count, w: 1 = skinned.
    glm::uvec4 skinning{0u};
    // KHR_texture_transform: x: bindless material UV transform buffer (0xFFFFFFFF = identity),
    // y: material index.
    glm::uvec4 uvTransform{0xFFFFFFFFu, 0u, 0u, 0u};
};

// Per draw item morph state, indexed by ObjectPushConstants::drawIndex. Must match GpuMorphData
// in Renderer/Shaders/gbuffer.vert.slang and shadow.vert.slang.
struct GpuMorphData
{
    // x: morph delta bindless buffer slot, y: morph target count, z: vertex count, w: unused.
    glm::uvec4 data{0u};
    // x: current weights offset, y: previous weights offset (in the per-frame weights buffer).
    glm::uvec4 offsets{0u};
};

// Meshlet header as stored at the start of a per primitive meshlet buffer. Must match GpuMeshlet
// in Renderer/Shaders/meshlet.slang.
struct GpuMeshlet
{
    glm::vec4 centerRadius{0.0f};   // xyz: local center, w: radius
    glm::vec4 coneAxisCutoff{0.0f}; // xyz: local cone axis, w: min dot(face normal, axis)
    // x: vertex count, y: triangle count, z: vertex list offset, w: triangle list offset
    glm::uvec4 data{0u};
};

// Compute meshlet culling compacts each draw's visible meshlets into one per-frame index list and
// writes one indirect mesh-task command per draw. Draws beyond the capacity fall back to direct
// dispatch with in-shader culling, so the budget covers the dense forest (the terrain demo has
// ~1.05M visible meshlets with the treegen conifers; crossing the budget disables compaction for
// the whole pass and costs >100 ms per frame).
inline constexpr std::uint32_t kMeshletCompactionCapacity = 1u << 21;
// Shadow views need their own compacted meshlet list per view; this bounds the total per frame.
inline constexpr std::uint32_t kShadowMeshletCompactionCapacity = 1u << 22;
inline constexpr std::uint32_t kMeshletCullDisabled = 0xFFFFFFFFu;
inline constexpr std::uint32_t kMeshletCullGroupSize = 64;
// Per-frame joint palette capacity (joint matrices per region). Exceeding it disables skinning
// for the instances that no longer fit.
inline constexpr std::uint32_t kMaxJointMatrices = 1u << 14;

// Per draw item meshlet source, indexed by ObjectPushConstants::drawIndex. Must match GpuMeshDraw
// in Renderer/Shaders/meshlet.slang.
struct GpuMeshDraw
{
    std::uint32_t meshletOffset = 0;      // first meshlet of the draw
    std::uint32_t meshletCount = 0;
    std::uint32_t vertexIndexBase = 0;    // byte offset of the meshlet vertex index list
    std::uint32_t triangleBase = 0;       // byte offset of the packed micro triangle list
    std::uint32_t vertexBufferIndex = 0;  // bindless slot of the source vertex buffer
    std::uint32_t meshletBufferIndex = 0; // bindless slot of the meshlet data buffer
    // First slot of the frame's compacted meshlet index list, or kMeshletCullDisabled when the draw
    // uses direct mesh-task dispatch and culls in the mesh shader.
    std::uint32_t compactedOffset = kMeshletCullDisabled;
    std::uint32_t padding1 = 0;
};

// One indirect mesh-task command, matching VkDrawMeshTasksIndirectCommandEXT and the flat uint
// array written by meshlet_cull.comp.slang.
struct GpuMeshTaskCommand
{
    std::uint32_t groupCountX = 0;
    std::uint32_t groupCountY = 1;
    std::uint32_t groupCountZ = 1;
};
static_assert(sizeof(GpuMeshTaskCommand) == 12, "Unexpected mesh task command layout");

class DeferredRenderer
{
public:
    struct Desc
    {
        std::filesystem::path shaderDirectory{};
        JobSystem* jobSystem = nullptr;
    };

    DeferredRenderer() = default;
    ~DeferredRenderer() = default;

    DeferredRenderer(const DeferredRenderer&) = delete;
    DeferredRenderer& operator=(const DeferredRenderer&) = delete;

    bool Init(rhi::Device& device, const Desc& desc);
    void Shutdown();
    void Resize(std::uint32_t width, std::uint32_t height);
    void Render(rhi::CommandList& commandList, const FrameView& view);

    // Replaces the lights used by the next Render call. Up to kMaxLights are uploaded; additional
    // lights are ignored.
    void SetLights(std::span<const Light> lights);
    [[nodiscard]] std::uint32_t GetLightCount() const;

    // Uniform scale applied to the loaded glTF model about the world origin. The ground plane is
    // not affected.
    void SetModelScale(float scale);
    [[nodiscard]] float GetModelScale() const { return m_modelScale; }

    // Meshlet rendering draws opaque glTF geometry through a mesh shader pipeline. It is enabled by
    // default when the device supports mesh shaders and automatically falls back to the vertex
    // pipeline for items without meshlets (or when disabled).
    void SetMeshletRenderingEnabled(bool enabled);
    [[nodiscard]] bool IsMeshletRenderingEnabled() const { return m_meshletRenderingEnabled; }
    [[nodiscard]] bool IsMeshletRenderingSupported() const { return m_meshletRenderingSupported; }
    // Colors every opaque G-buffer meshlet with a distinct debug color. Requires the mesh shader
    // pipeline; the transparent forward pass is skipped while active.
    void SetMeshletDebugView(bool enabled);
    [[nodiscard]] bool IsMeshletDebugViewEnabled() const { return m_meshletDebugView; }

    // Advances animation time and re-evaluates the poses of animated scene objects. Call once per
    // frame before Render (after physics has synced the object transforms).
    void UpdateAnimations(float deltaSeconds);
    [[nodiscard]] bool HasAnimation(std::size_t objectIndex) const;
    [[nodiscard]] std::vector<std::string> GetAnimationClips(std::size_t objectIndex) const;
    [[nodiscard]] const std::string& GetAnimationClipName(std::size_t objectIndex) const;
    [[nodiscard]] bool IsAnimationPlaying(std::size_t objectIndex) const;
    [[nodiscard]] float GetAnimationTime(std::size_t objectIndex) const;
    [[nodiscard]] float GetAnimationDuration(std::size_t objectIndex) const;
    [[nodiscard]] float GetAnimationSpeed(std::size_t objectIndex) const;
    void SetAnimationClip(std::size_t objectIndex, std::string_view clipName);
    void SetAnimationPlaying(std::size_t objectIndex, bool playing);
    void SetAnimationTime(std::size_t objectIndex, float seconds);
    void SetAnimationSpeed(std::size_t objectIndex, float speed);
    void SetAnimationLoop(std::size_t objectIndex, bool loop);
    [[nodiscard]] std::uint64_t GetMeshletCount() const { return m_meshletCount; }
    [[nodiscard]] std::uint64_t GetMeshletTriangleCount() const { return m_meshletTriangleCount; }

    // View frustum culling of raster draw items. Enabled by default; the MRE_FRUSTUM_CULL_OFF
    // environment variable disables it for comparisons. The counters report the last Render call.
    void SetFrustumCullingEnabled(bool enabled) { m_frustumCullingEnabled = enabled; }
    [[nodiscard]] bool IsFrustumCullingEnabled() const { return m_frustumCullingEnabled; }
    [[nodiscard]] std::uint32_t GetVisibleDrawItemCount() const { return m_lastVisibleDrawItemCount; }
    [[nodiscard]] std::uint32_t GetTotalDrawItemCount() const { return m_lastTotalDrawItemCount; }

    // Built-in ground plane (20x20 world units around the origin when the extent is 10) used as
    // the default floor. The extent scales it uniformly about the origin and follows into the
    // shadow culling radius and the ray traced instance transform.
    void SetGroundPlaneExtent(float halfExtent);
    [[nodiscard]] float GetGroundPlaneExtent() const { return m_groundPlaneExtent; }
    void SetGroundVisible(bool visible);
    [[nodiscard]] bool IsGroundVisible() const { return m_groundVisible; }

    // Updates the transform of a scene object instantiated by LoadScene. Object indices follow the
    // order of SceneDescription::objects.
    void UpdateSceneObjectTransform(std::size_t objectIndex, const glm::mat4& transform);
    [[nodiscard]] std::size_t GetSceneObjectCount() const { return m_objectInstances.size(); }

    // World space bounds of the instantiated scene objects. Returns false when no object is loaded.
    [[nodiscard]] bool GetSceneBounds(glm::vec3& outMin, glm::vec3& outMax) const;

    // World space axis aligned bounds of one instantiated scene object (fitted model bounds,
    // including the object transform and the uniform model scale but not the object rotation).
    // Used to fit physics colliders. Returns false when the index is not instantiated.
    [[nodiscard]] bool GetSceneObjectFittedBounds(
        std::size_t objectIndex,
        glm::vec3& outMin,
        glm::vec3& outMax) const;

    // Fitted model-space bounds of an instantiated scene object (before the object transform), used
    // to place procedural effects such as the jet exhaust on the authored model.
    [[nodiscard]] bool GetSceneObjectLocalBounds(
        std::size_t objectIndex,
        glm::vec3& outMin,
        glm::vec3& outMax) const;

    // Migration bridge for Phase 4: spawns a dynamically-loaded model instance at the end of the
    // scene instance list (model resources are shared through the existing model cache) and hides
    // an instance by disabling its draw items. Phase 7 replaces this with SyncScene(RenderSnapshot).
    [[nodiscard]] std::optional<std::size_t> SpawnDynamicModelInstance(
        const std::filesystem::path& modelPath,
        const glm::mat4& transform);
    void HideDynamicModelInstance(std::size_t objectIndex);

    // Gameplay overlay debug lines (projectile tracers) drawn every frame, independent of the
    // editor/gizmo toggles.
    void SetGameplayDebugLines(DebugLines lines) { m_gameplayDebugLines = std::move(lines); }

    // Extra world space debug lines appended to the gizmo pass after lights and probes (physics
    // colliders). The lines are only drawn while SetPhysicsGizmoView(true) is set.
    void SetPhysicsDebugLines(DebugLines lines) { m_physicsDebugLines = std::move(lines); }
    void SetPhysicsGizmoView(bool enabled) { m_showPhysicsGizmos = enabled; }
    [[nodiscard]] bool ArePhysicsGizmosEnabled() const { return m_showPhysicsGizmos; }

    // Extra world space debug lines for the PCG window (decoration markers, patch borders).
    // Drawn only while SetPcgGizmoView(true) is set.
    void SetPcgDebugLines(DebugLines lines) { m_pcgDebugLines = std::move(lines); }
    void SetPcgGizmoView(bool enabled) { m_showPcgGizmos = enabled; }
    [[nodiscard]] bool ArePcgGizmosEnabled() const { return m_showPcgGizmos; }

    // Replaces the lit image with a heatmap of the clustered light counts for debugging.
    void SetClusterDebugView(bool enabled) { m_clusterDebugView = enabled; }
    [[nodiscard]] bool IsClusterDebugViewEnabled() const { return m_clusterDebugView; }

    // Debug view that shows only the indirect (GI) lighting: ambient SH/IBL diffuse, the traced
    // indirect diffuse (per-pixel or probes) and the traced reflections, without direct lights.
    void SetGiDebugView(bool enabled) { m_giDebugView = enabled; }
    [[nodiscard]] bool IsGiDebugViewEnabled() const { return m_giDebugView; }

    // Shows the accumulated ray traced sun visibility mask as a grayscale image.
    void SetShadowDebugView(bool enabled) { m_shadowDebugView = enabled; }
    [[nodiscard]] bool IsShadowDebugViewEnabled() const { return m_shadowDebugView; }

    // Screen space subsurface scattering (KHR_materials_diffuse_transmission). The lighting pass
    // moves the back-lit diffuse transmission into a source buffer, blurs it with a
    // radius-parameterized diffusion LUT and composites the result before tone mapping.
    struct SssSettings
    {
        bool enabled = true;
        float radiusPixels = 18.0f;   // diffusion radius in half-resolution pixels
        float strength = 1.0f;
        float depthTolerance = 2.0f;  // multiples of the local pixel world size
        std::uint32_t iterations = 2; // 1..3 ping-pong pairs (larger halos)
        int debugView = 0;            // 0 = off, 1 = blurred SSS, 2 = sharp SSS source
    };

    void SetSssSettings(const SssSettings& settings) { m_sssSettings = settings; }
    [[nodiscard]] const SssSettings& GetSssSettings() const { return m_sssSettings; }

    // True when the GI trace is currently replaced by the irradiance probes.
    [[nodiscard]] bool IsProbeGiActive() const;

    // Reads back the GPU-resident irradiance probe coefficients (waits for the device to be idle).
    // The CPU probe copy is refreshed so the probe gizmos reflect the accumulated SH (including
    // the punctual-light contribution). Returns false when there are no probes or no probe buffer.
    [[nodiscard]] bool ReadGiProbes(std::vector<GpuGiProbe>& out);

    // World space debug gizmos: wireframe markers for lights and world space GI probes.
    void SetGiProbes(std::span<const GiProbe> probes);
    void SetGizmoView(bool showLights, bool showProbes)
    {
        m_showLightGizmos = showLights;
        m_showProbeGizmos = showProbes;
    }
    [[nodiscard]] bool AreLightGizmosEnabled() const { return m_showLightGizmos; }
    [[nodiscard]] bool AreProbeGizmosEnabled() const { return m_showProbeGizmos; }

    // Directional cascaded shadow map settings. Shadows come from the first directional light that
    // has Light::castShadows set.
    void SetShadowSettings(const ShadowSettings& settings)
    {
        // Any change to the ray traced sun setup invalidates the accumulated visibility history.
        if (settings.rtSunShadows != m_shadowSettings.rtSunShadows ||
            settings.rtShadowSamples != m_shadowSettings.rtShadowSamples ||
            settings.rtSunAngularRadiusDegrees != m_shadowSettings.rtSunAngularRadiusDegrees ||
            settings.rtShadowAccumulation != m_shadowSettings.rtShadowAccumulation ||
            settings.normalBias != m_shadowSettings.normalBias)
        {
            for (std::size_t frame = 0; frame < m_rtShadowHistoryValid.size(); ++frame)
            {
                m_rtShadowHistoryValid[frame] = false;
            }
        }
        m_shadowSettings = settings;
    }
    [[nodiscard]] const ShadowSettings& GetShadowSettings() const { return m_shadowSettings; }

    // Ray traced diffuse and glossy global illumination settings.
    void SetGiSettings(const GiSettings& settings);
    [[nodiscard]] const GiSettings& GetGiSettings() const { return m_giSettings; }
    [[nodiscard]] bool IsGiActive() const;

    // Ray traced glossy reflection settings. Reflections reuse the GI trace resolution.
    void SetReflectionSettings(const ReflectionSettings& settings);
    [[nodiscard]] const ReflectionSettings& GetReflectionSettings() const
    {
        return m_reflectionSettings;
    }

    // Image based lighting environment (procedural sky). The SH coefficients and the BRDF LUT are
    // rebuilt on change.
    void SetEnvironmentSettings(const EnvironmentSettings& settings);
    [[nodiscard]] const EnvironmentSettings& GetEnvironmentSettings() const
    {
        return m_environmentSettings;
    }

    // Nubis-style volumetric clouds rendered over the sky.
    void SetCloudSettings(const CloudSettings& settings);
    [[nodiscard]] const CloudSettings& GetCloudSettings() const { return m_cloudSettings; }

    // Procedural mesh-shader grass over the generated terrain. The patch grid streams around the
    // camera, so changing the settings or supplying a heightfield (`RebuildGrass`) only refreshes
    // the terrain sampling buffers. Scenes with a terrain block build it automatically.
    // `GetGrassGridCellCount` reports the number of candidate grid cells evaluated per frame.
    void SetGrassSettings(const GrassSettings& settings);
    [[nodiscard]] const GrassSettings& GetGrassSettings() const { return m_grassSettings; }
    void RebuildGrass(const TerrainHeightfield& heightfield);
    void ClearGrass();
    [[nodiscard]] std::uint32_t GetGrassGridCellCount() const { return m_grassGridCellCount; }
    [[nodiscard]] std::uint32_t GetGrassFarGridCellCount() const { return m_grassFarGridCellCount; }
    [[nodiscard]] bool IsGrassActive() const { return m_grassActive; }

    // Lit water surface over the generated terrain. Phase 0 wires the settings and scene plumbing
    // (level/footprint derived from the heightfield); the shading pass arrives in a later phase.
    void SetWaterSettings(const WaterSettings& settings) { m_waterSettings = settings; }
    [[nodiscard]] const WaterSettings& GetWaterSettings() const { return m_waterSettings; }
    void RebuildWater(const TerrainHeightfield& heightfield);
    void ClearWater();
    [[nodiscard]] bool IsWaterActive() const;

    // Procedural afterburner plume drawn additively over the lit image. The caller supplies the
    // plane transform whose local +Z follows the exhaust direction. Disabled by default.
    void SetJetExhaust(const JetExhaustSettings& settings) { m_jetExhaust = settings; }
    [[nodiscard]] const JetExhaustSettings& GetJetExhaust() const { return m_jetExhaust; }
    [[nodiscard]] bool IsCloudActive() const;

    bool LoadModel(const std::filesystem::path& path);
    void RequestModelLoad(const std::filesystem::path& path);
    bool PollModelLoad();
    void UnloadModel();

    // KHR_lights_punctual fixtures imported from the standalone model, in world space. Scene
    // loads apply their model lights directly to the light list; standalone callers can merge
    // these into their own light rig after PollModelLoad() reports completion.
    [[nodiscard]] const std::vector<Light>& GetModelLights() const { return m_modelLights; }

    // Uploads an in-memory model that is already authored in world units (procedurally generated
    // terrain), without the automatic fit-and-centre normalization applied to glTF files. Replaces
    // the current models and instances; lights and the ground plane are kept.
    bool LoadGeneratedModel(std::string name, GltfModel model);

    // Chunked-LOD terrain variant of LoadGeneratedModel. The generated model carries one ray
    // tracing proxy primitive plus one mesh per chunk and LOD; the renderer selects exactly one
    // render LOD per chunk from the camera distance and leaves the proxy in the TLAS for GI,
    // reflections and ray traced shadows. Primitive flags decide which path each mesh feeds.
    bool LoadGeneratedTerrain(std::string name, TerrainLodModel terrain);

    // Decoration batching budgets shared with the sandbox PCG window (draw items must stay
    // below the kMaxObjectData budget).
    inline static constexpr std::uint32_t kMaxDecorationProps = 24000;
    inline static constexpr std::uint32_t kMaxDecorationBatches = 4000;
    inline static constexpr float kDecorationCellMeters = 256.0f;

    // Loads every glTF object and light from a scene description. Models referenced more than once
    // are loaded and uploaded only once. Replaces the current models and lights; the ground plane
    // is kept.
    bool LoadScene(const SceneDescription& scene);
    void ClearScene();

    // Heightfield generated by the most recent LoadScene when the scene contains a terrain block.
    // Returns null for scenes without terrain (or after the models are cleared). Used to build the
    // static heightfield collider and the terrain editor preview.
    [[nodiscard]] const TerrainHeightfield* GetSceneTerrain() const
    {
        return m_sceneTerrain.has_value() ? &*m_sceneTerrain : nullptr;
    }

    // Result of the PCG decoration pipeline from the most recent LoadScene. Empty when the scene
    // does not decorate its terrain or the pipeline failed (a warning is logged in that case).
    [[nodiscard]] const std::optional<PcgDecorationResult>& GetSceneDecorations() const
    {
        return m_sceneDecorations;
    }

    // Replaces the rendered decoration set: props become instances of their cached glTF models
    // and the merged groundcover batches upload as one static world-space model. The instances
    // are appended after the scene objects so removing and reapplying them is safe. The models
    // are taken by mutable reference so the groundcover geometry can be uploaded without a
    // second ~100 MB copy.
    void ApplyDecorations(PcgDecorationModels& models);

    [[nodiscard]] bool IsInitialized() const { return m_initialized; }
    [[nodiscard]] bool IsModelLoading() const { return m_asyncLoader.IsLoading(); }
    [[nodiscard]] bool HasModel() const { return !m_modelDrawItems.empty(); }
    [[nodiscard]] const std::string& GetModelName() const { return m_modelName; }
    [[nodiscard]] std::uint64_t GetModelVertexCount() const { return m_modelVertexCount; }
    [[nodiscard]] std::uint64_t GetModelTriangleCount() const { return m_modelTriangleCount; }

    [[nodiscard]] rhi::Texture& GetAlbedoTexture() { return m_gbuffer.GetAlbedo(); }
    [[nodiscard]] rhi::Texture& GetNormalTexture() { return m_gbuffer.GetNormal(); }
    [[nodiscard]] rhi::Texture& GetPositionTexture() { return m_gbuffer.GetPosition(); }
    [[nodiscard]] rhi::Texture& GetMotionTexture() { return m_gbuffer.GetMotion(); }

private:
    struct DrawItem
    {
        rhi::Buffer* vertexBuffer = nullptr;
        rhi::Buffer* indexBuffer = nullptr;
        std::uint32_t indexCount = 0;
        std::uint32_t firstIndex = 0;
        ObjectPushConstants pushConstants{};
        const rhi::AccelerationStructure* blas = nullptr;
        // Rendering path flags. Terrain LOD chunks are raster-only, the ray tracing proxy is
        // tracing-only, and `visible` selects the active LOD of each terrain chunk.
        bool raster = true;
        bool rayTracing = true;
        bool visible = true;
        // Per-draw visibility flags. `castShadows == false` skips the draw in every shadow view;
        // `gi == false` keeps it out of the TLAS (no GI/reflection/RT-shadow contribution).
        // Decorations author these per instance (grass disables both).
        bool castShadows = true;
        bool gi = true;
        // Local-space bounding sphere for view frustum culling. The center is in mesh-local space;
        // the world sphere is derived from pushConstants.model. Skinned and morphed draws leave
        // `hasBounds` false because their posed bounds differ from the bind pose, and meshes
        // without usable bounds stay unculled.
        glm::vec3 boundsCenter{0.0f};
        float boundsRadius = 0.0f;
        bool hasBounds = false;
        std::uint32_t vertexBufferIndex = 0;
        std::uint32_t indexBufferIndex = 0;
        // Meshlet source. Items without meshlets (meshletCount == 0) use the vertex pipeline.
        std::uint32_t meshletOffset = 0;
        std::uint32_t meshletCount = 0;
        std::uint32_t meshletVertexIndexBase = 0; // byte offset in the meshlet buffer
        std::uint32_t meshletTriangleBase = 0;    // byte offset in the meshlet buffer
        std::uint32_t meshletBufferIndex = 0;     // bindless slot of the meshlet buffer
        // Slot of the compute-compacted meshlet list, or kMeshletCullDisabled when uncompacted.
        std::uint32_t compactedOffset = kMeshletCullDisabled;
        // Skeletal animation: the glTF node this draw belongs to and the skin driving it.
        int nodeIndex = -1;
        int skinIndex = -1;
        // Joint palette offsets in the per-frame joint buffer (matrices). jointCount == 0 when the
        // draw is rigid.
        std::uint32_t jointOffset = 0;
        std::uint32_t jointCount = 0;
        std::uint32_t previousJointOffset = 0;
        // Morph targets: bindless slot of the per-primitive delta buffer and the target/vertex
        // counts (morphTargetCount == 0 when the draw has no morphs).
        std::uint32_t morphBufferIndex = 0;
        std::uint32_t morphTargetCount = 0;
        std::uint32_t morphVertexCount = 0;
        // fit * rest node world transform (rigid draws), reused by transform updates.
        glm::mat4 baseNodeWorld{1.0f};
        // KHR_materials_specular material data (see GpuObjectData).
        glm::vec4 specular{0.0f};
        glm::uvec4 specularTextureIndices{0u};
        glm::uvec4 specularSamplerIndices{0u};
        // Glass / transparency material data (see GpuObjectData).
        glm::vec4 volume{0.0f};
        glm::vec4 attenuation{0.0f};
        glm::uvec4 volumeTextureIndices{0u};
        glm::uvec4 volumeSamplerIndices{0u};
        glm::vec4 alpha{0.0f};
        bool alphaBlend = false;
        glm::vec4 sheen{0.0f};
        glm::uvec4 sheenTextureIndices{0u};
        glm::uvec4 sheenSamplerIndices{0u};
        // KHR_materials_clearcoat (see GpuObjectData).
        glm::vec4 clearcoat{0.0f};
        glm::uvec4 clearcoatTextureIndices{0u};
        glm::uvec4 clearcoatSamplerIndices{0u};
    // Emissive: rgb = emissiveFactor (scaled by emissive strength), a = 1 when any emissive.
    glm::vec4 emissive{0.0f};
    glm::uvec4 emissiveTextureIndices{0u};
    glm::uvec4 emissiveSamplerIndices{0u};
    // KHR_materials_diffuse_transmission (see GpuObjectData).
    glm::vec4 subsurface{0.0f};               // rgb: diffuseTransmissionColorFactor, a: factor
    glm::uvec4 subsurfaceTextureIndices{0u};  // x: diffuseTransmissionTexture, y: color texture
    glm::uvec4 subsurfaceSamplerIndices{0u};
    // KHR_texture_transform (see GpuObjectData).
    glm::uvec4 uvTransform{0xFFFFFFFFu, 0u, 0u, 0u};
    };


    // Per draw item data read by ray traced effects (global illumination color bleeding).
    struct GpuGeometryData
    {
        glm::vec4 baseColorFactor{1.0f}; // rgb: albedo, a: unused
        glm::uvec4 bufferIndices{0u};    // x: vertex buffer, y: index buffer, z: vertex stride
        glm::uvec4 textureIndices{0u};   // x: base color texture, y: metallic-roughness texture
        glm::uvec4 samplerIndices{0u};   // x: base color sampler, y: metallic-roughness sampler
        glm::vec4 params{0.0f};          // x: roughness, y: metalness, z: alpha mode (0/1/2), w: alpha cutoff
        glm::vec4 volume{0.0f};          // x: transmission, y: ior, z: thickness, w: dispersion
        glm::vec4 attenuation{0.0f};     // rgb: attenuation color, a: attenuation distance (0 = none)
        glm::uvec4 volumeTextureIndices{0u}; // x: transmission texture, y: thickness texture
        glm::uvec4 volumeSamplerIndices{0u}; // x: transmission sampler, y: thickness sampler
        glm::vec4 sheen{0.0f};               // rgb: sheenColorFactor, a: sheenRoughnessFactor
        glm::uvec4 sheenTextureIndices{0u};  // x: sheenColorTexture, y: sheenRoughnessTexture
        glm::uvec4 sheenSamplerIndices{0u};
        glm::vec4 clearcoat{0.0f};           // x: clearcoatFactor, y: clearcoatRoughnessFactor
        glm::uvec4 clearcoatTextureIndices{0u}; // x: clearcoatTexture, y: clearcoatRoughnessTexture
        glm::uvec4 clearcoatSamplerIndices{0u};
    glm::vec4 emissive{0.0f};             // rgb: emissiveFactor (incl. strength), a: unused
    glm::uvec4 emissiveTextureIndices{0u}; // x: emissiveTexture
    glm::uvec4 emissiveSamplerIndices{0u}; // x: emissive sampler
    glm::vec4 subsurface{0.0f};            // rgb: diffuseTransmissionColor, a: factor
    glm::uvec4 subsurfaceTextureIndices{0u}; // x: diffuseTransmissionTexture, y: color texture
    glm::uvec4 subsurfaceSamplerIndices{0u};
    // KHR_texture_transform: x: bindless material UV transform buffer (0xFFFFFFFF = identity),
    // y: material index.
    glm::uvec4 uvTransform{0xFFFFFFFFu, 0u, 0u, 0u};
    };


    // Maximum draw items (scene + model instances) uploaded per frame. Chunked terrain plus
    // dense PCG decorations (with LOD copies for landmarks and multi-variant tree kits) exceed
    // sixty thousand draw items, and the world-scale treegen conifers add a 12-item landmark
    // footprint each, so the budget leaves room for the demo scenes plus headroom.
    inline static constexpr std::uint32_t kMaxObjectData = 131072;
    // Morph weights per draw item; primitives with more targets warn and render un-morphed.
    inline static constexpr std::uint32_t kMaxMorphTargets = 16;

    // Decoration batching budgets (draw items must stay below kMaxObjectData).
    struct Material
    {
        std::unique_ptr<rhi::Texture> baseColorTexture{};
        std::unique_ptr<rhi::Texture> metallicRoughnessTexture{};
        std::unique_ptr<rhi::Texture> specularTexture{};
        std::unique_ptr<rhi::Texture> specularColorTexture{};
        std::unique_ptr<rhi::Texture> transmissionTexture{};
        std::unique_ptr<rhi::Texture> thicknessTexture{};
        std::unique_ptr<rhi::Texture> sheenColorTexture{};
        std::unique_ptr<rhi::Texture> sheenRoughnessTexture{};
        std::unique_ptr<rhi::Texture> clearcoatTexture{};
        std::unique_ptr<rhi::Texture> clearcoatRoughnessTexture{};
        std::unique_ptr<rhi::Texture> emissiveTexture{};
        std::unique_ptr<rhi::Texture> diffuseTransmissionTexture{};
        std::unique_ptr<rhi::Texture> diffuseTransmissionColorTexture{};
    };

    struct SceneObjectBounds
    {
        glm::vec3 center{0.0f};
        float radius = 0.0f;
    };

    struct ModelResources
    {
        // Meshlets of one primitive. The buffer holds [GpuMeshlet array][vertex indices][packed
        // micro triangles] and is registered in the bindless storage buffer array.
        struct MeshletPrimitive
        {
            std::uint32_t meshletCount = 0;
            std::uint32_t vertexIndexBase = 0;
            std::uint32_t triangleBase = 0;
            std::uint32_t bufferIndex = 0;
        };

        std::string name{};
        std::vector<Material> materials{};
        std::vector<std::unique_ptr<rhi::Buffer>> vertexBuffers{};
        std::vector<std::unique_ptr<rhi::Buffer>> indexBuffers{};
        std::vector<std::uint32_t> vertexBufferIndices{};
        std::vector<std::uint32_t> indexBufferIndices{};
        std::vector<std::unique_ptr<rhi::AccelerationStructure>> accelerationStructures{};
        std::vector<std::unique_ptr<rhi::Buffer>> meshletBuffers{};
        std::vector<MeshletPrimitive> meshletPrimitives{};
        // Morph delta buffers per primitive ([target * vertexCount + vertex] of two float4s:
        // position delta, normal delta), registered in the bindless storage buffer array.
        std::vector<std::unique_ptr<rhi::Buffer>> morphBuffers{};
        std::vector<std::uint32_t> morphBufferIndices{};
        // KHR_texture_transform: [material][slot] UV transforms, registered in the bindless
        // storage buffer array when the model uses non-identity transforms.
        std::unique_ptr<rhi::Buffer> uvTransformBuffer{};
        std::uint32_t uvTransformBufferIndex = 0xFFFFFFFFu;
        std::vector<DrawItem> drawItems{};
        SceneObjectBounds fittedBounds{};
        glm::vec3 fittedMin{0.0f};
        glm::vec3 fittedMax{0.0f};
        std::uint64_t vertexCount = 0;
        std::uint64_t triangleCount = 0;
        // Model fitting transform (bounds centering + uniform scale) applied to node transforms.
        glm::mat4 fitMatrix{1.0f};
        // KHR_lights_punctual fixtures in fitted model space (instance transform not yet applied).
        std::vector<GltfLight> lights{};
        // Shared immutable animation data; null for models without skins or clips.
        std::shared_ptr<AnimationData> animationData{};
        // Chunked terrain annotation (empty for glTF assets). `terrainLod` drives the runtime LOD
        // selection distances and the chunk draw item slots are derived from `primitiveIndex`.
        std::vector<TerrainChunk> terrainChunks{};
        TerrainLodSettings terrainLod{};
        // Static prop LODs (LOD 1..n) as draw item lists sharing the base materials. The runtime
        // toggles LOD copies per instance by camera distance; `lodDistances` mirrors the upload
        // order and holds the camera distance at which each LOD becomes active.
        std::vector<std::vector<DrawItem>> lodDrawItems{};
        std::vector<float> lodDistances{};
    };

    // Static prop LOD selection state: every LOD of an instance owns its own draw item copies
    // (only the selected one is visible). Mirrors the terrain chunk LOD scheme.
    inline static constexpr std::uint32_t kMaxStaticLods = 4;
    struct StaticLodInstanceState
    {
        std::size_t sceneObjectIndex = 0;
        std::size_t modelIndex = 0;
        std::array<std::size_t, kMaxStaticLods> firstDrawItem{};
        std::array<std::size_t, kMaxStaticLods> drawItemCount{};
        std::uint32_t lodCount = 0;
        std::uint32_t selectedLod = 0;
    };
    std::vector<StaticLodInstanceState> m_staticLodInstances{};

    struct SceneObjectInstance
    {
        // Per-instance animation state. Only instances of models with skins or clips own one.
        struct AnimationInstance
        {
            int clipIndex = -1;
            std::string clipName{};
            float time = 0.0f;
            float speed = 1.0f;
            bool playing = false;
            bool loop = true;
            bool poseValid = false;
            // Joint palette range in the per-frame joint buffer (matrices).
            std::uint32_t jointPaletteOffset = 0;
            std::uint32_t jointMatrixCount = 0;
            PoseData pose{};
            PoseData previousPose{};
        };

        std::size_t modelIndex = 0;
        std::size_t firstDrawItem = 0;
        std::size_t drawItemCount = 0;
        glm::mat4 transform{1.0f};
        SceneObjectBounds bounds{};
        std::unique_ptr<AnimationInstance> animation{};
    };

    struct ShadowPushConstants
    {
        ObjectPushConstants object{};
        std::uint32_t viewIndex = 0;
        // Slot in the frame's shadow meshlet list, or kMeshletCullDisabled when uncompacted.
        std::uint32_t compactedOffset = kMeshletCullDisabled;
    };

    struct ShadowUniform
    {
        glm::mat4 viewProjections[kMaxShadowViews]{}; // cascades, spot maps, point cube faces
        glm::vec4 cascadeSplits{0.0f}; // x, y, z: split distances between cascades
        glm::vec4 params{0.0f};        // x: depthBias, y: normalBias, z: distance, w: enabled
        glm::vec4 rtParams{0.0f};      // x: ray traced sun shadows enabled, y/z/w: unused
    };

    // Matches Renderer/Shaders/rt_shadows.comp.slang.
    struct RtShadowUniform
    {
        glm::mat4 inverseViewProjection{1.0f};
        glm::vec4 screenSize{0.0f};            // x: width, y: height
        glm::vec4 sunDirectionIntensity{0.0f}; // xyz: toward the sun, w: intensity
        glm::vec4 cameraPosition{0.0f};        // xyz: camera world position
        glm::vec4 params{0.0f}; // x: samples, y: angular radius (radians), z: frame counter, w: normal bias
        glm::vec4 depthParams{0.0f};   // x: depth error scale, y: max view bias (metres)
        glm::vec4 temporalParams{0.0f}; // x: new-sample alpha, y: reset history, z: accumulate, w: unused
    };

    // One mesh item of a shadow view, drawn through the compute-compacted indirect path.
    struct ShadowMeshDraw
    {
        const DrawItem* item = nullptr;
        std::uint32_t commandIndex = kMeshletCullDisabled;
        std::uint32_t compactedOffset = kMeshletCullDisabled;
    };

    // One shadow map render view: a cascade layer, a spot layer or a point cube face (rendered
    // into a tile of the point shadow atlas).
    struct ShadowView
    {
        std::uint32_t viewIndex = 0;
        rhi::Texture* texture = nullptr;
        std::uint32_t layer = 0;
        rhi::RenderArea area{};
        std::vector<const DrawItem*> items{};
        std::vector<ShadowMeshDraw> meshDraws{};
    };

    struct ShadowCullItem
    {
        const DrawItem* item = nullptr;
        glm::vec3 center{0.0f};
        float radius = 0.0f;
    };

    struct GiAtrousPushConstants
    {
        std::uint32_t signal = 0;
        std::uint32_t iteration = 0;
    };

    static constexpr std::uint32_t kMaxAtrousIterations = 8;

    struct GiFrameResources
    {
        std::unique_ptr<rhi::Texture> diffuseNoisy{};
        std::unique_ptr<rhi::Texture> specularNoisy{};
        std::unique_ptr<rhi::Texture> hitDistance{};
        std::unique_ptr<rhi::Texture> diffuseHistory[2]{};
        std::unique_ptr<rhi::Texture> specularHistory[2]{};
        std::unique_ptr<rhi::Texture> diffuseMoments[2]{};
        std::unique_ptr<rhi::Texture> specularMoments[2]{};
        std::unique_ptr<rhi::Texture> diffuseFiltered{};
        std::unique_ptr<rhi::Texture> specularFiltered{};
        std::unique_ptr<rhi::Texture> indirect{};
        std::unique_ptr<rhi::Buffer> uniformBuffer{};
        std::unique_ptr<rhi::DescriptorSet> traceSet{};
        std::unique_ptr<rhi::DescriptorSet> temporalSet{};
        // One descriptor set per iteration and signal: a set must never be updated after binding.
        std::array<std::unique_ptr<rhi::DescriptorSet>, kMaxAtrousIterations * 2> atrousSets{};
        std::unique_ptr<rhi::DescriptorSet> upsampleSet{};
        std::uint32_t historyParity = 0;
        bool historyValid = false;

        // Ray traced reflections share the GI trace resolution and the GI a-trous pipeline.
        std::unique_ptr<rhi::Texture> reflectionNoisy{};
        std::unique_ptr<rhi::Texture> reflectionHitDistance{};
        std::unique_ptr<rhi::Texture> reflectionHistory[2]{};
        std::unique_ptr<rhi::Texture> reflectionMoments[2]{};
        std::unique_ptr<rhi::Texture> reflectionFiltered{};
        std::unique_ptr<rhi::Texture> reflections{};
        std::unique_ptr<rhi::DescriptorSet> reflectionTraceSet{};
        std::unique_ptr<rhi::DescriptorSet> reflectionTemporalSet{};
        std::array<std::unique_ptr<rhi::DescriptorSet>, kMaxAtrousIterations> reflectionAtrousSets{};
        std::unique_ptr<rhi::DescriptorSet> reflectionUpsampleSet{};
        std::uint32_t reflectionParity = 0;
        bool reflectionValid = false;
    };

    bool LoadShaders(rhi::Device& device, const std::filesystem::path& shaderDirectory);
    bool CreatePipelines(rhi::Device& device);
    bool CreateScene();
    bool CreateClusterResources(rhi::Device& device);
    void CreateMeshletResources(rhi::Device& device);
    bool CreateShadowResources(rhi::Device& device);
    void CreateLightingSets(rhi::Device& device);
    void UpdateUniforms(std::uint32_t frameIndex, const FrameView& view);
    void UpdateShadowUniforms(std::uint32_t frameIndex, const FrameView& view);
    [[nodiscard]] const Light* FindShadowLight() const;
    void BuildShadowCullItems();
    void BuildShadowViews();
    // World-space culling sphere of a draw item. Returns false when it has no usable bounds (skinned
    // or morphed draws), in which case callers must not cull it.
    [[nodiscard]] bool GetDrawItemWorldBounds(
        const DrawItem& item,
        glm::vec3& outCenter,
        float& outRadius) const;
    void BuildShadowMeshletCull(std::uint32_t frameIndex);
    [[nodiscard]] std::vector<const DrawItem*> CollectShadowItems(
        const glm::vec3& lightPosition,
        float range) const;
    void RecordShadowViews(
        std::uint32_t frameIndex,
        bool meshShadowActive,
        bool meshCompactionActive);
    void RecordShadowView(
        std::uint32_t frameIndex,
        const ShadowView& view,
        bool meshShadowActive,
        bool meshCompactionActive,
        rhi::CommandList& secondary,
        const rhi::RenderingDesc& desc);
    void RecordShadowMeshletCullPass(rhi::CommandList& commandList, std::uint32_t frameIndex);
    void CreateJointPaletteResources(rhi::Device& device);
    void RebuildJointPaletteLayout();
    void UploadJointPalettes(std::uint32_t frameIndex);
    void UpdateAnimatedDrawTransforms();
    void UploadMorphData(std::uint32_t frameIndex);
    [[nodiscard]] const AnimationData* GetAnimationData(const SceneObjectInstance& instance) const;
    void ApplyModelScale();
    void UpdateObjectData(std::uint32_t frameIndex);
    // Registers the chunk/LOD draw item slots of a terrain model instance.
    void ConfigureTerrainLod(const ModelResources& model, std::size_t firstDrawItem);
    // Picks one visible LOD per terrain chunk from the camera distance (with hysteresis).
    void UpdateTerrainLod(const glm::vec3& cameraPosition);
    void UpdateStaticLods(const glm::vec3& cameraPosition);
    void BuildAccelerationStructures(rhi::CommandList& commandList, std::uint32_t frameIndex);
    bool CreateGiResources(rhi::Device& device);
    void UpdateGiUniform(
        std::uint32_t frameIndex,
        const FrameView& view,
        const glm::mat4& historyViewProjection);
    void BindGiDescriptors(std::uint32_t frameIndex);
    void ReloadEnvironmentMap();
    bool CreateCloudResources(rhi::Device& device);
    void GenerateCloudNoiseTextures();
    void UpdateCloudUniform(
        std::uint32_t frameIndex,
        const FrameView& view,
        const glm::mat4& historyViewProjection);
    void RecordCloudPasses(rhi::CommandList& commandList, std::uint32_t frameIndex);
    void UpdateCloudShadowUniform(std::uint32_t frameIndex, const FrameView& view);
    void RecordCloudShadowPass(rhi::CommandList& commandList, std::uint32_t frameIndex);
    void RecordGiPasses(rhi::CommandList& commandList, std::uint32_t frameIndex);
    bool CreateRtShadowResources(rhi::Device& device);
    void UpdateRtShadowUniform(std::uint32_t frameIndex, const FrameView& view);
    void RecordRtShadowPass(rhi::CommandList& commandList, std::uint32_t frameIndex);
    [[nodiscard]] bool IsRtShadowActive() const;
    [[nodiscard]] rhi::Texture* CurrentRtSunShadowMask(std::uint32_t frameIndex) const;
    bool CreateGiProbeResources(rhi::Device& device);
    void RecordGiProbes(rhi::CommandList& commandList, std::uint32_t frameIndex);

    // Screen space subsurface scattering resources and passes.
    struct SssBlurPushConstants
    {
        glm::vec4 params{0.0f};     // x: radius px, y: depth tolerance, z: tap spacing px
        glm::vec4 fullSize{0.0f};   // xy: full resolution
        glm::vec4 sourceSize{0.0f}; // xy: source resolution
        glm::vec4 destSize{0.0f};   // xy: destination resolution
        glm::vec4 direction{0.0f};  // xy: blur axis
        glm::vec4 cameraPosition{0.0f};
        glm::vec4 projection{0.0f}; // x: tan(fovY / 2), y: full height
        glm::vec4 lutParams{0.0f};  // x/y: bucket mapping
    };

    struct CompositePushConstants
    {
        glm::vec4 params{0.0f}; // x: strength, y: debug view, z: passthrough
    };

    // Compute meshlet cull push constants; must match meshlet_cull.comp.slang.
    struct MeshletCullPushConstants
    {
        glm::mat4 model{1.0f};
        std::uint32_t drawIndex = 0;
        std::uint32_t meshletCount = 0;
    };

    // Per (shadow view, draw) cull push constants; must match shadow_cull.comp.slang.
    struct ShadowCullPushConstants
    {
        glm::mat4 model{1.0f};
        std::uint32_t viewIndex = 0;
        std::uint32_t drawIndex = 0;
        std::uint32_t compactedOffset = 0;
        std::uint32_t commandIndex = 0;
        std::uint32_t meshletCount = 0;
    };

    bool CreateSssResources(rhi::Device& device);
    void CreateSssDescriptorSets();
    void RecordSssPasses(rhi::CommandList& commandList, const FrameView& view);
    [[nodiscard]] bool IsSssActive() const;
    [[nodiscard]] bool IsPerPixelGiActive() const;
    bool CreateWaterResources(rhi::Device& device);
    void CreateWaterDescriptorSets();
    void UpdateWaterUniform(std::uint32_t frameIndex);
    void RecordWaterPass(rhi::CommandList& commandList, std::uint32_t frameIndex);
    bool CreateReflectionResources(rhi::Device& device);
    void UpdateReflectionUniform(std::uint32_t frameIndex);
    void BindReflectionDescriptors(std::uint32_t frameIndex);
    void RecordReflectionPasses(rhi::CommandList& commandList, std::uint32_t frameIndex);
    [[nodiscard]] bool IsReflectionActive() const;
    void RecordDebugLines(rhi::CommandList& commandList, const FrameView& view);
    [[nodiscard]] std::optional<std::size_t> UploadModel(
        const std::filesystem::path& path,
        GltfModel& model,
        ModelFitMode fitMode = ModelFitMode::ScaleToFit,
        const std::vector<ModelLodUpload>& lods = {});
    [[nodiscard]] std::optional<std::size_t> LoadModelResources(
        const std::filesystem::path& path,
        ModelFitMode fitMode = ModelFitMode::ScaleToFit,
        std::vector<std::string> nodeFilter = {},
        const ModelLodRequest* lodRequest = nullptr);
    void AddModelInstance(
        std::size_t modelIndex,
        const glm::mat4& transform,
        bool castShadows = true,
        bool gi = true);
    void ClearModelInstances();
    void ClearModels();
    // Runs the scene's embedded decoration grammar over the generated heightfield and returns the
    // result plus the render-ready models; a nullopt (with a warning logged) when the catalog or
    // program cannot be loaded.
    struct SceneDecorationSet
    {
        PcgDecorationResult result{};
        PcgDecorationModels models{};
    };
    [[nodiscard]] static std::optional<SceneDecorationSet> RunSceneDecorations(
        const SceneDecorations& decorations,
        const std::filesystem::path& assetRoot,
        const TerrainHeightfield& heightfield);
    [[nodiscard]] std::uint32_t GetSamplerIndex(rhi::AddressMode addressModeU, rhi::AddressMode addressModeV);
    [[nodiscard]] std::uint32_t AllocateBindlessBuffer();
    [[nodiscard]] std::uint32_t RecordGBufferSecondaries(
        std::uint32_t frameIndex,
        const rhi::RenderingDesc& desc,
        const std::vector<const DrawItem*>& items,
        bool meshRenderingActive,
        bool meshCompactionActive);
    void RecordGBufferBatch(
        std::uint32_t frameIndex,
        const std::vector<const DrawItem*>& items,
        std::size_t begin,
        std::size_t end,
        bool meshRenderingActive,
        bool meshCompactionActive,
        rhi::CommandList& secondary,
        const rhi::RenderingDesc& desc);
    void RecordMeshletCullPass(
        rhi::CommandList& commandList,
        std::uint32_t frameIndex,
        const std::vector<const DrawItem*>& items);

    rhi::Device* m_device = nullptr;
    JobSystem* m_jobSystem = nullptr;
    AsyncGltfLoader m_asyncLoader{};
    GBuffer m_gbuffer{};
    std::unique_ptr<BufferManager> m_bufferManager{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_uniformBuffers{};
    rhi::Buffer* m_planeVertexBuffer = nullptr;
    rhi::Buffer* m_planeIndexBuffer = nullptr;
    DrawItem m_groundDrawItem{};
    bool m_groundDrawItemValid = false;
    float m_groundPlaneExtent = 10.0f;
    bool m_groundVisible = true;
    std::unique_ptr<rhi::Sampler> m_gbufferSampler{};
    std::vector<std::unique_ptr<rhi::Sampler>> m_bindlessSamplers{};
    std::unordered_map<std::uint32_t, std::uint32_t> m_samplerCache{};
    std::unique_ptr<rhi::Texture> m_whiteTexture{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_sceneSetLayout{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_bindlessSetLayout{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_lightingSetLayout{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_clusterSetLayout{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_shadowSetLayout{};
    std::unique_ptr<rhi::Texture> m_shadowMap{};
    std::unique_ptr<rhi::Texture> m_spotShadowMap{};
    // One six-layer depth map per point shadow slot, updated independently (see ShadowView).
    std::vector<std::unique_ptr<rhi::Texture>> m_pointShadowMaps{};
    std::array<PointShadowSlotState, kMaxPointShadowLights> m_pointShadowSlotStates{};
    // Bumped whenever model/instance geometry or transforms change; invalidates cached point maps.
    std::uint32_t m_geometryRevision = 0;
    std::unique_ptr<rhi::Sampler> m_shadowSampler{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_shadowSets{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_shadowUniformBuffers{};
    std::vector<std::vector<std::unique_ptr<rhi::CommandList>>> m_shadowSecondaries{};
    std::vector<ShadowView> m_shadowViews{};
    std::vector<ShadowCullItem> m_shadowCullItems{};
    std::unique_ptr<rhi::Shader> m_shadowCullShader{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_shadowCullSetLayout{};
    std::unique_ptr<rhi::Pipeline> m_shadowCullPipeline{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_shadowMeshletIndexBuffers{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_shadowMeshletCommandBuffers{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_shadowMeshSets{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_shadowCullSets{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_jointBuffers{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_morphDataBuffers{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_morphWeightBuffers{};
    bool m_shadowMeshletCompactionActive = false;
    std::vector<Light> m_spotShadowLights{};
    std::vector<Light> m_pointShadowLights{};
    std::unique_ptr<rhi::DescriptorSet> m_bindlessSet{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_sceneSets{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_lightingSets{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_clusterSets{};
    std::unique_ptr<rhi::Shader> m_gbufferVertexShader{};
    std::unique_ptr<rhi::Shader> m_gbufferMeshShader{};
    std::unique_ptr<rhi::Shader> m_gbufferFragmentShader{};
    std::unique_ptr<rhi::Shader> m_transparentFragmentShader{};
    std::unique_ptr<rhi::Shader> m_lightingVertexShader{};
    std::unique_ptr<rhi::Shader> m_lightingFragmentShader{};
    std::unique_ptr<rhi::Shader> m_clusterCullingShader{};
    std::unique_ptr<rhi::Shader> m_shadowVertexShader{};
    std::unique_ptr<rhi::Shader> m_shadowMeshShader{};
    std::unique_ptr<rhi::Shader> m_shadowFragmentShader{};
    std::unique_ptr<rhi::Pipeline> m_gbufferPipeline{};
    std::unique_ptr<rhi::Pipeline> m_gbufferMeshPipeline{};
    std::unique_ptr<rhi::Pipeline> m_transparentPipeline{};
    std::unique_ptr<rhi::Pipeline> m_lightingPipeline{};
    std::unique_ptr<rhi::Pipeline> m_clusterCullingPipeline{};
    std::unique_ptr<rhi::Pipeline> m_shadowPipeline{};
    std::unique_ptr<rhi::Pipeline> m_shadowMeshPipeline{};
    std::unique_ptr<rhi::Shader> m_meshletCullShader{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_meshletCullSetLayout{};
    std::unique_ptr<rhi::Pipeline> m_meshletCullPipeline{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_meshSetLayout{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_meshDrawBuffers{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_meshletIndexBuffers{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_meshletCommandBuffers{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_meshSets{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_meshletCullSets{};
    std::uint64_t m_meshletCount = 0;
    std::uint64_t m_meshletTriangleCount = 0;
    bool m_meshletRenderingSupported = false;
    bool m_meshletRenderingEnabled = true;
    bool m_meshletCompactionActive = false;
    bool m_meshletDebugView = false;
    // View frustum culling of raster draw items (main view and each shadow cascade).
    bool m_frustumCullingEnabled = true;
    std::uint32_t m_lastVisibleDrawItemCount = 0;
    std::uint32_t m_lastTotalDrawItemCount = 0;
    std::vector<DrawItem> m_sceneDrawItems{};
    std::vector<DrawItem> m_modelDrawItems{};
    std::vector<glm::mat4> m_modelBaseTransforms{};
    std::vector<std::unique_ptr<ModelResources>> m_models{};
    // Heightfield backing GetSceneTerrain; regenerated by LoadScene and cleared with the models.
    std::optional<TerrainHeightfield> m_sceneTerrain{};
    // Decoration pipeline result backing GetSceneDecorations; regenerated by LoadScene and
    // cleared with the models.
    std::optional<PcgDecorationResult> m_sceneDecorations{};
    // Chunked terrain LOD runtime state. Each chunk owns one draw item slot per LOD; exactly one
    // of them is visible. Empty for monolithic or non-terrain models.
    struct TerrainChunkState
    {
        std::array<std::size_t, kMaxTerrainLods> drawItems{};
        glm::vec3 center{0.0f};
        float radius = 0.0f;
        std::uint32_t lodCount = 0;
        std::uint32_t selectedLod = 0;
    };
    std::vector<TerrainChunkState> m_terrainChunks{};
    TerrainLodSettings m_terrainLodSettings{};
    bool m_terrainLodActive = false;
    std::unique_ptr<rhi::AccelerationStructure> m_planeBlas{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_objectDataBuffers{};
    // Reusable per-frame upload scratch for the compacted active draw items (visible raster items
    // only; hidden LOD copies and ray tracing proxies are skipped).
    std::vector<GpuObjectData> m_objectDataScratch{};
    std::vector<GpuMeshDraw> m_meshDrawScratch{};
    std::vector<std::uint32_t> m_meshCommandScratch{};
    std::vector<GpuMorphData> m_morphDataScratch{};
    std::vector<float> m_morphWeightScratch{};
    std::size_t m_activeDrawItemCount = 0;
    // Temporal history textures are per frame slot, so reprojection and motion vectors must target
    // the transforms that slot used when it last rendered (`framesInFlight` frames ago), not the
    // immediately preceding frame. The view-projection is recorded when the slot renders and
    // `historyModels[frameIndex]` holds the draw transforms that slot last submitted.
    std::vector<glm::mat4> m_historyViewProjections{};
    std::vector<std::vector<glm::mat4>> m_historyModels{};
    std::vector<GiFrameResources> m_gi{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_giTraceSetLayout{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_giTemporalSetLayout{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_giAtrousSetLayout{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_giUpsampleSetLayout{};
    std::unique_ptr<rhi::Shader> m_giTraceShader{};
    std::unique_ptr<rhi::Shader> m_giTemporalShader{};
    std::unique_ptr<rhi::Shader> m_giAtrousShader{};
    std::unique_ptr<rhi::Shader> m_giUpsampleShader{};
    std::unique_ptr<rhi::Pipeline> m_giTracePipeline{};
    std::unique_ptr<rhi::Pipeline> m_giTemporalPipeline{};
    std::unique_ptr<rhi::Pipeline> m_giAtrousPipeline{};
    std::unique_ptr<rhi::Pipeline> m_giUpsamplePipeline{};
    GiUniform m_giUniform{};
    GiSettings m_giSettings{};
    ReflectionSettings m_reflectionSettings{};
    EnvironmentSettings m_environmentSettings{};
    EnvironmentSh m_environmentSh{};
    EnvironmentSh m_environmentMapShBase{};
    std::unique_ptr<rhi::Texture> m_environmentMap{};
    std::filesystem::path m_loadedEnvironmentMapPath{};
    std::uint32_t m_environmentMapIndex = 0;
    std::uint32_t m_environmentMapSamplerIndex = 0;
    bool m_environmentMapBound = false;
    std::unique_ptr<rhi::Texture> m_brdfLut{};
    std::unique_ptr<rhi::Sampler> m_brdfLutSampler{};
    CloudSettings m_cloudSettings{};
    CloudUniform m_cloudUniform{};
    std::unique_ptr<rhi::Shader> m_cloudShader{};
    std::unique_ptr<rhi::Shader> m_cloudUpsampleShader{};
    std::unique_ptr<rhi::Shader> m_cloudReprojectShader{};
    std::unique_ptr<rhi::Shader> m_cloudGodRayShader{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_cloudSetLayout{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_cloudUpsampleSetLayout{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_cloudReprojectSetLayout{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_cloudGodRaySetLayout{};
    std::unique_ptr<rhi::Pipeline> m_cloudPipeline{};
    std::unique_ptr<rhi::Pipeline> m_cloudUpsamplePipeline{};
    std::unique_ptr<rhi::Pipeline> m_cloudReprojectPipeline{};
    std::unique_ptr<rhi::Pipeline> m_cloudGodRayPipeline{};
    std::unique_ptr<rhi::Texture> m_cloudBaseNoise{};
    std::unique_ptr<rhi::Texture> m_cloudDetailNoise{};
    std::unique_ptr<rhi::Texture> m_cloudCurlNoise{};
    std::unique_ptr<rhi::Texture> m_cloudWeatherMap{};
    std::unique_ptr<rhi::Sampler> m_cloudSampler{};
    std::unique_ptr<rhi::Sampler> m_cloudClampSampler{};
    std::unique_ptr<rhi::Texture> m_cloudEmpty{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_cloudUniformBuffers{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_cloudSets{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_cloudUpsampleSets{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_cloudReprojectSets{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_cloudGodRaySets{};
    std::vector<std::unique_ptr<rhi::Texture>> m_cloudCurrent{};
    std::vector<std::unique_ptr<rhi::Texture>> m_cloudDistance{};
    std::vector<std::unique_ptr<rhi::Texture>> m_cloudMask{};
    std::vector<std::unique_ptr<rhi::Texture>> m_cloudFull{};
    std::vector<std::array<std::unique_ptr<rhi::Texture>, 2>> m_cloudHistory{};
    std::vector<std::array<std::unique_ptr<rhi::Texture>, 2>> m_cloudHistoryDistance{};
    std::vector<std::array<std::unique_ptr<rhi::Texture>, 2>> m_cloudHistoryMask{};
    std::vector<std::unique_ptr<rhi::Texture>> m_cloudGodRays{};
    std::vector<std::uint32_t> m_cloudHistoryParity{};
    std::vector<bool> m_cloudHistoryValid{};
    // Sun-projected cloud shadow map (one per frame slot), sampled by the lighting pass.
    std::unique_ptr<rhi::Shader> m_cloudShadowShader{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_cloudShadowSetLayout{};
    std::unique_ptr<rhi::Pipeline> m_cloudShadowPipeline{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_cloudShadowUniformBuffers{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_cloudShadowSets{};
    std::vector<std::unique_ptr<rhi::Texture>> m_cloudShadowMaps{};
    CloudShadowUniform m_cloudShadowUniform{};
    std::uint32_t m_cloudWidth = 0;
    std::uint32_t m_cloudHeight = 0;
    std::uint32_t m_cloudFrameCounter = 0;
    bool m_cloudNoiseReady = false;

    // Procedural grass (mesh shader patches culled into an indirect dispatch).
    void BuildGrassGeometry();
    void CreateGrassResources(rhi::Device& device);
    void ReleaseGrassResources();
    void RecordGrassCullPass(rhi::CommandList& commandList, std::uint32_t frameIndex);
    void RecordGrassDraw(rhi::CommandList& commandList, std::uint32_t frameIndex);
    void RecordGrassSecondary(std::uint32_t frameIndex, const rhi::RenderingDesc& desc);
    void RecordJetExhaust(rhi::CommandList& commandList, std::uint32_t frameIndex);
    [[nodiscard]] bool IsGrassRenderable() const
    {
        return m_grassActive && m_grassPipeline != nullptr && m_grassCullPipeline != nullptr &&
               m_grassSets.size() > 0;
    }
    GrassSettings m_grassSettings{};
    std::optional<TerrainHeightfield> m_grassHeightfield{};
    // Shared terrain sampling inputs: heights (metres) and per-vertex biome indices.
    std::unique_ptr<rhi::Buffer> m_grassHeightBuffer{};
    std::unique_ptr<rhi::Buffer> m_grassBiomeBuffer{};
    std::uint32_t m_grassGridCellCount = 0;
    std::uint32_t m_grassFarGridCellCount = 0;
    std::unique_ptr<rhi::Shader> m_grassCullShader{};
    std::unique_ptr<rhi::Shader> m_grassMeshShader{};
    std::unique_ptr<rhi::Shader> m_grassFragmentShader{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_grassSetLayout{};
    std::unique_ptr<rhi::Pipeline> m_grassCullPipeline{};
    std::unique_ptr<rhi::Pipeline> m_grassPipeline{};
    // Water surface state; `m_waterHeightfield` mirrors the scene terrain so the shading pass can
    // sample terrain heights for shoreline foam and depth without keeping the full scene terrain.
    WaterSettings m_waterSettings{};
    std::optional<TerrainHeightfield> m_waterHeightfield{};
    // Water surface compute pass (fullscreen).
    std::unique_ptr<rhi::Shader> m_waterShader{};
    std::unique_ptr<rhi::Pipeline> m_waterPipeline{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_waterSetLayout{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_waterUniformBuffers{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_waterSets{};
    std::unique_ptr<rhi::Texture> m_waterColor{};
    std::unique_ptr<rhi::Sampler> m_waterSampler{};
    std::unique_ptr<rhi::Buffer> m_waterHeightBuffer{};
    WaterUniform m_waterUniform{};
    float m_waterTimeSeconds = 0.0f;
    // Spectral FFT ocean feeding the water pass: height/foam and slope fields per frame in flight.
    OceanSimulation m_oceanSimulation{};
    OceanSettings m_oceanSettings{};
    bool m_oceanSettingsValid = false;
    OceanFrameData m_oceanFrameData{};
    std::vector<glm::vec2> m_oceanHeightFoamData{};
    std::vector<glm::vec2> m_oceanSlopeData{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_oceanHeightFoamBuffers{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_oceanSlopeBuffers{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_grassVisibleBuffers{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_grassIndirectBuffers{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_grassSets{};
    GrassPushConstants m_grassPushConstants{};
    float m_grassTimeSeconds = 0.0f;
    float m_grassPreviousTimeSeconds = 0.0f;
    std::uint32_t m_grassObjectIndex = 0;
    bool m_grassActive = false;

    // Procedural jet exhaust (additive plume over the HDR lighting image).
    JetExhaustSettings m_jetExhaust{};
    JetExhaustPushConstants m_jetExhaustPushConstants{};
    std::unique_ptr<rhi::Shader> m_jetExhaustVertexShader{};
    std::unique_ptr<rhi::Shader> m_jetExhaustFragmentShader{};
    std::unique_ptr<rhi::Pipeline> m_jetExhaustPipeline{};
    std::uint32_t m_giFrameCounter = 0;
    std::unique_ptr<rhi::Texture> m_blackTexture{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_reflectionTraceSetLayout{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_reflectionTemporalSetLayout{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_reflectionUpsampleSetLayout{};
    std::unique_ptr<rhi::Shader> m_rtReflectionShader{};
    std::unique_ptr<rhi::Shader> m_reflectionTemporalShader{};
    std::unique_ptr<rhi::Shader> m_reflectionUpsampleShader{};
    std::unique_ptr<rhi::Pipeline> m_rtReflectionPipeline{};
    std::unique_ptr<rhi::Pipeline> m_reflectionTemporalPipeline{};
    std::unique_ptr<rhi::Pipeline> m_reflectionUpsamplePipeline{};
    std::unique_ptr<rhi::Shader> m_rtShadowShader{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_rtShadowSetLayout{};
    std::unique_ptr<rhi::Pipeline> m_rtShadowPipeline{};
    // Two masks per frame slot: the shadow pass reads the history parity, writes the other parity and
    // flips so the lighting/GI sets sample the accumulated result. The frames overlap on the GPU, so
    // the parity is also per slot rather than shared by every frame.
    std::vector<std::array<std::unique_ptr<rhi::Texture>, 2>> m_rtSunShadowMasks{};
    std::vector<std::uint32_t> m_rtShadowHistoryParity{};
    std::vector<bool> m_rtShadowHistoryValid{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_rtShadowUniformBuffers{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_rtShadowSets{};
    RtShadowUniform m_rtShadowUniform{};
    std::unique_ptr<rhi::Shader> m_giProbeShader{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_giProbeSetLayout{};
    std::unique_ptr<rhi::Pipeline> m_giProbePipeline{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_giProbeUniformBuffers{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_giProbeSets{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_giLightBuffers{};
    std::vector<GpuLight> m_giLights{};
    std::unique_ptr<rhi::Buffer> m_giProbeBuffer{};
    std::unique_ptr<rhi::Buffer> m_giProbeDummyBuffer{};
    std::vector<GpuGiProbe> m_giProbeData{};
    bool m_giProbeDataDirty = false;
    bool m_probeGiActiveLastFrame = false;
    GiUniform m_giProbeUniform{};
    std::unique_ptr<rhi::Shader> m_debugLineVertexShader{};
    std::unique_ptr<rhi::Shader> m_debugLineFragmentShader{};
    std::unique_ptr<rhi::Pipeline> m_debugLinePipeline{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_debugLineBuffers{};
    std::size_t m_debugLineBufferCapacity = 0;
    std::vector<GiProbe> m_giProbes{};
    // Screen space subsurface scattering (KHR_materials_diffuse_transmission).
    SssSettings m_sssSettings{};
    bool m_hasSssMaterials = false;
    std::unique_ptr<rhi::Shader> m_sssBlurShader{};
    std::unique_ptr<rhi::Shader> m_compositeShader{};
    std::unique_ptr<rhi::Pipeline> m_sssBlurPipeline{};
    std::unique_ptr<rhi::Pipeline> m_compositePipeline{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_sssBlurSetLayout{};
    std::unique_ptr<rhi::DescriptorSetLayout> m_compositeSetLayout{};
    std::unique_ptr<rhi::Texture> m_lightingColor{};
    std::unique_ptr<rhi::Texture> m_sssSource{};
    std::unique_ptr<rhi::Texture> m_sssBlurTargets[2]{};
    std::unique_ptr<rhi::Texture> m_sssLut{};
    std::unique_ptr<rhi::Sampler> m_sssSampler{};
    std::vector<std::unique_ptr<rhi::DescriptorSet>> m_sssBlurSets{};
    std::unique_ptr<rhi::DescriptorSet> m_compositeSet{};
    std::uint32_t m_sssHalfWidth = 0;
    std::uint32_t m_sssHalfHeight = 0;
    bool m_showLightGizmos = true;
    bool m_showProbeGizmos = true;
    bool m_showPhysicsGizmos = false;
    DebugLines m_physicsDebugLines{};
    DebugLines m_gameplayDebugLines{};
    bool m_showPcgGizmos = false;
    DebugLines m_pcgDebugLines{};
    // First object instance added by ApplyDecorations (decorations always trail the scene
    // objects); sentinel means no decorations are applied.
    std::size_t m_firstDecorationInstance = std::numeric_limits<std::size_t>::max();
    glm::mat4 m_inverseViewProjection{1.0f};
    std::vector<std::unique_ptr<rhi::AccelerationStructure>> m_tlas{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_geometryDataBuffers{};
    std::vector<GpuGeometryData> m_geometryData{};
    std::vector<std::size_t> m_tlasInstanceCounts{};
    std::uint32_t m_nextBindlessBuffer = 0;
    bool m_blasDirty = false;
    std::unordered_map<std::string, std::size_t> m_modelCache{};
    std::vector<SceneObjectInstance> m_objectInstances{};
    std::vector<std::vector<std::unique_ptr<rhi::CommandList>>> m_gbufferSecondaries{};
    // One extra secondary per frame records the indirect grass mesh dispatch into the G-buffer
    // scope (recording it as a secondary avoids mixing inline draws with secondary batches).
    std::vector<std::unique_ptr<rhi::CommandList>> m_grassSecondaries{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_lightBuffers{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_clusterUniformBuffers{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_clusterCountBuffers{};
    std::vector<std::unique_ptr<rhi::Buffer>> m_clusterIndexBuffers{};
    std::vector<Light> m_lights{};
    std::vector<GpuLight> m_gpuLights{};
    std::vector<std::uint32_t> m_zeroClusterCounts{};
    SceneUniform m_sceneUniform{};
    ClusterUniform m_clusterUniform{};
    ShadowUniform m_shadowUniform{};
    ShadowSettings m_shadowSettings{};
    ClusterGrid m_clusterGrid{};
    std::string m_modelName{};
    std::vector<Light> m_modelLights{};
    std::uint64_t m_modelVertexCount = 0;
    std::uint64_t m_modelTriangleCount = 0;
    float m_modelScale = 1.0f;
    std::uint32_t m_secondaryBatchCount = 1;
    bool m_lightingSetsDirty = true;
    bool m_clusterDebugView = false;
    bool m_giDebugView = false;
    bool m_shadowDebugView = false;
    bool m_initialized = false;
};

} // namespace mukki
