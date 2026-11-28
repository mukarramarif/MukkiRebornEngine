#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <vector>

#include <glm/gtc/quaternion.hpp>
#include <glm/trigonometric.hpp>

#include "Physics/PhysicsWorld.h"
#include "Renderer/Debug/DebugLines.h"
#include "Terrain/TerrainGenerator.h"

namespace
{

mukki::PhysicsSettings TestSettings()
{
    mukki::PhysicsSettings settings{};
    settings.gravity = glm::vec3{0.0f, -9.81f, 0.0f};
    settings.stepHz = 60.0f;
    settings.subSteps = 4;
    return settings;
}

std::uint32_t CreateGround(mukki::PhysicsWorld& world)
{
    mukki::BodyDesc ground{};
    ground.type = mukki::BodyType::Static;
    ground.position = glm::vec3{0.0f, -0.5f, 0.0f};
    ground.collider.shape = mukki::ColliderShapeType::Box;
    ground.collider.halfExtents = glm::vec3{10.0f, 0.5f, 10.0f};
    ground.collider.friction = 0.8f;
    return world.CreateBody(ground);
}

} // namespace

TEST(PhysicsWorld, DynamicSphereRestsOnGround)
{
    mukki::PhysicsWorld world{};
    ASSERT_TRUE(world.Init(TestSettings()));
    CreateGround(world);

    mukki::BodyDesc sphere{};
    sphere.type = mukki::BodyType::Dynamic;
    sphere.position = glm::vec3{0.0f, 3.0f, 0.0f};
    sphere.collider.shape = mukki::ColliderShapeType::Sphere;
    sphere.collider.radius = 0.5f;
    const std::uint32_t handle = world.CreateBody(sphere);
    ASSERT_NE(handle, 0u);

    for (int step = 0; step < 300; ++step)
    {
        world.Step(1.0f / 60.0f);
    }

    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    ASSERT_TRUE(world.GetBodyTransform(handle, position, rotation));
    EXPECT_NEAR(position.y, 0.5f, 0.1f);
    EXPECT_NEAR(position.x, 0.0f, 0.05f);
    EXPECT_NEAR(position.z, 0.0f, 0.05f);
    EXPECT_EQ(world.GetBodyCount(), 2u);
}

TEST(PhysicsWorld, StaticBodiesIgnoreGravity)
{
    mukki::PhysicsWorld world{};
    ASSERT_TRUE(world.Init(TestSettings()));
    const std::uint32_t handle = CreateGround(world);

    for (int step = 0; step < 120; ++step)
    {
        world.Step(1.0f / 60.0f);
    }

    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    ASSERT_TRUE(world.GetBodyTransform(handle, position, rotation));
    EXPECT_FLOAT_EQ(position.y, -0.5f);
}

TEST(PhysicsWorld, TeleportMovesBodyAndZerosVelocity)
{
    mukki::PhysicsWorld world{};
    ASSERT_TRUE(world.Init(TestSettings()));

    mukki::BodyDesc box{};
    box.type = mukki::BodyType::Dynamic;
    box.position = glm::vec3{0.0f, 5.0f, 0.0f};
    box.collider.shape = mukki::ColliderShapeType::Box;
    box.collider.halfExtents = glm::vec3{0.5f};
    const std::uint32_t handle = world.CreateBody(box);
    ASSERT_NE(handle, 0u);

    for (int step = 0; step < 30; ++step)
    {
        world.Step(1.0f / 60.0f);
    }

    world.TeleportBody(handle, glm::vec3{2.0f, 10.0f, -1.0f}, glm::quat{1.0f, 0.0f, 0.0f, 0.0f});

    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    ASSERT_TRUE(world.GetBodyTransform(handle, position, rotation));
    EXPECT_NEAR(position.x, 2.0f, 1.0e-4f);
    EXPECT_NEAR(position.y, 10.0f, 1.0e-4f);
    EXPECT_NEAR(position.z, -1.0f, 1.0e-4f);

    world.Step(1.0f / 60.0f);
    ASSERT_TRUE(world.GetBodyTransform(handle, position, rotation));
    EXPECT_LT(position.y, 10.0f);
    EXPECT_NEAR(position.x, 2.0f, 1.0e-3f);
}

