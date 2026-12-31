# ECS, game modules, editor and runtime

Status: **Phases 0-5 implemented** — the ECS core, cached queries, command buffers and deterministic
scheduler are joined by engine components, MRES v17 typed components, `SceneLoader`, CPU model
bounds, `PhysicsSystem`, `RenderExtractSystem` + `RendererSceneAdapter`, and the `Games/Flight/`
fighter-template systems. `mukki_core` and `mukki_engine` are shared libraries; `mukki_game_flight`
is a loadable shared module (`MreCreateGameModule` / `IGameModule`), and the generic `mukki_runtime`
and `mukki_editor` hosts load it dynamically through `RuntimeHost` without linking game code.
`mukki_scene_compiler --game/--project` validates game components through the same registry.
Phase 6 (full editor/PIE parity and sandbox retirement) is next. Review decisions are locked in:
game modules are loaded dynamically as shared libraries, engine libraries are shared, and the
flight demo is extended into a fighter-loop game template with enemy jets and a minimal HUD.

This document proposes an archetype/chunk ECS for gameplay simulation, followed by a split into
engine, game modules, a generic editor executable and a generic runtime executable. The migration is
staged so the existing sandbox, renderer, physics and tests keep working after every step.

---

## 1. Goals

- Make gameplay iteration fast and predictable by caching query/archetype/column views and the
  compiled system schedule instead of looking up components per entity every frame.
- Make the ECS world the authoritative simulation state. The renderer consumes a render snapshot;
  it does not own gameplay objects or expose gameplay handles.
- Keep gameplay code out of the engine: the engine knows nothing about planes, flights, enemies,
  weapons, crashes or game rules.
- Ship two generic executables that do not link any game module at build time:
  - `mukki_editor`: authoring, scene hierarchy/inspector, play-in-editor.
  - `mukki_runtime`: plays a project with a game module; no editor panels.
- Load game modules dynamically: `mukki_editor`, `mukki_runtime` and `mukki_scene_compiler` resolve
  a project's shared library at runtime (`LoadLibrary`/`dlopen`); rebuilding a game module never
  requires rebuilding an executable.
- Keep scenes authorable as JSON and compiled to little-endian `MRES` bytecode, now with
  engine and game components.
- Migrate the flight demo as the first real game module (`Games/Flight/`) and extend it into a
  minimal fighter-game template: enemy jets, player weapons, waves, a score, game over and restart.
  Prove flight parity first, then add the fighter loop.
- Keep the in-game runtime UI minimal: a compact HUD and a game-over/restart prompt, with no game
  menus or editor panels in the runtime.

## 2. What in the current code drives the design

The current structure is a good renderer demo, but gameplay and engine ownership are mixed:

- `mukki_engine` is one static library that contains the window/input layer, renderer, scene format,
  physics, UI layer and **`Application/PlaneController.*`**, which is flight game logic.
- `Sandbox/main.cpp` (~3,100 lines) combines the editor UI (scene browser, object/light/probe editors,
  GI/clouds/physics panels), scene loading/saving, physics synchronisation, flight gameplay, the
  chase camera and the flight HUD in one `Application` subclass.
- `DeferredRenderer` owns scene instances and exposes
  `UpdateSceneObjectTransform(objectIndex, transform)` and `GetSceneObjectFittedBounds(objectIndex)`.
  Object indices are therefore used as gameplay handles, and collision/physics collider fitting reads
  model bounds back from the renderer.
- `SceneDescription` is a fixed typed schema (`objects`, `lights`, `probes`, physics, animation,
  terrain, decorations, audio and scene-setting blocks, plus `playerPlane`). `SceneBinary` v16
  serialises exactly that schema; there is no place for game components.
- `PhysicsWorld` is already independent (Box3D, single-threaded, internal fixed-step accumulator),
  but the sandbox manually copies transforms and body handles between it, the scene description and
  the renderer.

Consequences for the plan:

1. Separate **simulation data** (ECS components) from **render data** (`RenderSnapshot`).
2. Remove renderer lookups from gameplay/physics; asset metadata supplies model bounds.
3. Give scenes a typed component registry so game modules can add their own data.
4. Split build targets before adding more games, otherwise every game pays for every other game and
   the editor.

## 3. Target architecture

```mermaid
flowchart LR
    Project["Project manifest"] --> Editor["mukki_editor<br/>edit world + panels + PIE"]
    Project --> Runtime["mukki_runtime<br/>RuntimeHost"]
    Module["Game module (shared library)<br/>mukki_game_flight"] -. "loaded at runtime" .-> Editor
    Module -. "loaded at runtime" .-> Runtime

    Editor --> EditWorld["ECS World (edit)"]
    Editor -->|"snapshot, play"| Runtime
    Runtime --> World["ECS World (simulation)"]

    World --> Schedule["Cached system schedule"]
    Schedule --> Physics["PhysicsSystem<br/>PhysicsWorld (Box3D)"]
    Schedule --> Extract["RenderExtractSystem"]
    Extract --> Snapshot["RenderSnapshot<br/>instances · lights · probes · settings"]
    Snapshot --> Renderer["DeferredRenderer"]

    Json["Scene JSON"] --> Compiler["mukki_scene_compiler"] --> Binary["MRES v17"] --> Loader["SceneLoader"]
    Loader --> World
    Loader --> EditWorld
```

### 3.1 Ownership

- **ECS World** is authoritative for entities and gameplay state.
- **Game module** owns game components, game systems, the minimal game HUD, game-specific input
  bindings, serializers for its components and its scenes. `Games/Flight/` is the only place that
  knows what an aircraft, an enemy jet, a weapon or a wave is.
- **Engine** owns ECS, scene schema/format, asset metadata, physics, rendering, window/input,
  application services and the game-module ABI. It has no flight/gameplay code.
- **RuntimeHost** (library used by both executables) owns the device, renderer, `World`, schedule,
  physics step, render extraction and game-module loading. `mukki_runtime` is a thin `main`;
  `mukki_editor` wraps the same host with editing panels and play-in-editor (PIE).
- **Renderer** owns GPU resources and model/GPU caches. It consumes a `RenderSnapshot` and only
  reports render statistics. It has no ECS includes and never calls back into gameplay.

### 3.2 Engine / game boundary

Game modules are **dynamically loaded shared libraries** (`.dll`/`.so`). `mukki_editor`,
`mukki_runtime` and `mukki_scene_compiler` have no compile-time or link-time dependency on a game
module; each resolves the project's module path at runtime so one editor/runtime pair can open any
project. The module exports one C entry point; no STL containers cross the C boundary:

