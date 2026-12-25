#include "PCG/PcgRewriter.h"

#include "Terrain/TerrainGenerator.h"
#include "Utilities/Assert.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec2.hpp>

namespace mukki
{
namespace
{

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kDegreesPerRadian = 57.29577951308232f;
// Anchors steeper than this are rejected (sheer cliff faces should not carry decorations).
constexpr float kMaxAnchorSlopeDegrees = 60.0f;
constexpr float kWaterEpsilonMeters = 0.001f;
constexpr std::uint64_t kHashMix = 0x9E3779B97F4A7C15ull;

std::uint64_t SplitMix64(std::uint64_t& state)
{
    state += kHashMix;
    std::uint64_t result = state;
    result = (result ^ (result >> 30)) * 0xBF58476D1CE4E5B9ull;
    result = (result ^ (result >> 27)) * 0x94D049BB133111EBull;
    return result ^ (result >> 31);
}

// Uniform float in [0, 1) from the top 24 bits (enough precision for placement jitter).
float RandomFloat01(std::uint64_t& state)
{
    return static_cast<float>(SplitMix64(state) >> 40) * (1.0f / 16777216.0f);
}

const PcgArgument* FindArgument(const PcgNodeSpec& node, std::string_view name)
{
    for (const PcgArgument& argument : node.args)
    {
        if (argument.name == name)
        {
            return &argument;
        }
    }
    return nullptr;
}

// Everything the guard evaluator can query for one host. Biome fields are engine biome names;
// numeric fields use native units (slopes in degrees, heights/lengths in metres, areas in m2,
// water/moisture as fractions in [0, 1]).
struct HostFieldValues
{
    std::string biome{};
    float slope = 0.0f;
    float height = 0.0f;
    float moisture = 0.0f;
    float water = 0.0f;
    float area = 0.0f;
    float normalY = 1.0f;
    float length = 0.0f;
    std::string patchABiome{};
    float patchASlope = 0.0f;
    float patchAHeight = 0.0f;
    float patchAWater = 0.0f;
    std::string patchBBiome{};
    float patchBSlope = 0.0f;
    float patchBHeight = 0.0f;
    float patchBWater = 0.0f;
};

HostFieldValues PatchFields(const PcgRegionStats& stats, const PcgRegion& region)
{
    HostFieldValues fields{};
    fields.biome = TerrainBiomeName(stats.dominantBiome);
    fields.slope = stats.slopeMeanDegrees;
    fields.height = stats.heightMeanMeters;
    fields.moisture = stats.moistureMean;
    fields.water = stats.waterFraction;
    fields.area = 4.0f * region.halfSizeMeters * region.halfSizeMeters;
    fields.normalY = std::cos(stats.slopeMeanDegrees / kDegreesPerRadian);
    return fields;
}

// Canonical boundary sides: A is the wetter leaf (ties keep the lower region id) so asymmetric
// water guards match every shoreline segment regardless of the emitted orientation.
struct CanonicalBoundary
{
    std::uint32_t boundaryIndex = 0;
    std::uint32_t regionA = kInvalidPcgRegion;
    std::uint32_t regionB = kInvalidPcgRegion;
};

CanonicalBoundary Canonicalise(const PcgTerrainGraph& graph, std::uint32_t boundaryIndex)
{
    const PcgBoundary& stored = graph.boundaries[boundaryIndex];
    const PcgRegion& leafA = graph.regions[stored.regionA];
    const PcgRegion& leafB = graph.regions[stored.regionB];

    CanonicalBoundary boundary{};
    boundary.boundaryIndex = boundaryIndex;
    boundary.regionA = stored.regionA;
    boundary.regionB = stored.regionB;
    if (leafB.stats.waterFraction > leafA.stats.waterFraction ||
        (leafB.stats.waterFraction == leafA.stats.waterFraction && leafB.id < leafA.id))
    {
        std::swap(boundary.regionA, boundary.regionB);
    }
    return boundary;
}

HostFieldValues BoundaryFields(const PcgTerrainGraph& graph, const CanonicalBoundary& boundary)
{
    const PcgBoundary& stored = graph.boundaries[boundary.boundaryIndex];
    const PcgRegionStats& statsA = graph.regions[boundary.regionA].stats;
    const PcgRegionStats& statsB = graph.regions[boundary.regionB].stats;

    HostFieldValues fields{};
    fields.length = stored.lengthMeters;
    fields.slope = 0.5f * (statsA.slopeMeanDegrees + statsB.slopeMeanDegrees);
    fields.height = 0.5f * (statsA.heightMeanMeters + statsB.heightMeanMeters);
    fields.moisture = 0.5f * (statsA.moistureMean + statsB.moistureMean);
    fields.water = 0.5f * (statsA.waterFraction + statsB.waterFraction);
    fields.normalY = std::cos(fields.slope / kDegreesPerRadian);
    fields.patchABiome = TerrainBiomeName(statsA.dominantBiome);
    fields.patchASlope = statsA.slopeMeanDegrees;
    fields.patchAHeight = statsA.heightMeanMeters;
    fields.patchAWater = statsA.waterFraction;
    fields.patchBBiome = TerrainBiomeName(statsB.dominantBiome);
    fields.patchBSlope = statsB.slopeMeanDegrees;
    fields.patchBHeight = statsB.heightMeanMeters;
    fields.patchBWater = statsB.waterFraction;
    return fields;
}

const std::string* BiomeForField(const HostFieldValues& fields, std::string_view field)
{
    if (field == "biome")
    {
        return &fields.biome;
    }
    if (field == "patchA.biome")
    {
        return &fields.patchABiome;
    }
    if (field == "patchB.biome")
    {
        return &fields.patchBBiome;
    }
    return nullptr;
}

bool BiomeGuardMatches(const PcgGuard& guard, const std::string& biome)
{
    if (guard.value.kind == PcgValue::Kind::EnumSet)
    {
        const bool contains = std::find(guard.value.values.begin(), guard.value.values.end(), biome) !=
                              guard.value.values.end();
        return guard.op == "in" ? contains : !contains;
    }
    if (guard.value.kind == PcgValue::Kind::Ident || guard.value.kind == PcgValue::Kind::String)
    {
        const bool equal = guard.value.text == biome;
        if (guard.op == "==")
        {
            return equal;
        }
        if (guard.op == "!=")
        {
            return !equal;
        }
        return false;
    }
    return false;
}

float NumericFieldValue(const HostFieldValues& fields, std::string_view field)
{
    if (field == "slope")
    {
        return fields.slope;
    }
    if (field == "height")
    {
        return fields.height;
    }
    if (field == "moisture")
    {
        return fields.moisture;
    }
    if (field == "water")
    {
        return fields.water;
    }
    if (field == "area")
    {
        return fields.area;
    }
    if (field == "normalY")
    {
        return fields.normalY;
    }
    if (field == "length")
    {
        return fields.length;
    }
    if (field == "patchA.slope")
    {
        return fields.patchASlope;
    }
    if (field == "patchA.height")
    {
        return fields.patchAHeight;
    }
    if (field == "patchA.water")
    {
        return fields.patchAWater;
    }
    if (field == "patchB.slope")
    {
        return fields.patchBSlope;
    }
    if (field == "patchB.height")
    {
        return fields.patchBHeight;
    }
    if (field == "patchB.water")
    {
        return fields.patchBWater;
    }
    return 0.0f;
}

bool GuardMatches(const PcgGuard& guard, const HostFieldValues& fields)
{
    if (const std::string* biome = BiomeForField(fields, guard.field); biome != nullptr)
    {
        return BiomeGuardMatches(guard, *biome);
    }

    const float value = NumericFieldValue(fields, guard.field);

    if (guard.value.kind == PcgValue::Kind::Bool)
    {
        // Water guards compare against the majority state (>= 0.5 is "true").
        const bool isWater = value >= 0.5f;
        const bool expected = guard.value.text == "true";
        if (guard.op == "==")
        {
            return isWater == expected;
        }
        if (guard.op == "!=")
        {
            return isWater != expected;
        }
        return false;
    }

    if (guard.value.kind == PcgValue::Kind::Number)
    {
        const float rhs = guard.value.number;
        if (guard.op == "==")
        {
            return std::abs(value - rhs) <= 1.0e-4f;
        }
        if (guard.op == "!=")
        {
            return std::abs(value - rhs) > 1.0e-4f;
        }
        if (guard.op == "<")
        {
            return value < rhs;
        }
        if (guard.op == "<=")
        {
            return value <= rhs;
        }
        if (guard.op == ">")
        {
            return value > rhs;
        }
        if (guard.op == ">=")
        {
            return value >= rhs;
        }
        return false;
    }

    if (guard.value.kind == PcgValue::Kind::Range)
    {
        const float low = guard.value.number;
        const float high = guard.value.number2;
        if (guard.op == "==")
        {
            return value >= low && value <= high;
        }
        if (guard.op == "!=")
        {
            return value < low || value > high;
        }
        if (guard.op == "<")
        {
            return value < low;
        }
        if (guard.op == "<=")
        {
            return value <= high;
        }
        if (guard.op == ">")
        {
            return value > high;
        }
        if (guard.op == ">=")
        {
            return value >= low;
        }
        return false;
    }

    return false;
}

bool GuardsMatch(const PcgRule& rule, const HostFieldValues& fields)
{
    for (const PcgGuard& guard : rule.match.guards)
    {
        if (!GuardMatches(guard, fields))
        {
            return false;
        }
    }
    return true;
}

struct Anchor
{
    glm::vec2 xz{0.0f};
};

// Bilinear height (exact) plus the nearest-vertex normal, consistent with the region statistics
// which floor to the containing grid cell.
bool SampleAnchorSurface(
    const TerrainHeightfield& heightfield,
    const glm::vec2& xz,
    float& outHeightMeters,
    glm::vec3& outNormal)
{
    float heightMeters = 0.0f;
    if (!SampleTerrainHeight(heightfield, xz, heightMeters))
    {
        return false;
    }
    outHeightMeters = heightMeters;

    const float halfSize = heightfield.settings.sizeMeters * 0.5f;
    const float resolutionFloat = static_cast<float>(heightfield.resolution);
    const float normalizedX = std::clamp((xz.x + halfSize) / heightfield.settings.sizeMeters, 0.0f, 1.0f);
    const float normalizedZ = std::clamp((xz.y + halfSize) / heightfield.settings.sizeMeters, 0.0f, 1.0f);
    const std::uint32_t gridX = static_cast<std::uint32_t>(normalizedX * resolutionFloat);
    const std::uint32_t gridZ = static_cast<std::uint32_t>(normalizedZ * resolutionFloat);
    const std::size_t index = heightfield.Index(
        std::min(gridX, heightfield.resolution),
        std::min(gridZ, heightfield.resolution));
    outNormal = heightfield.normals.size() == heightfield.VertexCount()
                    ? heightfield.normals[index]
                    : glm::vec3{0.0f, 1.0f, 0.0f};
    return true;
}

// Node spacing used for anchor generation and the minimum-separation check. Density-derived
// spacing is the area grid cell; an explicit spacing (number or range minimum) wins as a floor.
float NodeSpacing(const PcgArgument* spacing, const PcgArgument* density)
{
    float cell = 1.0f;
    if (density != nullptr)
    {
        cell = std::sqrt(std::max(1.0f / std::max(density->value.number, 1.0e-6f), 1.0e-3f));
    }
    if (spacing != nullptr)
    {
        const float spacingValue = spacing->value.kind == PcgValue::Kind::Range
                                       ? spacing->value.number
                                       : spacing->value.number;
        cell = std::max(cell, std::max(spacingValue, 1.0e-3f));
    }
    return cell;
}

// Minimum separation for curve anchors (boundary scatters and embeds): the explicit spacing
// (number or range minimum), else the density-derived cell. Unlike the area grid, a dense border
// spacing stays dense instead of being inflated to the area cell.
float CurveSpacing(const PcgArgument* spacing, const PcgArgument* density)
{
    if (spacing != nullptr)
    {
        const float spacingValue = spacing->value.kind == PcgValue::Kind::Range
                                       ? spacing->value.number
                                       : spacing->value.number;
        return std::max(spacingValue, 1.0e-3f);
    }
    if (density != nullptr)
    {
        return std::sqrt(std::max(1.0f / std::max(density->value.number, 1.0e-6f), 1.0e-3f));
    }
    return 1.0f;
}

float RandomInRange(std::uint64_t& state, const PcgValue& value)
{
    if (value.kind == PcgValue::Kind::Range)
    {
        return value.number + (value.number2 - value.number) * RandomFloat01(state);
    }
    return value.number;
}

// A spatial hash that rejects anchors closer than `spacing` to an already accepted anchor of the
// same node. Only curve anchors (boundary scatters and embeds) run through it; area anchors sit
// on an exact grid and cluster anchors are deliberately allowed to overlap.
class SpacingGrid
{
public:
    explicit SpacingGrid(float spacing) : m_cell(std::max(spacing, 1.0e-3f)) {}