TEST(PhysicsWorld, RotationRoundTrips)
{
    mukki::PhysicsWorld world{};
    ASSERT_TRUE(world.Init(TestSettings()));

    const glm::quat rotation = glm::quat{glm::vec3{0.3f, 0.7f, -0.2f}};
    mukki::BodyDesc box{};
    box.type = mukki::BodyType::Static;
    box.position = glm::vec3{1.0f, 2.0f, 3.0f};
    box.rotation = rotation;
    box.collider.halfExtents = glm::vec3{1.0f, 2.0f, 3.0f};
    const std::uint32_t handle = world.CreateBody(box);
    ASSERT_NE(handle, 0u);

    glm::vec3 position{0.0f};
    glm::quat stored{1.0f, 0.0f, 0.0f, 0.0f};
    ASSERT_TRUE(world.GetBodyTransform(handle, position, stored));
    EXPECT_NEAR(position.x, 1.0f, 1.0e-4f);
    EXPECT_NEAR(position.y, 2.0f, 1.0e-4f);
    EXPECT_NEAR(position.z, 3.0f, 1.0e-4f);
    EXPECT_NEAR(std::abs(glm::dot(rotation, stored)), 1.0f, 1.0e-4f);
}

TEST(PhysicsWorld, DisabledSettingsSkipSimulation)
{
    mukki::PhysicsWorld world{};
    mukki::PhysicsSettings settings = TestSettings();
    settings.enabled = false;
    ASSERT_TRUE(world.Init(settings));

    mukki::BodyDesc box{};
    box.type = mukki::BodyType::Dynamic;
    box.position = glm::vec3{0.0f, 5.0f, 0.0f};
    const std::uint32_t handle = world.CreateBody(box);

    for (int step = 0; step < 120; ++step)
    {
        world.Step(1.0f / 60.0f);
    }

    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    ASSERT_TRUE(world.GetBodyTransform(handle, position, rotation));
    EXPECT_FLOAT_EQ(position.y, 5.0f);
}

TEST(PhysicsWorld, DestroyAndClearBodies)
{
    mukki::PhysicsWorld world{};
    ASSERT_TRUE(world.Init(TestSettings()));
    const std::uint32_t ground = CreateGround(world);
    const std::uint32_t box = world.CreateBody(mukki::BodyDesc{});
    ASSERT_EQ(world.GetBodyCount(), 2u);

    world.DestroyBody(ground);
    EXPECT_EQ(world.GetBodyCount(), 1u);

    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    EXPECT_FALSE(world.GetBodyTransform(ground, position, rotation));

    world.ClearBodies();
    EXPECT_EQ(world.GetBodyCount(), 0u);
    EXPECT_FALSE(world.GetBodyTransform(box, position, rotation));
}

TEST(PhysicsWorld, BuildsColliderDebugLines)
{
    mukki::PhysicsWorld world{};
    ASSERT_TRUE(world.Init(TestSettings()));
    CreateGround(world);

    mukki::BodyDesc sphere{};
    sphere.type = mukki::BodyType::Dynamic;
    sphere.position = glm::vec3{0.0f, 3.0f, 0.0f};
    sphere.collider.shape = mukki::ColliderShapeType::Sphere;
    ASSERT_NE(world.CreateBody(sphere), 0u);

    mukki::BodyDesc capsule{};
    capsule.type = mukki::BodyType::Dynamic;
    capsule.position = glm::vec3{1.0f, 3.0f, 0.0f};
    capsule.collider.shape = mukki::ColliderShapeType::Capsule;
    capsule.collider.radius = 0.3f;
    capsule.collider.height = 1.4f;
    ASSERT_NE(world.CreateBody(capsule), 0u);

    mukki::DebugLines lines{};
    world.BuildDebugLines(lines);
    EXPECT_GT(lines.VertexCount(), 0u);

    world.ClearBodies();
    mukki::DebugLines cleared{};
    world.BuildDebugLines(cleared);
    EXPECT_EQ(cleared.VertexCount(), 0u);
}

