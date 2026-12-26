#include "Assets/ModelAssetInfo.h"
#include "ECS/Ecs.h"
#include "Physics/PhysicsSystem.h"
#include "Scene/RenderSnapshot.h"
#include "Scene/SceneBinary.h"
#include "Scene/SceneComponentRegistry.h"
#include "Scene/SceneComponents.h"
#include "Scene/SceneJson.h"
#include "Scene/SceneLoader.h"
#include "Scene/SceneSystems.h"
#include "Utilities/PathUtils.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <new>
#include <string>
#include <string_view>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <nlohmann/json.hpp>

namespace ecs_scene_test
{

struct SceneTag
{
    int value = 0;
    std::string label{};
};

} // namespace ecs_scene_test

MRE_COMPONENT_TYPE(ecs_scene_test::SceneTag, "Test.SceneTag")

namespace mukki
{

template <>
struct ComponentJsonTraits<ecs_scene_test::SceneTag>
{
    static constexpr std::uint32_t kVersion = 1;

    static std::string ToJson(const ecs_scene_test::SceneTag& value)
    {
        return nlohmann::json{{"value", value.value}, {"label", value.label}}.dump();
    }

    static bool FromJson(std::string_view json, ecs_scene_test::SceneTag& value, std::string& error)
    {
        const nlohmann::json node = nlohmann::json::parse(json.begin(), json.end(), nullptr, false);
        if (node.is_discarded() || !node.is_object() || !node.contains("value") || !node.contains("label"))
        {
            error = "SceneTag payload must contain value and label";
            return false;
        }
        value.value = node["value"].get<int>();
        value.label = node["label"].get<std::string>();
        return true;
    }
};

} // namespace mukki