```cpp
// Engine-owned public header (Core/Game/GameModule.h)
extern "C" MRE_GAME_API mukki::IGameModule* MreCreateGameModule(std::uint32_t engineAbiVersion);

class IGameModule
{
public:
    virtual ~IGameModule() = default;
    virtual GameModuleInfo GetInfo() const = 0;

    // Called once per host: register component traits/serializers, system factories,
    // default input bindings and the minimal game-HUD hook.
    virtual void Register(GameRegistry& registry) = 0;

    // Per-world hook. PIE and the standalone runtime can own different worlds at the same time.
    virtual void OnWorldCreated(World& world, const SceneLoadContext& context) = 0;

    // Optional game UI (HUD + game-over/restart prompt). Invoked by the runtime host,
    // not by game systems, so gameplay code stays independent of the UI backend.
    virtual void DrawGameUi(GameUiFrame& frame, const World& world) const = 0;
};
```

- The host checks `engineAbiVersion`, loads the library with `LoadLibrary`/`dlopen` behind a small
  `DynamicLibrary` wrapper, resolves `MreCreateGameModule`, creates one module instance and calls
  `Register` once. The library stays loaded until all worlds using it are destroyed, then unloads at
  host shutdown (no hot reload).
- `mukki_scene_compiler` uses the same dynamic loading path when passed `--game <module>` or a
  project manifest, so validating game components never links the game into the tool.
- Systems are registered as descriptors/factories, not global singletons, so each `World` gets its
  own system instances with queries bound to that world.
- Game modules are expected to include only the public game API (`ECS/`, `Scene/`, game DTOs and
  math), never `Renderer/Vulkan`, `Renderer/Deferred`, `Editor/` or backend headers. A CI include
  check enforces this.
- Gameplay systems receive input as a read-only snapshot and do not draw UI. `DrawGameUi` is the
  only game UI entry point and is called only by the runtime host (standalone runtime or PIE), with
  a narrow UI-frame interface so the module does not include ImGui or backend headers.
- **Shared libraries (confirmed):** `mukki_core` (ECS/Scene/Physics) and `mukki_engine`
  (renderer/application) are shared libraries with explicit export macros. Host, tools and game
  modules share one copy of the ECS registry, allocator and scene services; linking `mukki_core`
  statically into both host and module would duplicate registries and is not supported.

A project manifest ties a module to content:

```json
{
  "name": "Flight Fighter",
  "gameModule": "mukki_game_flight",
  "defaultScene": "Scenes/flight.scene.mres",
  "assetRoots": ["../../AssetLibrary"]
}
```

`gameModule` is resolved relative to the manifest or next to the executable (platform prefix/suffix
applied, e.g. `mukki_game_flight.dll`). A `--game <path>` CLI override may be added for tools/tests.

CLI shape:

```powershell
# Editor: open project, edit scenes, Play/Stop runs PIE.
.\build\windows-debug\Debug\mukki_editor.exe Games\Flight\flight.project.json

# Runtime: standalone play, smoke tests, optional scene override.
.\build\windows-debug\Debug\mukki_runtime.exe --project Games\Flight\flight.project.json --frames 240
.\build\windows-debug\Debug\mukki_runtime.exe --project Games\Flight\flight.project.json --scene Games\Flight\Scenes\flight.scene.mres
```

The editor may open a project without its game module for engine-only components, but it must not
decode or re-save scenes containing unknown game components. It reports the missing component and
module instead.

### 3.3 Build targets

| Target | Type | Responsibility |
| --- | --- | --- |
| `mukki_ecs` | static (header-heavy) | ECS storage, queries, commands, component registry interfaces, scheduler |
| `mukki_core` | shared | utilities, core, ECS, scene schema/MRES, CPU assets/model bounds, physics, game API, `RenderSnapshot` DTOs |
| `mukki_engine` | shared | window/input, RHI/Vulkan, deferred renderer, ImGui layer, application framework |
| `mukki_runtime_lib` | static | `RuntimeHost`, scene loading into a world, render extraction, game-module loading, PIE sessions |
| `mukki_runtime` | executable | thin entry point over `mukki_runtime_lib`; no `Editor/` sources and no linked game module |
| `mukki_editor` | executable | editor shell, hierarchy/inspector, asset/scene browser, PIE, save/compile; no linked game module |
| `mukki_game_flight` | loadable game module (shared) | fighter-template components/systems/minimal HUD, flight scene data, game tests |
| `mukki_scene_compiler` | executable | JSON + component registry -> MRES v17; loads `--game` modules dynamically |
| `mukki_tests` / game tests | executable | engine/ECS tests plus per-game tests (game tests load or link the module separately) |

`mukki_editor` and `mukki_runtime` must not appear in any target link interface of `mukki_game_*`,
and `mukki_game_*` must not appear in their link libraries. A CMake helper `mukki_add_game_module()`
builds the shared module and, where requested, copies it next to the runtime/editor for development;
the binaries still locate it at runtime through the project manifest.

CMake options become `MRE_BUILD_EDITOR`, `MRE_BUILD_RUNTIME`, `MRE_BUILD_GAMES`,
`MRE_BUILD_TESTS`; `MRE_BUILD_SANDBOX` stays as a temporary compatibility option and is removed
when the editor reaches parity.

## 4. ECS design

The ECS is written in-house (`ECS/`, namespace `mukki`, C++20, standard containers, engine asserts).
EnTT is not added: the engine needs deterministic storage identities, stable component IDs across
game modules/scene binaries, and a scheduler tied to `JobSystem` and `PhysicsWorld`.

### 4.1 Entities and components

- `Entity` is a 64-bit handle: 32-bit slot index plus 32-bit generation. `kInvalidEntity` is zero.
  - `World::IsAlive` validates slot bounds and generation.
  - Destroying increments the slot generation and pushes the slot onto a free list; stale handles
    are rejected in debug and release.
  - No pointers or references to components are stored across frames or across structural changes.
  - Scene files use scene-local IDs; `SceneLoader` remaps them to runtime `Entity` handles.
    Runtime generations are never serialised.
- Components are plain data/movable values, preferably small and cache-friendly. They must not own
  GPU handles or renderer objects. Example engine components: `LocalTransform`, `WorldTransform`,
  `Name`, `Parent`, `MeshRenderer`, `Light`, `GiProbe`, `RigidBody`, `Collider`. Example game
  components: `Aircraft`, `PlayerControlled` (tag), `FlightInputState`, `CrashState`.