    bool TryInsert(const glm::vec2& xz)
    {
        const int x = static_cast<int>(std::floor(xz.x / m_cell));
        const int y = static_cast<int>(std::floor(xz.y / m_cell));
        for (int dy = -1; dy <= 1; ++dy)
        {
            for (int dx = -1; dx <= 1; ++dx)
            {
                const auto found = m_grid.find(Key(x + dx, y + dy));
                if (found == m_grid.end())
                {
                    continue;
                }
                const float dxMeters = xz.x - found->second.x;
                const float dzMeters = xz.y - found->second.y;
                if (dxMeters * dxMeters + dzMeters * dzMeters < m_cell * m_cell)
                {
                    return false;
                }
            }
        }
        m_grid.emplace(Key(x, y), xz);
        return true;
    }

private:
    static std::uint64_t Key(int x, int y)
    {
        return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32u) |
               static_cast<std::uint32_t>(y);
    }

    float m_cell = 1.0f;
    std::unordered_map<std::uint64_t, glm::vec2> m_grid{};
};

// A spatial hash that rejects anchors closer than their `clearance` radius to any previously
// accepted anchor across the whole run (all nodes, hosts and rules). Asset nodes with a `clearance`
// argument register their emitted positions here so independent scatter nodes (e.g. maples, pines
// and logs) do not stack trees on top of each other.
class ClearanceGrid
{
public:
    explicit ClearanceGrid(float cell) : m_cell(std::max(cell, 0.5f)) {}

