#include "PCG/PcgValidator.h"
#include "Terrain/TerrainTypes.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <unordered_set>

namespace mukki
{
namespace
{

std::string RuleError(const PcgRule& rule, const std::string& message)
{
    return "rule '" + rule.name + "' (line " + std::to_string(rule.line) + "): " + message;
}

bool IsTerrainBiomeName(std::string_view name)
{
    for (std::uint32_t biome = 0; biome < kTerrainBiomeCount; ++biome)
    {
        if (TerrainBiomeName(static_cast<TerrainBiome>(biome)) == name)
        {
            return true;
        }
    }
    return false;
}

// Fields queryable on each built-in host type.
bool IsValidField(std::string_view hostType, std::string_view field)
{
    const auto equals = [field](const char* candidate) { return field == candidate; };

    if (hostType == "patch")
    {
        return equals("biome") || equals("slope") || equals("height") || equals("moisture") ||
               equals("water") || equals("area") || equals("normalY");
    }
    if (hostType == "boundary")
    {
        return equals("length") || equals("slope") || equals("height") || equals("water") ||
               equals("patchA.biome") || equals("patchB.biome") ||
               equals("patchA.slope") || equals("patchB.slope") ||
               equals("patchA.height") || equals("patchB.height") ||
               equals("patchA.water") || equals("patchB.water");
    }
    if (hostType == "region")
    {
        return equals("depth") || equals("size") || equals("biome") || equals("slope") ||
               equals("height") || equals("water") || equals("entropy") || equals("moisture");
    }
    return false;
}

bool IsBiomeField(std::string_view field)
{
    return field == "biome" || field == "patchA.biome" || field == "patchB.biome";
}

bool IsWaterField(std::string_view field)
{
    return field == "water" || field == "patchA.water" || field == "patchB.water";
}

bool IsSlopeField(std::string_view field)
{
    return field == "slope" || field == "patchA.slope" || field == "patchB.slope";
}

bool IsLengthField(std::string_view field)
{
    return field == "height" || field == "length" || field == "size" ||
           field == "patchA.height" || field == "patchB.height";
}

bool IsAreaField(std::string_view field)
{
    return field == "area";
}

bool CheckUnit(const PcgValue& value, std::string_view field, const PcgRule& rule, std::string& error)
{
    if (value.kind != PcgValue::Kind::Number && value.kind != PcgValue::Kind::Range)
    {
        return true;
    }
    if (value.unit.empty())
    {
        return true;
    }

    const auto allowed = [&value](const char* unit) { return value.unit == unit; };
    if (IsSlopeField(field) && allowed("deg"))
    {
        return true;
    }
    if (IsLengthField(field) && allowed("m"))
    {
        return true;
    }
    if (IsAreaField(field) && allowed("m2"))
    {
        return true;
    }

    error = RuleError(rule, "unit '" + value.unit + "' does not fit guard field '" + std::string{field} + "'");
    return false;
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

bool ValidateGuards(const PcgRule& rule, std::string& error)
{
    for (const PcgGuard& guard : rule.match.guards)
    {
        if (!IsValidField(rule.match.hostType, guard.field))
        {
            error = RuleError(
                rule,
                "unknown guard field '" + guard.field + "' for host type '" + rule.match.hostType + "'");
            return false;
        }

        if (guard.op == "in")
        {
            if (!IsBiomeField(guard.field))
            {
                error = RuleError(rule, "'in' is only valid on biome fields");
                return false;
            }
            if (guard.value.kind != PcgValue::Kind::EnumSet)
            {
                error = RuleError(rule, "'in' requires a biome set like { grassland, forest }");
                return false;
            }
            for (const std::string& biome : guard.value.values)
            {
                if (!IsTerrainBiomeName(biome))
                {
                    error = RuleError(rule, "unknown biome '" + biome + "' in the guard set");
                    return false;
                }
            }
        }
        else
        {
            if (guard.value.kind == PcgValue::Kind::EnumSet ||
                guard.value.kind == PcgValue::Kind::WeightedList)
            {
                error = RuleError(rule, "a comparison operator requires a scalar value");
                return false;
            }
            if (guard.value.kind == PcgValue::Kind::Bool && !IsWaterField(guard.field))
            {
                error = RuleError(rule, "a boolean value is only valid on water guards");
                return false;
            }
            if (guard.value.kind != PcgValue::Kind::Bool &&
                !CheckUnit(guard.value, guard.field, rule, error))
            {
                return false;
            }
        }
    }
    return true;
}

bool ValidateNode(const PcgRule& rule, const PcgNodeSpec& node, const PcgCatalog& catalog,
                  const std::unordered_set<std::string>& nodeNames, std::string& error)
{
    const auto nodeError = [&rule, &node](const std::string& message) {
        return RuleError(rule, "node '" + node.name + "' (line " + std::to_string(node.line) +
                                   "): " + message);
    };

    if (node.type != "scatter" && node.type != "cluster" && node.type != "asset" &&
        node.type != "skip")
    {
        error = nodeError("unknown node type '" + node.type + "'");
        return false;
    }

    std::unordered_set<std::string> seenArgs{};
    for (const PcgArgument& argument : node.args)
    {
        if (!seenArgs.insert(argument.name).second)
        {
            error = nodeError("duplicate argument '" + argument.name + "'");
            return false;
        }
    }

    if (node.type == "skip")
    {
        if (!node.args.empty())
        {
            error = nodeError("skip nodes take no arguments");
            return false;
        }
        return true;
    }

    if (node.type == "scatter" || node.type == "cluster")
    {
        for (const PcgArgument& argument : node.args)
        {
            const bool isHostArg = argument.name == "host" || argument.name == "along";
            const bool known = isHostArg || argument.name == "density" ||
                               argument.name == "spacing" || argument.name == "jitter" ||
                               argument.name == "radius" || argument.name == "count" ||
                               argument.name == "members";
            if (!known)
            {
                error = nodeError("unknown argument '" + argument.name + "'");
                return false;
            }
            if (argument.name == "density" && node.type == "cluster")
            {
                error = nodeError("cluster nodes do not take a density");
                return false;
            }
            if (argument.name == "members" && node.type != "cluster")
            {
                error = nodeError("only cluster nodes take members");
                return false;
            }
            if (isHostArg && argument.value.kind != PcgValue::Kind::Ident)
            {
                error = nodeError("the host argument must be a node name");
                return false;
            }
        }
        return true;
    }

    // asset nodes.
    const PcgArgument* idArgument = FindArgument(node, "id");
    if (idArgument == nullptr || idArgument->value.kind != PcgValue::Kind::Ident)
    {
        error = nodeError("asset nodes require a catalog id, e.g. asset(mossy_rock_formation)");
        return false;
    }

    const PcgAsset* asset = FindPcgAsset(catalog, idArgument->value.text);
    if (asset == nullptr)
    {
        error = nodeError("unknown catalog asset '" + idArgument->value.text + "'");
        return false;
    }

    for (const PcgArgument& argument : node.args)
    {
        const bool known =
            argument.name == "id" || argument.name == "source" || argument.name == "variant" ||
            argument.name == "scale" || argument.name == "yaw" || argument.name == "align" ||
            argument.name == "sink" || argument.name == "limit" || argument.name == "gi" ||
            argument.name == "castShadows" || argument.name == "collision" ||
            argument.name == "clearance";
        if (!known)
        {
            error = nodeError("unknown argument '" + argument.name + "'");
            return false;
        }
        if ((argument.name == "gi" || argument.name == "castShadows" ||
             argument.name == "collision") &&
            argument.value.kind != PcgValue::Kind::Bool)
        {
            error = nodeError("'" + argument.name + "' requires true or false");
            return false;
        }
        if (argument.name == "clearance" && argument.value.kind != PcgValue::Kind::Number &&
            argument.value.kind != PcgValue::Kind::Range)
        {
            error = nodeError("'clearance' requires a distance in metres");
            return false;
        }
    }

    if (const PcgArgument* variant = FindArgument(node, "variant"); variant != nullptr)
    {
        if (variant->value.kind != PcgValue::Kind::WeightedList)
        {
            error = nodeError("'variant' requires a weighted list like { A: 1, B: 2 }");
            return false;
        }
        for (const auto& entry : variant->value.weights)
        {
            if (entry.second <= 0.0f)
            {
                error = nodeError("variant weights must be positive");
                return false;
            }
            const auto matches = std::find_if(
                asset->variants.begin(),
                asset->variants.end(),
                [&entry](const PcgAssetVariant& assetVariant) { return assetVariant.id == entry.first; });
            if (matches == asset->variants.end())
            {
                error = nodeError("asset '" + asset->id + "' has no variant '" + entry.first + "'");
                return false;
            }
        }
    }

    if (const PcgArgument* source = FindArgument(node, "source"); source != nullptr)
    {
        if (source->value.kind != PcgValue::Kind::Ident)
        {
            error = nodeError("'source' must reference a scatter or cluster node");
            return false;
        }
        const bool isHost = source->value.text == "host";
        const bool isNode = nodeNames.count(source->value.text) > 0u;
        if (!isHost && !isNode)
        {
            error = nodeError("'source' references unknown node '" + source->value.text + "'");
            return false;
        }
        if (isNode)
        {
            const auto referenced = std::find_if(
                rule.nodes.begin(),
                rule.nodes.end(),
                [&source](const PcgNodeSpec& candidate) { return candidate.name == source->value.text; });
            if (referenced == rule.nodes.end() ||
                (referenced->type != "scatter" && referenced->type != "cluster"))
            {
                error = nodeError("'source' must reference a scatter or cluster node");
                return false;
            }
        }
    }
    return true;
}

} // namespace

bool ValidatePcgProgram(const PcgAst& ast, const PcgCatalog& catalog, std::string& error)
{
    error.clear();

    std::unordered_set<std::string> ruleNames{};
    for (const PcgRule& rule : ast.rules)
    {
        if (!ruleNames.insert(rule.name).second)
        {
            error = RuleError(rule, "duplicate rule name '" + rule.name + "'");
            return false;
        }

        if (rule.match.hostName != "host")
        {
            error = RuleError(rule, "the match host must be named 'host'");
            return false;
        }
        if (rule.match.hostType != "patch" && rule.match.hostType != "boundary" &&
            rule.match.hostType != "region")
        {
            error = RuleError(rule, "unknown host type '" + rule.match.hostType + "'");
            return false;
        }

        if (!ValidateGuards(rule, error))
        {
            return false;
        }

        std::unordered_set<std::string> nodeNames{};
        for (const PcgNodeSpec& node : rule.nodes)
        {
            if (!nodeNames.insert(node.name).second)
            {
                error = RuleError(rule, "duplicate node name '" + node.name + "'");
                return false;
            }
            if (node.name == "host")
            {
                error = RuleError(rule, "node names must not shadow 'host'");
                return false;
            }
        }

        bool producesOutput = false;
        for (const PcgNodeSpec& node : rule.nodes)
        {
            if (node.type == "asset" || node.type == "skip")
            {
                producesOutput = true;
            }
            if (!ValidateNode(rule, node, catalog, nodeNames, error))
            {
                return false;
            }
        }
        if (!producesOutput)
        {
            error = RuleError(rule, "the replace block must declare an asset or skip node");
            return false;
        }

        for (const PcgEdge& edge : rule.edges)
        {
            if (nodeNames.count(edge.from) == 0u)
            {
                error = RuleError(rule, "edge source '" + edge.from + "' is not a declared node");
                return false;
            }
            if (nodeNames.count(edge.to) == 0u)
            {
                error = RuleError(rule, "edge target '" + edge.to + "' is not a declared node");
                return false;
            }
            if (edge.type != "spawns" && edge.type != "contains" && edge.type != "adjacent" &&
                edge.type != "near")
            {
                error = RuleError(rule, "unknown edge type '" + edge.type + "'");
                return false;
            }
        }

        for (const PcgEmbed& embed : rule.embeds)
        {
            if (embed.sourceField != "adjacent" && embed.sourceField != "contains")
            {
                error = RuleError(
                    rule,
                    "unknown embed source 'host." + embed.sourceField + "'");
                return false;
            }
            if (nodeNames.count(embed.target) == 0u)
            {
                error = RuleError(rule, "embed target '" + embed.target + "' is not a declared node");
                return false;
            }
        }
    }
    return true;
}

} // namespace mukki
