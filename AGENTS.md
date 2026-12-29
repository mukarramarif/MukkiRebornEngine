# MukkiRebornEngine - Agent Guide

## Project

Rewrite of a Vulkan renderer into a proper game engine (C++20, Vulkan 1.4, deferred rendering,
multithreading in mind, Slang shaders). The engine is vendor agnostic: the RHI in `Renderer/RHI/`
must not expose backend types, and Vulkan types may only appear under `Renderer/Vulkan/`.
`Renderer/DX12/` is planned for the future.

## Locked decisions

- Windowing: GLFW. Math: glm. Containers: std.
- `Utilities/array.h`, `linkedlist.h` and `memory.h` are placeholders; implement later only if
  profiling justifies custom containers/allocators.
- Vulkan: vulkan.hpp (RAII) + VMA (`vulkan-memory-allocator`; the `vulkan-memory-allocator-hpp`
  port is incompatible with VMA 3.4.0 and must not be used).
- Modern Vulkan path: dynamic rendering, synchronization2, timeline semaphores; no
  `VkRenderPass`/`VkFramebuffer`.
- 2 frames in flight, no MSAA initially.
- Slang shaders compiled at build time with `slangc` (found through `$ENV{VULKAN_SDK}`). SPIR-V is
  reflected at load time with SPIRV-Reflect (vcpkg port `spirv-reflect`, used only under
  `Renderer/Vulkan/`); `rhi::MergeShaderReflectionBindings` and `rhi::ApplyShaderReflection` build
  descriptor set layouts, vertex input layouts and push constant ranges from the shader interface.
  Only the bindless set (update-after-bind runtime arrays) is declared by hand.
