#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace mukki
{

// A literal value in a guard or node argument. `Range` holds number..number2, `EnumSet` bare
// identifiers (biome sets), `WeightedList` identifier:weight pairs (asset variants).
struct PcgValue
{
    enum class Kind : std::uint8_t
    {
        Number,
        Range,
        String,
        Bool,
        Ident,
        EnumSet,
        WeightedList,
    };

    Kind kind = Kind::Number;
    float number = 0.0f;
    float number2 = 0.0f;
    std::string text{}; // String / Ident / Bool ("true"/"false")
    // Optional unit attached to a number or range ("deg", "m", "m2", "x", ...).
    std::string unit{};
    std::vector<std::string> values{};
    std::vector<std::pair<std::string, float>> weights{};
};

struct PcgArgument
{
    std::string name{};
    PcgValue value{};
};

// One node declared inside a rule's replace block (scatter/cluster/asset/skip).
struct PcgNodeSpec
{
    std::string name{};
    std::string type{};
    std::vector<PcgArgument> args{};
    int line = 0;
};

struct PcgGuard
{
    std::string field{}; // "biome", "slope", "patchA.biome", ...
    std::string op{};    // "in", "==", "!=", "<", "<=", ">", ">="
    PcgValue value{};
    int line = 0;
};

struct PcgMatch
{
    std::string hostName = "host";
    std::string hostType{};
    std::vector<PcgGuard> guards{};
    int line = 0;
};

struct PcgEdge
{
    std::string from{};
    std::string to{};
    std::string type{};
    int line = 0;
};

// `host.<field> -> target` inside an embed block.
struct PcgEmbed
{
    std::string sourceField{};
    std::string target{};
    int line = 0;
};

struct PcgRule
{
    std::string name{};
    PcgMatch match{};
    std::vector<PcgNodeSpec> nodes{};
    std::vector<PcgEdge> edges{};
    std::vector<PcgEmbed> embeds{};
    int line = 0;
};

struct PcgAst
{
    std::string catalog{};
    std::vector<PcgRule> rules{};
};

} // namespace mukki
