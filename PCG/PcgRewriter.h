#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include "PCG/PcgAst.h"
#include "PCG/PcgCatalog.h"
#include "PCG/PcgTerrainGraph.h"
#include "Terrain/TerrainTypes.h"

namespace mukki
{

// Budgets that bound one decoration run. The grammar is single stage (a rewrite replaces a host
// with terminal scatter/cluster/asset/skip nodes, so rules cannot recurse), but the leaf and
// boundary counts of a large terrain can still push anchor generation past memory limits; the
// budgets cap that work deterministically.
struct PcgDecorationBudgets
{
    // Total rule applications (hosts rewritten) across the run.
    std::uint32_t maxRewrites = 200000u;
    // Total non-terminal nodes (scatter/cluster/skip) created by rule applications.
    std::uint32_t maxNodes = 1000000u;
    // Total emitted decoration instances.
    std::uint32_t maxInstances = 200000u;
    // Anchors one scatter/cluster node may generate (guards a single node against unbounded
    // spacing/density combinations).
    std::uint32_t maxAnchorsPerNode = 16384u;
};

// One placed decoration instance. The transform is a bottom-pivot placement: `position` sits on
// the terrain surface minus the sink depth, `yawRadians` rotates around Y, `scale` is uniform,
// and `align` in [0, 1] tells the renderer how strongly to tilt the asset toward `normal`
// (0 keeps it upright).
struct DecorationInstance
{
    std::string assetId{};
    std::string variantId{};
    glm::vec3 position{0.0f};
    float yawRadians = 0.0f;
    float scale = 1.0f;
    float align = 0.0f;
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    // Per-instance flags; the defaults come from the catalog asset and are overridden by the
    // grammar's gi/castShadows/collision arguments.
    bool collision = true;
    bool castShadows = true;
    bool gi = true;
    // Source context for debugging and renderer-side grouping. kInvalidPcgRegion means "none".
    std::uint32_t regionId = kInvalidPcgRegion;
    std::uint32_t boundaryIndex = kInvalidPcgRegion;
    std::uint32_t ruleIndex = kInvalidPcgRegion;
};

enum class PcgRejectReason : std::uint8_t
{
    None = 0,
    OutsideTerrain, // the anchor or its scaled footprint leaves the terrain
    UnderWater,     // the sampled surface height is at or below the water level
    Slope,          // the local surface is steeper than kMaxAnchorSlopeDegrees
    Spacing,        // the anchor is closer than the node spacing to an accepted anchor
    Budget,         // an asset `limit` or a global budget would be exceeded
};

// Per-rule counters. `hostsEvaluated` counts hosts of the rule's type that were still unconsumed
// when the rule was considered; `applications` counts hosts the rule actually rewrote (the first
// matching rule wins per host, so later rules see fewer hosts).
struct PcgRuleStats
{
    std::string ruleName{};
    std::uint64_t hostsEvaluated = 0;
    std::uint64_t applications = 0;
    std::uint64_t anchorsGenerated = 0;
    std::uint64_t instancesEmitted = 0;
    std::uint64_t rejectedOutside = 0;
    std::uint64_t rejectedWater = 0;
    std::uint64_t rejectedSlope = 0;
    std::uint64_t rejectedSpacing = 0;
    std::uint64_t rejectedBudget = 0;
};

struct PcgDecorationStats
{
    double seconds = 0.0;
    std::uint64_t rewrites = 0;
    // Hosts no rule matched (left undecorated).
    std::uint64_t hostsWithoutRule = 0;
    bool budgetExhausted = false;
    std::vector<PcgRuleStats> rules{};
    std::uint64_t totalInstances = 0;
};

struct PcgDecorationSettings
{
    PcgDecorationBudgets budgets{};
    // Determinism seed. The per-host random streams are keyed with this seed plus the host id and
    // rule index, so a future parallel evaluation reproduces the same placements.
    std::uint64_t seed = 1337ull;
};

struct PcgDecorationResult
{
    std::vector<DecorationInstance> instances{};
    PcgDecorationStats stats{};
};

// Runs a validated grammar over the terrain patch graph and emits the decoration instances.
//
// Semantics:
// - Hosts are the quadtree leaves (`patch`) and the shared edge segments (`boundary`). Each host
//   is rewritten by the first rule (in declaration order) whose host type and guards match.
// - Boundary hosts are canonicalised so `patchA` is the wetter of the two leaves (ties keep the
//   leaf with the lower region id), which makes asymmetric guards like `patchA.water == true &&
//   patchB.water == false` match every shoreline segment regardless of the emitted orientation.
// - Patch guard fields: biome (dominant biome), slope (mean slope, degrees), height (mean height,
//   metres), moisture (mean moisture), water (water fraction; a boolean guard compares >= 0.5),
//   area (m2), normalY (cosine of the mean slope, an approximation).
// - Boundary guard fields: length (segment length, metres), slope/height/water (the average of the
//   two leaves), plus patchA.*/patchB.* resolved against the canonical sides.
// - scatter(host) covers the patch area on a jitter-free grid at max(sqrt(1/density), spacing);
//   spacing; on a boundary host it scatters along the curve (equivalent to scatter(along host),
//   which spaces anchors along the segment with an optional perpendicular jitter toward the drier
//   leaf). cluster(host, radius, count, members) drops `count` clump centres and places `members`
//   anchors per clump inside the (optionally ranged) radius.
// - embed { host.adjacent -> node } adds curve anchors along the host's adjacent boundaries
//   (for a patch: its emitted North/East borders; for a boundary: the segments sharing an
//   endpoint) at the node's spacing; embed { host.contains -> node } on a boundary host scatters
//   over the drier leaf's area.
// - Asset nodes attach to their `source` argument (default: the `-spawns->` edge source, or the
//   host itself) and emit one instance per anchor. An asset `limit` is distributed evenly across
//   the hosts that apply the rule (each host gets its share of the remaining limit), so limiting
//   an asset thins the placement instead of truncating it to the first-processed hosts. Anchors
//   are rejected when they leave the terrain, sit at or below the water level, are steeper than
//   kMaxAnchorSlopeDegrees, or violate the source node's minimum spacing.
//
// Programs with rules on `region` hosts are rejected: the quadtree subdivision stage is built in
// and region rewriting is not supported yet.
//
// Note: the per-rule statistics do not carry triangle counts; the renderer fills those in when it
// uploads the instances (it loads the meshes anyway).
[[nodiscard]] bool RunPcgDecorations(
    const PcgAst& program,
    const PcgCatalog& catalog,
    const PcgTerrainGraph& graph,
    const TerrainHeightfield& heightfield,
    const PcgDecorationSettings& settings,
    PcgDecorationResult& result,
    std::string& error);

} // namespace mukki