- Model import: `Assets/ModelLoader.h` defines the engine's internal model IR (`GltfModel`,
  `GltfVertex`, `GltfNode`, `GltfSkin`, `GltfAnimation`, ...) and `LoadModel(path, model,
  options)`. `Assets/ModelLoader.cpp` dispatches by file type (`.gltf`/`.glb`, GLB magic or a JSON
  `asset` block): glTF/GLB goes to `LoadModelWithTinyGltf` (`Assets/GltfLoader.cpp`, tinygltf vcpkg
  port 2.9.3, pinned by `overlay-ports/tinygltf` because the registry port's tarball hash is stale)
  and every other format (FBX/OBJ/DAE/...) to `LoadModelWithAssimp` (`Assets/AssimpModelLoader.cpp`,
  assimp); the backend declarations live in `Assets/ModelLoaderBackends.h`. Both build the same IR
  (geometry with bone weights and morph deltas, PBR materials, stb_image-decoded textures, node
  hierarchy/world bounds, skins and animations) and share `mergeStaticPrimitives` and
  `nodeFilter` support. The tinygltf path parses `KHR_materials_diffuse_transmission`,
  `KHR_materials_dispersion` and `KHR_materials_clearcoat` directly and expands
  `EXT_mesh_gpu_instancing` nodes (unless `nodeFilter`/`mergeStaticPrimitives` is set): instance
  TRS is applied, the shared mesh is simplified with meshopt budgets by instance density (sparse
  < 16: 120k tris with cloned nodes; medium: 60k; dense >= 128: 1200 tris, up to 800 evenly spaced
  instances baked into world-space merged primitives per material). Foliage primitives (many small
  disconnected leaf/blade/needle components) are decimated by dropping whole connected components
  on a uniform stride instead of `meshopt_simplify`, which would merge vertices over card UV seams
  and shred alpha masks; smooth geometry still uses `meshopt_simplify`. Primitives no node
  references are compacted away. `EXT_mesh_opacity_micromap` (pbrt's ray tracing opacity
  acceleration structure, attached to primitives) is counted and logged, not stored: alpha
  coverage is already evaluated from the base color alpha textures. Compression and UV
  extensions: `KHR_draco_mesh_compression` is decoded by tinygltf through the draco vcpkg port
  (`TINYGLTF_ENABLE_DRACO`); `EXT_meshopt_compression` is decoded before tinygltf parses ASCII
  glTF (`DecodeMeshoptCompressionJson`: meshoptimizer vertex/index/sequence decoders plus the
  octahedral/quaternion/exponential/color filters fill the fallback buffers and inject them as
  data URIs; GLB files with meshopt warn and are not decoded); `KHR_mesh_quantization` normalized
  byte/short attributes are dequantized in `ReadComponent` (signed types clamp at -1);
  `KHR_texture_transform` is parsed into `GltfMaterial` per-texture transforms and applied in
  `gbuffer.frag`, `lighting.frag`, `transparent.frag` and GI `LoadSurface` via a per-material
  bindless UV transform SSBO (`texture_transform.slang`, slots 0-12; `GpuObjectData`/
  `GpuGeometryData::uvTransform` holds the buffer slot and material index, 0xFFFFFFFF = identity);
  only TEXCOORD_0 is loaded (a warning is logged when an asset selects another set).
  `KHR_materials_pbrSpecularGlossiness` is converted into the metallic-roughness work-flow at load
  (diffuse -> base color, specular color pre-divided by the ior dielectric F0 so the G-buffer
  recovers it, glossiness -> roughness) with a derived roughness/metalness image appended per
  specular-glossiness texture (`.g = 1 - alpha`, `.b = 0`). `KHR_lights_punctual` is parsed by
  tinygltf into `GltfModel::lights` (node world transform applied, local -Z direction, range
  scaled by the node scale); `DeferredRenderer` transforms the fixtures with the model fit and
  instance transform, drops zero-intensity lights, appends them to scene lights in `LoadScene`
  and exposes the standalone model's lights through `GetModelLights()` for the sandbox to merge
  into its rig. Images stb_image cannot identify (for example an `.dds` listed next to an `.png`)
  are skipped by a custom tinygltf image loader instead of failing the load; textures referencing
  them stay unbound. The
  assimp path bakes CUBICSPLINE to linear keys, fills animated nodes' TRS keys with rest values so
  constant rest-pose channels are filtered, converts Z-up sources (3ds Max FBX) to Y-up, skips
  meshes with no faces (FBX helper/locator geometry) and remaps mesh indices, falls back to
  `AI_MATKEY_COLOR_DIFFUSE` for base color, and when an FBX export drops its texture links (e.g.
  flattened `usdPreviewSurface` materials) matches loose `*diffuse*`/`*basecolor*`/`*albedo*`
  image files in the model directory and nearby `Textures/` folders by the material name's last
  token. assimp pulls `kubazip`, whose GitHub tarball hash is stale, so `overlay-ports/kubazip`
  pins the corrected hash. Sample models live in the shallow `ThirdParty/glTF-Sample-Models`
  submodule; the Khronos `ThirdParty/glTF-Sample-Assets` submodule is shallow + sparse
  (`Models/DiffuseTransmissionPlant`) for the SSS demo. `Sandbox/Scenes/landscape.scene.json`
  loads `AssetLibrary/gltf_research_scenes_landscape/landscape/gltf/landscape_extended.gltf`
  (~17M triangles, relies on the instancing expansion for its meadow grass and trees; the scene
  object is scaled 10x so the fitted diorama fills the default view; the asset itself is
  untracked, only the scene JSON is committed).
- Scenes: authored as JSON with nlohmann/json under `Scene/` (`SceneJson`), compiled offline or
  in-tool into the little-endian `SceneBinary` bytecode (magic `MRES`), and loaded by the engine
  from that bytecode at runtime. `SceneDescription` holds glTF object instances (model path plus
  position/rotation/scale) and named lights. Compile with `mukki_scene_compiler <scene.json>
  [scene.mres]`; the sandbox compiles and loads `Sandbox/Scenes/demo.scene.json`. `DeferredRenderer
  ::LoadScene` loads/caches the referenced glTF models and instantiates them. Scene binary v9 adds
  a per-object `modelRotation` (degrees, YXZ applied inside the heading, before `scale`;
  `BuildRotation`) so assets whose local forward axis is not the engine's -Z line up with their
  motion; `Sandbox/Scenes/terrain.scene.json` uses `[0, 90, 0]` for the F-16 asset (nose on +X)
  and the sandbox's `Model rotation (deg)` editor keeps the flying plane in sync. Scene binary v10
  adds the cloud shadow settings (`shadowEnabled`/`shadowStrength`) to the `clouds` block and v11
  adds the terrain `lod` settings (chunk size, level count, distances, skirt depth, RT proxy LOD). A scene
  graph and entity-component-system architecture is still planned.
- Physics: optional per-object Box3D rigid bodies (`ScenePhysics`: `body` none/static/dynamic,
  `shape` box/sphere/capsule, fitted to the model bounds unless `halfExtents`/`radius`/`height` are
  authored). `Physics/` (`PhysicsWorld`, pimpl) is the only place Box3D types appear; the port is a
  local overlay (`overlay-ports/box3d`, static MSVC runtime line removed). The world is single
  threaded (`workerCount=1`) and advanced by `PhysicsWorld::Step` through a fixed-step accumulator
  (`stepHz`/`subSteps`); callers sync dynamic transforms after stepping (post-step, no render
  interpolation) — the sandbox writes them into `SceneDescription::objects` and calls
  `DeferredRenderer::UpdateSceneObjectTransform`. A ground box collider is created by default; scene
  gravity/stepHz/subSteps live in the JSON root and are editable in the UI, and the `Objects &
  Physics` `Static floor` section adjusts the runtime-only ground collider (enable, top Y, XZ
  center/size, thickness; editing it recreates only the ground body). Colliders are built from
  `DeferredRenderer::GetSceneObjectFittedBounds`; `PhysicsWorld::BuildDebugLines` feeds collision
  gizmos through `DeferredRenderer::SetPhysicsDebugLines`. Scene binary v5 added the physics data
  (v4 still decodes with defaults); v6 adds the scene settings below. Heightfields are supported as
  `ColliderShapeType::Heightfield`: `ColliderDesc::heightfield` holds a shared
  `HeightfieldCollider` (row-major heights, `cellSize` x/z, height scale in y) and `PhysicsWorld`
  owns the `b3HeightFieldData` for the shape lifetime. They are static bodies only. The sandbox
  creates one from `DeferredRenderer::GetSceneTerrain()` (scaled by `GetModelScale`) when a scene
  terrain has `collision` enabled, and disables the default floor body. Debug gizmos draw a coarse
  heightfield wireframe.
- Scene settings (binary v6, terrain v8, decorations v12): optional root `environment` (`map` path resolved against
  `assetRoot` plus `intensity`) and `clouds` (all `CloudSettings` fields) override the renderer on
  scene load; absent blocks leave the current environment/clouds untouched so `--env` and UI edits
  survive older scenes. Root `playerPlane` names the scene object that enters flight mode. Scene
  binary v8 adds an optional root `terrain` block (`SceneDescription::terrain`, a `SceneTerrain`
  with the full `TerrainSettings`, `collision` and `friction`); `DeferredRenderer::LoadScene`
  generates the heightfield, uploads the world-space terrain model after the glTF objects (so object
  indices keep matching `SceneDescription::objects`) and exposes it through `GetSceneTerrain()`.
  `SceneJson` parses/serializes both blocks and `SceneBinary` writes them after the physics block;
  v4-v7 still decode with defaults. The sandbox hides the built-in ground plane for scene terrain,
  sets the scene camera far plane from the terrain size, and can frame the landscape when the scene
  has no `playerPlane`.
- Subsurface scattering (Phases 1+2): `KHR_materials_diffuse_transmission` is parsed into
  `GltfMaterial`/`DrawItem`/`GpuObjectData` (factor in texture alpha, sRGB color texture) and
  `GpuGeometryData`; `brdf.slang` exposes `SubsurfaceTransmissionRadiance` (back-lit diffuse BTDF)
  and the diffuse BRDF albedo is scaled by `(1 - factor)`. The lighting pass now renders offscreen
  with two attachments (`m_lightingColor` + `m_sssSource`, both RGBA16F) and the transparent pass
  runs in that HDR scope; ACES moved to `composite.frag.slang` (adds the blurred SSS, then tone
  maps; cluster-heatmap/GI-only debug views pass through). `sss_blur.comp.slang` is a separable
  depth-aware diffusion at half resolution using the radius-parameterized LUT from
  `Renderer/Lighting/Subsurface.h` (`BuildSubsurfaceLut`, 128x16, tap distance x log radius bucket,
  per-channel radii); the sets are created lazily after the first lighting pass because the color
  targets start in the undefined layout. `DeferredRenderer::SssSettings` (enabled/radius/strength/
  depth tolerance/iterations/debug view) is exposed in the `Subsurface scattering` UI section and
  `m_hasSssMaterials` (set when a material has a factor, cleared with the models) gates the passes.
  `Sandbox/Scenes/sss.scene.json` uses `ThirdParty/glTF-Sample-Assets` (shallow + sparse:
  `Models/DiffuseTransmissionPlant`); `Tests/test_subsurface.cpp` and the loader test cover the LUT
  and the extension parsing.
- Flight demo: `Sandbox/Scenes/flight.scene.json` spawns a glass skyscraper city with a low-poly
  airplane as the `playerPlane` object (flight mode auto-enables on load), a 0.9-2.8 km cloud layer
  and the sunrise HDR environment.
  `Application/PlaneController` is the arcade flight model (body-local rates scaled by airspeed,
  bank->turn coupling, auto-level, throttle -> target speed) with tests; the sandbox syncs the
  plane object through `DeferredRenderer::UpdateSceneObjectTransform` and drives a banked chase
  camera via `Camera::SetView(position, forward, up)`. The chase camera smooths its pose but is hard
  capped to the POV offset distance, so the plane stays close at any airspeed (default offset 1.25 m
  behind / 0.7x above; the `Flight` window's `POV distance` slider spans 0.5-30 m). The offset is
  also pushed outside the airplane's `GetSceneObjectFittedBounds` box (slab exit + 0.75 m
  clearance) because the flight-scene plane is instanced at scale 35, where a metre-scale offset
  would sit inside the fuselage and clip against the near plane. Crash detection
  tests the plane sphere against cached building AABBs (`GetSceneObjectFittedBounds`), the floor top
  and a 12 km boundary; a crash freezes the plane, respawns after ~1.6 s and counts attempts (`R`
  resets). Flight near plane is 0.25 m / 25 km at 70 degrees FOV so the model is not clipped when the
  camera sits close. `DeferredRenderer::SetGroundPlaneExtent`/`SetGroundVisible`
  scale the built-in ground plane (also updates its shadow cull radius); flight mode uses a 9 km
  extent. Sandbox shutdown calls `Device::WaitIdle` before the UI/renderer release resources.
- Sandbox UI: ImGui docking is enabled in `Renderer/Vulkan/UiLayer`; `Sandbox/main.cpp` builds a
  default dock layout with the `imgui_internal.h` DockBuilder API — `Stats`/`Scenes`/`G-buffer`
  tabbed in the left group and `GI & Lights`/`Objects & Physics`/`Volumetrics`/`Terrain`/`Flight`
  tabbed in the main group. The layout persists in `imgui.ini` next to the executable
  (`io.IniFilename`); the `Stats` `View` menu toggles windows and has `Reset layout`; layouts that
  predate the marker windows are rebuilt automatically.
- Animation & skinning: the loader parses skins, animations and the interleaved `JOINTS_0`/
  `WEIGHTS_0` attributes into `GltfVertex` (position/normal/uv + joints u32x4 + weights f32x4 =
  64-byte stride; the `meshlet.slang` `kMeshletVertexStride` and the BLAS/`GpuGeometryData`
  `bufferIndices.z` stride must stay in sync). `GltfNode` keeps the full hierarchy,
  `ComposeNodeTransform` builds local TRS/matrix transforms and unnamed clips get indexed names
  ("Clip N") so the empty string stays reserved as the "no clip" sentinel. `Animation/`
  (`AnimationData` moved out of the model by `ExtractAnimationData`, `PoseEvaluator`)
  evaluates poses on the CPU: `DeferredRenderer::UpdateAnimations(dt)` advances per-instance
  clip time, evaluates rest + current pose (`RestPose`, `EvaluatePose`; linear/step/hermite
  cubic-spline with slerp for rotations) and keeps the previous pose for motion vectors. Joint
  palettes live in one host-visible storage buffer per frame in flight (`2 * kMaxJointMatrices`,
  previous region at `kMaxJointMatrices`; `RebuildJointPaletteLayout` prefix-sums per-instance
  offsets and warns on overflow). The scene set binds set 0 binding 2 (`gJoints`) and the shadow
  set binds the same buffer at its binding 2; `GpuObjectData.skinning` (x = joint offset, y =
  previous offset, z = count, w = skinned flag) is kept in sync across all shader copies. The
  G-buffer vertex shader skins position + normal (current and previous palette, so motion
  vectors stay correct), `shadow.vert` skins with the current pose only, and skinned primitives
  always take the vertex pipeline (no meshlets) — the shadow pipeline vertex layout declares the
  interleaved locations 0/2/3/4 with the `GltfVertex` offsets. Morph targets: `GltfPrimitive`
  carries per-target position/normal deltas (sparse accessors expanded via `ExpandAccessor`;
  TANGENT deltas are ignored) and the mesh default weights; WEIGHTS channels drive
  `channel.weightCount` values per key stored in `GltfAnimationSampler::weights` (packed
  [key][target]). `PoseData::nodeWeights` evaluates through `SampleMorphWeight` (linear/step/
  hermite cubic). The renderer uploads one bindless storage buffer per morphed primitive
  ([target * vertexCount + vertex] position/normal delta float4 pairs), skips meshlets for
  morphed primitives and applies the deltas in the vertex shaders before skinning (current +
  previous weights for motion vectors): `GpuMorphData` (delta slot/target count/vertex count +
  weight offsets) and the weight regions live in per-frame buffers bound at scene/shadow set
  bindings 3 and 4; the bindless storage array layout covers the vertex stage for this.
  `kMaxMorphTargets` is 16. Ray traced hits still shade the bind pose (per-instance BLAS refit is
  deferred). Scene binary v7 + `SceneJson` carry a per-object `animation` block
  (clip/autoplay/loop/speed/startTime); the sandbox applies it after `LoadScene` and the object
  editor exposes an `Animation` section. `Sandbox/Scenes/animation.scene.json` demos the Fox,
  `Sandbox/Scenes/morph.scene.json` the morph sphere/cube; `Tests/test_animation.cpp` covers
  wrapping/rest pose/interpolation/joint matrices, Fox skinning and morph weight evaluation, the
  loader test covers skin/animation/morph parsing.
- Materials: glTF `alphaMode = MASK` is supported. The flag and `alphaCutoff` are packed into
  `ObjectPushConstants.params.z/.w` (set by `DeferredRenderer` from `GltfMaterial`), the G-buffer
  discards `baseColor.a * baseColorFactor.a < cutoff`, and the shadow fragment stage alpha-tests
  through the bindless base color texture (the shadow pipeline binds the bindless set as set 1 and
  uses explicit vertex attribute offsets for position/uv). Ray traced hit shading also honours
  coverage: MASK hits below the cutoff are skipped and BLEND hits are stochastically accepted
  (`GpuGeometryData.params.z` = alpha mode 0/1/2, `.w` = cutoff). Emissive is supported
  (`emissiveFactor` scaled by `KHR_materials_emissive_strength` + `emissiveTexture`): the G-buffer
  stores the object index + 1 in `position.w` and the object UV in `motion.zw`, the lighting pass
  fetches `GpuObjectData` for the factor and samples the emissive texture, the transparent pass
  reads it through `gObjects`, and ray traced hit shading adds `GpuGeometryData.emissive`.
  `KHR_materials_specular` is supported: factor/color and the extension textures travel through the
  extended `GpuObjectData` SSBO (read by the G-buffer fragment), and the dielectric F0 is baked into
  the fifth G-buffer target (`GBuffer::GetSpecularF0`, 0.04 default); lighting and reflections use
  `f0 = lerp(specularF0, albedo, metalness)`.
  Transparency: `alphaMode = BLEND` surfaces skip the G-buffer and are drawn by a sorted
  back-to-front forward pass after lighting (`BeginSwapchainRendering` depth overload, depth test
  against the G-buffer depth, no depth write); shadow maps still include them. `KHR_materials_ior`,
  `transmission`, `volume` and `dispersion` are packed into G-buffer targets 5/6
  (`GBuffer::GetTransmission/GetAttenuation`); `rt_reflections` splits the microfacet lobe into
  reflection/refraction by fresnel and `ShadeHit` (`gi_shading.slang`) follows up to `params7.x`
  dielectric bounces with Beer-Lambert absorption and optional 3-channel dispersion. The lighting
  pass scales the surface terms by `(1 - transmission)` and composites the traced dielectric signal,
  so glass is reflected/refracted consistently in reflections, GI and probes.
  `KHR_materials_clearcoat` is supported: factor/roughness factor and their textures travel through
  `GpuObjectData`/`GpuGeometryData`; the lighting pass samples them from the object UV
  (`position.w` object index + `motion.zw` UV, the same path as emissive/subsurface) because the
  device exposes only 8 color attachments and the G-buffer is full. `EvaluateClearcoat` in
  `brdf.slang` adds the dielectric coat GGX lobe (F0 0.04) and returns the base-layer attenuation
  (`1 - clearcoat * F_coat`), used by direct lights, sky IBL and GI hit shading (`gi_shading.slang`
  samples the coat textures in `LoadSurface`). `clearcoatNormalTexture` is parsed into
  `GltfMaterial` but not applied (the renderer has no tangent-space normal mapping yet).
- Debug gizmos: `Renderer/Debug/DebugLines.h` builds CPU line lists (`DebugLines`) for light and
  probe markers; `DeferredRenderer::RecordDebugLines` draws them at the end of the swapchain
  lighting scope with a `PrimitiveTopology::LineList` pipeline (push constant viewProjection, no
  depth). World space GI probes are authored as `SceneDescription::probes` (JSON + scene binary v4+);
  the sandbox feeds `GiProbe` markers through `SetGiProbes` and toggles them with `SetGizmoView`.
  The probe UI can `Fill scene`/`Maximize probes`, distributing a Halton set of up to
  `kMaxGiProbes` probes over `DeferredRenderer::GetSceneBounds`.
  Probe markers are generated from the uploaded GI probe data and show the SH direction arrow.
- Namespace `mukki`; PascalCase files/types/methods; `m_` prefixed members.
- Multithreading: `Core/JobSystem` is the shared thread pool. glTF parsing runs asynchronously
  (`Assets/AsyncGltfLoader`) and the G-buffer draw calls are recorded into secondary command buffers
  on worker threads, then replayed from the primary command list with `ExecuteCommands`.
- Meshlets: `Renderer/Meshlets/MeshletBuilder` clusters glTF triangle lists with meshoptimizer
  (`meshopt_buildMeshlets`, 64 vertices / 124 triangles, `meshopt_computeMeshletBounds`) and packs
  `[GpuMeshlet array][vertex index list][packed micro triangles]` into one storage buffer per
  primitive. The buffer is bound in the bindless storage buffer array; a per-frame `GpuMeshDraw`
  SSBO (descriptor set 2, indexed by `ObjectPushConstants::drawIndex`) tells the shader where the
  meshlets and the source vertex buffer live. Opaque items with meshlets render through
  `gbuffer.mesh.slang` / `shadow.mesh.slang` (one mesh shader workgroup per meshlet) when
  `Device::IsMeshShaderSupported()`; the RHI exposes `ShaderStage::Mesh`, `PipelineDesc::meshShader`,
  `CommandList::DrawMeshTasks`/`DrawMeshTasksIndirect` and `MeshTaskIndirectBarrier`. Culling is
  frustum based; the G-buffer path additionally uses the meshoptimizer normal cone
  (`dot(center - camera, axis) >= cutoff * distance + radius`; mirrored transforms skip the cone).
  The path is enabled by default when supported (`MRE_MESHLETS_OFF` disables it, the `Scenes`
  window toggles it); transparent materials, the ground plane and items without meshlets use the
  vertex pipeline in the same rendering scope. G-buffer meshlets are compacted by
  `meshlet_cull.comp.slang`: one compute dispatch per draw culls the meshlets into a per-frame
  index buffer (`kMeshletCompactionCapacity`, 64 threads per workgroup) and atomically accumulates
  the draw's `GpuMeshTaskCommand` group count, which `CommandList::DrawMeshTasksIndirect` consumes;
  `gbuffer.mesh.slang` remaps `gl_WorkGroupID` through the compacted list. Shadow views use
  `shadow_cull.comp.slang` per (view, draw) against the shadow frustum and write into their own
  per-frame list (`kShadowMeshletCompactionCapacity`), with `shadow.mesh.slang` remapping through
  it. The capacities are sized for the dense forest (2M G-buffer / 4M shadow meshlets; the terrain
  demo exposes ~1.05M) because overflowing one disables compaction for the whole pass with a
  warning and falls back to direct dispatch (which costs >100 ms per frame on that scene). The cull
  writes are published with `CommandList::MeshTaskIndirectBarrier`. Draws beyond the
  capacities and cull-shader-less devices fall back to direct mesh-task dispatch with in-shader
  culling. The G-buffer and shadow secondary command buffers (recorded on the JobSystem) replay
  meshlet and vertex draws in the same batch, binding each pipeline at most once. The `Scenes`
  window's `Meshlet debug view` (`MRE_MESHLET_DEBUG`) colors each meshlet through the G-buffer.
- View frustum culling: `Renderer/Deferred/Frustum.h/.cpp` extracts the six clip planes from a
  view-projection (Vulkan 0..1 depth) and tests world-space spheres. Every raster `DrawItem` carries a
  mesh-local bounding sphere computed from its primitive vertices at upload (skinned and morphed draws
  stay unbounded because their posed extents differ from the bind pose); the world sphere is derived
  from the item's draw matrix, so instance transforms, model scale, animated nodes and terrain LOD
  switches stay in sync. The main pass culls per item against the camera frustum, each shadow cascade
  culls casters against its light-space box, and the spot/point range tests reuse the same spheres.
  `GetVisibleDrawItemCount`/`GetTotalDrawItemCount` feed the sandbox `Stats` HUD, the `Scenes` window
  has a toggle and `MRE_FRUSTUM_CULL_OFF` disables the pass; `Tests/test_frustum.cpp` covers the math.
- Procedural grass (GPUOpen "Procedural grass rendering" mesh shader technique): the patch grid
  streams around the camera in two tiers. `grass_cull.comp.slang` evaluates a world-aligned square
  of near grid cells sized by `GrassSettings::endDistanceMeters`/`patchSpacingMeters` plus a coarse
  far meadow grid sized by `farEndDistanceMeters`/`farPatchSpacingMeters`/`farMaxBladesPerPatch`
  (`GrassFarGridCellCount`, default 10 m patches out to 1000 m), samples the heightfield (heights
  and biome indices uploaded by `DeferredRenderer`), filters water/slope/biomes, culls by distance
  and frustum, and writes the visible `GpuGrassPatch` records into one shared list (near region
  first, far region after) plus two indirect mesh-task commands (`CommandList::MeshTaskIndirectBarrier`;
  `gIndirect[0]` near, `gIndirect[3]` far). `Renderer/Shaders/grass.slang` holds the shared
  Bezier-blade helpers, RNG (stable per world cell), push constants (`farParams` and per-draw
  `tierParams` select the patch-list base, blade cap and width scale), wind and terrain sampling;
  `grass.mesh.slang` grows up to 32 blades per patch (8 vertices / 6 triangles each, inside the
  guaranteed 256/256 mesh output limits) grouped into `clumpsPerPatch` tufts tightened by
  `clumpRadiusScale`, thins the blade count with distance while widening the survivors (the
  defaults use 2 m patches, 150 m near cull distance and 4 clumps, ~8 blades/m^2 in the full-detail
  near field; far patches grow up to 4 four-times-wider blades so the meadow silhouette reads from
  the air out to 1 km), grounds each blade on the heightfield, evaluates the current and previous
  wind pose for motion vectors, and `grass.frag.slang` writes all eight G-buffer targets
  (root-to-tip self shadow, meadow noise, ground-normal blended normal). Grass draws through a
  secondary command buffer inside the G-buffer scope (two indirect mesh draws, near then far) and
  appends one extra `GpuObjectData` entry so the deferred lighting fetches neutral material data
  via `position.w`. `DeferredRenderer::SetGrassSettings`/`RebuildGrass` drive it
  (`LoadScene` builds scene-terrain grass automatically, the sandbox rebuilds standalone
  landscapes); the `Terrain` window exposes the controls and `Tests/test_grass.cpp` covers the grid
  determinism. Grass requires mesh shader support and is skipped otherwise.
- Jet exhaust: procedural afterburner plume for the flight demo. `Renderer/Effects/JetExhaustSettings.h`
  holds the settings/push constants; `jet_exhaust.vert.slang` builds a cone shell behind the nozzle
  from `SV_VertexID` (no vertex buffer) with per-vertex flutter, and `jet_exhaust.frag.slang` shades
  the hot core-to-tail gradient, scrolling turbulence, shock diamonds, flicker and a near-camera
  fade. It renders additively (`PipelineDesc::additiveBlend`) inside the HDR lighting scope after the
  transparent pass, depth tested against the G-buffer without writing depth. The sandbox derives the
  nozzle from the player plane's fitted model bounds (`GetSceneObjectLocalBounds`, tail at the
  model's -X), builds an exhaust frame whose +Z follows the tail through the scene `modelRotation`,
  and feeds the flight throttle every frame; the `Flight` window has the plume controls. Hidden
  while not flying (or crashed).
- Audio: miniaudio (vcpkg port `miniaudio`, header-only) wrapped in `Audio/` as an engine core
  module; the sandbox and public headers never expose miniaudio types (the implementation lives in
  `Audio/Backend/Miniaudio/`). `AudioSettings.h` holds the dB helpers, `AudioGroup`
  (Master/Sfx/Music/Ambient), `AudioListener` and the clip/voice descriptors; `AudioEngine` is a
  pimpl with `Init/Shutdown`, `LoadClip` (WAV/FLAC/MP3, decoded to float or streamed), `CreateClip`
  (procedural PCM for tests/effects), `Play/Stop/Pause/StopAll`, per-voice transform/volume/pitch,
  listener + group volume/mute, and `Update(dt)` for fades, approximate doppler and retiring
  finished voices. The API is dB-based; master volume maps to `ma_engine_set_volume`. The `Null`
  backend drives a real miniaudio null device (via a null-backend context) so sounds still start and
  finish headlessly; select it with `MRE_AUDIO_OFF` / `--audio-off`. Scene binary v13 adds an
  optional root `audio` block (`SceneAudioSettings`: enabled/masterVolumeDb/music/ambience tracks)
  and a per-object `audio` block (`SceneAudio`: clip/loop/volumeDb/pitch/spatialized/
  min/max distance/autoplay); `SceneJson` parses/serializes both and `SceneBinary` writes them after
  the decorations block (v4-v12 still decode with defaults). `DeferredRenderer::LoadScene` is
  renderer-only, so the sandbox applies audio in `ApplySceneAudio` (music/ambience stream + loop,
  per-object autoplay emitters) and drives the player plane's jet engine voice from the flight
  throttle in `UpdateJetAudio` (volume -26..0 dB, pitch 0.6..1.5); when `AssetLibrary/audio/
  jet_engine.wav` is missing it synthesizes a deterministic loop (`BuildProceduralJetLoop`) so the
  demo has engine audio out of the box. The listener follows the camera each frame with a velocity
  approximated from the camera displacement, and the plane's source velocity is `forward * speed`,
  giving approximate doppler. `Tests/test_audio.cpp` covers dB conversion, the null backend,
  clip/voice/group handling and transform/doppler calls.
- Bindless: descriptor indexing is a hard device requirement. Textures get a bindless index from the
  device and are bound into a global update-after-bind `SampledImage` array set; shaders sample them
  through `Texture2D textures[]` with `NonUniformResourceIndex`.
- Lighting: clustered deferred. `Renderer/Lighting/` holds the light types (`LightType`/`Light`) and
  the cluster grid (`kClusterTileSize`, `kClusterZSliceCount`, `kMaxLightsPerCluster`, `kMaxLights`).
  `Renderer/Shaders/cluster_culling.comp.slang` bins the lights submitted through
  `DeferredRenderer::SetLights` into an exponential-slice cluster grid, and the lighting pass iterates
  the per-cluster light lists with a Cook-Torrance BRDF. Directional, point and spot lights are
  supported; lights are uploaded as an SSBO (`GpuLight`, packed float4s). `SetClusterDebugView`
  renders a light-count heatmap for debugging.
- Shadows: `Renderer/Lighting/ShadowCascade.h` drives cascaded shadow maps (4x1024 `D32Sfloat`
  array) for the first directional `Light` with `castShadows`, spot shadows (4x1024 array) and up
  to 4 point shadow lights with their own 512x512x6 `D32Sfloat` cube arrays (`m_pointShadowMaps`).
  The shadow pass renders every view (cascade layer, spot layer, point face) with depth-only
  dynamic rendering and secondary command buffers, culling spot/point views by light range with
  per-instance bounding spheres. With `ShadowSettings.dynamicPointShadows` (default on) a point
  light's map is only re-rendered when `PointShadowNeedsUpdate` reports that the light moved/
  changed or `m_geometryRevision` changed (bumped by model/instance transform edits), so static
  lights keep their cached map while moving lights refresh every frame; faces still clear even with
  no casters. The RHI supports array textures with per-layer depth views, sub-rect render
  areas/viewports, comparison samplers and dynamic depth bias. The lighting pass samples the maps
  as a `Texture2DArray` descriptor array (set 0 binding 11, indexed by shadow slot) and does 3x3
  hardware PCF with a normal bias from `ShadowSettings` (UI-adjustable); spot/point slot indices
  are packed into `GpuLight::params.w`.
- Ray traced sun shadows: optional (`ShadowSettings.rtSunShadows`, requires ray tracing).
  `Renderer/Shaders/rt_shadows.comp.slang` reconstructs the surface from the G-buffer depth/normal
  and traces `rtShadowSamples` jittered rays toward the sun into a full-res `R16Sfloat` mask. Each
  frame slot owns two masks: the pass reads the history parity, writes the other and flips, so the
  lighting pass samples the accumulated result; motion-vector reprojection converges the penumbrae
  (the exact depth/normal validation only runs for near-static pixels, because the current-frame
  G-buffer describes a different surface once the camera moves; moving pixels only reject clearly
  discontinuous history), the jitter changes every frame, and the history is reset when the sun or
  the RT shadow settings change. The lighting pass samples binding 13 and uses the mask instead
  of the cascades while `ShadowUniform.rtParams.x` is set; the GI trace also samples it (set 0
  binding 9, `GiUniform.params4.w`) for hit points that are visible on screen, falling back to
  jittered shadow rays otherwise. The pass binds the TLAS + G-buffer position/normal/motion/depth
  per frame after the G-buffer pass; the mask is bound as a fallback white texture when inactive.
  Ray origins are reconstructed from the float depth buffer. Because the nonlinear `D32Sfloat`
  depth is only metre-accurate at kilometre range (the world-space error grows with the squared
  view distance), the origin is pulled toward the camera by `depthParams.x * distance^2` (scale
  derived from the view's near/far planes) on top of the `SceneBias` normal offset; a fixed normal
  bias alone leaves a view-dependent self-shadow acne pattern that shimmers as the camera moves.
  The mask history is sampled bilinearly and blended with a low weight (0.04) so the per-slot
  accumulations stay stable; moving pixels only reject clearly discontinuous history (sky or a
  surface far behind). The cone is traced with a per-frame rotated golden-angle stratification
  (default 8 samples) to keep the per-frame penumbra variance low, and the lighting pass applies a
  7x7 tent filter to the mask. Spot/point shadows remain cascaded maps. The `Shadows` UI has a `Shadow mask
  view` toggle (and the sandbox
  accepts `--shadow-mask`) that displays the accumulated mask as grayscale for diagnostics, and an
  `Accumulate RT shadows` toggle that disables the temporal blend to show the raw per-frame trace.
- Ray traced reflections: optional (`ReflectionSettings`, requires ray tracing).
  `rt_reflections.comp.slang` traces `samples` Heitz GGX VNDF rays per pixel at
  `ReflectionSettings::resolutionScale` (default 1.0, i.e. full resolution; the trace/temporal/
  a-trous/upsample sizes come from `GiUniform.reflectionSize`), shades hits through the shared
  `gi_shading.slang` (screen-space feedback disabled by binding the 1x1 black texture) and weights
  by `Schlick fresnel * Smith G2/G1`. Surfaces fade out toward `maxRoughness` while the GI specular
  signal fades in over the same band, so the specular integral is not double counted (when
  reflections are inactive `params6.w = 0` makes the GI trace cover smooth specular).
  `reflection_temporal.comp.slang` accumulates with moments and firefly rejection, the a-trous pass
  reuses the GI atrous pipeline with push-constant signal 2 (which switches the tap mapping to
  `reflectionSize`), and `reflection_upsample.comp.slang` bilaterally upsamples to full res
  (roughness-aware). The lighting pass adds binding 15 scaled by `SceneUniform.reflectionParams.x`.
  `GiUniform.params6` carries the reflection parameters and `params5.w` the history reset flag.
- Volumetric clouds: Nubis/Decima-style ray marched layer (`Renderer/Clouds/`). `CloudNoise.h/.cpp`
  generates tileable noise on the JobSystem at init (no authored assets): 128^3 RGBA8 base
  (r Perlin-Worley, g/b/a Worley octaves), 32^3 detail, 128^2 curl and a 256^2 weather map holding
  regional variation around 0.5 (the sliders offset coverage/type/altitude in the shader).
  `clouds.comp.slang` traces the half-resolution layer (`CloudSettings::resolutionScale`, default
  0.5, sky pixels only so geometry occludes clouds), applies curl distortion and per-cloud-type
  height gradients, then light-marches toward the sun (cone samples, dual-lobe Henyey-Greenstein,
  double Beer-Lambert and powder) and writes scattering/transmittance, a sun-occlusion mask and an
  estimated distance. `cloud_reproject.comp.slang` accumulates per frame slot (world reprojection
  `cloud_reproject.comp.slang` accumulates per frame slot (world reprojection
  at the estimated distance with previous view-projection, depth/distance validation, history
  invalidated by setting changes), `cloud_upsample.comp.slang` resolves to full res, and
  `cloud_godrays.comp.slang` radially blurs the mask toward the sun's screen position at full
  resolution (64 jittered taps sampling the half-res mask bilinearly through a clamp sampler) so
  the streaks do not inherit the cloud grid. `lighting.frag` composites
  `sky * transmittance + scattering + godRays` on sky pixels (bindings 23-25). `CloudSettings`/`CloudUniform` (`Renderer/Clouds/CloudSettings.h`) mirror the shaders;
  noise generation costs ~4 s Debug (<1 s Release) at startup. `.hdr` environment maps, the
  gradient sky, GI and reflections are unaffected (clouds are sky-only).
  Cloud shadows: `Renderer/Shaders/cloud_shadows.comp.slang` marches
  `cloud_density.slang` (shared with `clouds.comp.slang`, so the pattern matches the visible
  clouds) along the sun direction from the layer bottom and writes a 1024^2 `R16Sfloat`
  transmittance map per frame slot (`kCloudShadowResolution`/`kCloudShadowExtentMetres`, 16 km,
  entry-point indexed, camera-relative and snapped to whole texels). `CloudShadowUniform` carries
  the map transform, layer/density, coverage/type/curl, wind offset (same animated cloud time),
  sun direction/strength and the enable flag. The lighting set binds the map at 26 and the uniform
  at 27; `SampleCloudShadow` projects the shaded world position to the layer bottom and multiplies
  the directional sun radiance by the bilinearly sampled value (bindings compose with RT/cascaded
  shadows). The march uses the base shape (no detail erosion) and nominal layer heights, so it is
  smooth at the 15 m texel scale. Scene binary v10 adds `CloudSettings::shadowEnabled` and
  `shadowStrength` (JSON `shadows`/`shadowStrength`); the sandbox `Volumetrics` window exposes
  `Cloud shadows` and `Shadow strength`.
- PCG terrain: `Terrain/` generates deterministic landscapes for landscaping (`TerrainSettings`,
  `GenerateTerrain`). Seeded 2D Perlin noise (`TerrainNoise`, explicit permutation shuffle) is
  layered into domain-warped ridged multifractal mountains blended with FBM greenland and coast
  masks. Degradation runs in two stages: `TerrainErosion` droplet-based hydraulic erosion on the
  normalised heightfield (sediment transport, bilinear deposition, deterministic SplitMix droplet
  stream, capped at 250k droplets) and talus-angle thermal relaxation in metres. Low points are
  flattened at `waterLevel`, normals are recomputed, and every vertex is classified into water /
  beach / grassland / forest / rock / snow from height, slope and a moisture FBM
  (`ClassifyTerrainBiome`); isolated biome pixels are removed before colouring. `BuildTerrainModel`
  emits a world-space Y-up `GltfModel` with the biome albedo as an sRGB base colour texture at
  `TerrainHeightfield::albedoResolution` (2x the grid, clamped to 256-1024) carrying coherent
  low-frequency detail rather than per-vertex white noise, and `DeferredRenderer::LoadGeneratedModel`
  uploads such an in-memory model without the glTF fit-and-centre normalization. Terrain rendering
  uses chunked LOD (`TerrainLodSettings`, `BuildTerrainLodModel`, `LoadGeneratedTerrain`): the
  heightfield is cut into square chunks meshed once per LOD (vertex stride 2^lod) with crack-hiding
  skirts, and the renderer picks one LOD per chunk from the camera distance with hysteresis
  (`TerrainLodForDistance`). Every chunk primitive is meshlet-buildable, so the existing mesh shader
  and compute meshlet-culling path applies; hidden LOD copies are excluded from the G-buffer,
  shadow views, object-data compaction and the TLAS. GI/reflections/RT shadows trace a single stable
  ray tracing proxy primitive at `rayTracingLod` (raster-only chunks build no BLAS), so the TLAS does
  not churn when the camera changes render LOD. Scene terrain (root
  `terrain`
  block, binary v8; binary v11 adds the `lod` block) is generated inside `LoadScene` alongside the
  glTF objects; the sandbox uses
  `GetSceneTerrain` to build a static Box3D heightfield collider and to show the scene terrain in
  the `Terrain` window. The sandbox `Terrain` window regenerates standalone landscapes
  asynchronously on the JobSystem, replaces the scene geometry (keeping lights), hides the ground
  plane, frames the camera and shows a hill-shaded biome preview; the `--terrain` CLI flag generates
  the default standalone landscape at startup. `SampleTerrainHeight` bilinearly samples the
  heightfield for flight crash detection. `Sandbox/Scenes/terrain.scene.json` drops dynamic crates
  onto an authored terrain and authors an explicit LOD block. `Tests/test_terrain.cpp` covers
  determinism, noise ranges, both erosion stages, biome classification, the mesh builder, LOD
  the chunked LOD model, sampling and the preview; `test_physics.cpp` covers heightfield
  collisions.
- PCG decorations (host-centric graph grammar, phases 0-3): `PCG/PcgCatalog` builds and loads
  `AssetLibrary/PCG/catalog.json` from the extracted Poly Haven/Quixel assets; the
  `mukki_pcg_catalog` tool regenerates it. Each entry maps an asset id to its glTF, role
  (prop/groundcover/landmark), engine biome tags, world-space bounds, material alpha mode and
  variant/LOD node names (grass = 3 variants x 3 LODs in one glTF). Plain `<folder>/scene.gltf`
  exports without metadata (tree/, tree2/) are imported with id = folder name, role from the
  authored bounds (<= 5 m prop, else landmark; both tree exports are authored in centimetres so
  they are world-scale landmarks), alphaMode = max over the materials, and biomes `forest` for
  tree ids. Loose world-scale tree glTFs placed directly in the asset root (Poly Haven treegen
  downloads named `<slug>-<id>.gltf`) are listed manually in the importer's `manualTrees` table
  under grammar-friendly ids (`atlas_cedar`, `big_sagebrush`, `coast_redwood`,
  `deodar_cedar`, `norfolk_island_pine`, `norway_spruce`, `rosemary`, `western_redcedar`) with
  inlined name/biomes/root-node/bounds metadata so importing the catalog never parses the 20-35 MB
  self-contained glTFs: always landmarks (authored in metres, keeping world scale and static LODs)
  with one `default` variant whose `nodeFilter` is the species root node (keeping both the `bark`
  and `leaf` children) and alphaMode `mask` for the cutout foliage. Variants may also carry a `nodeFilter` (glTF node subtree names kept when the prop
  loads; e.g. tree2 keeps `stems` + `leaves` and drops only the SketchUp groundcover meshes, so
  the maples keep their foliage cards; keeping the branch levels instead left them leafless). The
  plain `tree/` export is the EZTree kit (seven trees/bushes laid out in one scene): its first
  variant is the default whole-kit forest ribbon and the extra `Large`/`Medium010`/`Medium011`/
  `Large001`/`Large009`/`Medium002`/`Bush006` variants isolate each tree shape through
  `plainVariants` in the catalog importer, with the leaf materials converted to alpha MASK so
  cutout foliage renders through the opaque G-buffer and shadows. `PCG/PcgTerrainGraph` builds
  the adaptive quadtree seed graph from a generated heightfield: regions split on biome entropy,
  height range, slope deviation or a mixed water fraction, bounded by `maxDepth`/`minSizeMeters`;
  leaves carry sampled statistics and boundaries between leaves carry the shared edge segments
  (T-junctions produce one segment per touching pair). Sampling floors to the containing
  heightfield cell so cliffs and biome boundaries never smear neighbouring leaves. To support the
  tools, `GltfLoadOptions.skipImageDecode` loads glTF geometry without PNG decode,
  `GltfLoadOptions.nodeFilter` keeps only the named node subtrees (world transforms are baked
  before filtering; dropped nodes' primitives are pruned and skins/animations cleared) and
  `GltfNode` carries world-space bounds.
  Grammar (`.pcgg`, phases 2-3): `PCG/PcgLexer`/`PcgParser`/`PcgValidator` parse and validate
  programs (`catalog "..."`, `rule Name : hostType { match { host: ... guard field op value }
  replace { nodes; edge a -type-> b } embed { host.adjacent|contains -> node } }`) with line:col
  errors; guards cover `biome in {set}`, comparisons with `deg|m|m2` units, water bools, ranges
  and `patchA.*`/`patchB.*` fields on boundary hosts. Nodes are terminal `scatter|cluster|asset|skip`
  (asset args: `id`, `source`, `variant` weighted list, `scale`/`yaw`/`align`/`sink`, run-wide
  `limit`, `clearance`, `gi|castShadows|collision`). `clearance` is a run-wide spatial hash
  (`ClearanceGrid` in `PcgRewriter.cpp`) that rejects anchors closer than the clearance radius
  (or the existing entry's radius) to any previously accepted asset, so separate tree/log/mound
  nodes never stack on top of each other. `PCG/PcgRewriter::RunPcgDecorations` runs the program over
  the graph: hosts are the leaves (`patch`) and boundary segments (`boundary`, canonicalised so
  `patchA` is the wetter leaf and `patchB` the drier one, so asymmetric water guards match every
  shoreline segment); the first matching rule in declaration order rewrites each host once.
  Field mappings: patch `biome`=dominant, `slope`/`height`=mean, `water`=fraction (bool >= 0.5),
  `area`=m2, `normalY`=cos(mean slope); boundary own fields average the two leaves, `length` is the
  segment length. `scatter(host)` fills the patch on an exact grid at max(sqrt(1/density), spacing);
  `scatter(along host)` walks a boundary segment with per-step spacing (ranges draw per step) and a
  perpendicular jitter biased toward the drier leaf; `cluster(host, radius, count)` drops cluster
  centres; embeds add curve anchors along the host's adjacent segments (patch: its emitted
  North/East borders; boundary: the endpoint-sharing segments) or, for `contains` on a boundary
  host, an area scatter over the drier leaf. Anchors reject outside the terrain, at/below water,
  steeper than 60 degrees, or closer than the node spacing (curve anchors only; corner duplicates
  between embedded segments dedup). Emission samples the bilinear surface height (exact) and the
  nearest-vertex normal, applies the bottom-pivot transform (sink/scale/yaw/align) and the
  per-instance flags; deterministic SplitMix streams are keyed (seed, host, rule) so placement is
  reproducible. The match phase runs first (first rule wins per host), then the application phase
  walks the matched hosts in a deterministic seed-shuffled order (so limit-thinned assets spread
  over the map instead of piling into the first-processed corner) and
  hands each host its share of the remaining asset limits (`quota = ceil(remaining / remaining
  applications)`), so `limit` thins the placement evenly across the terrain instead of truncating
  it to the first-processed hosts. Budgets (`PcgDecorationBudgets`: rewrites/nodes/instances/anchors-per-node)
  guarantee termination; region-host rules are rejected
  (the quadtree stage is built in). Stats per rule cover hosts evaluated/applied, anchors,
  emitted instances and rejections by reason. `mukki_pcg_catalog --check <program.pcgg>` validates
  a program, `--graph <scene.json>` previews the quadtree, and `--decorate <scene.json> --program
  <program.pcgg>` runs the full pipeline and can dump the instances as JSON;
  `Sandbox/PCG/terrain.pcgg` is the demo grammar.
  Scene integration (binary v12): an optional root `decorations` block (`SceneDecorations`:
  enabled/catalog/program or inline source/seed/budgets, paths resolved against `assetRoot`)
  authorizes a scene's decoration grammar. `PrepareSceneDecorations` (used by `mukki_scene_compiler`
  and the sandbox's JSON compile path) validates the program against the catalog and embeds the
  source into the binary, so the engine never reads a .pcgg at runtime. `DeferredRenderer::LoadScene`
  runs the pipeline over the scene heightfield (warnings, not failures, when the catalog is missing)
  and exposes the result through `GetSceneDecorations()`; the sandbox `PCG` window edits the
  program/catalog/seed/budgets, toggles rules, re-runs the pipeline on the JobSystem and shows
  per-rule stats plus debug gizmos (instance markers, patch borders) through the new
  `SetPcgDebugLines`/`SetPcgGizmoView` renderer API.
  Rendering (phase 5): `PCG/PcgBatching::BuildDecorationModels` turns the instances into
  render-ready models - props stay CPU instances (`PcgPropInstance`, absolute glTF path +
  bottom-pivot transform with yaw/scale/align tilt; models and BLASes are shared through the
  model cache; the variant's `nodeFilter` travels with the prop and landmarks keep their authored
  world scale through `ModelFitMode::OriginPivot` instead of the 2.5-unit prop fit) and
  groundcover merges into world-space batches per (asset, variant, 128 m cell)
  from the variant's lowest LOD node (the grass cross-quad billboards) with the material forced
  to alpha MASK (the catalog grass is authored BLEND). `DeferredRenderer::ApplyDecorations`
  appends them after the scene objects (tracked by `m_firstDecorationInstance` so re-applying
  truncates the previous set) within the kMaxObjectData draw budget (131072;
  `kMaxDecorationProps` 24000/`kMaxDecorationBatches`/`kDecorationCellMeters`); `LoadScene` applies
  the scene's embedded grammar and the PCG window applies its re-runs. The grammar's per-instance
  `castShadows`/`gi` flags are applied to the draw items: `castShadows == false` skips the draw in
  every shadow view and `gi == false` keeps it out of the TLAS (no GI/reflection/RT-shadow
  contribution), so the 200k grass tufts no longer pay shadow or trace cost (the merged
  groundcover instance aggregates the flags with an OR). Per frame `UpdateObjectData` compacts the
  GPU upload to visible raster draw items only (hidden static-LOD copies and the terrain RT proxy
  skip `GpuObjectData`/`GpuMeshDraw`; the scene has ~68k items but only ~8k active), reuses its
  scratch vectors, keeps per-item previous transforms for hidden LOD copies, and `UploadMorphData`
  returns without touching its buffers when no active draw morphs. The renderer's `kMaxObjectData` is 131072
  and `rhi::kMaxBindlessBuffers` 16384 to fit the dense batches, the LOD copies and the tree/prop
  variety. Static props are
  uploaded with `GltfLoadOptions::mergeStaticPrimitives` (baked node transforms, one primitive per
  material; the sugar maple drops from 110 draw items to 2, bark plus leaf cards) and landmarks
  additionally request
  static LODs (`ModelLodRequest` in `LoadModelResources`): `Assets/ModelLod.cpp` simplifies the
  merged model three times with meshoptimizer (`BuildModelLod`; LOD primitive `rayTracing = false`
  so only LOD 0 joins the TLAS; per-LOD error budget grows 0.06/0.20/0.60 so foliage cards actually
  reduce, and `ModelLodRequest::maxBaseTriangles` pre-simplifies heavy scans once before upload
  (16k for landmarks, 8k for props) while keeping LOD 0 traced), `UploadModel` shares LOD 0's materials for the extra draw item
  lists (`ModelResources::lodDrawItems`/`lodDistances`), and `AddModelInstance` adds hidden copies
  per instance that `UpdateStaticLods` toggles by camera distance through `StaticLodForDistance`
  (hysteresis; LOD copies render through the same meshlet/mesh-shader and frustum/shadow culling
  as LOD 0). Follow-ups: per-cell groundcover LOD selection, static prop colliders.
  Poly Haven tree/rock packs and Quixel/Fab snow items live under `AssetLibrary/PCG` (metadata JSON
  layout, one 1k glTF per asset): `pine_sapling_small` (3 variants, conifer), `quiver_tree_01`,
  `quiver_tree_02` (dry-zone trees), `dead_tree_trunk_02` (prop log), plus the added
  `othonna_cerarioides`/`searsia_lucida` (7 variants each), `shrub_02` (4), `fir_sapling` (3),
  tree stumps and dead trunks (`tree_stump_01/02`, `dead_tree_trunk`, `dead_quiver_trunk`), and
  rocks (`namaqualand_boulder_02/03/05`, `rock_moss_set_01/02` with 6-7 shapes each, and the
  `rock_face_01`/`namaqualand_cliff_01/02`/`mountainside` outcrops). Eight loose Poly Haven
  treegen trees sit at the catalog root (`atlas_cedar`, `coast_redwood`, `deodar_cedar`,
  `norfolk_island_pine`, `norway_spruce`, `western_redcedar` as 17-33 m forest conifers/redwoods,
  plus the 1.6-1.8 m `big_sagebrush` and `rosemary` shrubs). Two Quixel Megascans snow
  props from Fab were added as `xfsgaggab` (Snow Pile 02) and `vcyiedgfa` (Snow Embankment 02)
  with `license.txt` noting the Fab listing. `ImportPcgCatalog` derives variants from node names
  (`_VarA`/`_VarB`, `<id>_a`, `<id>_rock01` suffixes), sets each non-groundcover variant's
  `nodeFilter` to its main node (keeping multi-variant packs separate and the loader's `_meshN`
  split children in the same variant), excludes tree-category assets from the groundcover role, and
  maps `desert biome` to grassland+rock. The terrain grammar is mixed green-biome woodland: mature
  and young sugar maples, single pines plus tight conifer groves, six EZTree understory variants and
  bushes, Searsia/Othonna/fir species, the world-scale treegen conifers/redwoods and
  sagebrush/rosemary shrubs, dead logs, stumps, quiver trees/shrubs, mossy mounds,
  boulders, mossy rock sets and cliff outcrops, a `GreenBoundary` rule softening forest/meadow and
  same-biome edges, snow piles/embankments, and groundcover clumps. All asset nodes carry
  `clearance` so trees/logs/mounds stay apart (the demo keeps ~5.5k trees/bushes with min spacing
  > 3 m). `Sandbox/Scenes/terrain.scene.json` runs the demo grammar with ~138k instances (120k
  grass tufts in ~2.4k merged batches, rocks, snow, mounds, ~4.5k mixed trees/understory with LODs
  and two forest-ribbon landmarks); `BuildDecorationModels` and the scene decoration result release easily rebuilt
  data (the instance list) after batching and `LoadScene` catches `std::bad_alloc` so a dense
  run degrades to no decorations instead of crashing.
- Image based lighting: `Renderer/Lighting/Environment.h/.cpp` defines a parametric gradient sky
  (`EnvironmentSettings`); `ComputeEnvironmentSh` numerically projects it onto SH L2 with the
  Lambert band factors folded in (diffuse = `albedo * EvaluateSkySh`), and `BuildEnvironmentBrdfLut`
  generates the split-sum LUT (bound at lighting set 0 binding 21/22). `sky.slang` holds the shared
  evaluation (`SkyRadiance`, `EvaluateSkySh`, `PrefilteredSky`, `SkyBackground`) used by
  `lighting.frag` (sky background, SH ambient, prefiltered specular) and by the GI/reflection/probe
  sky misses through `GiSkyRadiance`/`GiIrradianceOverPi`. `SceneUniform`/`GiUniform` carry
  `skySh[9]`, `skyParams`, the zenith/horizon/ground colors and `skyMap` (bindless index, sampler,
  has-map). Disabling the environment falls back to the flat `ambientColor`/`skyColor`.
  Radiance `.hdr` equirectangular maps (`Assets/HdrLoader.h/.cpp`: flat + RLE RGBE decoding, RGBE
  to half-float packing, `PackHdrToRgba16`) replace the gradient when
  `EnvironmentSettings::environmentMap` is set (UI `HDR map (.hdr)` / `--env <path>`): the map is
  uploaded as an `R16G16B16A16Sfloat` texture in the bindless set, its SH is projected by
  `ComputeEnvironmentSh(equirectRgb, ...)` and the shaders sample it through
  `EnvironmentRadiance`/`EnvironmentPrefiltered`/`EnvironmentBackground` (equirect convention
  `u = atan2(z,x)/2pi + 0.5`, `v = acos(y)/pi`, matching the CPU projection).
- GI probes: world space `SceneDescription::probes` become irradiance probes. When probes are
  active (`GiSettings.useProbes`, requires ray tracing) `gi_probes.comp.slang` traces `probeRays`
  uniform-sphere rays per probe through the shared hit shading in `gi_shading.slang`, accumulates
  premultiplied SH L1 and blends with `probeHysteresis`; the lighting pass inverse-distance blends
  the probes (binding 14, count in `SceneUniform.ambientColor.w`) and the per-pixel trace + SVGF
  denoiser are skipped so indirect is not double counted (`IsPerPixelGiActive`). `gi_shading.slang`
  is an include, not a standalone shader; keep `GiUniform` in sync across all gi_*.slang files.
  `SceneUniform.screenSize.z` selects the lighting debug view: 0 = lit, 1 = cluster light count
  heatmap (`SetClusterDebugView`), 2 = GI only (`SetGiDebugView`: ambient SH/IBL diffuse, indirect
  or probes and reflections, no direct/emissive), 3 = per-meshlet colors (`SetMeshletDebugView`,
  written by `gbuffer.mesh.slang` through a location 4 G-buffer attribute and passed through by
  the lighting/composite passes). Keep the `SceneUniform` field order identical in the gbuffer,
  transparent, lighting, mesh and cull shaders: a missing field silently shifts every later member
  (omitting `inverseViewProjection` made `screenSize.z` alias the cluster grid and pinned the
  meshlet debug view on). `DeferredRenderer::ReadGiProbes` waits idle and
  reads the GPU probe buffer back via `rhi::Buffer::Read`; the sandbox rebuilds a 32x16-per-probe
  equirectangular SH irradiance atlas (`R8G8B8A8Srgb`) on a timer and shows it in the probe UI,
  retiring old textures for a few frames before releasing them (ImGui descriptors must outlive the
  frames that referenced them). Non-finite ray results are skipped in `gi_probes.comp.slang` /
  `gi_trace.comp.slang`, and the shared BRDF guards degenerate normalizations (retroreflection
  half vector, zero-length interpolated normals) because a single NaN ray would permanently poison
  a probe (hysteresis) and blacken the probe-blended scene. Probe depth checks: `GpuGiProbe.depth`
  carries x = mean hit distance, y = mean squared, z = valid flag, w = smoothed backface fraction
  (hardware `RayQuery.CommittedTriangleFrontFace`, so node rotations/mirrored transforms are
  handled); probes above 0.6 backfaces are treated as embedded in geometry, skipped by the
  lighting pass and tinted red by the gizmos, and fills auto-remove them. Lighting weights valid
  probes with a Chebyshev visibility from the depth mean/variance to stop light bleeding through
  walls. Probe placement helpers: `Fill scene` covers the whole scene bounds and `Fill target` (or
  the object editor's `Fill probes inside`) a single object's `GetSceneObjectFittedBounds` box
  (e.g. a Sponza interior), both Halton-distributed with inset and vertical-bottom/top sliders
  (`FillProbesInBounds` in the sandbox).
- Global illumination: optional hardware ray tracing (`VK_KHR_acceleration_structure`,
  `VK_KHR_ray_query`, `VK_KHR_deferred_host_operations`; `Device::IsRayTracingSupported()`). The RT
  entry points are loaded manually by `Renderer/Vulkan/Core/VkRayTracingDispatch` because the Vulkan
  loader import library does not export them. `Renderer/GlobalIllumination/` holds `GiTypes.h`
  (`GiSettings`/`GiUniform`, keep in sync with `Renderer/Shaders/gi_*.slang`) and the a-trous
  schedule (tested). Per frame: half-res trace (`traceSamples` diffuse+specular path pairs per
  pixel; sun visibility from the RT shadow mask when active, else `sunShadowSamples` jittered rays
  within `sunAngularRadiusDegrees`; previous-frame feedback) -> SVGF temporal accumulation with
  moments and firefly rejection -> a-trous ping-pong (variance-clamped taps) ->
  joint bilateral upsample into `indirect`, composited in `lighting.frag.slang` (`gIndirect`,
  gated by `SceneUniform.screenSize.w`). Storage textures live in `GENERAL` (transitioned once at
  creation); each a-trous iteration uses its own descriptor set because updating a descriptor set
  bound to a recording command buffer invalidates that command buffer. The bindless descriptor set
  declares `FragmentCompute` stages; geometry buffers need storage usage for the ray hit shading;
  RT pipelines use two descriptor set layouts (GI set 0 + bindless set 1). Slang gotchas: no
  lambdas, `RayQuery.CommittedInstanceID()`.
  Punctual lights feed the hit shading through a dedicated per-frame `GpuLight` buffer bound at set
  0 binding 13 in `gi_trace`/`gi_probes`/`rt_reflections` (`gi_structs.slang` `kMaxGiLights`,
  `SelectGiLights` in `Light.cpp`, `GiUniform.params8`: count/shadows/bias). `ShadeOpaqueSurface`
  shades the sun and every GI light with the shared `brdf.slang` Cook-Torrance evaluation plus one
  ray traced shadow ray per light (`TraceLightVisibility`); spot cones and the windowed
  inverse-square falloff match `lighting.frag`.
- Temporal stability: history textures (GI, reflections, clouds) are per frame slot, so a slot's
  history is `framesInFlight` frames old. Reprojection and motion vectors therefore use the
  view-projection and draw transforms recorded the last time the slot rendered
  (`DeferredRenderer::m_historyViewProjections` / `m_historyModels`), not the immediately previous
  frame; `FrameView::previousViewProjection` only seeds a new slot. The RT sun shadow mask is also
  per frame in flight so overlapping frames cannot overwrite it while the previous frame's lighting
  pass samples it. The GI/reflection SVGF history validation compares against the current-frame
  G-buffer, which is only valid for near-static pixels: moving pixels trust the motion vector and
  use a reduced sample-count cap so disocclusion ghosting clears in a few frames.
- Water: a fullscreen compute pass (`Renderer/Shaders/water.comp.slang`, shared math in
  `water.slang`) runs after the HDR lighting scope and blends into `composite.frag.slang`. The
  surface footprint comes from the terrain heightfield (`gHeights`), coverage is stable at range,
  and `WaterSettings`/`WaterUniform` (`Renderer/Water/WaterSettings.h`, `WaterSurface.h/.cpp`)
  carry the authored JSON/binary v16 `water` block plus the sandbox `Water` window sliders. Waves
  are a spectral FFT ocean (`Renderer/Water/OceanSimulation.h/.cpp`, CPU-side Tessendorf JONSWAP-
  like wind sea + swell with Stockham-style FFT over height/slope/Jacobian foam fields, `Tests/
  test_ocean.cpp`) blended with seven wind-spread analytic components with deep-water dispersion
  (`omega = sqrt(g k)`), Gerstner-like choppiness, two-layer animated detail normals and a
  displaced surface intersection with distance fades to avoid far-field shimmer; `spectralWavesEnabled`
  (JSON/binary v16) toggles the FFT field, whose patch size follows the wind-speed dominant
  wavelength and tiles in the shader with wrapped bilinear sampling. The CPU mirror has tests in
  `Tests/test_water.cpp`. Distant shimmer is suppressed by a world-space pixel-footprint filter
  (`WaterFootprint` / `WaterWaveFilter` in `water.slang`): each analytic wave component, the fbm
  swell, the FFT ocean slopes (per-texel), both detail-normal layers, foam noise and screen-space
  reflection confidence fade as their wavelength/texel approaches the footprint, the normal flattens
  toward up, and the filtered slope variance is baked into roughness so far-field specular stays a
  broad smooth highlight. Water is a
  volume: above water the refracted scene is attenuated/in-scattered along the surface-to-bed path
  (`WaterVolumeRadiance`), `surfaceOpacity` alpha-blends the translucent top layer, and an
  underwater camera gets full-scene volume fog plus the underside surface (Snell's window, total
  internal reflection and SSR). Foam forms only where a crest crashes (`WaterWaveBreaking` combines
  Gerstner crest compression with crest height; recent past-time samples let it dissolve into a
  trail); the shallow shoreline band only boosts broken-wave foam. Caustics are applied to
  underwater receivers in `lighting.frag.slang`/`gi_shading.slang` via `WaterCausticPattern`.
  `Sandbox/Scenes/water.scene.json` demos it; the `Water` window exposes the controls (including
  `Spectral waves (FFT)`) and a `Dive below surface` button. SSR rejects hits below the water plane
  (`rejectBelowY`) and the refraction offset is bounded and validated (must be underwater, behind
  the water bed depth and not sky) so the submerged lake bed does not smear into the surface.
  `VkCommandList::EndRendering` targets shader-read stages `eFragmentShader | eComputeShader` for
  the color/depth attachments because the water, GI, reflection and SSS compute passes read the
  attachments immediately after a render scope; missing the compute stage produced blocky
  ray-traced GI/reflection artifacts on water.
- Profiling: Tracy (on-demand). Use the `MRE_PROFILE_*` macros from `Utilities/Profiling.h` for CPU
  zones and `rhi::CommandList::BeginGpuZone/EndGpuZone` for GPU pass zones. Enabled via the
  `*-tracy` CMake presets (`MRE_ENABLE_TRACY=ON`, `VCPKG_MANIFEST_FEATURES=tracy`); connect with the
  Tracy GUI.
- Build: CMake + vcpkg manifest (`vcpkg.json`), presets in `CMakePresets.json`.
- Tests: GoogleTest under `Tests/`. CI: GitHub Actions. UI: ImGui (docking).

## Rules

- Use .h/.cpp pairs for new files and functions.
- Always initialize variables.
- Assert assumptions in code with the engine assert macro (`Utilities/Assert.h`, phase 1).
- Implement incrementally and build/test after each change.
- For changes to utilities or core engine features, create a new branch and open a pull request.
- Keep dependencies and compiler/toolchain up to date.
