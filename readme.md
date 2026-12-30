# MukkiRebornEngine

A vendor-agnostic game engine: C++20, Vulkan 1.4 (vulkan.hpp + VMA), deferred rendering, Slang
shaders and an ImGui docking UI. Rewrite of an older Vulkan renderer into a proper engine.

## ShowCase of Progress


https://github.com/user-attachments/assets/78b79053-3ed6-4d1a-850c-03a4e3dcfa5d

<img width="1006" height="1163" alt="Screenshot 2026-12-23 012423" src="https://github.com/user-attachments/assets/f48839b6-9c44-4fd2-9e29-a5edb02022dd" />
<img width="1706" height="1390" alt="Screenshot 2026-12-23 150935" src="https://github.com/user-attachments/assets/f3c76554-5896-4b1a-9e70-cefbe61e2e28" />

<img width="3426" height="1390" alt="Screenshot 2026-10-08 155529" src="https://github.com/user-attachments/assets/bfc08da8-e0d1-461f-ac46-f6d258a5a229" />
<img width="3440" height="1404" alt="Screenshot 2026-10-02 211233" src="https://github.com/user-attachments/assets/0a43a918-3dd0-48c4-8ab4-f67b8975c896" />
<img width="3426" height="1390" alt="Screenshot 2026-10-01 131615" src="https://github.com/user-attachments/assets/3b49fa13-8b27-43d5-a5f8-50f9ac46854e" />
<img width="2044" height="997" alt="Screenshot 2026-10-10 174436" src="https://github.com/user-attachments/assets/0b7da713-29e9-480e-af50-b2f35241ede1" />


## Requirements