- **Stable component IDs:** every component type has `ComponentTraits<T>` providing a namespaced
  name, schema version and serialization hooks. `ComponentId` is a 64-bit hash of that registered
  name, not `typeid`, a pointer, or registration order. Host, game module and scene compiler
  therefore agree on IDs without sharing a static registry. `ComponentRegistry` maps `ComponentId`
  to size/alignment/move/destroy/serializer metadata and asserts duplicate hashes and missing
  registrations.
- Register component traits for every type used by a world: engine components during engine
  initialisation, game components in `IGameModule::Register`.

### 4.2 Archetype/chunk storage

- An **archetype** is the sorted set of component IDs on an entity. All entities with the same
  component set live in the same archetype.
- An archetype owns **chunks** (target about 16 KiB). A chunk contains:
  - the entity handles for its rows;
  - one contiguous, aligned column per component, with capacity derived from the 16 KiB budget;
  - `count` and `capacity`.
- Outer loops walk chunks, inner loops walk typed component spans. There is no per-entity hash
  lookup, map lookup or pointer chasing during iteration.
- The world keeps an entity location table (`archetype`, `chunk`, `row`) and a free list with
  generations. Destroy and component add/remove use swap-remove inside the chunk; adding/removing
  components moves the entity's data into the destination archetype's chunk.
- Archetype add/remove transition edges (signature -> destination archetype) can be cached later as
  a pure optimisation; they are not required for correctness.

### 4.3 Cached access — the performance core

"What is cached" is explicit:

1. **System query plans** — systems own/cache queries created at registration
   (`Query<Read<Velocity>, Write<LocalTransform>>`), not rebuilt per frame.
2. **Archetype match lists** — `QueryCache` maps an included/excluded component signature to the
   list of matching archetypes. The list is rebuilt only when the archetype set changes (a new
   component combination or an archetype becoming empty and being removed), not when entities are
   added/removed, not per frame.
3. **Chunk column views** — for a matching archetype, column sizes/offsets and cached views are
   computed when the archetype is built. Iteration gets `std::span<const T>` / `std::span<T>` plus
   the entity span and count directly; no component ID lookups occur in the inner loop.
4. **Compiled system schedule** — system order, phases and access declarations are compiled once on
   registration/changes; the frame loop walks a cached list. No graph rebuild or query construction
   runs per frame.
5. **Structural versioning** — the world increments a structural version when entity locations,
   chunk lists or archetypes change. Each query iteration checks the version once at the start and
   refreshes its chunk snapshot if needed. Chunks themselves are stable allocations; caches store
   chunk references/indices, not raw pointers that reallocation could invalidate.

Sketch of a system using a cached query (API shape, not final headers):

```cpp
struct MovementSystem final : ISystem
{
    // Bound to one World, created once when the world's systems are instantiated.
    Query<Read<Velocity>, Write<LocalTransform>> query;

    void Describe(SystemDesc& desc) const override
    {
        desc.phase = SystemPhase::Update;
        desc.Reads<Velocity>();
        desc.Writes<LocalTransform>();
    }

    void Execute(FrameContext& frame) override
    {
        for (auto chunk : query.Each(frame.world))
        {
            const auto velocities = chunk.Read<Velocity>();          // std::span<const Velocity>
            auto transforms = chunk.Write<LocalTransform>();         // std::span<LocalTransform>
            for (std::size_t i = 0; i < chunk.Count(); ++i)
            {
                transforms[i].position += velocities[i].value * frame.deltaTime;
            }
        }
    }
};
```

Single-entity access (`World::Get<T>`, `Has<T>`, `Set<T>`) stays available for sparse logic but is
not used for bulk loops.

### 4.4 Structural changes and safety

- Queries and iteration are read-only with respect to structure. `Create`, `Destroy`, `Add<T>`,
  `Remove<T>` and `Emplace<T>` are allowed directly outside iteration.
- Inside iteration, structural changes go through a per-system `CommandBuffer`, played back at a
  defined sync point after the system/phase. Command records are compact typed/erased inline
  writes, not one heap allocation per command. Playback order is deterministic (registration order
  within a phase).
- Debug and release asserts enforce: valid live entity, component registered, duplicate add,
  no structural mutation while an iterator is active, no use of a stale cached query.
- Commands that need to refer to a newly spawned entity use a deferred-entity token resolved during
  playback, or spawn in a later pass. No command may observe a half-applied structural change.
- **Change detection** is deliberately deferred. When needed, mutable chunk access marks a chunk
  dirty for the current world tick; `Changed<T>` filters chunks. This lets render extraction skip
  unchanged transforms/lights later. It is not part of the first ECS milestone.

### 4.5 System scheduler

Phases give a stable frame shape without needing a full dependency graph for every pair of systems:

```
Input -> FixedUpdate (reserved) -> Update -> LateUpdate -> RenderExtract -> Cleanup
```

- Each system declares its phase, components read/written, non-component resources used
  (`Time`, `InputSnapshot`, `PhysicsWorld`, `RenderSnapshot`, ...) and whether it records
  structural commands.
- Within a phase, execution order is registration order, with optional `Before`/`After` constraints.
  `Scheduler::Build()` validates cycles and conflicting access and compiles the cached execution
  plan; registration changes rebuild it, frame execution does not.
- First implementation runs systems sequentially on the main thread and is deterministic. The access
  metadata is collected from day one so later work can run **batches of systems with disjoint write
  sets on `JobSystem`**, each with its own `CommandBuffer`, merged in system order. Parallel query
  chunk iteration is a separate later optimisation. Both wait for single-threaded correctness and
  profiling evidence.
- Each system execution is a Tracy CPU zone named after the system.
- **Physics initial behaviour is unchanged:** `PhysicsSystem` calls the existing
  `PhysicsWorld::Step(frameDeltaTime)` inside `Update` (preserving the Box3D fixed-step accumulator)
  and then synchronises dynamic body transforms into `WorldTransform`/`LocalTransform`.
  `FixedUpdate` is reserved for a later refactor; do not duplicate the accumulator now.
- Profiling helpers and `MRE_ASSERT` follow existing `Utilities/Profiling.h` and
  `Utilities/Assert.h` conventions.

## 5. Scene data, serialisation and the editor

### 5.1 Persistent versus runtime components