    bool TryInsert(const glm::vec2& xz, float radius)
    {
        const float clearance = std::max(radius, 0.0f);
        if (clearance <= 0.0f)
        {
            return true;
        }
        const int cellX = static_cast<int>(std::floor(xz.x / m_cell));
        const int cellZ = static_cast<int>(std::floor(xz.y / m_cell));
        const int reach = static_cast<int>(std::ceil(clearance / m_cell));
        for (int dz = -reach; dz <= reach; ++dz)
        {
            for (int dx = -reach; dx <= reach; ++dx)
            {
                const auto found = m_grid.find(Key(cellX + dx, cellZ + dz));
                if (found == m_grid.end())
                {
                    continue;
                }
                for (const Entry& entry : found->second)
                {
                    const float offsetX = xz.x - entry.xz.x;
                    const float offsetZ = xz.y - entry.xz.y;
                    const float required = std::max(clearance, entry.radius);
                    if (offsetX * offsetX + offsetZ * offsetZ < required * required)
                    {
                        return false;
                    }
                }
            }
        }
        m_grid[Key(cellX, cellZ)].push_back(Entry{xz, clearance});
        return true;
    }

private:
    struct Entry
    {
        glm::vec2 xz{0.0f};
        float radius = 0.0f;
    };

    static std::uint64_t Key(int x, int z)
    {
        return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32u) |
               static_cast<std::uint32_t>(z);
    }

    float m_cell = 4.0f;
    std::unordered_map<std::uint64_t, std::vector<Entry>> m_grid{};
};

// Fills the patch area with anchors on an exact grid centred on the region (no jitter, so the
// minimum separation is exactly the cell size).
void GenerateAreaAnchors(
    const PcgRegion& region,
    float cell,
    std::uint32_t budgetRemaining,
    std::vector<Anchor>& out)
{
    if (cell <= 0.0f || budgetRemaining == 0u)
    {
        return;
    }
    const float side = region.halfSizeMeters * 2.0f;
    std::uint32_t columns = static_cast<std::uint32_t>(std::lround(side / cell));
    columns = std::max(std::min(columns, budgetRemaining), 1u);
    const std::uint32_t rows = std::max(
        std::min(
            static_cast<std::uint32_t>(std::lround(side / cell)),
            budgetRemaining / columns),
        1u);

    const glm::vec2 first{
        region.center.x - static_cast<float>(columns - 1u) * 0.5f * cell,
        region.center.y - static_cast<float>(rows - 1u) * 0.5f * cell};
    for (std::uint32_t iz = 0; iz < rows; ++iz)
    {
        for (std::uint32_t ix = 0; ix < columns; ++ix)
        {
            out.push_back(Anchor{glm::vec2{
                first.x + static_cast<float>(ix) * cell,
                first.y + static_cast<float>(iz) * cell}});
        }
    }
}

