#include "PCG/PcgParser.h"
#include "PCG/PcgValidator.h"

#include <string>
#include <string_view>

#include <gtest/gtest.h>

namespace mukki
{
namespace
{

constexpr std::string_view kValidProgram = R"(
# Scenes/terrain.pcgg
catalog "catalog.json"

rule MeadowCover : patch {
  match {
    host: patch
    guard host.biome in { grassland, forest }
    guard host.slope <= 26 deg
    guard host.water == false
    guard host.area >= 40 m2
  }
  replace {
    g: scatter(host, density = 0.05 / m2, spacing = 0.20 m)
    a: asset(grass_clumps, source = g, variant = { VarA: 1, VarB: 1, VarC: 1 },
             scale = 0.6 .. 1.4, yaw = random, align = 0.25, sink = 0.05 m,
             limit = 2000, gi = false, castShadows = false)
    edge g -spawns-> a
  }
  embed { host.adjacent -> g }
}

rule ForestEdgeRocks : boundary {
  match {
    host: boundary
    guard host.patchA.biome in { forest, grassland }
    guard host.patchB.biome == rock
    guard host.slope <= 40 deg
  }
  replace {
    s: scatter(along host, spacing = 5 m .. 9 m, jitter = 0.35)
    a: asset(mossy_rock_formation, source = s, scale = 0.8 .. 1.5,
             align = 0.6, sink = 0.20 m, collision = true)
    edge s -spawns-> a
  }
  embed { host.adjacent -> s }
}
)";

PcgCatalog MakeCatalog()
{
    PcgCatalog catalog{};
    catalog.version = 1;

    PcgAsset grass{};
    grass.id = "grass_clumps";
    grass.name = "Grass Clumps";
    grass.role = "groundcover";
    grass.variants = {
        PcgAssetVariant{"VarA", {"SM_rbdoo_VarA"}},
        PcgAssetVariant{"VarB", {"SM_rbdoo_VarB"}},
        PcgAssetVariant{"VarC", {"SM_rbdoo_VarC"}},
    };
    catalog.assets.push_back(std::move(grass));

    PcgAsset rock{};
    rock.id = "mossy_rock_formation";
    rock.name = "Mossy Rock Formation";
    rock.role = "prop";
    rock.variants = {PcgAssetVariant{"default", {"plFhY_LOD0_TIER2_000"}}};
    catalog.assets.push_back(std::move(rock));
    return catalog;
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

const PcgNodeSpec* FindNode(const PcgRule& rule, std::string_view name)
{
    for (const PcgNodeSpec& node : rule.nodes)
    {
        if (node.name == name)
        {
            return &node;
        }
    }
    return nullptr;
}

TEST(PcgParser, ParsesAValidProgram)
{
    PcgAst ast{};
    std::string error{};
    ASSERT_TRUE(ParsePcgProgram(kValidProgram, ast, error)) << error;

    EXPECT_EQ(ast.catalog, "catalog.json");
    ASSERT_EQ(ast.rules.size(), 2u);

    const PcgRule& meadow = ast.rules[0];
    EXPECT_EQ(meadow.name, "MeadowCover");
    EXPECT_EQ(meadow.match.hostName, "host");
    EXPECT_EQ(meadow.match.hostType, "patch");
    ASSERT_EQ(meadow.match.guards.size(), 4u);
    EXPECT_EQ(meadow.match.guards[0].field, "biome");
    EXPECT_EQ(meadow.match.guards[0].op, "in");
    EXPECT_EQ(meadow.match.guards[0].value.kind, PcgValue::Kind::EnumSet);
    EXPECT_EQ(meadow.match.guards[0].value.values, (std::vector<std::string>{"grassland", "forest"}));
    EXPECT_EQ(meadow.match.guards[1].field, "slope");
    EXPECT_EQ(meadow.match.guards[1].op, "<=");
    EXPECT_FLOAT_EQ(meadow.match.guards[1].value.number, 26.0f);
    EXPECT_EQ(meadow.match.guards[1].value.unit, "deg");
    EXPECT_EQ(meadow.match.guards[2].op, "==");
    EXPECT_EQ(meadow.match.guards[2].value.kind, PcgValue::Kind::Bool);
    EXPECT_EQ(meadow.match.guards[2].value.text, "false");
    EXPECT_EQ(meadow.match.guards[3].field, "area");
    EXPECT_EQ(meadow.match.guards[3].value.unit, "m2");

    const PcgNodeSpec* scatter = FindNode(meadow, "g");
    ASSERT_NE(scatter, nullptr);
    EXPECT_EQ(scatter->type, "scatter");
    const PcgArgument* host = FindArgument(*scatter, "host");
    ASSERT_NE(host, nullptr);
    EXPECT_EQ(host->value.kind, PcgValue::Kind::Ident);
    EXPECT_EQ(host->value.text, "host");
    const PcgArgument* density = FindArgument(*scatter, "density");
    ASSERT_NE(density, nullptr);
    EXPECT_FLOAT_EQ(density->value.number, 0.05f);
    EXPECT_EQ(density->value.unit, "m2");

    const PcgNodeSpec* asset = FindNode(meadow, "a");
    ASSERT_NE(asset, nullptr);
    EXPECT_EQ(asset->type, "asset");
    const PcgArgument* id = FindArgument(*asset, "id");
    ASSERT_NE(id, nullptr);
    EXPECT_EQ(id->value.text, "grass_clumps");
    const PcgArgument* variant = FindArgument(*asset, "variant");
    ASSERT_NE(variant, nullptr);
    ASSERT_EQ(variant->value.kind, PcgValue::Kind::WeightedList);
    ASSERT_EQ(variant->value.weights.size(), 3u);
    EXPECT_EQ(variant->value.weights[0].first, "VarA");
    EXPECT_FLOAT_EQ(variant->value.weights[1].second, 1.0f);
    const PcgArgument* scale = FindArgument(*asset, "scale");
    ASSERT_NE(scale, nullptr);
    EXPECT_EQ(scale->value.kind, PcgValue::Kind::Range);
    EXPECT_FLOAT_EQ(scale->value.number, 0.6f);
    EXPECT_FLOAT_EQ(scale->value.number2, 1.4f);
    const PcgArgument* yaw = FindArgument(*asset, "yaw");
    ASSERT_NE(yaw, nullptr);
    EXPECT_EQ(yaw->value.kind, PcgValue::Kind::Ident);
    EXPECT_EQ(yaw->value.text, "random");
    const PcgArgument* gi = FindArgument(*asset, "gi");
    ASSERT_NE(gi, nullptr);
    EXPECT_EQ(gi->value.kind, PcgValue::Kind::Bool);
    EXPECT_EQ(gi->value.text, "false");

    ASSERT_EQ(meadow.edges.size(), 1u);
    EXPECT_EQ(meadow.edges[0].from, "g");
    EXPECT_EQ(meadow.edges[0].type, "spawns");
    EXPECT_EQ(meadow.edges[0].to, "a");
    ASSERT_EQ(meadow.embeds.size(), 1u);
    EXPECT_EQ(meadow.embeds[0].sourceField, "adjacent");
    EXPECT_EQ(meadow.embeds[0].target, "g");

    const PcgRule& rocks = ast.rules[1];
    EXPECT_EQ(rocks.match.hostType, "boundary");
    ASSERT_EQ(rocks.match.guards.size(), 3u);
    EXPECT_EQ(rocks.match.guards[0].field, "patchA.biome");
    EXPECT_EQ(rocks.match.guards[1].field, "patchB.biome");
    EXPECT_EQ(rocks.match.guards[1].value.text, "rock");
    const PcgNodeSpec* boundaryScatter = FindNode(rocks, "s");
    ASSERT_NE(boundaryScatter, nullptr);
    const PcgArgument* along = FindArgument(*boundaryScatter, "along");
    ASSERT_NE(along, nullptr);
    EXPECT_EQ(along->value.text, "host");
    const PcgArgument* spacing = FindArgument(*boundaryScatter, "spacing");
    ASSERT_NE(spacing, nullptr);
    EXPECT_EQ(spacing->value.kind, PcgValue::Kind::Range);
    EXPECT_FLOAT_EQ(spacing->value.number, 5.0f);
    EXPECT_FLOAT_EQ(spacing->value.number2, 9.0f);
    EXPECT_EQ(spacing->value.unit, "m");
}

TEST(PcgParser, ReportsSyntaxErrorsWithPositions)
{
    const auto expectFailure = [](std::string_view source, const char* expected) {
        PcgAst ast{};
        std::string error{};
        EXPECT_FALSE(ParsePcgProgram(source, ast, error));
        EXPECT_NE(error.find(':'), std::string::npos);
        EXPECT_NE(error.find(expected), std::string::npos) << "error was: " << error;
    };

    expectFailure("rule Broken patch {}", "expected");
    expectFailure("rule Broken : patch { match { host: patch guard host.slope = 5 } replace { x: skip() } }",
                  "operator");
    expectFailure("rule Broken : patch { match { host: patch } replace { x: skip() ", "expected");
    expectFailure("rule Broken : patch { match { host: patch } replace { x: skip() \"oops }",
                  "unterminated string");
    expectFailure("$", "unexpected character");
    expectFailure("catalog 5", "expected a string");
    expectFailure("rule Broken : patch { match { host: patch } }", "no replace block");
    expectFailure("rule Broken : patch { replace { x: skip() } }", "no match block");
    expectFailure("rule Broken : patch { match { host: patch } replace { x: skip() } junk }",
                  "expected 'match'");
    expectFailure(
        "rule Broken : patch { match { host: patch } replace { 5: skip() } }",
        "expected a node name");
    expectFailure(
        "rule Broken : patch { match { host: patch } replace { x: skip() } embed { host.bogus x } }",
        "expected '->'");
}

TEST(PcgValidator, AcceptsTheExampleProgram)
{
    PcgAst ast{};
    std::string error{};
    ASSERT_TRUE(ParsePcgProgram(kValidProgram, ast, error)) << error;

    const PcgCatalog catalog = MakeCatalog();
    EXPECT_TRUE(ValidatePcgProgram(ast, catalog, error)) << error;
}

TEST(PcgValidator, AcceptsClusterMembers)
{
    const PcgCatalog catalog = MakeCatalog();
    constexpr std::string_view kProgram = R"(
catalog "c"
rule Clumps : patch {
  match { host: patch }
  replace {
    c: cluster(host, radius = 1.5 m .. 3.5 m, count = 4 .. 8, members = 8 .. 14)
    a: asset(grass_clumps, source = c)
    edge c -spawns-> a
  }
}
)";

    PcgAst ast{};
    std::string error{};
    ASSERT_TRUE(ParsePcgProgram(kProgram, ast, error)) << error;
    EXPECT_TRUE(ValidatePcgProgram(ast, catalog, error)) << error;
}

TEST(PcgValidator, RejectsSemanticErrors)
{
    const PcgCatalog catalog = MakeCatalog();
    const auto expectFailure = [&catalog](std::string_view rule, const char* expected) {
        const std::string program = std::string{"catalog \"c\"\n"} + std::string{rule};
        PcgAst ast{};
        std::string error{};
        ASSERT_TRUE(ParsePcgProgram(program, ast, error)) << error;
        EXPECT_FALSE(ValidatePcgProgram(ast, catalog, error));
        EXPECT_NE(error.find(expected), std::string::npos) << "error was: " << error;
    };

    expectFailure(
        "rule A : meadow { match { host: meadow } replace { x: skip() } }",
        "unknown host type");
    expectFailure(
        "rule A : patch { match { host: patch guard host.bogus < 1 } replace { x: skip() } }",
        "unknown guard field");
    expectFailure(
        "rule A : patch { match { host: patch guard host.slope in { rock } } replace { x: skip() } }",
        "only valid on biome fields");
    expectFailure(
        "rule A : patch { match { host: patch guard host.biome in { tundra } } replace { x: skip() } }",
        "unknown biome");
    expectFailure(
        "rule A : patch { match { host: patch guard host.slope <= 26 m } replace { x: skip() } }",
        "does not fit");
    expectFailure(
        "rule A : patch { match { host: patch guard host.height == true } replace { x: skip() } }",
        "only valid on water guards");
    expectFailure(
        "rule A : patch { match { host: patch } replace { x: asset(missing_asset) } }",
        "unknown catalog asset");
    expectFailure(
        "rule A : patch { match { host: patch } replace { x: asset(grass_clumps, variant = { Nope: 1 }) } }",
        "has no variant");
    expectFailure(
        "rule A : patch { match { host: patch } replace { x: asset(grass_clumps, variant = { VarA: 0 }) } }",
        "positive");
    expectFailure(
        "rule A : patch { match { host: patch } replace { x: asset(grass_clumps, source = missing) } }",
        "unknown node");
    expectFailure(
        "rule A : patch { match { host: patch } replace { g: scatter(host) a: asset(grass_clumps, source = g) edge g -bogus-> a } }",
        "unknown edge type");
    expectFailure(
        "rule A : patch { match { host: patch } replace { x: skip() } embed { host.adjacent -> missing } }",
        "not a declared node");
    expectFailure(
        "rule A : patch { match { host: patch } replace { x: skip() } embed { host.bogus -> x } }",
        "unknown embed source");
    expectFailure(
        "rule A : patch { match { host: patch } replace { g: scatter(host) } }",
        "must declare an asset or skip node");
    expectFailure(
        "rule A : patch { match { host: patch } replace { x: skip() x: skip() } }",
        "duplicate node name");
    expectFailure(
        "rule A : patch { match { host: patch } replace { x: skip(density = 1) } }",
        "take no arguments");
    expectFailure(
        "rule A : patch { match { host: patch } replace { x: thing() y: skip() } }",
        "unknown node type");
    expectFailure(
        "rule A : patch { match { host: patch } replace { x: skip(limit = 3) } }",
        "take no arguments");

    // Duplicate rule names and unknown scatter arguments.
    const std::string duplicateRules = R"(
rule A : patch { match { host: patch } replace { x: skip() } }
rule A : patch { match { host: patch } replace { x: skip() } }
)";
    PcgAst duplicateAst{};
    std::string duplicateError{};
    ASSERT_TRUE(ParsePcgProgram(duplicateRules, duplicateAst, duplicateError));
    EXPECT_FALSE(ValidatePcgProgram(duplicateAst, catalog, duplicateError));
    EXPECT_NE(duplicateError.find("duplicate rule name"), std::string::npos);

    expectFailure(
        "rule A : patch { match { host: patch } replace { g: scatter(host, members = 3) a: asset(grass_clumps, source = g) } }",
        "only cluster");

    expectFailure(
        "rule A : patch { match { host: patch } replace { g: scatter(host, bogus = 1) a: asset(grass_clumps, source = g) } }",
        "unknown argument");
}

TEST(PcgParser, SkipsCommentsAndWhitespace)
{
    const std::string source = R"(
# leading comment
rule A : patch {
  # inline
  match { host: patch } # trailing
  replace { x: skip() }
}
)";
    PcgAst ast{};
    std::string error{};
    ASSERT_TRUE(ParsePcgProgram(source, ast, error)) << error;
    ASSERT_EQ(ast.rules.size(), 1u);
    EXPECT_EQ(ast.rules[0].name, "A");
}

} // namespace
} // namespace mukki