| Layer | Components | Serialised |
| --- | --- | --- |
| Engine persistent | `Name`, `Parent`, `LocalTransform`, `MeshRenderer`, `Light`, `GiProbe`, `RigidBody`, `Collider`, world settings (environment, clouds) | yes |
| Flight persistent | `Aircraft` (settings, start pose), `PlayerControlled`, `RespawnPoint` | yes |
| Engine runtime | `WorldTransform`, physics body handle, cached model bounds, render instance ID | no |
| Flight runtime | `FlightInputState`, stick state, `CrashState` (timer, attempts), camera state | no |

Components declare whether they are persistent and which serializer version they use. The editor
serialises only persistent components; runtime-only data is rebuilt on load. Gameplay tuning values
that the UI exposes (flight rates, throttle, etc.) live in persistent components.

### 5.2 MRES v17 (implemented)

- Keep JSON as the authoring source and `MRES` as the runtime format.
- MRES **v17** is additive: it keeps the existing v16 fixed scene blocks (objects, lights, probes,
  physics, terrain, animation, decorations, audio, water, ...) and appends a component-name table
  plus per-object records containing typed component payloads with schema version and JSON payload.
  Authored components live under an object's `"components"` JSON block and are loaded/saved through
  `SceneComponentRegistry` codecs; unknown names or schema-version mismatches fail in `SceneLoader`.
- Keep decoding v4-v16 through the existing `SceneDescription` adapter, which is then lowered
  into engine components (`MeshRenderer`, `Light`, `GiProbe`, `RigidBody`, `LocalTransform`, ...).
  All existing scene tests remain valid; new tests cover v17 round-trips and v4-v16 compatibility.
- JSON authoring keeps the current readable fields for engine components (objects with
  `model`, `position`, `physics`, lights, probes, environment/clouds). Game components are authored
  under the object's optional `components` block, e.g.
  `"components": { "Flight.Aircraft": { "maxSpeed": 280.0, ... } }`.
- `mukki_scene_compiler` needs the component registry. For engine-only scenes it runs as today;
  for game components it takes `--game <module>` (or a project manifest) and loads the module's
  registry before validating/writing. Unknown components are a compile error naming the component.
- Runtime load fails clearly if binary data references an unregistered component, naming the
  component and the required game module. The editor will not overwrite such a scene JSON without
  the module loaded.
- `playerPlane` and other game-only root fields are not added to the engine schema. During migration
  the flight module's `OnWorldCreated` maps legacy `playerPlane` to its components; new scenes author
  the component directly.

### 5.3 Editor versus runtime

- **Editor** (`Editor/`): project open, scene browser, hierarchy, component inspector (generic
  serializers + optional drawers registered by the owning layer), lights/probes/physics/render
  settings panels, transform gizmos/camera, save JSON, compile MRES. It uses a separate **edit
  world** and never runs gameplay systems on it.
- **Play-in-editor**: serialise a snapshot of the edit world to an in-memory MRES image, create a
  new simulation `World` and `RuntimeHost` session, run the game module's systems, render through
  the same renderer, draw the same minimal game HUD, and discard the session on Stop. The edit world
  is untouched, so stopping restores authored state.
- **Runtime** (`Runtime/`): load manifest, module, compiled scene; run schedule, physics,
  render extraction and the game's minimal UI; support `--scene` and `--frames` for smoke tests. It
  contains no editor panels, hierarchy/inspector or scene saving code.
- **Game UI is minimal (confirmed):** the runtime/PIE HUD is limited to player health, score,
  wave/enemy count, a small crosshair if needed, and a game-over line with the restart key. No game
  menus, settings screens, pause menus or radar in the template. Editor panels for flight/weapon
  tuning remain in the editor's inspector, not in the runtime.
- Engine component drawers live in `Editor/`; the game's HUD is drawn through `DrawGameUi`.
  `mukki_ecs` and `mukki_core` stay UI-agnostic.

## 6. Renderer, physics and asset boundary

### 6.1 Render snapshot

Add engine-owned `RenderSnapshot` DTOs (no ECS types) under the public scene/game API:

- mesh instances keyed by a stable `RenderObjectId`, with model asset reference, world transform,
  visibility and material overrides;
- lights, GI probes, debug lines and render settings (environment, clouds, ground extent, ...);
- scene revision counters/sections so the renderer can update only changed instances.

`RenderExtractSystem` reads ECS components and fills the snapshot each frame or when relevant data
dirty. `DeferredRenderer` gets a `SyncScene(const RenderSnapshot&)` entry point and owns GPU-side
instance/light buffers by `RenderObjectId`. Renderer-side model loading, meshlets, BLAS and material
textures stay in the renderer.

**Migration bridge:** until `SyncScene` exists, a `RendererSceneAdapter` keeps the old
`LoadScene`/`UpdateSceneObjectTransform`/`SetLights`/`SetGiProbes` calls and maps `RenderObjectId`
to the renderer's current object index. This lets gameplay move to ECS before the renderer scene API
is rewritten, without leaking indices into components or systems.

### 6.2 Model bounds move out of the renderer

`GetSceneObjectFittedBounds` currently makes collision and collider fitting depend on renderer
state. Add a CPU-side `ModelAssetInfo`/bounds cache in the asset layer (loaded from the same glTF
metadata the renderer uses) and have `Collider`/physics systems read bounds from it. Renderer bounds
queries are removed from gameplay; the renderer adapter may still share the metadata.

### 6.3 Physics

- `PhysicsSystem` owns `PhysicsWorld`; `RigidBody`/`Collider` components hold authored parameters and
  a runtime-only body handle.
- Large structural changes (create/destroy/replace colliders) are applied at a physics sync point,
  after commands are played back, so iteration never mutates Box3D mid-query. Existing behaviour is
  preserved: step once per frame with Box3D's accumulator, then post-step transform sync, no render
  interpolation.
- The runtime-only ground collider and gizmo debug lines become engine components/resources rather
  than fields in a single application class.

## 7. Flight demo -> fighter template and migration map

The flight demo becomes the `Games/Flight/` module (`mukki_game_flight`) and is extended into a
**basic sky-only fighter-game template** using the F-16 model from `AssetLibrary/airplanes/scene.gltf`
for the player and enemy jets. It keeps the camera, controls and arcade flight model as the base
flight layer, hides the ground plane and drops the city/building collision, then adds enemy jets and
a small complete game loop. Work happens in two steps so flight parity is protected: **7a** port
existing flight behaviour to ECS, **7b** add the fighter loop.