// Walks a boundary segment with per-step spacing (optionally drawn from a range) and a
// perpendicular jitter offset biased toward `preferredSide` (a unit XZ direction).
void GenerateCurveAnchors(
    const glm::vec2& from,
    const glm::vec2& to,
    const PcgValue* spacingValue,
    float defaultSpacing,
    float jitter,
    const glm::vec2& preferredSide,
    std::uint32_t budgetRemaining,
    std::uint64_t& state,
    SpacingGrid* spacingGrid,
    std::vector<Anchor>& out,
    std::uint64_t& rejectedSpacing)
{
    const glm::vec2 delta = to - from;
    const float length = glm::length(delta);
    if (length <= 1.0e-4f || budgetRemaining == 0u)
    {
        return;
    }
    const glm::vec2 dir = delta / length;
    glm::vec2 normal{-dir.y, dir.x};
    if (glm::dot(normal, preferredSide) < 0.0f)
    {
        normal = -normal;
    }

    float distance = 0.0f;
    while (distance < length && out.size() < budgetRemaining)
    {
        const float step = std::max(
            spacingValue != nullptr ? RandomInRange(state, *spacingValue) : defaultSpacing,
            1.0e-3f);
        const glm::vec2 anchor{
            from + dir * distance +
            normal * (jitter * step * (2.0f * RandomFloat01(state) - 1.0f))};
        if (spacingGrid == nullptr || spacingGrid->TryInsert(anchor))
        {
            out.push_back(Anchor{anchor});
        }
        else
        {
            ++rejectedSpacing;
        }
        distance += step;
    }
}

std::uint64_t EndpointKey(const glm::vec2& point)
{
    const std::int32_t x = static_cast<std::int32_t>(std::llround(point.x * 100.0f));
    const std::int32_t z = static_cast<std::int32_t>(std::llround(point.y * 100.0f));
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32u) |
           static_cast<std::uint32_t>(z);
}

// Boundary index -> indices sharing an endpoint, built once per run (exact endpoint coordinates,
// quantised to centimetres).
std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> BuildEndpointMap(
    const PcgTerrainGraph& graph)
{
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> map{};
    for (std::uint32_t index = 0; index < graph.boundaries.size(); ++index)
    {
        const PcgBoundary& boundary = graph.boundaries[index];
        map[EndpointKey(boundary.from)].push_back(index);
        map[EndpointKey(boundary.to)].push_back(index);
    }
    return map;
}

} // namespace