TEST(PhysicsWorld, DynamicSphereRestsOnHeightfield)
{
    mukki::PhysicsWorld world{};
    ASSERT_TRUE(world.Init(TestSettings()));

    auto heightfield = std::make_shared<mukki::HeightfieldCollider>();
    heightfield->countX = 3u;
    heightfield->countZ = 3u;
    heightfield->cellSize = glm::vec3{1.0f, 1.0f, 1.0f};
    heightfield->heights.assign(9u, 4.0f);

    mukki::BodyDesc terrain{};
    terrain.type = mukki::BodyType::Static;
    terrain.position = glm::vec3{-1.0f, 0.0f, -1.0f};
    terrain.collider.shape = mukki::ColliderShapeType::Heightfield;
    terrain.collider.friction = 0.8f;
    terrain.collider.heightfield = heightfield;
    const std::uint32_t terrainHandle = world.CreateBody(terrain);
    ASSERT_NE(terrainHandle, 0u);

    mukki::BodyDesc sphere{};
    sphere.type = mukki::BodyType::Dynamic;
    sphere.position = glm::vec3{0.0f, 8.0f, 0.0f};
    sphere.collider.shape = mukki::ColliderShapeType::Sphere;
    sphere.collider.radius = 0.5f;
    const std::uint32_t sphereHandle = world.CreateBody(sphere);
    ASSERT_NE(sphereHandle, 0u);

    for (int step = 0; step < 300; ++step)
    {
        world.Step(1.0f / 60.0f);
    }

    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    ASSERT_TRUE(world.GetBodyTransform(sphereHandle, position, rotation));
    EXPECT_NEAR(position.y, 4.5f, 0.1f);
    EXPECT_NEAR(position.x, 0.0f, 0.05f);
    EXPECT_NEAR(position.z, 0.0f, 0.05f);
    EXPECT_EQ(world.GetBodyCount(), 2u);

    mukki::DebugLines lines{};
    world.BuildDebugLines(lines);
    EXPECT_GT(lines.VertexCount(), 0u);
}

TEST(PhysicsWorld, RejectsDynamicHeightfield)
{
    mukki::PhysicsWorld world{};
    ASSERT_TRUE(world.Init(TestSettings()));

    auto heightfield = std::make_shared<mukki::HeightfieldCollider>();
    heightfield->countX = 2u;
    heightfield->countZ = 2u;
    heightfield->heights.assign(4u, 0.0f);

    mukki::BodyDesc terrain{};
    terrain.type = mukki::BodyType::Dynamic;
    terrain.collider.shape = mukki::ColliderShapeType::Heightfield;
    terrain.collider.heightfield = heightfield;
    EXPECT_EQ(world.CreateBody(terrain), 0u);
    EXPECT_EQ(world.GetBodyCount(), 0u);
}