### 7a. Flight parity systems

`FlightInputSystem`, `FlightControlSystem` (shared by player and enemy aircraft), `FlightCollisionSystem`,
`FlightRespawnSystem`, `ChaseCameraSystem`, `FlightHud`, plus engine `PhysicsSystem`,
transform/world-transform propagation and `RenderExtractSystem`.

The flight demo must match the current behaviour before the old path is deleted: mouse/keys, throttle,
auto-level, crash into buildings/ground/12 km boundary, 1.6 s respawn, attempt counter, `R` reset, `F`
toggle, chase camera, handling sliders and dynamic bodies under Box3D.

### 7b. Fighter template loop

The template is deliberately small and uses existing assets:

- **Round start:** the scene loads with the player jet and starts in `Playing` at wave 1, score 0 and
  full health. Tuning (initial health, max enemies, enemy fire rate, projectile speed/damage, etc.)
  lives in a persistent `FighterSettings` component so it is inspectable in the editor.
- **Enemies:** each wave spawns enemy jets on a ring or air points around the player inside the 12 km
  boundary. They reuse the same low-poly jet model (`Aircraft` + `EnemyJet` + `EnemyAi` + `Weapon` +
  `Health`); enemy jets are gameplay entities, not new asset types. Wave `N` spawns
  `min(2 + N, 8)` enemies for the template.
- **Enemy AI:** `EnemyAiSystem` computes a `FlightInput` for its aircraft (pursue/steer toward the
  player, throttle toward a preferred range, bank into the turn) and fires when the player is in a
  forward firing cone, within weapon range and off cooldown. AI uses the same
  `FlightControlSystem` as the player; no pathfinding, formations, missiles or advanced tactics.
- **Player weapons:** fire input is `Space` or left mouse button. `WeaponSystem` respects a fire
  cooldown and spawns a `Projectile` entity through the command buffer, with owner/faction, velocity,
  damage and lifetime. Projectiles are tested as moving spheres/segments against aircraft bounds and
  expire on hit, lifetime end or leaving the airspace. For the template they are rendered as short
  tracer lines in the engine's debug-line part of the render snapshot (no new mesh asset required).
- **Damage and score:** projectile hits reduce `Health`; an enemy reduced to zero is destroyed and
  scores a point for the player. Player projectiles do not damage the player, and enemy projectiles
  do not damage enemies. World collisions keep the existing crash/respawn behaviour (freeze, 1.6 s
  respawn, attempt counter); an enemy hitting the world is removed.
- **Waves:** when no `EnemyJet` entities remain, `WaveSpawnerSystem` waits a short configured delay
  and starts the next wave with one more enemy (up to the cap). There is no campaign or boss.
- **Game over and restart:** player `Health` reaching zero enters `GameOver`: weapon/AI systems stop
  acting, and the HUD shows the final score and `Press R to restart`. `R` restarts the round in place
  (destroy enemies/projectiles, reset player pose, health, throttle, camera, score and wave, start
  wave 1) without reloading the scene or GPU assets. While playing, `R` keeps its current meaning of
  resetting/respawning the player; `F` keeps flight/free-camera toggle.
- **Minimal UI (confirmed):** the game's `DrawGameUi` hook draws only a compact HUD (health, score,
  wave, enemies remaining), a small crosshair, and the game-over/restart line. No menus, pause screen,
  radar/minimap, loadout or options UI in the runtime; tuning stays in the editor inspector.

Suggested game components:

| Component | Lifetime | Purpose |
| --- | --- | --- |
| `Aircraft` | persistent on player / runtime on enemies | Shared flight state, settings, throttle, speed, input |
| `PlayerControlled` | persistent | Marks the player aircraft and identifies the HUD target |
| `FighterSettings` | persistent | Round/wave/enemy/weapon tuning for the template |
| `EnemyJet` + `EnemyAi` | runtime | Enemy tag and AI steering/fire state (target, cooldown, range) |
| `Weapon` | persistent/runtime | Fire interval, cooldown, projectile speed, damage, muzzle offset |
| `Health` | persistent initial / runtime value | Current/max health for player and enemies |
| `Projectile` | runtime | Owner, faction, velocity, lifetime, damage |
| `CrashState` | runtime | Crash/respawn timer and attempt handling |
| `RoundState`, `WaveState`, `ScoreState`, `HudState` | runtime resources/components | Playing/GameOver, current wave and spawn delay, score, HUD values |

Suggested systems and frame flow: `PlayerInputSystem` and `EnemyAiSystem` produce flight/fire
intents; `FlightControlSystem` integrates aircraft; `WeaponSystem` and `ProjectileSystem` handle
firing and tracers/hits; `DamageSystem` applies hits; `FlightCollisionSystem` handles world crashes;
`FlightRespawnSystem`, `WaveSpawnerSystem`, `GameFlowSystem` and `ScoreSystem` update round state;
`ChaseCameraSystem` updates the camera; `RenderExtractSystem` emits aircraft, enemies, tracers and
HUD-relevant state. Structural changes (spawning enemies/projectiles, destroying entities) go through
command buffers at system/phase boundaries.

Template tests to add under `Games/Flight/Tests/`:

- player and enemy aircraft share flight integration and preserve the old controller test vectors;
- AI produces valid steering and fires only inside cone/range/cooldown;
- fire cooldown spawns at most one projectile per interval; projectile hit applies damage and expires;
- enemy death increments score and removes the entity; clearing a wave advances wave and spawn count;
- player health zero enters `GameOver`, stops combat, and `R` restart leaves no stale enemy/projectile
  entities, render instances or physics bodies;
- minimal HUD state reflects health/score/wave/enemy count/game over.

### 7c. Migration map

