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

- [ ] **Tree LOD pipeline.** Generate simplified static LOD levels (meshoptimizer
      `meshopt_simplify`) for prop/landmark assets at load and switch them per instance by camera
      distance (hysteresis), keeping LOD0 as the only TLAS member.
- [ ] **Draw item reduction for props.** Merge static node primitives by material (baked node
      transforms) before upload so multi-node exports (e.g. the sugar maple) stop costing one draw
      item per node primitive.
- [ ] **Dense forest grammar.** Scatter the sugar maple and forest ribbon over all eligible forest
      patches with high limits, and add a baseline groundcover-grass rule using the catalog clump
      asset so merged groundcover batches are populated.
- [ ] **Grass density and tiers.** Stream tighter, denser grass patches around the camera with a
      sharper distance LOD curve (full near, thinned and widened mid/far), keeping patch culling
      (frustum + distance + biome/slope) and the per-tier mesh dispatch inside the frame budget.
- [ ] **Per-cell groundcover LOD.** Pick the catalog LOD node per groundcover cell by camera
      distance instead of always baking the lowest LOD.
- [ ] **Static prop colliders.** Optional collision shapes for scattered rocks and trees.