bool RunPcgDecorations(
    const PcgAst& program,
    const PcgCatalog& catalog,
    const PcgTerrainGraph& graph,
    const TerrainHeightfield& heightfield,
    const PcgDecorationSettings& settings,
    PcgDecorationResult& result,
    std::string& error)
{
    result = PcgDecorationResult{};
    error.clear();

    for (const PcgRule& rule : program.rules)
    {
        if (rule.match.hostType == "region")
        {
            error = "rule '" + rule.name + "': 'region' hosts are not supported yet (the "
                    "quadtree subdivision stage is built in)";
            return false;
        }
    }
    if (graph.regions.empty() || heightfield.Empty())
    {
        return true; // nothing to decorate
    }

    const auto start = std::chrono::steady_clock::now();

    // Internal working state.
    std::uint64_t rewrites = 0;
    std::uint64_t nodesCreated = 0;
    bool budgetExhausted = false;
    std::vector<PcgRuleStats> ruleStats(program.rules.size());
    for (std::size_t index = 0; index < program.rules.size(); ++index)
    {
        ruleStats[index].ruleName = program.rules[index].name;
    }

    // Boundaries a patch emits (stored regionA side); each shared border is covered exactly once.
    std::vector<std::vector<std::uint32_t>> boundariesByEmitter(graph.regions.size());
    for (std::uint32_t index = 0; index < graph.boundaries.size(); ++index)
    {
        boundariesByEmitter[graph.boundaries[index].regionA].push_back(index);
    }
    const std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> endpointMap =
        BuildEndpointMap(graph);

    std::vector<DecorationInstance> instances{};
    instances.reserve(std::min<std::size_t>(settings.budgets.maxInstances, 65536u));

    // Instances emitted per asset node across the whole run (the grammar's per-asset `limit`).
    std::unordered_map<std::uint64_t, std::uint64_t> assetNodeEmitted{};
    // Cross-asset anti-overlap: asset nodes with `clearance` reserve their footprints for the whole
    // run, so separate scatter nodes (maple/pine/log) cannot land on the same spot.
    ClearanceGrid clearanceGrid{4.0f};

    struct WorkNode
    {
        const PcgNodeSpec* spec = nullptr;
        std::vector<Anchor> anchors{};
        std::unique_ptr<SpacingGrid> spacingGrid{};
    };

    const auto findWorkNode = [](std::vector<WorkNode>& nodes, std::string_view name) -> WorkNode* {
        for (WorkNode& node : nodes)
        {
            if (node.spec != nullptr && node.spec->name == name)
            {
                return &node;
            }
        }
        return nullptr;
    };

    const float halfSizeMeters = heightfield.settings.sizeMeters * 0.5f;

    // Applies one rule to one host: anchors the RHS nodes, redistributes the embeds and emits
    // the asset instances. Exactly one of patchId / boundaryIndex is valid.
    // `remainingApplications` is the number of hosts this rule still has to rewrite (including
    // this one); asset limits are distributed over the remaining applications so the decorations
    // spread across the whole terrain instead of piling into the first-processed hosts.
    const auto applyRule = [&](const PcgRule& rule, std::size_t ruleIndex,
                               std::uint32_t patchId, std::uint32_t boundaryIndex,
                               std::uint64_t remainingApplications) {
        PcgRuleStats& stats = ruleStats[ruleIndex];

        if (rewrites >= settings.budgets.maxRewrites || budgetExhausted)
        {
            budgetExhausted = true;
            return;
        }
        if (nodesCreated + rule.nodes.size() > settings.budgets.maxNodes)
        {
            budgetExhausted = true;
            return;
        }
        ++rewrites;
        nodesCreated += rule.nodes.size();
        ++stats.applications;

        // Canonical sides for boundary hosts (A = wetter leaf, B = drier leaf).
        CanonicalBoundary canonical{};
        if (boundaryIndex != kInvalidPcgRegion)
        {
            canonical = Canonicalise(graph, boundaryIndex);
        }

        // Deterministic RNG stream for this application, keyed by host and rule.
        std::uint64_t state = settings.seed;
        state ^= static_cast<std::uint64_t>(
                     patchId != kInvalidPcgRegion
                         ? patchId + 1u
                         : 0x80000000u + boundaryIndex + 1u) *
                 kHashMix;
        state ^= static_cast<std::uint64_t>(ruleIndex + 1u) * 0xBF58476D1CE4E5B9ull;

        // The anchor source for assets bound to the host itself.
        Anchor hostAnchor{};
        if (patchId != kInvalidPcgRegion)
        {
            hostAnchor.xz = graph.regions[patchId].center;
        }
        else
        {
            const PcgBoundary& stored = graph.boundaries[boundaryIndex];
            hostAnchor.xz = 0.5f * (stored.from + stored.to);
        }

        const auto preferredSideFor = [&](const PcgBoundary& boundary) {
            const std::uint32_t towardPatch = boundaryIndex != kInvalidPcgRegion
                                                  ? canonical.regionB
                                                  : patchId;
            const glm::vec2 midpoint = 0.5f * (boundary.from + boundary.to);
            const glm::vec2 toward = graph.regions[towardPatch].center - midpoint;
            const float length = glm::length(toward);
            return length > 1.0e-4f ? toward / length : glm::vec2{1.0f, 0.0f};
        };

        // Build one work node per RHS node and generate its base anchors.
        std::vector<WorkNode> nodes;
        nodes.reserve(rule.nodes.size());
        for (const PcgNodeSpec& spec : rule.nodes)
        {
            WorkNode node{};
            node.spec = &spec;
            if (spec.type == "skip")
            {
                nodes.push_back(std::move(node));
                continue;
            }

            const PcgArgument* spacingArg = FindArgument(spec, "spacing");
            const PcgArgument* densityArg = FindArgument(spec, "density");
            const PcgArgument* alongArg = FindArgument(spec, "along");
            const PcgArgument* hostArg = FindArgument(spec, "host");
            const PcgArgument* jitterArg = FindArgument(spec, "jitter");
            const PcgArgument* radiusArg = FindArgument(spec, "radius");
            const PcgArgument* countArg = FindArgument(spec, "count");
            const float spacing = NodeSpacing(spacingArg, densityArg);
            const float curveSpacing = CurveSpacing(spacingArg, densityArg);
            const float jitter = std::clamp(
                jitterArg != nullptr ? jitterArg->value.number : 0.0f,
                0.0f,
                1.0f);
            const bool alongHost =
                alongArg != nullptr && alongArg->value.kind == PcgValue::Kind::Ident &&
                alongArg->value.text == "host";
            const bool hostSource =
                hostArg != nullptr && hostArg->value.kind == PcgValue::Kind::Ident &&
                hostArg->value.text == "host";

            // Spacing checks apply to scatter nodes with an explicit spacing or density; the
            // curve anchors they generate must keep the minimum separation.
            const bool useSpacingCheck = spec.type == "scatter" &&
                                         (spacingArg != nullptr || densityArg != nullptr);
            if (useSpacingCheck)
            {
                node.spacingGrid = std::make_unique<SpacingGrid>(curveSpacing);
            }

            const std::uint32_t nodeBudget = settings.budgets.maxAnchorsPerNode;

            if (spec.type == "scatter")
            {
                const bool scatterAlongCurve =
                    alongHost || (hostSource && boundaryIndex != kInvalidPcgRegion);
                if (scatterAlongCurve)
                {
                    if (boundaryIndex != kInvalidPcgRegion)
                    {
                        const PcgBoundary& stored = graph.boundaries[boundaryIndex];
                        GenerateCurveAnchors(
                            stored.from,
                            stored.to,
                            spacingArg != nullptr ? &spacingArg->value : nullptr,
                            curveSpacing,
                            jitter,
                            preferredSideFor(stored),
                            nodeBudget,
                            state,
                            node.spacingGrid.get(),
                            node.anchors,
                            stats.rejectedSpacing);
                    }
                    else
                    {
                        // Along the patch's emitted North/East borders.
                        for (const std::uint32_t index : boundariesByEmitter[patchId])
                        {
                            const PcgBoundary& stored = graph.boundaries[index];
                            GenerateCurveAnchors(
                                stored.from,
                                stored.to,
                                spacingArg != nullptr ? &spacingArg->value : nullptr,
                                curveSpacing,
                                jitter,
                                preferredSideFor(stored),
                                nodeBudget,
                                state,
                                node.spacingGrid.get(),
                                node.anchors,
                                stats.rejectedSpacing);
                        }
                    }
                }
                else
                {
                    // Area scatter over a patch: the host patch, or (for boundary rules) the
                    // drier canonical leaf.
                    const std::uint32_t areaPatch =
                        boundaryIndex != kInvalidPcgRegion ? canonical.regionB : patchId;
                    GenerateAreaAnchors(
                        graph.regions[areaPatch],
                        spacing,
                        nodeBudget,
                        node.anchors);
                }
            }
            else if (spec.type == "cluster")
            {
                std::uint32_t count = 1u;
                if (countArg != nullptr && countArg->value.kind == PcgValue::Kind::Range)
                {
                    const float low = countArg->value.number;
                    const float high = countArg->value.number2;
                    count = static_cast<std::uint32_t>(std::floor(
                        low + RandomFloat01(state) * (high - low + 1.0f)));
                    count = std::clamp(count, 1u, nodeBudget);
                }
                else if (countArg != nullptr)
                {
                    count = std::clamp(
                        static_cast<std::uint32_t>(std::max(countArg->value.number, 1.0f)),
                        1u,
                        nodeBudget);
                }

                // Tufts per clump; ranges draw once per application.
                const PcgArgument* membersArg = FindArgument(spec, "members");
                std::uint32_t members = 1u;
                if (membersArg != nullptr && membersArg->value.kind == PcgValue::Kind::Range)
                {
                    const float low = membersArg->value.number;
                    const float high = membersArg->value.number2;
                    members = static_cast<std::uint32_t>(std::floor(
                        low + RandomFloat01(state) * (high - low + 1.0f)));
                }
                else if (membersArg != nullptr)
                {
                    members = static_cast<std::uint32_t>(std::max(membersArg->value.number, 1.0f));
                }
                members = std::max(1u, std::min(members, nodeBudget / std::max(count, 1u)));
                count = std::min(count, nodeBudget);

                for (std::uint32_t index = 0; index < count; ++index)
                {
                    glm::vec2 center{0.0f};
                    if (boundaryIndex != kInvalidPcgRegion)
                    {
                        const PcgBoundary& stored = graph.boundaries[boundaryIndex];
                        center = stored.from + (stored.to - stored.from) * RandomFloat01(state);
                    }
                    else
                    {
                        const PcgRegion& region = graph.regions[patchId];
                        center = region.center + glm::vec2{
                            (2.0f * RandomFloat01(state) - 1.0f) * region.halfSizeMeters,
                            (2.0f * RandomFloat01(state) - 1.0f) * region.halfSizeMeters};
                    }
                    const float radius =
                        radiusArg != nullptr
                            ? std::max(
                                  radiusArg->value.kind == PcgValue::Kind::Range
                                      ? RandomInRange(state, radiusArg->value)
                                      : radiusArg->value.number,
                                  0.0f)
                            : 1.0f;
                    for (std::uint32_t member = 0; member < members; ++member)
                    {
                        const float angle = kTwoPi * RandomFloat01(state);
                        const float offset = radius * std::sqrt(RandomFloat01(state));
                        node.anchors.push_back(Anchor{center + glm::vec2{
                            std::cos(angle) * offset,
                            std::sin(angle) * offset}});
                    }
                }
            }
            nodes.push_back(std::move(node));
        }

        // Embeds: redistribute the host's adjacency onto the RHS nodes.
        for (const PcgEmbed& embed : rule.embeds)
        {
            WorkNode* target = findWorkNode(nodes, embed.target);
            if (target == nullptr || target->spec->type == "skip")
            {
                continue;
            }
            const PcgArgument* spacingArg = FindArgument(*target->spec, "spacing");
            const PcgArgument* densityArg = FindArgument(*target->spec, "density");
            const PcgArgument* jitterArg = FindArgument(*target->spec, "jitter");
            const float spacing = NodeSpacing(spacingArg, densityArg);
            const float curveSpacing = CurveSpacing(spacingArg, densityArg);
            const float jitter = std::clamp(
                jitterArg != nullptr ? jitterArg->value.number : 0.0f,
                0.0f,
                1.0f);
            const std::uint32_t nodeBudget = settings.budgets.maxAnchorsPerNode;

            if (embed.sourceField == "adjacent")
            {
                if (patchId != kInvalidPcgRegion)
                {
                    // The patch's emitted borders.
                    for (const std::uint32_t index : boundariesByEmitter[patchId])
                    {
                        const PcgBoundary& stored = graph.boundaries[index];
                        GenerateCurveAnchors(
                            stored.from,
                            stored.to,
                            spacingArg != nullptr ? &spacingArg->value : nullptr,
                            curveSpacing,
                            jitter,
                            preferredSideFor(stored),
                            nodeBudget,
                            state,
                            target->spacingGrid.get(),
                            target->anchors,
                            stats.rejectedSpacing);
                    }
                }
                else
                {
                    // Boundary host: the segments sharing an endpoint continue the curve.
                    const PcgBoundary& stored = graph.boundaries[boundaryIndex];
                    std::vector<std::uint32_t> touching{};
                    const auto collect = [&](const std::vector<std::uint32_t>* indices) {
                        if (indices == nullptr)
                        {
                            return;
                        }
                        for (const std::uint32_t candidate : *indices)
                        {
                            if (candidate != boundaryIndex)
                            {
                                touching.push_back(candidate);
                            }
                        }
                    };
                    const auto fromFound = endpointMap.find(EndpointKey(stored.from));
                    const auto toFound = endpointMap.find(EndpointKey(stored.to));
                    collect(fromFound != endpointMap.end() ? &fromFound->second : nullptr);
                    collect(toFound != endpointMap.end() ? &toFound->second : nullptr);
                    std::sort(touching.begin(), touching.end());
                    touching.erase(
                        std::unique(touching.begin(), touching.end()),
                        touching.end());

                    for (const std::uint32_t candidate : touching)
                    {
                        const PcgBoundary& neighbor = graph.boundaries[candidate];
                        GenerateCurveAnchors(
                            neighbor.from,
                            neighbor.to,
                            spacingArg != nullptr ? &spacingArg->value : nullptr,
                            curveSpacing,
                            jitter,
                            preferredSideFor(neighbor),
                            nodeBudget,
                            state,
                            target->spacingGrid.get(),
                            target->anchors,
                            stats.rejectedSpacing);
                    }
                }
            }
            else // contains
            {
                // A boundary host "contains" its drier leaf; scatter over that area. For patch
                // hosts the area is already covered by scatter(host), so this is a no-op.
                if (boundaryIndex != kInvalidPcgRegion)
                {
                    GenerateAreaAnchors(
                        graph.regions[canonical.regionB],
                        spacing,
                        nodeBudget,
                        target->anchors);
                }
            }
        }

        for (const WorkNode& node : nodes)
        {
            stats.anchorsGenerated += node.anchors.size();
        }

        // Emit asset instances.
        std::vector<Anchor> hostAnchors{};
        hostAnchors.push_back(hostAnchor);
        for (std::size_t nodeIndex = 0; nodeIndex < rule.nodes.size(); ++nodeIndex)
        {
            const PcgNodeSpec& spec = rule.nodes[nodeIndex];
            if (spec.type != "asset")
            {
                continue;
            }

            const PcgArgument* idArg = FindArgument(spec, "id");
            MRE_ASSERT(idArg != nullptr && idArg->value.kind == PcgValue::Kind::Ident);
            const PcgAsset* asset = FindPcgAsset(catalog, idArg->value.text);
            if (asset == nullptr)
            {
                continue; // validation guarantees this cannot happen
            }

            // Resolve the anchor source: the `source` argument, else the first edge pointing at
            // this asset, else the host itself.
            const WorkNode* source = nullptr;
            const PcgArgument* sourceArg = FindArgument(spec, "source");
            if (sourceArg != nullptr && sourceArg->value.kind == PcgValue::Kind::Ident)
            {
                if (sourceArg->value.text != "host")
                {
                    source = findWorkNode(nodes, sourceArg->value.text);
                }
            }
            else
            {
                for (const PcgEdge& edge : rule.edges)
                {
                    if (edge.to == spec.name)
                    {
                        source = findWorkNode(nodes, edge.from);
                        break;
                    }
                }
            }
            const std::vector<Anchor>& anchors = source != nullptr ? source->anchors : hostAnchors;

            // Per-asset-node limit, distributed evenly across the run's applications. The quota
            // is the share of the remaining limit for the remaining hosts, so every host that
            // matches the rule contributes roughly the same number of instances.
            const std::uint64_t key =
                (static_cast<std::uint64_t>(ruleIndex) << 32u) | static_cast<std::uint64_t>(nodeIndex);
            std::uint64_t& emitted = assetNodeEmitted[key];
            const PcgArgument* limitArg = FindArgument(spec, "limit");
            const std::uint64_t limit =
                limitArg != nullptr
                    ? static_cast<std::uint64_t>(std::max(limitArg->value.number, 0.0f))
                    : std::numeric_limits<std::uint64_t>::max();
            std::uint64_t quota = std::numeric_limits<std::uint64_t>::max();
            if (limitArg != nullptr)
            {
                const std::uint64_t remainingLimit = emitted >= limit ? 0u : limit - emitted;
                quota = remainingApplications > 0u
                            ? (remainingLimit + remainingApplications - 1u) / remainingApplications
                            : 0u;
            }
            std::uint64_t emittedThisApplication = 0;

            const PcgArgument* variantArg = FindArgument(spec, "variant");
            const PcgArgument* scaleArg = FindArgument(spec, "scale");
            const PcgArgument* yawArg = FindArgument(spec, "yaw");
            const PcgArgument* alignArg = FindArgument(spec, "align");
            const PcgArgument* sinkArg = FindArgument(spec, "sink");
            const PcgArgument* collisionArg = FindArgument(spec, "collision");
            const PcgArgument* shadowArg = FindArgument(spec, "castShadows");
            const PcgArgument* giArg = FindArgument(spec, "gi");
            const PcgArgument* clearanceArg = FindArgument(spec, "clearance");
            const float clearance =
                clearanceArg != nullptr ? std::max(clearanceArg->value.number, 0.0f) : 0.0f;

            const float halfExtentX = std::max(std::abs(asset->boundsMin.x), std::abs(asset->boundsMax.x));
            const float halfExtentZ = std::max(std::abs(asset->boundsMin.z), std::abs(asset->boundsMax.z));

            for (const Anchor& anchor : anchors)
            {
                if (emittedThisApplication >= quota)
                {
                    ++stats.rejectedBudget;
                    continue;
                }
                if (instances.size() >= settings.budgets.maxInstances)
                {
                    budgetExhausted = true;
                    ++stats.rejectedBudget;
                    continue;
                }

                float heightMeters = 0.0f;
                glm::vec3 normal{0.0f, 1.0f, 0.0f};
                if (!SampleAnchorSurface(heightfield, anchor.xz, heightMeters, normal))
                {
                    ++stats.rejectedOutside;
                    continue;
                }
                if (heightMeters <= heightfield.waterLevelMeters + kWaterEpsilonMeters)
                {
                    ++stats.rejectedWater;
                    continue;
                }
                const float slopeDegrees = std::acos(std::clamp(normal.y, -1.0f, 1.0f)) *
                                           kDegreesPerRadian;
                if (slopeDegrees > kMaxAnchorSlopeDegrees)
                {
                    ++stats.rejectedSlope;
                    continue;
                }
                if (clearance > 0.0f && !clearanceGrid.TryInsert(anchor.xz, clearance))
                {
                    ++stats.rejectedSpacing;
                    continue;
                }

                // Variant selection (weighted) or the asset's first variant.
                std::string variantId{};
                if (variantArg != nullptr)
                {
                    float total = 0.0f;
                    for (const auto& entry : variantArg->value.weights)
                    {
                        total += entry.second;
                    }
                    float pick = RandomFloat01(state) * total;
                    for (const auto& entry : variantArg->value.weights)
                    {
                        if (pick <= entry.second)
                        {
                            variantId = entry.first;
                            break;
                        }
                        pick -= entry.second;
                    }
                }
                else if (!asset->variants.empty())
                {
                    variantId = asset->variants.front().id;
                }

                // Scale, then the scaled-footprint check.
                float scale = 1.0f;
                if (scaleArg != nullptr)
                {
                    scale = std::max(RandomInRange(state, scaleArg->value), 1.0e-3f);
                }
                if (std::abs(anchor.xz.x) + halfExtentX * scale > halfSizeMeters ||
                    std::abs(anchor.xz.y) + halfExtentZ * scale > halfSizeMeters)
                {
                    ++stats.rejectedOutside;
                    continue;
                }

                // Yaw: random | fixed radians | range (radians).
                float yaw = 0.0f;
                if (yawArg != nullptr)
                {
                    if (yawArg->value.kind == PcgValue::Kind::Ident &&
                        yawArg->value.text == "random")
                    {
                        yaw = kTwoPi * RandomFloat01(state);
                    }
                    else
                    {
                        yaw = RandomInRange(state, yawArg->value);
                    }
                }

                const float align = std::clamp(
                    alignArg != nullptr ? alignArg->value.number : 0.0f,
                    0.0f,
                    1.0f);
                const float sink = sinkArg != nullptr ? sinkArg->value.number : 0.0f;

                const auto flagOrDefault = [](const PcgArgument* argument, bool fallback) {
                    return argument != nullptr && argument->value.kind == PcgValue::Kind::Bool
                               ? argument->value.text == "true"
                               : fallback;
                };

                DecorationInstance instance{};
                instance.assetId = asset->id;
                instance.variantId = std::move(variantId);
                instance.position = glm::vec3{anchor.xz.x, heightMeters - sink, anchor.xz.y};
                instance.yawRadians = yaw;
                instance.scale = scale;
                instance.align = align;
                instance.normal = normal;
                instance.collision = flagOrDefault(collisionArg, asset->collision);
                instance.castShadows = flagOrDefault(shadowArg, asset->castShadows);
                instance.gi = flagOrDefault(giArg, asset->gi);
                instance.regionId = patchId;
                instance.boundaryIndex = boundaryIndex;
                instance.ruleIndex = static_cast<std::uint32_t>(ruleIndex);
                instances.push_back(std::move(instance));

                ++emitted;
                ++emittedThisApplication;
                ++stats.instancesEmitted;
            }
        }
    };

    // ------------------------------------------------------------------ host matching

    // Phase A: match every host against the rules (first match wins) and count the applications
    // per rule so the asset limits can be distributed evenly across the run.
    std::vector<std::optional<std::size_t>> patchMatches(graph.leaves.size());
    std::vector<std::optional<std::size_t>> boundaryMatches(graph.boundaries.size());
    std::vector<std::uint64_t> ruleApplications(program.rules.size(), 0u);

    const auto matchHost = [&](bool boundaryHost, const HostFieldValues& fields,
                               std::optional<std::size_t>& outMatch) {
        for (std::size_t index = 0; index < program.rules.size(); ++index)
        {
            const PcgRule& rule = program.rules[index];
            const bool kindMatches = boundaryHost ? rule.match.hostType == "boundary"
                                                  : rule.match.hostType == "patch";
            if (!kindMatches)
            {
                continue;
            }
            ++ruleStats[index].hostsEvaluated;
            if (!GuardsMatch(rule, fields))
            {
                continue;
            }
            outMatch = index;
            ++ruleApplications[index];
            return;
        }
        ++result.stats.hostsWithoutRule;
    };

    for (std::size_t index = 0; index < graph.leaves.size(); ++index)
    {
        const PcgRegion& region = graph.regions[graph.leaves[index]];
        matchHost(false, PatchFields(region.stats, region), patchMatches[index]);
    }
    for (std::size_t index = 0; index < graph.boundaries.size(); ++index)
    {
        const CanonicalBoundary canonical = Canonicalise(graph, index);
        matchHost(true, BoundaryFields(graph, canonical), boundaryMatches[index]);
    }

    // ------------------------------------------------------------------ host application

    // Phase B: apply the matches in a deterministic, seed-shuffled host order. When an asset's
    // `limit` is below the number of applications the per-host quota truncates emission to the
    // first-processed hosts; with plain index order (the quadtree traversal order) limit-thinned
    // assets like sparse trees would pile into one corner of the terrain. Shuffling scatters them
    // over the whole map while keeping the run reproducible (the per-host random streams stay
    // keyed by seed/host/rule, so anchors do not move).
    std::uint64_t shuffleState = settings.seed ^ 0x2545f4914f6cdd1dull;
    const auto nextShuffle = [&shuffleState]() {
        shuffleState += 0x9e3779b97f4a7c15ull;
        std::uint64_t z = shuffleState;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    };
    const auto shuffleOrder = [&nextShuffle](std::vector<std::size_t>& order) {
        for (std::size_t index = order.size(); index > 1u; --index)
        {
            const std::size_t swapIndex = static_cast<std::size_t>(nextShuffle() % index);
            std::swap(order[index - 1u], order[swapIndex]);
        }
    };

    std::vector<std::size_t> patchOrder{};
    patchOrder.reserve(patchMatches.size());
    for (std::size_t index = 0; index < patchMatches.size(); ++index)
    {
        if (patchMatches[index].has_value())
        {
            patchOrder.push_back(index);
        }
    }
    shuffleOrder(patchOrder);

    for (const std::size_t index : patchOrder)
    {
        if (budgetExhausted)
        {
            break;
        }
        const std::size_t ruleIndex = *patchMatches[index];
        applyRule(
            program.rules[ruleIndex],
            ruleIndex,
            graph.leaves[index],
            kInvalidPcgRegion,
            ruleApplications[ruleIndex]--);
    }

    std::vector<std::size_t> boundaryOrder{};
    boundaryOrder.reserve(boundaryMatches.size());
    for (std::size_t index = 0; index < boundaryMatches.size(); ++index)
    {
        if (boundaryMatches[index].has_value())
        {
            boundaryOrder.push_back(index);
        }
    }
    shuffleOrder(boundaryOrder);

    for (const std::size_t index : boundaryOrder)
    {
        if (budgetExhausted)
        {
            break;
        }
        const std::size_t ruleIndex = *boundaryMatches[index];
        applyRule(
            program.rules[ruleIndex],
            ruleIndex,
            kInvalidPcgRegion,
            index,
            ruleApplications[ruleIndex]--);
    }

    // ------------------------------------------------------------------ result

    result.stats.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
                               .count();
    result.stats.rewrites = rewrites;
    result.stats.budgetExhausted = budgetExhausted;
    result.stats.rules = std::move(ruleStats);
    result.stats.totalInstances = instances.size();
    result.instances = std::move(instances);
    return true;
}

} // namespace mukki