| Current code | Target |
| --- | --- |
| `Application/PlaneController.*`, `Tests/test_plane_controller.cpp` | `Games/Flight/` flight integration used by `FlightControlSystem`; parity tests move with it and no longer compile into the engine |
| `SandboxApp::m_plane`, `m_planeStartPosition/Rotation`, `m_crashed`, `m_crashTimer`, `m_crashCount` | `Aircraft` + `PlayerControlled` + `CrashState` on the player entity; enemy aircraft use the same `Aircraft` component |
| `UpdateFlight`, input stick code | `PlayerInputSystem` + `FlightControlSystem`; fire input becomes a weapon intent; existing integration math and test vectors move with it |
| `SyncPlaneObject`, `m_planeObjectIndex` | `LocalTransform` write by flight system, then `RenderExtractSystem`; no renderer index; enemy transforms use the same path |
| `CacheCollisionBounds`, `CheckPlaneCrash` | collision queries over static `Collider` components using asset bounds and the floor; aircraft collisions handled by `FlightCollisionSystem`/`FlightRespawnSystem` |
| `UpdateChaseCamera`, camera fields | `ChaseCameraSystem` writing the engine camera resource; engine camera controller remains for editor/free-camera mode |
| `PrepareFlight`, legacy `playerPlane` lookup | flight module `OnWorldCreated` migration hook; new scenes author `Aircraft`/`PlayerControlled` directly and `FighterSettings` starts the fighter round |
| `DrawFlightWindow` | `DrawGameUi`: compact HUD + game-over/restart line only |
| `DrawObjectsPhysicsWindow`, scene/probe/light/GI/cloud panels | `Editor/` (reusing existing ImGui code where practical) |
| `LoadSceneFromJson`, `SaveSceneJson`, `CompileSceneBinary` | `RuntimeHost`/editor scene services using `SceneLoader` and `ComponentRegistry`; save/compile no longer lives in one `SandboxApp` |
| `Sandbox/Scenes/flight.scene.json` | `Games/Flight/Scenes/flight.scene.json`: sky-only F-16 player jet becomes the fighter-template scene; generic renderer sample scenes stay engine-only samples |
| (new gameplay) | `Games/Flight/`: enemy jets, `EnemyAiSystem`, weapons/projectiles, waves, score, game-over/restart, minimal HUD and fighter tests |

No new external assets are required for the template: enemy jets reuse the airplane model, and
tracers use the existing debug-line rendering path through `RenderSnapshot`.

## 8. Implementation phases

Each phase is a separate branch/PR, built and tested before the next one starts (follows the
repository rule for core/engine changes). No step requires a flag day; old tests and demos stay
green while adapters exist.

### Phase 0 — Review and guardrails

- Confirm the remaining **Proposed** defaults in section 10; the **Confirmed** rows (dynamic game
  modules, shared engine libraries, minimal in-game UI, fighter-template scope) are locked.
- Add the `ECS/` target skeleton, test target wiring and the include-boundary check.
- Exit: plan accepted; build/test commands unchanged.

### Phase 1 — ECS core and cached queries (implemented)

Deliverables:

- `ECS/` entity handles, component traits/registry, archetype/chunk storage, world operations,
  cached queries (`Read`/`Write`/`With`/`Without`), command buffer.
- `Tests/test_ecs.cpp` covering entity lifecycle/generations, add/remove/move across archetypes,
  chunk boundaries, query include/exclude matching, cached match-list refresh when a new archetype
  appears, deferred command ordering, duplicate/stale-handle assertions.
- A benchmark target (`mukki_ecs_bench` or benchmark mode in tests) that measures create/destroy,
  add/remove, cold vs warm query iteration and per-entity ns for representative component sizes.
  Record results after running them; do not set unmeasured targets in advance.

Exit: ECS tests pass Debug and Release; benchmark shows bulk iteration runs over contiguous spans
and query match lists are not rebuilt on ordinary spawns/destroys; sandbox is untouched.

### Phase 2 — Scheduler and world loop (implemented)

Deliverables:

- System base/descriptor, phases, read/write/resource access declarations, `Before`/`After`,
  schedule validation and cached execution plan, `FrameContext`, per-system command buffers.
- Tests for deterministic order, cycle/conflict detection, structural mutation assertions and
  query reuse across frames.
- Tracy zones per system.

Exit: a world with test systems runs deterministically; changing registrations rebuilds the plan,
steady-state frames do not; conflicts fail fast in tests/debug.

### Phase 3 - Engine components, scenes and extraction bridge (implemented)

Deliverables:

- Engine component types and registry serializers; `SceneLoader` builds a `World` from MRES.
- MRES v17 encode/decode with component-table and entity records; v4-v16 adapter; JSON `components`
  authoring; scene compiler `--game` support.
- `ModelAssetInfo` bounds service; `PhysicsSystem`; `RenderExtractSystem` plus the
  `RendererSceneAdapter`.
- Tests: component serialization round-trip, v4-v16 compatibility, unknown-component errors, scene
  load into a world, physics body sync, render snapshot contents.

Exit: existing demo/sss/bistro/sponza scenes load through the ECS path and render identically via the
adapter; existing physics tests and scene binary tests pass; `mukki_scene_compiler` still writes
readable MRES.

### Phase 4 - Move flight gameplay and build the fighter template on ECS (still in Sandbox host) (implemented)

Deliverables:

- **7a parity:** `Games/Flight/` library with flight components/systems, module registration
  (invoked directly by the sandbox during this phase only), migrated `PlaneController` logic/tests
  and the flight HUD hook.
- **7b fighter loop:** enemy-jet spawning and `EnemyAiSystem`, player/enemy `Weapon` +
  `Projectile` entities and tracers, damage/health, waves, score, game-over/restart, minimal HUD
  state, `FighterSettings` tuning and fighter template tests.
- `SandboxApp` creates a world, registers engine + flight systems and drives it; UI reads/writes
  components through a temporary adapter where needed.
- Flight and enemy collision/physics no longer call `DeferredRenderer::GetSceneObjectFittedBounds`.

Exit: the 7a flight parity checklist and 7b fighter-template checklist in section 7 pass in the
sandbox; `--frames` smoke test passes; no flight/fighter simulation state remains outside
components/systems; `PlaneController` is no longer in the engine sources.

### Phase 5 — Runtime executable and dynamic game-module boundary (implemented)

Deliverables:

- Split `mukki_core` / `mukki_engine` into shared libraries with export macros.
- `GameModule` ABI, `DynamicLibrary` (`LoadLibrary`/`dlopen`), manifest path resolution, ABI/version
  validation and registry plumbing; `mukki_editor`, `mukki_runtime` and `mukki_scene_compiler` load
  modules dynamically and do not link any `mukki_game_*` target.
- `mukki_runtime_lib` (`RuntimeHost`, project manifest, scene loading, render extraction, dynamic
  module loading, minimal-HUD host) and thin `mukki_runtime` executable.
- `mukki_game_flight` as a loadable shared module; project manifest and CLI; game tests load the
  module through the same boundary (or link it as a separate test dependency).