TEST(PhysicsWorld, DynamicBodyRestsOnGeneratedTerrain)
{
    mukki::TerrainSettings settings{};
    settings.seed = 99u;
    settings.resolution = 48u;
    settings.sizeMeters = 480.0f;
    settings.maxHeightMeters = 160.0f;
    settings.hydraulicDropletDensity = 0.08f;
    settings.thermalIterations = 2u;
    const mukki::TerrainHeightfield terrain = mukki::GenerateTerrain(settings);
    ASSERT_FALSE(terrain.Empty());

    // Choose the flattest grid vertex so the crate does not slide off the terrain during the test.
    const float halfSize = settings.sizeMeters * 0.5f;
    glm::vec2 dropXz{0.0f, 0.0f};
    float flattestSlope = 2.0f;
    for (std::uint32_t z = 0; z <= terrain.resolution; ++z)
    {
        for (std::uint32_t x = 0; x <= terrain.resolution; ++x)
        {
            const glm::vec3& normal = terrain.normals[terrain.Index(x, z)];
            const float slope = 1.0f - normal.y;
            if (slope < flattestSlope)
            {
                flattestSlope = slope;
                dropXz = glm::vec2{
                    static_cast<float>(x) / static_cast<float>(terrain.resolution) *
                            settings.sizeMeters -
                        halfSize,
                    static_cast<float>(z) / static_cast<float>(terrain.resolution) *
                            settings.sizeMeters -
                        halfSize};
            }
        }
    }

    float centerHeight = 0.0f;
    ASSERT_TRUE(mukki::SampleTerrainHeight(terrain, dropXz, centerHeight));

    mukki::PhysicsWorld world{};
    ASSERT_TRUE(world.Init(TestSettings()));

    auto heightfield = std::make_shared<mukki::HeightfieldCollider>();
    heightfield->countX = terrain.SideVertices();
    heightfield->countZ = terrain.SideVertices();
    heightfield->cellSize = glm::vec3{terrain.cellSizeMeters, 1.0f, terrain.cellSizeMeters};
    heightfield->heights = terrain.heights;

    mukki::BodyDesc terrainBody{};
    terrainBody.type = mukki::BodyType::Static;
    terrainBody.position = glm::vec3{
        -0.5f * static_cast<float>(heightfield->countX - 1u) * heightfield->cellSize.x,
        0.0f,
        -0.5f * static_cast<float>(heightfield->countZ - 1u) * heightfield->cellSize.z};
    terrainBody.collider.shape = mukki::ColliderShapeType::Heightfield;
    terrainBody.collider.heightfield = heightfield;
    terrainBody.collider.friction = 0.8f;
    ASSERT_NE(world.CreateBody(terrainBody), 0u);

    mukki::BodyDesc crate{};
    crate.type = mukki::BodyType::Dynamic;
    crate.position = glm::vec3{dropXz.x, centerHeight + 30.0f, dropXz.y};
    crate.collider.shape = mukki::ColliderShapeType::Box;
    crate.collider.halfExtents = glm::vec3{0.5f};
    crate.collider.friction = 0.8f;
    const std::uint32_t crateHandle = world.CreateBody(crate);
    ASSERT_NE(crateHandle, 0u);

    for (int step = 0; step < 600; ++step)
    {
        world.Step(1.0f / 60.0f);
    }

    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    ASSERT_TRUE(world.GetBodyTransform(crateHandle, position, rotation));
    EXPECT_LT(position.y, centerHeight + 30.0f);
    EXPECT_GT(position.y, terrain.stats.minHeightMeters - 1.0f);
    EXPECT_EQ(world.GetBodyCount(), 2u);
}

TEST(PhysicsWorld, UsesNoSharedStateAcrossWorlds)
{
    mukki::PhysicsWorld first{};
    mukki::PhysicsWorld second{};
    ASSERT_TRUE(first.Init(TestSettings()));
    ASSERT_TRUE(second.Init(TestSettings()));
    EXPECT_EQ(first.GetBodyCount(), 0u);
    EXPECT_EQ(second.GetBodyCount(), 0u);

    const std::uint32_t handle = first.CreateBody(mukki::BodyDesc{});
    EXPECT_EQ(first.GetBodyCount(), 1u);
    EXPECT_EQ(second.GetBodyCount(), 0u);

    // Handles are per world; the second world must not resolve the first world's body.
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    EXPECT_FALSE(second.GetBodyTransform(handle, position, rotation));
    EXPECT_TRUE(first.GetBodyTransform(handle, position, rotation));
}
