# TODO

Roadmap and follow-up work. Keep entries short; move finished items out of this file.

## Water

Water surface direction: hybrid of Poseidon (spectral ocean) and open-water (analytic volume/optics).
The spectral FFT field, analytic swells, GGX sun specular and underwater volume are implemented;
the remaining phases are:

- [ ] **Persistent foam.** Replace the per-frame breaking-only foam with a two-stage foam layer:
      active breaking foam (fresh whitecaps, ~0.4 s lifetime) and residual foam lace that trails and
      dissolves. Advect the foam field in a small persistent texture (half-res, double buffered) so
      crests leave trails instead of popping. Calibrate whitecap coverage against wind speed with a
      Monahan-style coverage curve tied to `WaterSettings`.
- [ ] **GPU ocean simulation.** Move the CPU spectral FFT (`OceanSimulation`) to compute shaders with
      Ping-Pong textures: 2-3 cascades (e.g. 128 m / 512 m / 2 km patches) plus a high-frequency
      capillary band, so the near field has short wave detail without enlarging a single CPU FFT.
      Keep the CPU mirror for tests/fallback (`Tests/test_ocean.cpp`).
- [ ] **Planar reflection and refraction optics.** Replace offset-UV screen-space refraction with a
      planar reflection pass (mirrored camera, half resolution, clipped at the water plane) and a
      refracted ray based depth/optics model for the underwater path. Resolve Fresnel between
      planar reflection and the refracted scene depth; keep the current water compute pass as the
      composer.
- [ ] **Crest and glitter shading.** Add back-lit crest subsurface scattering (thin-crest
      transmittance when looking toward the sun) and Poisson-distributed sun glitter on top of the
      GGX lobe, using LEAN-style slope-variance blending between analytic and spectral normals so
      far-field sparkle does not shimmer.
- [ ] **Shoaling and shore breakers.** Drive wave shoaling from the terrain heightfield: build an
      eikonal travel-time (distance-to-shore) field or a depth-based surf line so wave amplitude
      grows and wavelength compresses as depth decreases, then spawn breakers along the surf line
      with a swash run-up band on the beach. Replaces the current shoreline-only foam boost.
- [ ] **Floating objects and wakes (optional).** Buoyancy sampling of the wave height/slope field
      for rigid bodies (Box3D) plus a simple wake/ripple injection into the foam/normal field for
      moving floaters.

## Vegetation

Goal: a map that reads as densely vegetated while holding a 30 ms frame budget, with per-instance
LODs driven through mesh shaders (meshlets) and CPU/GPU culling.

- [x] **Tree LOD pipeline.** Generate simplified static LOD levels (meshoptimizer
      `meshopt_simplify`) for prop/landmark assets at load and switch them per instance by camera
      distance (hysteresis), keeping LOD0 as the only TLAS member.
- [x] **Draw item reduction for props.** Merge static node primitives by material (baked node
      transforms) before upload so multi-node exports (e.g. the sugar maple) stop costing one draw
      item per node primitive.
- [x] **Dense forest grammar.** Scatter the sugar maple and forest ribbon over all eligible forest
      patches with high limits, and add a baseline groundcover-grass rule using the catalog clump
      asset so merged groundcover batches are populated.
- [x] **Grass density and tiers.** Stream tighter, denser grass patches around the camera with a
      sharper distance LOD curve (full near, thinned and widened mid/far) plus a coarse far meadow
      tier out to 1000 m, keeping patch culling (frustum + distance + biome/slope) and the two
      indirect mesh dispatches inside the frame budget.
- [x] **Green biome variety.** Mix mature/young maples, single pines and conifer groves, EZTree
      understory trees/bushes, quiver shrubs, logs, mossy mounds and boulders across forest and
      meadow, with clearance spacing and a forest/meadow edge rule so assets don't stack.
- [ ] **Per-cell groundcover LOD.** Pick the catalog LOD node per groundcover cell by camera
      distance instead of always baking the lowest LOD.
- [ ] **Static prop colliders.** Optional collision shapes for scattered rocks and trees.

## Snow

Snow biome terrain, snow-pile props and snow-topped distant peaks exist; the rendering/shading side
is still a plain albedo. Planned work:

- [ ] **Snow material model.** Replace the flat snow albedo with a proper BRDF: wrapped diffuse +
      blue-tinted shadow fill / shallow subsurface scattering so shaded snow reads cold instead of
      grey, roughness variation from wind crusts, and anisotropic microflake glints filtered by
      pixel footprint (same footprint-based filtering as the water shading) so sparkle does not
      shimmer at range.
- [ ] **Procedural snow cover.** Drive a world-space snow layer from scene weather / snow line /
      altitude: accumulate on up-facing surfaces (terrain, rocks, logs, tree branches) using
      slope and normal masking, blend it into the G-buffer albedo/roughness/normal instead of
      authoring per-asset snow textures, and expose coverage/line controls in the sandbox.
- [ ] **Snow-dusted vegetation.** Give distant tree/groundcover LODs a snow-capped material or
      vertex-blended snow amount tied to the cover layer so forested slopes read snowy from the
      flight sky view without extra textures.
- [ ] **Snow terrain detail and deformation.** World-space snow detail normals/micro-relief in the
      terrain material, wind-drift displacement on gentle slopes, and trail deformation (foot /
      vehicle / landing tracks) via a heightfield delta layer or decal atlas.
- [ ] **Snowfall and blowing snow.** GPU particle snowfall with wind advection, ground blizzard
      sheets and ridge spindrift, plus reduced-visibility snow fog in the volumetric/fog pass.
- [ ] **Frozen water and ice.** Partial shoreline ice / slush, temperature- or altitude-driven
      lake freeze with snow-dusted ice, and snow accumulation on the water shoreline band.
- [ ] **Snow interaction and physics.** Snow friction/drag and sinkage for dynamic bodies and the
      flight demo landing; optional snow cohesion mask / avalanche slab release and rolling snow
      debris.
- [ ] **Snow showcase scene.** Add a winter variant (or weather slider) of the terrain showcase
      scene with full snow cover, snowfall and frozen lakes for validating the whole stack.