- `mukki_scene_compiler --game <module>` dynamically loads the module's component registry.
- Keep `mukki_sandbox` as a transitional host.

Exit: `mukki_runtime --project Games\Flight\flight.project.json --frames N` runs the fighter
template and a generic engine-only sample scene; replacing `mukki_game_flight.dll`/`.so` requires no
runtime/editor/tool rebuild; link inspection shows the runtime, editor and compiler have no link
dependency on any game module; the engine libraries contain no flight/fighter symbols or headers.

### Phase 6 — Editor executable, PIE and sandbox retirement

Deliverables:

- `mukki_editor` built from the sandbox panels split into reusable editor panels, plus dynamically
  loaded game-module drawers and the minimal game HUD during PIE; project open; scene
  browser/compile/save through the registry; Play/Stop PIE using `RuntimeHost` and an in-memory
  MRES snapshot.
- Remove `Application/PlaneController.*` from engine, delete `Sandbox/main.cpp` (and sandbox target)
  after parity; update readme, AGENTS and CI commands.
- Move flight/fighter scene(s) to `Games/Flight/Scenes`; document generic sample scenes as
  engine-only content and their asset roots.

Exit: editor opens projects/scenes, edits and saves engine + flight/fighter components, reloads
them, PIE runs/stops the fighter loop cleanly with the minimal HUD, and `mukki_runtime` remains free
of `Editor/` sources and panels. Neither executable links a game module. Full test suite and runtime
smoke tests pass.

### Phase 7 — Renderer snapshot cleanup and later performance work

Deliverables:

- `DeferredRenderer::SyncScene(const RenderSnapshot&)` with stable `RenderObjectId` instances;
  remove the adapter path and legacy renderer-owned `SceneDescription` loading from runtime.
- Optional, profiling-driven: change detection/dirty extraction, parallel disjoint system batches
  on `JobSystem`, parallel query chunk iteration, archetype transition edges, spatial index for
  static colliders.
- Update benchmarks with measured numbers and add a runtime frame breakdown (simulation vs
  extraction vs render submission).

Exit: renderer has no knowledge of ECS or gameplay; same scenes render through the snapshot path;
performance work is justified by profiles, not added speculatively.

## 9. Validation

- **Unit tests:** ECS lifecycle/storage/queries/commands, scheduler order/conflicts, registry and
  serialization, scene v4-v17 compatibility, physics sync, render snapshot extraction, game-module
  ABI/version rejection and missing-module/invalid-module errors. Engine tests stay in `Tests/`;
  flight parity and fighter-loop tests move to `Games/Flight/Tests/`.
- **Fighter template tests:** flight parity vectors, AI steering/firing gates, weapon cooldown,
  projectile hit/damage/expiry, enemy death/score, wave advancement, game over and in-place restart
  without stale entities/render instances/physics bodies, and minimal HUD state.
- **Integration smoke:** keep `--frames N` behaviour on `mukki_runtime` and the editor; run the
  fighter-template flight project (with enemies and waves) plus demo, sss and a ray-tracing/clouds
  scene through the engine-only path to catch extraction/serialization regressions.
- **Benchmarks/profiling:** cold vs warm query iteration, structural change cost, system schedule
  overhead, per-system Tracy timings, and later extraction/render sync cost. Numbers are recorded
  in this readme after Phase 1 and Phase 7.
- **No regressions:** every phase runs the existing CMake presets and GoogleTest suite; shader
  compilation and existing renderer tests are unaffected.

### Phase 1 benchmark results (implemented)

The `mukki_ecs_bench` target runs 100,000 entities; the Release build was measured on Windows x64
with MSVC 14.51.36231 from the `windows-release` preset (one run, `mukki_ecs_bench.exe`):

| Benchmark | Total | Per entity / per iteration |
| --- | --- | --- |
| Create empty entity | 4.419 ms | 44.2 ns |
| Destroy empty entity | 1.693 ms | 16.9 ns |
| Spawn entity with Position + Velocity + Health | 36.675 ms | 366.7 ns |
| Add Velocity to an existing Position + Health archetype | 14.625 ms | 146.3 ns |
| Remove Velocity from all entities | 11.831 ms | 118.3 ns |
| Cold query: first `Read<Velocity>, Write<Position>` iteration (builds plan + chunk cache) | 0.176 ms | 1.765 ns |
| Warm query: 100 cached iterations | 6.894 ms total | 0.689 ns per entity (0.0689 ms/iteration) |

Cold and warm query runs both reported `chunk_cache_builds=1` and `match_list_builds=1`, confirming
that the 99 warm iterations reused the cached match list and flat chunk-access vector without
rebuilding either. These are single-machine measurements for comparison during development, not
hard performance guarantees.
- **Boundary checks:** CI grep/include and link-dependency checks that `mukki_engine`/`mukki_core`
  do not include game headers, game modules do not include renderer-backend or editor headers, and
  `mukki_editor`/`mukki_runtime`/`mukki_scene_compiler` do not link any game module.

### Implemented scope notes (Phases 3-4)

- **Engine components & scenes:** `Scene/SceneComponents` (`Name`, `LocalTransform`, `WorldTransform`,
  `MeshRenderer`, `Light`, `GiProbe`, `RigidBody`, `Collider`, `RenderObjectId`, `TracerLine`),
  `SceneComponentRegistry` JSON codecs, `SceneLoader`, and MRES v17 encode/decode with v4-v16 read
  compatibility. `SceneJson` parses/serialises object `"components"` blocks.
- **Bridge & physics:** `Assets/ModelAssetInfoCache` (CPU `ScaleToFit` bounds shared with collider
  fitting/collision), `PhysicsSystem` (owns `PhysicsWorld`, creates/fits bodies, steps once and syncs
  dynamic poses), `TransformPropagationSystem`, `RenderExtractSystem`, and `RendererSceneAdapter`.
  The adapter updates only explicitly controlled scene instances and spawns/hides dynamic instances
  through `DeferredRenderer::SpawnDynamicModelInstance`/`HideDynamicModelInstance`; gameplay overlay
  tracers use `SetGameplayDebugLines`. Rich scene blocks and lights/probes keep their existing
  renderer-owned paths until Phase 7's `SyncScene(RenderSnapshot)`.