- CMake 3.25 or newer
- [vcpkg](https://github.com/microsoft/vcpkg), with the `VCPKG_ROOT` environment variable set
- Visual Studio 2022+ with the "Desktop development with C++" workload (Windows), or a C++20
  compiler with Ninja (Linux)
- Vulkan SDK 1.4 or newer, for `slangc` (Vulkan headers and the loader come from vcpkg)
- Git

## Setup

Dependencies are declared in `vcpkg.json` and installed automatically in manifest mode on the first
configure into `build/<preset>/vcpkg_installed`.

Sample assets live in two submodules (about 1.7 GB and 12 MB, cloned shallow):

```sh
git clone --recurse-submodules git@github.com:mukarramarif/MukkiRebornEngine.git
# or, in an existing checkout
git submodule update --init --depth 1
```

Without the submodules the engine still builds and tests pass, but the demo scenes cannot load their
models.

Shader compilation uses `slangc` from the Vulkan SDK, found through the `VULKAN_SDK` environment
variable (or on `PATH`). If `slangc` is missing, CMake prints a warning, shader targets are skipped
and the sandbox will fail to load its shaders.

Compiled SPIR-V is reflected with [SPIRV-Reflect](https://github.com/KhronosGroup/SPIRV-Reflect)
when a shader is loaded (`rhi::Shader::GetReflection`). Descriptor set layouts
(`rhi::MergeShaderReflectionBindings`), vertex input layouts and push constant ranges
(`rhi::ApplyShaderReflection`) are generated from the shader interface instead of being declared by
hand. The bindless texture set is the only hand-written layout because update-after-bind descriptor
indexing and runtime arrays cannot be expressed in reflection.

## Build

Windows (Visual Studio generator, Debug or Release):

```powershell
cmake --preset windows-debug
cmake --build --preset windows-debug
ctest --preset windows-debug
```

Linux (Ninja):

```sh
sudo apt-get install ninja-build xorg-dev libgl1-mesa-dev

cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug
```

Use the `*-release` presets for optimized builds. The presets in `CMakePresets.json` use the
"Visual Studio 18 2026" generator; with another Visual Studio version, configure manually instead:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

CMake options:

- `MRE_BUILD_EDITOR` (default `ON`) - build the generic `mukki_editor` executable (loads game modules
  dynamically from a project manifest or `--game`)
- `MRE_BUILD_RUNTIME` (default `ON`) - build the minimal `mukki_runtime` executable
- `MRE_BUILD_GAMES` (default `ON`) - build loadable game modules such as `mukki_game_flight`
- `MRE_BUILD_SANDBOX` (default `ON`) - also expose the legacy `mukki_sandbox` executable name (a copy
  of the editor shell after game-module separation)
- `MRE_BUILD_TESTS` (default `ON`) - build the GoogleTest unit tests

`mukki_core` (ECS, scenes/MRES, CPU asset bounds, physics) and `mukki_engine` (application, audio,
RHI/renderer, ImGui) are shared libraries. `mukki_editor`, `mukki_runtime` and
`mukki_scene_compiler` do not link any game module; they load `mukki_game_flight` at runtime through
the `GameModule` ABI (`MreCreateGameModule`).

## Run

The editor renders a deferred scene (G-buffer pass + PBR lighting pass with ACES tonemapping) with
an ImGui overlay, including a debug window showing the G-buffer channels. On ray tracing capable
GPUs the lighting is augmented with ray traced global illumination. Compiled Slang shaders are
copied next to the executable automatically. `mukki_sandbox.exe` remains as a compatibility copy of
the editor shell.

```powershell
# Editor shell (scene browser, inspectors, game Play toggle via F)
.\build\windows-debug\Debug\mukki_editor.exe
.\build\windows-debug\Debug\mukki_editor.exe --project Games\Flight\flight.project.json

# Generic runtime: loads the project's game module dynamically, minimal HUD only
.\build\windows-debug\Debug\mukki_runtime.exe --project Games\Flight\flight.project.json --frames 240
.\build\windows-debug\Debug\mukki_runtime.exe --project Games\Flight\flight.project.json --scene Games\Flight\Scenes\flight.scene.json
```

Pass `--frames N` to run a fixed number of frames and exit (used for smoke testing). Pass
`--model <path>` to load a specific glTF/GLB file instead of the default scene, `--scene <path>`
to load a JSON scene (compiled to bytecode next to the executable, see [Scenes](#scenes)),
`--env <path>` to use a Radiance `.hdr` equirectangular environment map for the image based
lighting (a sample lives in `AssetLibrary/lakeside_sunrise_2k.hdr`), or `--terrain` to generate
and display the default procedural terrain at startup. `--shadow-mask` shows the accumulated ray
traced sun visibility mask, `--static-camera` freezes the free camera (temporal diagnostics) and
`--hide-ui` hides the sandbox windows (clean screenshots and captures).

Controls: `WASD`/`QE` to move, mouse to look, `Shift` to move faster, `Tab` to toggle the cursor for
UI interaction (or hold `Left Alt`), `Esc` to quit.

The editor uses a docked ImGui layout persisted next to the executable (`imgui.ini`): `Stats`,
`Scenes` and `G-buffer` tab together in the left group, while `GI & Lights`, `Objects & Physics`,
`Volumetrics` (environment + clouds), `Terrain` and `Game` tab together in the main group. `View
-> Reset layout` in the `Stats` menu restores the default layout; stale layouts from older window
sets are rebuilt automatically. glTF objects loaded from a scene are auto-fitted to the ground
plane. The `Game` window shows the dynamically loaded module, session state, and the `Game mode
(F)` play toggle; game tuning lives in components rather than a flight-specific editor panel.

The `Terrain` window generates seeded PCG landscapes: Perlin-based mountains and greenland, hydraulic
and thermal erosion, biome classification (water, beach, grassland, forest, rock, snow), and a
hill-shaded biome preview. Generation runs asynchronously on the job system; `Generate` uploads the
new mesh and hides the ground plane.

## Rendering pipeline

One command list per frame; the shadow and G-buffer draw calls are recorded into secondary command
buffers on worker threads and replayed from the primary list. Clustered lighting and ray traced GI
converge in the fullscreen `lighting.frag` pass:

```mermaid
flowchart TB
    CPU["Scene / camera / UI edits"] --> UPLOAD["Per-frame uploads<br/>GpuLight SSBO · object SSBO · motion vectors · uniforms"]
    UPLOAD --> AS["Acceleration structures<br/>BLAS per primitive (rebuild when dirty)<br/>+ per-frame TLAS + geometry SSBO"]

    AS --> SHADOW["Shadow pass<br/>CSM · spot · point<br/>(secondary command buffers)"]
    GBUFFER["G-buffer pass<br/>mesh shader meshlets or vertex path<br/>albedo · normal+roughness · position · motion<br/>specularF0 · transmission · attenuation · sheen · depth"]
    GBUFFER --> RTSHADOW["RT sun shadow mask<br/>jittered rays, full-res R16F (optional)"]
    AS --> RTSHADOW

    subgraph CLUSTERS ["Clustered lights"]
        direction TB
        CULL["cluster_culling.comp<br/>32x32 tiles x 24 exponential Z slices"]
        LISTS["per-cluster light index lists + counts<br/>up to 64 lights per cluster, 256 total"]
        CULL --> LISTS
    end
    UPLOAD --> CULL

    subgraph GI ["Ray traced GI — half resolution, per-pixel mode"]
        direction TB
        TRACE["gi_trace.comp<br/>cosine diffuse + GGX VNDF specular rays<br/>sun visibility from the RT mask or jittered rays"]
        TEMPORAL["gi_temporal.comp<br/>SVGF moments + firefly rejection"]
        ATROUS["gi_atrous.comp<br/>variance-clamped ping-pong"]
        UPSAMPLE["gi_upsample.comp<br/>joint bilateral to full res"]
        TRACE --> TEMPORAL --> ATROUS --> UPSAMPLE
    end
    GBUFFER --> TRACE
    AS --> TRACE
    RTSHADOW --> TRACE

    subgraph PROBES ["GI probes — alternative mode"]
        PROBEPASS["gi_probes.comp<br/>uniform-sphere rays to SH L1 per probe"]
    end
    AS --> PROBEPASS

    subgraph REFL ["Ray traced reflections — 0.25x-1x trace scale"]
        direction TB
        RTRACE["rt_reflections.comp<br/>Heitz GGX VNDF rays, shared hit shading"]
        RTEMPORAL["reflection_temporal.comp<br/>SVGF moments + firefly rejection"]
        RATROUS["gi_atrous.comp (signal 2)<br/>roughness / hit-distance aware"]
        RUP["reflection_upsample.comp<br/>roughness-aware bilateral"]
        RTRACE --> RTEMPORAL --> RATROUS --> RUP
    end
    GBUFFER --> RTRACE
    AS --> RTRACE
    RTSHADOW --> RTRACE

    subgraph CLOUDS ["Volumetric clouds (Nubis, half res)"]
        direction TB
        CMARCH["clouds.comp<br/>density model + sun light march"]
        CTEMP["cloud_reproject.comp<br/>temporal history"]
        CUP["cloud_upsample.comp<br/>depth/distance aware"]
        CGOD["cloud_godrays.comp<br/>radial mask blur"]
        CMARCH --> CTEMP --> CUP
        CTEMP --> CGOD
    end
    GBUFFER --> CMARCH
    CUP --> LIGHTING
    CGOD --> LIGHTING

    LIGHTING["lighting.frag (fullscreen)<br/>clustered Cook-Torrance + sheen<br/>+ indirect GI / probes + reflections<br/>ACES tonemap"]
    LISTS --> LIGHTING
    UPSAMPLE --> LIGHTING
    PROBEPASS --> LIGHTING
    RUP --> LIGHTING
    LIGHTING --> TRANSPARENT["transparent forward pass<br/>sorted BLEND, depth tested"]
    TRANSPARENT --> OVERLAY["debug gizmos + ImGui"]
```

- **Clustered lights**: every light is uploaded once per frame; the culling compute shader bins them
  into a `32x32` tile by 24 exponential-depth-slice grid, and the lighting pass only iterates the
  index list of the cluster a fragment falls into.
- **GI**: the per-pixel trace shoots `Trace samples` diffuse+specular path pairs at half resolution,
  then the SVGF chain denoises it. When probes are enabled the per-pixel trace is skipped and the
  probe SH irradiance is blended instead, so indirect light is never counted twice.
- **Reflections**: a separate trace/denoise chain at the configurable trace scale; it shares the
  a-trous kernel with GI and fades into the GI specular signal at the roughness cutoff.
- **Lighting** composites direct clustered lights, indirect GI (or probes) and reflections in one
  pass, applies ACES tonemapping, and transparent `BLEND` geometry is drawn over the result.
- **Meshlets**: opaque glTF geometry is clustered with [meshoptimizer](https://github.com/zeux/meshoptimizer)
  (`Renderer/Meshlets/MeshletBuilder`) into meshlets of up to 64 vertices and 124 triangles. The
  G-buffer and shadow passes render them with `gbuffer.mesh.slang` / `shadow.mesh.slang`: one mesh
  shader workgroup per meshlet, culled against the view frustum and the normal cone, emitting its
  deduplicated vertices and packed triangles. The vertex pipeline remains for transparent
  materials, the ground plane, skinned and morphed primitives (their vertices deform per pose,
  so they use GPU skinning and morph deltas in the vertex shaders) and devices without
  `VK_EXT_mesh_shader`. Meshlet rendering is on by
  default when supported; the `Scenes` window toggles it and `MRE_MESHLETS_OFF` disables it. The
  G-buffer and shadow paths first run compute culls (`meshlet_cull.comp.slang` /
  `shadow_cull.comp.slang`): each (view, draw) compacts its surviving meshlets into a per-frame
  index buffer and accumulates an indirect mesh-task group count, so `gbuffer.mesh.slang` /
  `shadow.mesh.slang` only launch workgroups for visible meshlets. Draws beyond the compaction
  capacities fall back to direct dispatch with in-shader culling. The `Scenes` window's `Meshlet
  debug view` colors each G-buffer meshlet. Both the G-buffer and shadow passes record meshlet and
  vertex draws into secondary command buffers on the job system.

## Scenes

Scenes are authored as JSON and compiled into compact little-endian bytecode (magic `MRES`) that the
engine loads at runtime. The JSON is the source format; the bytecode is the only scene format the
renderer reads.

### Authoring

A minimal scene:

```json
{
  "name": "My Scene",
  "assetRoot": "assets/models",
  "objects": [
    {
      "name": "Helmet",
      "model": "DamagedHelmet/glTF/DamagedHelmet.gltf",
      "position": [0.0, 0.0, 0.0],
      "rotation": [0.0, 45.0, 0.0],
      "scale": [1.0, 1.0, 1.0]
    }
  ],
  "lights": [
    {
      "name": "Sun",
      "type": "directional",
      "direction": [-0.4, -1.0, -0.3],
      "color": [1.0, 0.97, 0.92],
      "intensity": 0.6
    },
    {
      "name": "Lamp",
      "type": "point",
      "position": [2.0, 2.0, 0.0],
      "color": [1.0, 0.4, 0.2],
      "intensity": 1.5,
      "range": 5.0
    },
    {
      "name": "Cone",
      "type": "spot",
      "position": [0.0, 3.5, 0.0],
      "direction": [0.0, -1.0, 0.0],
      "color": [0.3, 0.6, 1.0],
      "intensity": 3.0,
      "range": 9.0,
      "innerConeAngle": 20.0,
      "outerConeAngle": 35.0
    }
  ]
}
```

- `assetRoot` is optional; relative `model` paths are resolved against it. It defaults to the
  directory containing the JSON file.
- `rotation` is Euler degrees applied in YXZ order and defines the object's world heading. `position`
  and `scale` are in world units.
- `modelRotation` is an optional extra local rotation (degrees, YXZ) applied inside the object
  transform, before `scale`. Use it when the asset's forward axis is not the engine's `-Z` (the
  F-16 in `Sandbox/Scenes/terrain.scene.json` points along `+X`, so it authors `[0, 90, 0]`) while
  `rotation` keeps describing the world heading. Requires scene binary version 9+.
- Light `type` is `directional`, `point` or `spot`; cone angles are degrees. Point and spot lights
  use `range`, directional lights ignore `position`/`range`, and point lights ignore `direction`.
- Up to 256 lights (`kMaxLights`) and any number of glTF objects are supported. Models referenced
  more than once are loaded once and instanced.
- Optional per-object `physics` blocks make an object a static or dynamic rigid body; see
  [Physics](#physics).
- The optional scene root `environment` block (`{"map": "...", "intensity": 1.0}`) loads an HDR
  environment map (resolved like model paths), and `clouds` overrides the volumetric cloud settings
  (same fields as the `Volumetrics` UI). Scenes without these blocks keep the current renderer
  settings, so `--env` still works for older scenes.
- The optional root `terrain` block authors a procedural PCG landscape that is generated while the
  scene loads; see [Procedural terrain](#procedural-terrain).
- `playerPlane` names the scene object that enters flight mode on load; see the
  [Airplane demo](#airplane-demo).
- `Sandbox/Scenes/demo.scene.json` is a complete example with 11 glTF objects (including two dynamic
  bodies and one static body) and 10 lights; `Sandbox/Scenes/flight.scene.json` is the playable
  airplane demo, `Sandbox/Scenes/terrain.scene.json` drops dynamic crates onto procedural terrain
  and `Sandbox/Scenes/sss.scene.json` demonstrates subsurface scattering on the Khronos diffuse
  transmission plant.

### Compiling

`mukki_scene_compiler` converts a JSON scene into bytecode:

```powershell
# writes Sandbox\Scenes\demo.scene.mres
.\build\windows-debug\Debug\mukki_scene_compiler.exe Sandbox\Scenes\demo.scene.json

# explicit output and asset root override
.\build\windows-debug\Debug\mukki_scene_compiler.exe scene.json out\scene.mres --asset-root assets\models
```

Without an output path the bytecode is written next to the JSON file, replacing the `.json` extension
with `.mres`.

### Loading scenes from the command line

The sandbox compiles the JSON to bytecode next to the executable (`<exe>\scenes\<name>.mres`) and
then loads only that bytecode:

```powershell
# default: Sandbox/Scenes/demo.scene.json -> <exe>\scenes\demo.scene.mres
.\build\windows-debug\Debug\mukki_sandbox.exe

# any scene JSON
.\build\windows-debug\Debug\mukki_sandbox.exe --scene C:\scenes\city.scene.json

# procedural terrain with dynamic crates falling onto its heightfield collider
.\build\windows-debug\Debug\mukki_sandbox.exe --scene Sandbox\Scenes\terrain.scene.json

# smoke test a scene for a fixed number of frames
.\build\windows-debug\Debug\mukki_sandbox.exe --scene Sandbox\Scenes\demo.scene.json --frames 240
```

### Physics

Physics is optional per scene object and runs on [Box3D](https://github.com/erincatto/box3d)
(vendored through `overlay-ports/box3d`, stepped single threaded on the game thread). An object
without a `physics` block is render-only, and a ground box collider is created by default at the
bottom of the scene bounds.

```json
{
  "physics": { "gravity": [0.0, -9.81, 0.0], "stepHz": 60.0, "subSteps": 4 },
  "objects": [
    {
      "name": "Crate",
      "model": "Box/glTF/Box.gltf",
      "position": [0.0, 4.0, 0.0],
      "physics": { "body": "dynamic", "shape": "box", "density": 400.0, "friction": 0.6 }
    },
    {
      "name": "Pillar",
      "model": "BoomBox/glTF/BoomBox.gltf",
      "position": [-2.0, 1.5, 0.0],
      "physics": { "body": "static", "shape": "box" }
    }
  ]
}
```

- `body` is `none` (default), `static` or `dynamic`; `shape` is `box`, `sphere` or `capsule`.
  Scenes with terrain additionally get a static heightfield collider when `terrain.collision` is
  true (the collider uses the generated heights and follows the uniform model scale).
- With zero `halfExtents`/`radius`/`height` the collider is fitted to the loaded model bounds (a
  single box for boxes, the max extent as radius for spheres/capsules); set them to override.
  `offset` moves the collider in body local space and `density`/`friction`/`restitution` set the
  material.
- The optional scene root `physics` block authors gravity, the fixed step rate (`stepHz`, 15-240)
  and Box3D `subSteps` (1-8). All three are also editable in the `Objects & Physics` tab and are
  written back by `Save JSON`.
- Dynamic bodies are stepped once per frame and their transforms are written back into the scene
  objects (post-step sync, no render interpolation); editing a dynamic object in the UI teleports it
  and clears its velocity. Scale edits are disabled for dynamic bodies because the scale is baked
  into the collider.
- `Rebuild bodies` recreates every collider from the current scene description and `Show collision
  gizmos` draws collider wireframes (green static, cyan dynamic) through the debug line pass.
- The `Static floor` controls adjust the default ground collider at runtime: enable/disable, top
  surface height (Y), XZ center, half extents and thickness. `Reset floor` fits it to the loaded
  scene bounds again; only the floor collider is recreated while editing so moving bodies keep
  simulating. The floor is runtime only (not serialized into the scene JSON) and is disabled
  automatically for terrain scenes with collision.
- Scene files with physics require scene binary version 5+ (`MRES`); scene terrain requires version
  8+ and a per-object `modelRotation` version 9+; older files still load with defaults.

### Procedural terrain

Scenes can author a PCG landscape in the root `terrain` block. The renderer generates it while
loading the scene (after the glTF objects), appends it as an extra scene instance, and the sandbox
builds a static Box3D heightfield collider when `collision` is true. The built-in ground plane is
hidden and the default floor body is disabled so the terrain is the ground.

```json
{
  "assetRoot": "../../ThirdParty/glTF-Sample-Models/2.0",
  "terrain": {
    "enabled": true,
    "seed": 2026,
    "resolution": 192,
    "sizeMeters": 1200.0,
    "maxHeightMeters": 420.0,
    "waterLevel": 0.04,
    "snowLine": 0.62,
    "collision": true,
    "friction": 0.8
  },
  "objects": [
    {
      "name": "Crate",
      "model": "Box/glTF/Box.gltf",
      "position": [0.0, 500.0, 0.0],
      "physics": { "body": "dynamic", "shape": "box" }
    }
  ]
}
```

- The block accepts every `TerrainSettings` field exposed in the `Terrain` window; omitted fields use
  the defaults (`resolution` 256, `sizeMeters` 2048, `maxHeightMeters` 700, ...).
- `collision` (default `true`) builds the static heightfield collider and `friction` sets its
  material. Dynamic bodies dropped on the landscape settle on the rendered surface.
- The landscape is deterministic for a given seed. The scene binary stores only the settings
  (version 8), not the generated mesh. A scene with terrain and no `playerPlane` frames the
  landscape on load.
- `Sandbox/Scenes/terrain.scene.json` drops seven dynamic crates onto the default landscape.

### F-16 sky fighter demo

`Games/Flight/Scenes/flight.scene.json` (also kept as `Sandbox/Scenes/flight.scene.json` for older
commands) is a sky-only playable fighter template: an F-16 Fighting Falcon loaded from
`AssetLibrary/airplanes/scene.gltf` under the `lakeside_sunrise_2k.hdr` environment, with a
volumetric cloud layer (0.9-2.8 km) and no city or ground geometry. The flight/fighter game is the
loadable `mukki_game_flight` shared module (`Games/Flight/`); the project manifest
`Games/Flight/flight.project.json` ties it to the scene. The editor and runtime load it dynamically:

```powershell
# Standalone runtime (minimal HUD)
.\build\windows-debug\Debug\mukki_runtime.exe --project Games\Flight\flight.project.json

# Editor shell with the flight project loaded; F toggles game/free camera
.\build\windows-debug\Debug\mukki_editor.exe --project Games\Flight\flight.project.json

# Legacy sandbox name / scene path still works
.\build\windows-debug\Debug\mukki_sandbox.exe --scene Sandbox\Scenes\flight.scene.json
```

Controls while flying:

| Input | Action |
| --- | --- |
| Mouse | pitch / roll (the cursor is captured; `Tab` frees it for the UI) |
| `W` / `S` | throttle up / down |
| `A` / `D` | rudder left / right |
| `Space` / left mouse | fire high-velocity cannon rounds at enemy jets |
| `Shift` (hold) | afterburner: raises target speed and flares the engine plume |
| `R` | reset the plane; on Game Over, restart the round |
| `F` | toggle game / free camera (editor) |

The fighter loop is ECS-driven (`Games/Flight/`): enemy F-16 jets spawn in waves, and an encounter
director keeps one bandit engaged at a time - that jet pursues and fires in a readable attack run,
breaks when the player gets on its tail, then extends during a cooldown window, while the other
wingmen orbit at standoff distance and hold fire. Damaging a wingman transfers the focus to it and
killing the engaged jet starts a short retarget delay before the next one attacks; clearing a wave
advances to the next. Player health, score, wave and enemy count are shown in a minimal HUD, and
reaching zero health ends the round until `R` restarts it in place.
An aiming reticle is projected from the aircraft's forward gun line into the camera view (clamped
to the screen edge when aiming off-screen); the chase camera sits further behind the F-16 by default
with a larger adjustable POV distance range. The module requests the chase camera pose, exhaust
plume (including the brighter afterburner plume while holding Shift) and procedural engine audio
through the host presentation DTOs; the runtime shows only the compact HUD and reticle.

In flight mode the renderer's built-in ground plane is hidden and the sky-only scene has no ground
or building collision; leaving the 12 km airspace still triggers a crash/respawn. The F-16 asset is
"F-16 Fighting Falcon - Fighter Jet - Free" by bohmerang (Sketchfab), licensed CC-BY-NC-SA-4.0; see
`AssetLibrary/airplanes/license.txt` for the attribution text.

The volumetric clouds are composited on sky pixels only, so clouds never veil the jets; flying
through clouds against the sky works as expected.

### Shadows

The renderer implements shadow mapping for all light types:

- **Directional**: 4 cascades at 1024x1024 (`D32Sfloat`) with exponential/uniform blended splits,
  sphere-fitted ortho projections and texel snapping to avoid shimmering. The first directional
  light with `"castShadows": true` (JSON, default `true`) is used.
- **Spot**: up to 4 perspective shadow maps (1024x1024) in a `Texture2DArray`; the projection
  covers the light cone plus a small margin.
- **Point**: up to 4 lights, each with its own 512x512x6 depth map (six cube faces as array
  layers). The lighting pass picks the face from the major axis of the light-to-fragment vector
  and filters inside it. With `Dynamic point shadows` (default on) a light's map is only
  re-rendered when the light moves/changes or the scene geometry changes, so static lights keep
  their cached map and moving lights update every frame.
- All shadow views are rendered in one shadow pass, recorded into secondary command buffers on
  worker threads like the G-buffer pass. Spot and point views cull objects by light range using
  per-instance bounding spheres.
- The lighting pass filters with hardware comparison samplers (3x3 PCF) and a whole-shadow-map
  normal bias.
- Alpha-masked materials (glTF `MASK`) are cut out in both the G-buffer and the shadow pass, so the
  chain rails and foliage in Sponza cast shaped shadows instead of solid quads.
- On ray tracing hardware the `Shadows` section can switch the sun to **ray traced sun shadows**
  (`RT shadow samples`, `RT sun angular radius`): a compute pass traces a stratified cone of
  jittered rays from the G-buffer (8 samples by default, golden-angle pattern rotated per frame)
  and accumulates the visibility mask temporally per frame slot (bilinear motion reprojection;
  near-static pixels are depth/normal validated, moving pixels only reject clearly discontinuous
  history) so penumbrae are stable while the camera moves. The lighting pass reads the resulting
  full-resolution mask instead of the cascades and tent-filters it (7x7) to soften the residual
  noise. `Accumulate RT shadows` (on by default) keeps the temporal blend; disable it to inspect
  the raw per-frame trace. `Shadow mask view` displays the accumulated mask as grayscale. Spot and
  point lights keep using shadow maps.

The `Scene` window exposes `Enabled`, `Distance`, `Depth bias`, `Normal bias` and
`Dynamic point shadows` controls, and every light editor has a `Casts shadows` checkbox (subject
to the spot/point slot budgets above).

### Global illumination

On GPUs with ray query support the renderer adds path-traced global illumination on top of the
clustered lights:

- One bottom-level acceleration structure per glTF primitive plus one for the ground plane; a
  top-level structure with per-instance transforms is rebuilt every frame from the motion-vector
  object data.
- The trace pass runs at half resolution (adjustable 0.25x-1x) and shoots cosine-weighted diffuse
  rays plus GGX VNDF specular rays (`Trace samples` path pairs per pixel). Sun visibility uses the
  smoothed ray traced sun shadow mask when it is enabled and falls back to `sunShadowSamples`
  jittered rays within `Sun angular radius` otherwise. Hits are shaded with the bindless material
  textures, and the previous use of the frame slot's indirect result feeds multi-bounce energy
  back in. Temporal history is stored per frame in flight, so reprojection uses the transform
  recorded when that slot last rendered rather than the immediately preceding frame.
- Fireflies are rejected against the accumulated moments (mean + 4 sigma) before the history
  clamp, the a-trous taps are clamped to the center variance, and the history accumulates up to 64
  frames (`Temporal alpha min`).
- **Materials**: glTF `alphaMode = MASK` and `KHR_materials_specular` are supported, so the Khronos
  `SpecularTest` grid shows the dielectric F0 variation in both the analytic specular and the ray
  traced reflections (`--model <SpecularTest.gltf>`).
- **Glass**: `alphaMode = BLEND` materials render in a sorted forward pass over the lit image.
  Physically based glass (`KHR_materials_ior`, `transmission`, `volume`, `dispersion`) keeps its
  surface in the G-buffer and resolves reflection/refraction through the ray traced specular pass
  with up to `Refraction bounces` dielectric bounces, Beer-Lambert `Volume absorption` and optional
  `Dispersion`; glass seen in reflections, GI and probes refracts consistently.
- **Ray traced reflections**: surfaces below `Reflection max roughness` trace `Reflection samples`
  Heitz GGX VNDF rays (height-correlated Smith weighting) at `Reflection trace scale` of the
  swapchain (default full resolution), shade the hits with the shared path tracer, accumulate
  temporally (with the same denoiser settings as GI), filter through the GI a-trous and bilaterally
  upsample to full resolution. The GI specular signal fades out where the reflection pass takes
  over, so the specular integral stays energy consistent. Controls: `Reflections`,
  `Reflection intensity`, `Reflection max roughness`, `Reflection distance`, `Reflection samples`,
  `Reflection trace scale`.
- **Punctual lights in GI**: point and spot lights are evaluated at ray hit points with the shared
  Cook-Torrance BRDF (`GI light count` caps them at `kMaxGiLights`) and one ray traced shadow ray
  per light, so lamps bleed their color into indirect lighting, probes and reflections consistently
  with the analytic lighting pass.
- **Volumetric clouds (Nubis)**: a Decima-style ray marched cloud layer fills the sky with
  stratus/cumulus/cumulonimbus/cirrus types. The Perlin-Worley 3D noise, detail and curl textures
  plus a procedural weather map are generated in-engine on the JobSystem at startup (no authored
  assets; ~4 s Debug, <1 s Release). The half-resolution trace (0.25x-1x) reads the G-buffer
  depth, applies curl distortion and height gradients per cloud type, light-marches toward the sun
  (cone sampling, dual-lobe HG, double Beer-Lambert and powder), temporally reprojects per frame
  and upsamples depth/distance-aware; god rays radially blur the sun-occlusion mask at full
  resolution with jittered bilinear taps so the streaks do not inherit the half-res cloud grid.
  Clouds composite over the sky in the lighting pass only; the terrain, objects and water receive
  sun-projected cloud shadows: `cloud_shadows.comp.slang` marches the same density model along the
  sun for a 1024^2 transmittance map (16 km extent centred on the camera, indexed by where the sun
  rays enter the layer bottom, snapped to whole texels) and the lighting pass multiplies the
  directional sun radiance by the bilinearly sampled value. The shadow march uses the base cloud
  shape (no detail erosion) and the nominal layer heights, so it does not fight the 15 m texel
  resolution; `Cloud shadows` and `Shadow strength` control it. Controls: `Clouds`, `Coverage`,
  `Cloud type`, `Density`, `Detail erosion`, `Coverage variation`, layer/altitude,
  `Wind speed`/`direction`, `Curl strength`, `Primary/Light steps`, `Cloud trace scale`,
  `Cloud temporal blend`, `God rays`, `Cloud shadows` and `Shadow strength`.
- **Emissive materials**: glTF `emissiveFactor` (scaled by `KHR_materials_emissive_strength`) and
  `emissiveTexture` are lit into the HDR image before tonemapping, in the transparent forward pass,
  and in ray traced hits (so emissive surfaces glow in GI and reflections).
- **Image based lighting**: the `Environment (IBL)` controls drive a parametric gradient sky that
  provides diffuse SH irradiance, prefiltered specular reflections (split-sum with a BRDF LUT), the
  visible sky background (with a sun disc) and the sky term of the GI/reflection/probe rays.
  A Radiance `.hdr` equirectangular map can replace the gradient (`HDR map` dropdown listing the
  maps found in `AssetLibrary/`, or `--env <path>`); the SH coefficients are re-projected from the
  image on load. Controls: `Image based lighting`, `Sky intensity`, `HDR map`,
  `Sky zenith`/`horizon`/`ground`, `Sun disc`. Without IBL the flat ambient term is used.
- **GI probes**: world space probes added from the `Probes` section (independent of the glTF objects)
  feed the irradiance probe pass. `gi_probes.comp.slang`
  traces `Probe rays` uniform-sphere rays per probe with the same hit shading as the path tracer,
  projects the result onto SH L1 and blends it with the previous frame (`Probe hysteresis`). The
  trace also records **depth statistics** per probe: the mean/variance of the hit distances and the
  fraction of committed hits that are backfaces. Probes whose backface fraction stays above 0.6 are
  flagged as embedded in geometry (`depth.z = 0`): the lighting pass skips them, the debug gizmos
  draw them red, and fills automatically remove them (the `Probe irradiance (live)` section shows
  the count and has a manual `Remove stuck probes` action). For valid probes the lighting pass
  applies a **Chebyshev visibility weight** from the depth mean/variance, so a probe on the far side
  of a wall contributes almost nothing to the surface (no light bleeding through geometry). The
  lighting pass blends the surrounding probes by inverse distance, and the per-pixel trace/denoiser
  is skipped while probes are active (`Use probes for GI`) so the indirect lighting is not counted
  twice. Place several probes around the scene for smooth indirect; they update every frame and
  reset their accumulation when moved. The `Probe irradiance (live)` section reads the GPU
  coefficients back on a timer (or on `Refresh probes`) and shows each probe's SH as a 32x16
  equirectangular irradiance thumbnail, plus the numeric `sh0..shZ` of the selected probe.
- **Subsurface scattering**: `KHR_materials_diffuse_transmission` materials (thin back-lit surfaces
  such as leaves) mix part of their diffuse lobe into a diffuse transmission BTDF. The lighting
  pass writes that back-lit term into a second offscreen attachment (the HDR lit image and the
  subsurface source are produced together), the `sss_blur.comp.slang` passes run a separable,
  depth-aware diffusion at half resolution with a **radius-parameterized LUT**
  (`BuildSubsurfaceLut`, 128x16: normalized tap distance x logarithmic scattering radius bucket,
  per-channel radii so red scatters furthest) and `composite.frag.slang` adds the blurred result to
  the lighting image before applying ACES tone mapping. The `Subsurface scattering` UI section
  controls the effect: enabled, scatter radius in pixels, strength, depth tolerance and blur
  iterations, plus `Off`/`Blurred SSS`/`Sharp source` debug views. The same terms are evaluated in
  the ray traced hit shading (`gi_shading.slang`), so GI, reflections and probes stay consistent.
  `Sandbox/Scenes/sss.scene.json` is a demo built around the Khronos `DiffuseTransmissionPlant`
  with a firefly light behind the leaves.
- **Debug views**: `Visualize cluster light counts` replaces the image with the cluster heatmap and
  `GI only view` (in the GI section) shows just the indirect signal: ambient SH/IBL diffuse, the
  traced diffuse signal (or probes) and the traced reflections, without direct lights or emissive.
  Both are driven by `SceneUniform::screenSize.z` (0 lit, 1 cluster heatmap, 2 GI only).
- A hand-rolled SVGF denoiser accumulates edge-aware temporally (depth, normal, luminance and
  hit-distance rejection, variance from the first two moments), then runs 4 iterations of a
  depth/normal/roughness-aware a-trous filter and a joint bilateral upsample back to full
  resolution. Diffuse and specular are denoised as separate signals.
- Storage textures stay in the `GENERAL` layout for their whole lifetime and are transitioned once
  at creation; each a-trous iteration owns its descriptor set because updating a set that is bound
  to a recording command buffer invalidates that command buffer.

The `GI & Lights` window exposes the GI controls: `Ray traced GI`, `GI only view`, `Trace scale`,
`GI intensity`,
`Max ray distance`, `Bounce feedback`, `Specular min roughness`, the temporal/edge-stop
parameters, `A-trous iterations`, `Sun shadow ray` and the punctual-light controls
(`Point/spot lights in GI`, `GI light count`, `GI light shadows`, `GI light shadow bias`). Devices
without ray tracing report `(ray tracing unavailable)` and render the clustered lights only. The
`Volumetrics` window hosts the environment controls and the `Volumetric clouds (Nubis)`
coverage/type/density, layer, wind/curl, step count, trace scale, temporal blend, god-ray and cloud
shadow controls.

In the sandbox, the `Scenes` window browses and loads the JSON scenes found in `Sandbox/Scenes`
(with a global transform scale). The `Objects & Physics` window lists the loaded objects and
lights:

- Selecting an object lets you edit its position, rotation (degrees, YXZ), model rotation and
  scale; the change is applied to the renderer immediately. The `Probes` section below the objects manages the
  world-space GI probes (`Add probe` places one in front of the camera, `Add grid` drops a 3x2x3
  grid, and the selected probe has position/radius/enabled controls); they are persisted in the
  scene JSON and bytecode. The fill controls place the GPU-budget of `kMaxGiProbes` probes without
  hand placement: `Fill scene` covers the whole loaded scene bounds while `Fill target` fills only
  the object selected in the `Fill target` combo (for example a Sponza interior), both using a
  Halton sequence with `Inset`, `Bottom` and `Top` sliders to shape the volume; `Maximize probes`
  fills the target with the GPU limit. Fills run the depth check afterwards and remove the probes
  that landed inside walls or props (the status line reports how many). The object editor also has
  a `Fill probes inside` shortcut. The `Probe irradiance (live)` section below the probe editor
  visualizes the GPU probe data.
- Selecting a light opens a `Type` dropdown (directional/point/spot) plus position, direction,
  color, `Strength`, range and cone controls.
- `Show light gizmos` draws wireframe markers for the lights in the viewport: range spheres for
  point lights, inner/outer cones and a direction line for spot lights, and an arrow plus ring for
  the sun. `Show probe gizmos` toggles the probe markers.

`Reload JSON -> bytecode` recompiles the source file, `Compile bytecode` writes the current
in-memory edits to `<exe>\scenes\<name>.mres`, and `Save JSON` dumps them back to
`<exe>\scenes\<name>.json`.

## Layout

- `Application/` - windowing, input, keybinds, camera, ImGui styles
- `Assets/` - asset loading (glTF/FBX via assimp, KTX2 planned)
- `Core/` - engine core (version, time) and the public `Core/Game/` game-module ABI, `GameRegistry`,
  project manifest and `DynamicLibrary` loader
- `Runtime/` - `mukki_runtime_lib` (`RuntimeHost` session/scheduler/render extraction/game-module
  loading), minimal HUD overlay, game audio helper and the thin `mukki_runtime` executable
- `Games/Flight/` - loadable `mukki_game_flight` module (components/systems/HUD/presentation),
  fighter tests, flight scene and project manifest; never linked into editor/runtime/tools
- `Editor` - the `mukki_editor` executable (built from `Sandbox/main.cpp` for now) hosts the scene
  browser/inspectors and loads game modules dynamically
- `Physics/` - Box3D rigid body world (single threaded, fixed-step accumulator)
- `Renderer/RHI/` - vendor-agnostic render hardware interface (device, command lists, resources)
- `Renderer/Vulkan/` - Vulkan backend implementation
- `Renderer/Debug/` - world-space debug line builder (light/probe gizmos)
- `Renderer/Deferred/` - deferred renderer (G-buffer, lighting, tonemapping)
- `Renderer/GlobalIllumination/` - ray traced GI settings, uniforms and the a-trous schedule
- `Renderer/Lighting/` - light types and the clustered light grid
- `Renderer/Shaders/` - Slang shaders compiled at build time
- `Renderer/BufferManager` - vertex/index/uniform buffer management
- `Scene/` - scene description, JSON authoring (nlohmann/json) and `MRES` bytecode
- `Tools/` - command line tools (`mukki_scene_compiler` with `--game`/`--project` component
  validation, `mukki_pcg_catalog`)
- `ThirdParty/` - submodules (glTF sample models, glTF sample assets)
- `overlay-ports/` - local vcpkg ports (box3d, kubazip)
- `Utilities/` - logging, asserts, future containers and allocators
- `Tests/` - GoogleTest unit tests
- `Sandbox/` - sandbox executable and `Scenes/demo.scene.json`

`Renderer/DX12/`, a render graph and KTX2 textures are planned.

## Proposed architecture

The ECS, engine/game separation, editor and runtime executables are described in
[ECS/readme.md](ECS/readme.md). Phases 0-5 are implemented: ECS core/cached queries/scheduler, engine
components + MRES v17, `SceneLoader`, CPU model bounds, `PhysicsSystem`, render extraction, the
fighter template in `Games/Flight/`, shared `mukki_core`/`mukki_engine` libraries, the dynamic
game-module ABI/loader, `mukki_runtime`/`RuntimeHost`, `mukki_editor`, and dynamic module loading in
`mukki_scene_compiler`. Full editor parity/PIE polish and sandbox retirement (Phase 6) and renderer
snapshot cleanup (Phase 7) remain.