namespace
{

using namespace ecs_scene_test;

mukki::SceneDescription MakeScene()
{
    mukki::SceneDescription scene{};
    scene.name = "ECS Scene";
    scene.assetRoot = "assets";

    mukki::SceneObject object{};
    object.name = "Hero";
    object.modelPath = "models/hero.gltf";
    object.position = glm::vec3{1.0f, 2.0f, 3.0f};
    object.rotation = glm::vec3{0.0f, 90.0f, 0.0f};
    object.modelRotation = glm::vec3{0.0f, 0.0f, 15.0f};
    object.scale = glm::vec3{2.0f, 2.0f, 2.0f};
    object.physics.body = mukki::ScenePhysicsBody::Static;
    object.physics.shape = mukki::ScenePhysicsShape::Box;
    object.components.push_back(mukki::SceneComponentData{"Test.SceneTag", 1u, R"({"value":42,"label":"hero"})"});
    scene.objects.push_back(object);

    mukki::SceneObject plain{};
    plain.name = "Plain";
    plain.modelPath = "models/plain.gltf";
    plain.position = glm::vec3{-4.0f, 0.0f, 1.0f};
    scene.objects.push_back(plain);

    mukki::SceneLight sceneLight{};
    sceneLight.name = "Sun";
    sceneLight.light.type = mukki::LightType::Directional;
    sceneLight.light.direction = glm::vec3{0.0f, -1.0f, 0.0f};
    sceneLight.light.intensity = 2.5f;
    scene.lights.push_back(sceneLight);

    mukki::SceneProbe probe{};
    probe.name = "Probe";
    probe.position = glm::vec3{0.0f, 1.0f, 0.0f};
    probe.radius = 0.75f;
    probe.enabled = true;
    scene.probes.push_back(probe);

    scene.playerPlane = "Hero";
    return scene;
}

TEST(EcsScene, SceneJsonAndBinaryRoundTripGenericComponents)
{
    const mukki::SceneDescription scene = MakeScene();
    const std::string serialized = mukki::SceneJson::Serialize(scene);
    const nlohmann::json parsedJson = nlohmann::json::parse(serialized);
    ASSERT_TRUE(parsedJson.contains("objects"));
    ASSERT_EQ(parsedJson["objects"].size(), 2u);
    ASSERT_TRUE(parsedJson["objects"][0].contains("components"));
    EXPECT_EQ(parsedJson["objects"][0]["components"]["Test.SceneTag"]["value"].get<int>(), 42);

    mukki::SceneDescription fromJson{};
    std::string error{};
    ASSERT_TRUE(mukki::SceneJson::Parse(serialized, std::filesystem::path{"scenes"}, fromJson, error)) << error;
    ASSERT_EQ(fromJson.objects.size(), 2u);
    ASSERT_EQ(fromJson.objects[0].components.size(), 1u);
    EXPECT_EQ(fromJson.objects[0].components[0].name, "Test.SceneTag");
    EXPECT_EQ(fromJson.objects[0].components[0].version, 1u);
    EXPECT_EQ(fromJson.objects[0].components[0].json, R"({"label":"hero","value":42})");

    EXPECT_EQ(mukki::SceneBinary::kVersion, 17u);
    const std::vector<std::byte> data = mukki::SceneBinary::Encode(scene);
    mukki::SceneDescription fromBinary{};
    ASSERT_TRUE(mukki::SceneBinary::Decode(data, fromBinary, error)) << error;
    ASSERT_EQ(fromBinary.objects.size(), 2u);
    ASSERT_EQ(fromBinary.objects[0].components.size(), 1u);
    EXPECT_EQ(fromBinary.objects[0].components[0].name, "Test.SceneTag");
    EXPECT_EQ(fromBinary.objects[0].components[0].version, 1u);
    const nlohmann::json payload = nlohmann::json::parse(fromBinary.objects[0].components[0].json);
    EXPECT_EQ(payload["value"].get<int>(), 42);
    EXPECT_TRUE(fromBinary.objects[1].components.empty());
    EXPECT_EQ(fromBinary.playerPlane, "Hero");
}

TEST(EcsScene, LoaderBuildsEngineAndGameComponents)
{
    const mukki::SceneDescription scene = MakeScene();
    mukki::SceneComponentRegistry registry{};
    mukki::RegisterEngineSceneComponents(registry);
    registry.Register<SceneTag>();

    mukki::World world{};
    mukki::SceneLoadResult result{};
    std::string error{};
    ASSERT_TRUE(mukki::SceneLoader::Load(scene, world, registry, result, error)) << error;

    ASSERT_EQ(result.objects.size(), 2u);
    ASSERT_EQ(result.lights.size(), 1u);
    ASSERT_EQ(result.probes.size(), 1u);
    EXPECT_EQ(result.playerEntity, result.objects[0]);
    EXPECT_EQ(result.playerObjectIndex, 0u);
    EXPECT_EQ(world.GetEntityCount(), 4u);

    const mukki::Entity hero = result.objects[0];
    EXPECT_EQ(world.Get<mukki::NameComponent>(hero).name, "Hero");
    const mukki::LocalTransform& transform = world.Get<mukki::LocalTransform>(hero);
    EXPECT_FLOAT_EQ(transform.position.x, 1.0f);
    EXPECT_FLOAT_EQ(transform.position.y, 2.0f);
    EXPECT_FLOAT_EQ(transform.position.z, 3.0f);
    EXPECT_FLOAT_EQ(transform.scale.x, 2.0f);
    const glm::quat expectedRotation = mukki::BuildRotation(glm::vec3{0.0f, 90.0f, 0.0f});
    EXPECT_NEAR(std::abs(glm::dot(transform.rotation, expectedRotation)), 1.0f, 1.0e-4f);
    EXPECT_EQ(std::filesystem::path{world.Get<mukki::MeshRenderer>(hero).modelPath}.generic_string(),
              "assets/models/hero.gltf");
    EXPECT_EQ(world.Get<mukki::RenderObjectId>(hero).value, 1u);
    EXPECT_NEAR(world.Get<mukki::WorldTransform>(hero).matrix[0][0], transform.ToMatrix()[0][0], 1.0e-5f);

    EXPECT_TRUE(world.Has<mukki::RigidBody>(hero));
    EXPECT_EQ(world.Get<mukki::RigidBody>(hero).body, mukki::ScenePhysicsBody::Static);
    EXPECT_TRUE(world.Has<mukki::Collider>(hero));
    EXPECT_FALSE(world.Has<mukki::RigidBody>(result.objects[1]));

    const SceneTag& tag = world.Get<SceneTag>(hero);
    EXPECT_EQ(tag.value, 42);
    EXPECT_EQ(tag.label, "hero");

    EXPECT_EQ(world.Get<mukki::NameComponent>(result.lights[0]).name, "Sun");
    EXPECT_EQ(world.Get<mukki::LightComponent>(result.lights[0]).light.type, mukki::LightType::Directional);
    EXPECT_FLOAT_EQ(world.Get<mukki::GiProbeComponent>(result.probes[0]).radius, 0.75f);
}

TEST(EcsScene, LoaderReportsUnknownComponentsAndVersionMismatches)
{
    mukki::SceneComponentRegistry registry{};
    mukki::RegisterEngineSceneComponents(registry);
    registry.Register<SceneTag>();
    mukki::SceneLoadResult result{};
    std::string error{};

    mukki::SceneDescription unknown = MakeScene();
    unknown.objects[0].components[0].name = "Missing.Component";
    {
        mukki::World world{};
        EXPECT_FALSE(mukki::SceneLoader::Load(unknown, world, registry, result, error));
        EXPECT_NE(error.find("unknown component 'Missing.Component'"), std::string::npos);
        EXPECT_NE(error.find("Hero"), std::string::npos);
    }

    mukki::SceneDescription badVersion = MakeScene();
    badVersion.objects[0].components[0].version = 2u;
    {
        mukki::World world{};
        EXPECT_FALSE(mukki::SceneLoader::Load(badVersion, world, registry, result, error));
        EXPECT_NE(error.find("schema version 2"), std::string::npos);
    }

    mukki::SceneDescription badPayload = MakeScene();
    badPayload.objects[0].components[0].json = "not json";
    {
        mukki::World world{};
        EXPECT_FALSE(mukki::SceneLoader::Load(badPayload, world, registry, result, error));
        EXPECT_NE(error.find("Test.SceneTag"), std::string::npos);
    }
}

TEST(EcsScene, TransformPropagationAndRenderExtractionFillTheSnapshot)
{
    mukki::SceneDescription scene = MakeScene();
    scene.objects[0].components.clear();
    mukki::SceneComponentRegistry registry{};
    mukki::RegisterEngineSceneComponents(registry);

    mukki::World world{};
    mukki::SceneLoadResult result{};
    std::string error{};
    ASSERT_TRUE(mukki::SceneLoader::Load(scene, world, registry, result, error)) << error;

    const mukki::Entity tracerEntity = world.Create();
    world.Emplace<mukki::TracerLine>(
        tracerEntity,
        mukki::TracerLine{glm::vec3{1.0f, 2.0f, 3.0f}, glm::vec3{4.0f, 5.0f, 6.0f}, glm::vec4{1.0f, 0.5f, 0.0f, 1.0f}});

    const mukki::Entity dynamicMesh = world.Create();
    mukki::LocalTransform dynamicTransform{};
    dynamicTransform.position = glm::vec3{7.0f, 8.0f, 9.0f};
    world.Emplace<mukki::LocalTransform>(dynamicMesh, dynamicTransform);
    world.Emplace<mukki::WorldTransform>(dynamicMesh, mukki::WorldTransform{dynamicTransform.ToMatrix()});
    world.Emplace<mukki::MeshRenderer>(dynamicMesh, mukki::MeshRenderer{"dynamic.gltf", true});
    world.Emplace<mukki::RenderObjectId>(dynamicMesh, mukki::RenderObjectId{0});

    mukki::Scheduler scheduler{world};
    auto transformSystem = std::make_unique<mukki::TransformPropagationSystem>();
    auto extractSystem = std::make_unique<mukki::RenderExtractSystem>();
    mukki::RenderExtractSystem* extractPtr = extractSystem.get();
    ASSERT_TRUE(scheduler.AddSystem(std::move(transformSystem)));
    ASSERT_TRUE(scheduler.AddSystem(std::move(extractSystem)));
    ASSERT_TRUE(scheduler.Build()) << scheduler.GetLastBuildError();

    const glm::vec3 before = world.Get<mukki::LocalTransform>(result.objects[0]).position;
    world.Get<mukki::LocalTransform>(result.objects[0]).position += glm::vec3{1.0f, 0.0f, 0.0f};
    mukki::FrameContext frame{world, 0.016f};
    ASSERT_TRUE(scheduler.Execute(frame));
    EXPECT_NEAR(world.Get<mukki::WorldTransform>(result.objects[0]).matrix[3][0], before.x + 1.0f, 1.0e-4f);

    const mukki::RenderSnapshot& snapshot = extractPtr->GetSnapshot();
    EXPECT_EQ(snapshot.revision, 1u);
    ASSERT_EQ(snapshot.meshes.size(), 3u); // Hero, Plain, dynamicMesh
    bool sawHero = false;
    bool sawDynamic = false;
    for (const mukki::RenderMeshInstance& mesh : snapshot.meshes)
    {
        if (mesh.objectId == 1u)
        {
            sawHero = true;
            EXPECT_EQ(std::filesystem::path{mesh.modelPath}.generic_string(), "assets/models/hero.gltf");
            EXPECT_NEAR(mesh.transform[3][0], before.x + 1.0f, 1.0e-4f);
        }
        if (mesh.modelPath == "dynamic.gltf")
        {
            sawDynamic = true;
            EXPECT_GE(mesh.objectId, 0x400000000ull);
            EXPECT_NEAR(mesh.transform[3][1], 8.0f, 1.0e-4f);
        }
    }
    EXPECT_TRUE(sawHero);
    EXPECT_TRUE(sawDynamic);
    ASSERT_EQ(snapshot.lights.size(), 1u);
    EXPECT_EQ(snapshot.lights[0].light.type, mukki::LightType::Directional);
    EXPECT_FLOAT_EQ(snapshot.lights[0].light.intensity, 2.5f);
    ASSERT_EQ(snapshot.probes.size(), 1u);
    EXPECT_FLOAT_EQ(snapshot.probes[0].radius, 0.75f);
    ASSERT_EQ(snapshot.lines.size(), 1u);
    EXPECT_FLOAT_EQ(snapshot.lines[0].to.z, 6.0f);
}

TEST(EcsScene, PhysicsSystemCreatesStepsAndSyncsDynamicBodies)
{
    mukki::World world{};
    world.RegisterComponent<mukki::Collider>();
    world.RegisterComponent<mukki::MeshRenderer>();
    world.RegisterComponent<mukki::RigidBody>();
    world.RegisterComponent<mukki::LocalTransform>();
    world.RegisterComponent<mukki::WorldTransform>();

    mukki::PhysicsSystem physicsSystem{};
    ASSERT_TRUE(physicsSystem.Init(mukki::PhysicsSettings{}));

    mukki::BodyDesc ground{};
    ground.type = mukki::BodyType::Static;
    ground.position = glm::vec3{0.0f, -0.5f, 0.0f};
    ground.collider.shape = mukki::ColliderShapeType::Box;
    ground.collider.halfExtents = glm::vec3{10.0f, 0.5f, 10.0f};
    ASSERT_NE(physicsSystem.GetPhysicsWorld().CreateBody(ground), 0u);

    const mukki::Entity box = world.Create();
    mukki::RigidBody rigidBody{};
    rigidBody.body = mukki::ScenePhysicsBody::Dynamic;
    rigidBody.density = 1000.0f;
    rigidBody.friction = 0.5f;
    world.Emplace<mukki::RigidBody>(box, rigidBody);
    mukki::Collider collider{};
    collider.shape = mukki::ScenePhysicsShape::Box;
    collider.halfExtents = glm::vec3{0.5f, 0.5f, 0.5f};
    world.Emplace<mukki::Collider>(box, collider);
    world.Emplace<mukki::MeshRenderer>(box, mukki::MeshRenderer{});
    mukki::LocalTransform local{};
    local.position = glm::vec3{0.0f, 5.0f, 0.0f};
    world.Emplace<mukki::LocalTransform>(box, local);
    world.Emplace<mukki::WorldTransform>(box, mukki::WorldTransform{local.ToMatrix()});

    for (int frame = 0; frame < 240; ++frame)
    {
        mukki::FrameContext context{world, 1.0f / 60.0f};
        physicsSystem.Execute(context);
        ASSERT_NE(world.Get<mukki::RigidBody>(box).bodyHandle, 0u);
    }

    const mukki::LocalTransform& settled = world.Get<mukki::LocalTransform>(box);
    EXPECT_NEAR(settled.position.y, 0.5f, 0.08f);
    EXPECT_NEAR(settled.position.x, 0.0f, 0.05f);
    EXPECT_NEAR(settled.position.z, 0.0f, 0.05f);
    EXPECT_NEAR(world.Get<mukki::WorldTransform>(box).matrix[3][1], settled.position.y, 1.0e-4f);
    EXPECT_GE(physicsSystem.GetPhysicsWorld().GetBodyCount(), 2u);
}

TEST(EcsScene, FlightSceneIsSkyOnlyAndUsesTheF16Model)
{
    const std::filesystem::path scenePath =
        std::filesystem::path{MRE_SOURCE_DIR} / "Sandbox/Scenes/flight.scene.json";
    ASSERT_TRUE(std::filesystem::exists(scenePath)) << scenePath.string();

    mukki::SceneDescription scene{};
    std::string error{};
    ASSERT_TRUE(mukki::SceneJson::Load(scenePath, scene, error)) << error;

    ASSERT_EQ(scene.objects.size(), 1u);
    const mukki::SceneObject& player = scene.objects[0];
    EXPECT_EQ(player.name, scene.playerPlane);
    EXPECT_NE(player.modelPath.find("airplanes/scene.gltf"), std::string::npos);
    EXPECT_NEAR(player.modelRotation.y, 90.0f, 1.0e-3f); // F-16 +X nose aligned with flight -Z
    EXPECT_GT(player.position.y, 1000.0f);
    EXPECT_FALSE(scene.terrain.enabled);
    EXPECT_EQ(player.physics.body, mukki::ScenePhysicsBody::None);
    for (const mukki::SceneObject& object : scene.objects)
    {
        EXPECT_EQ(object.physics.body, mukki::ScenePhysicsBody::None);
    }
    EXPECT_GE(scene.lights.size(), 1u);
}

TEST(EcsScene, ModelAssetInfoProvidesCpuBounds)
{
    const std::filesystem::path modelPath =
        std::filesystem::path{MRE_SOURCE_DIR} / "ThirdParty/glTF-Sample-Models/2.0/Box/glTF/Box.gltf";
    if (!std::filesystem::exists(modelPath))
    {
        GTEST_SKIP() << "Box sample model is not available";
    }

    mukki::ModelAssetInfoCache cache{};
    glm::vec3 center{0.0f};
    glm::vec3 halfExtents{0.0f};
    ASSERT_TRUE(cache.GetFittedBounds(modelPath, center, halfExtents));
    EXPECT_GT(halfExtents.x, 0.0f);
    EXPECT_GT(halfExtents.y, 0.0f);
    EXPECT_GT(halfExtents.z, 0.0f);
    EXPECT_NEAR(std::max({halfExtents.x, halfExtents.y, halfExtents.z}) * 2.0f, 2.5f, 1.0e-3f);

    const std::shared_ptr<const mukki::ModelBoundsInfo> info = cache.GetOrLoad(modelPath);
    ASSERT_NE(info, nullptr);
    EXPECT_TRUE(info->valid);
    glm::vec3 worldMin{0.0f};
    glm::vec3 worldMax{0.0f};
    ASSERT_TRUE(mukki::TransformModelBoundsToWorldAabb(
        *info, glm::translate(glm::mat4{1.0f}, glm::vec3{10.0f, 0.0f, 0.0f}), 2.0f, worldMin, worldMax));
    EXPECT_GT(worldMax.x - worldMin.x, 1.0f);
    EXPECT_NEAR((worldMin.x + worldMax.x) * 0.5f, (10.0f + center.x) * 2.0f, 1.0e-3f);
}

} // namespace