- **Fighter template:** `Games/Flight/` static library (`mukki_game_flight`) with flight/fighter
  components, `FlightInputSystem`, `EnemyAiSystem`, `FlightControlSystem`, `WeaponSystem`,
  `ProjectileSystem`, `FlightCollisionSystem`, `FlightRespawnSystem`, `ChaseCameraSystem`,
  `GameFlowSystem`, `FlightHud`, `FighterSettings` serialization, and 16 game tests. The systems run
  in the scheduler phases Input -> FixedUpdate (AI) -> Update (flight) -> LateUpdate (weapons/
  projectiles/collision/transform propagation) -> PostUpdate (respawn) -> RenderExtract (camera/
  snapshot) -> Cleanup (game flow/waves/restart). `PostUpdate` was added to `SystemPhase` for the
  respawn-before-extraction ordering. Sandbox creates the ECS world from the scene, runs the systems
  in flight mode, mirrors the chase camera/HUD/audio/exhaust, and draws a minimal HUD overlay (health,
  score, wave, enemies, game-over/restart prompt). `Application/PlaneController.*` and its old test
  were removed from the engine; flight parity tests live in `Games/Flight/Tests/`.
- **Sandbox host still keeps** its existing terrain/PCG/audio/editor UI paths and generic `PhysicsWorld`
  for scene bodies/terrain; the ECS `PhysicsSystem` is covered by engine tests and will be the world
  physics driver once the runtime host owns the whole simulation (Phase 5/6).
- **Phase 5 boundary implemented:** `mukki_core` (shared: ECS, scenes/MRES, CPU assets/metadata,
  physics, utilities, game ABI) and `mukki_engine` (shared: application/audio/renderer/ImGui) have
  explicit export macros and DLL/so deployment helpers. `Core/Game/GameModule.h` defines
  `IGameModule`, `GameRegistry` (component serializers, system factories, portable input bindings),
  presentation DTOs (camera, exhaust, audio loop, `GameUiFrame`) and `MreCreateGameModule` with ABI
  versioning; `Utilities/DynamicLibrary` wraps `LoadLibrary`/`dlopen`.
  `Runtime/RuntimeHost` owns the World/Scheduler/module/adapter session, maps host input into the
  generic snapshot, runs the game schedule plus engine transform/extraction systems, applies
  presenter requests to the renderer, and exposes `GameUiFrame` to the host's ImGui overlay.
  `mukki_runtime` is a thin `Application` host (`--project`, `--scene`, `--game`, `--frames`,
  `--hide-ui`, `--audio-off`); `mukki_editor` is the generic editor shell (scene browser/inspectors/
  save/compile/Play toggle) and keeps a compatibility `mukki_sandbox.exe` copy. Neither links any
  game module; `mukki_scene_compiler --game <module>`/`--project <manifest>` loads the module
  registry dynamically and validates authored components. `Games/Flight/FlightModule.cpp` implements
  the flight/fighter module (systems, flight input mapping, camera/exhaust/audio presentation, HUD
  text and gun-line reticle), with `Games/Flight/flight.project.json` and
  `Games/Flight/Scenes/flight.scene.json` as the project entry points. New tests cover missing/
  invalid modules, project manifest resolution and loading/reloading the flight module through the
  dynamic boundary.

## 10. Decisions and review status

| Decision | Status | Choice / why |
| --- | --- | --- |
| Game module delivery | **Confirmed** | Dynamically loaded shared modules (`.dll`/`.so`) through the `GameModule` C entry point; `mukki_editor`, `mukki_runtime` and `mukki_scene_compiler` never link a game module and resolve it at runtime from the project manifest / `--game` |
| Engine libraries | **Confirmed** | `mukki_core` and `mukki_engine` are shared libraries with explicit exports; host, tools and game modules share one ECS registry/scene/allocator instance |
| In-game UI | **Confirmed** | Runtime/PIE game UI is minimal: compact HUD (health, score, wave, enemies), optional crosshair, game-over/restart line; no game menus or editor panels. Tuning UI stays in the editor |
| First game module scope | **Confirmed** | Extend the flight demo (`Games/Flight/`, `mukki_game_flight`) into the basic fighter-game template with enemy jets, player weapons, waves, score, game over and restart after flight parity is ported |
| In-house ECS vs EnTT | Accepted | In-house, small archetype/chunk core: stable cross-module component IDs, scene serialization hooks, scheduler/JobSystem integration, no new dependency |
| Simulation authority | Accepted | ECS world is authoritative; renderer consumes `RenderSnapshot`; removes renderer indices and bounds queries from gameplay |
| Component identity | Accepted | Namespaced names + 64-bit hash IDs in registry; works across host, dynamic game module, scene compiler and MRES without shared static state |
| Structural changes during iteration | Accepted | Command buffer; direct ops asserted outside iteration; prevents cached query/column invalidation bugs |
| Scene format | Accepted | Add MRES v17 typed components; keep reading v4-v16 and JSON authoring; backward compatibility with existing scenes/tests |
| Renderer migration | Accepted | Adapter first, `SyncScene(RenderSnapshot)` later; lets gameplay move to ECS before the renderer scene API is rewritten |
| Physics step | Accepted | Keep `PhysicsWorld::Step` accumulator in `Update` for now; unifying the fixed-step scheduler is a separate refactor |
| Multithreading | Accepted | Sequential systems first; parallel batches only after profiling; avoids debugging races before the access model is proven |
| Sample content | Accepted | Generic samples (demo/sss/bistro/sponza) stay engine-only scenes in the editor; no `Samples` game module |
| Sandbox | Accepted | Retire after editor/runtime parity; removes duplicate app logic and the old mixed ownership |

The previously open questions (dynamic generic binaries, shared-library conversion, runtime game UI
and keeping the runtime free of editor ImGui panels) are resolved by the confirmed rows above. The
remaining implementation defaults were accepted as part of Phase 0 and now form the starting point
for Phases 1-2; they can still be revised in follow-up reviews.

## 11. Explicit non-goals for the first pass

- No ECS inside rendering passes, RHI or shaders.
- No general-purpose reflection/property system; serializers plus optional inspector drawers are
  enough.
- No hot reload of game modules, no prefab/workflow framework, no custom allocators/containers.
- No parallel system execution before single-threaded ECS, scheduler and extraction are tested.
- No move of Box3D or renderer ownership into game modules.
- **Fighter template non-goals:** no multiplayer, missiles/lock-on, radar/minimap, formations or
  advanced AI, campaign/boss content, audio, menus/loadout/options UI, new enemy models, or a custom
  HUD framework. Enemy jets reuse the airplane model and tracers use the debug-line snapshot path.
