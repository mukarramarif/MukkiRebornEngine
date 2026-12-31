#include "ECS/Ecs.h"
#include "Games/Flight/FlightComponents.h"
#include "Games/Flight/FlightGame.h"
#include "Games/Flight/FlightHud.h"
#include "Games/Flight/FlightSerialization.h"
#include "Games/Flight/FlightSystems.h"
#include "Games/Flight/FlightTypes.h"
#include "Scene/SceneBinary.h"
#include "Scene/SceneComponentRegistry.h"
#include "Scene/SceneComponents.h"
#include "Scene/SceneLoader.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/trigonometric.hpp>

namespace
{

using namespace mukki;
using namespace mukki::flight;

constexpr float kEpsilon = 1.0e-3f;

Entity CreatePlayer(
    World& world,
    const glm::vec3& position,
    const glm::quat& rotation = glm::quat{1.0f, 0.0f, 0.0f, 0.0f},
    bool wavePending = false)
{
    const Entity entity = world.Create();
    world.Emplace<NameComponent>(entity, NameComponent{"Player"});
    LocalTransform local{};
    local.position = position;
    local.rotation = rotation;
    world.Emplace<LocalTransform>(entity, local);
    world.Emplace<WorldTransform>(entity, WorldTransform{local.ToMatrix()});
    world.Emplace<MeshRenderer>(entity, MeshRenderer{"player.gltf", true});
    world.Emplace<RenderObjectId>(entity, RenderObjectId{1});
    world.Emplace<PlayerControlled>(entity, PlayerControlled{});
    world.Emplace<Faction>(entity, Faction{Faction::Value::Player});
    world.Emplace<EngagementState>(entity, EngagementState{});
    world.Emplace<FlightInputState>(entity, FlightInputState{});
    world.Emplace<CrashState>(entity, CrashState{});
    world.Emplace<ChaseCamera>(entity, ChaseCamera{});

    FighterSettings settings{};
    world.Emplace<FighterSettings>(entity, settings);

    Aircraft aircraft{};
    aircraft.startPosition = position;
    aircraft.startOrientation = glm::normalize(rotation);
    aircraft.startSpeed = 120.0f;
    aircraft.startThrottle = 0.6f;
    aircraft.speed = aircraft.startSpeed;
    aircraft.throttle = aircraft.startThrottle;
    aircraft.groundY = 0.0f;
    aircraft.airspaceRadius = 12000.0f;
    aircraft.collisionRadius = 3.0f;
    world.Emplace<Aircraft>(entity, aircraft);

    world.Emplace<Health>(entity, Health{settings.playerHealth, settings.playerHealth});
    Weapon weapon{};
    weapon.fireInterval = settings.playerFireInterval;
    weapon.projectileSpeed = settings.playerProjectileSpeed;
    weapon.damage = settings.playerProjectileDamage;
    weapon.lifetime = settings.playerProjectileLifetime;
    weapon.muzzleOffset = 4.0f;
    world.Emplace<Weapon>(entity, weapon);

    RoundState round{};
    round.wavePending = wavePending;
    round.waveDelay = 0.0f;
    world.Emplace<RoundState>(entity, round);
    return entity;
}

Entity CreateEnemy(
    World& world,
    const glm::vec3& position,
    const glm::quat& rotation,
    float health = 40.0f,
    float fireInterval = 1.4f,
    float damage = 10.0f)
{
    const Entity entity = world.Create();
    LocalTransform local{};
    local.position = position;
    local.rotation = rotation;
    world.Emplace<LocalTransform>(entity, local);
    world.Emplace<WorldTransform>(entity, WorldTransform{local.ToMatrix()});
    world.Emplace<MeshRenderer>(entity, MeshRenderer{"player.gltf", true});
    world.Emplace<RenderObjectId>(entity, RenderObjectId{0});
    world.Emplace<Faction>(entity, Faction{Faction::Value::Enemy});
    world.Emplace<EnemyJet>(entity, EnemyJet{});
    world.Emplace<EnemyAi>(entity, EnemyAi{});
    world.Emplace<FlightInputState>(entity, FlightInputState{});
    world.Emplace<CrashState>(entity, CrashState{});

    Aircraft aircraft{};
    aircraft.startPosition = position;
    aircraft.startOrientation = glm::normalize(rotation);
    aircraft.startSpeed = 140.0f;
    aircraft.startThrottle = 0.65f;
    aircraft.speed = aircraft.startSpeed;
    aircraft.throttle = aircraft.startThrottle;
    aircraft.groundY = 0.0f;
    aircraft.airspaceRadius = 12000.0f;
    aircraft.collisionRadius = 3.0f;
    world.Emplace<Aircraft>(entity, aircraft);

    world.Emplace<Health>(entity, Health{health, health});
    Weapon weapon{};
    weapon.fireInterval = fireInterval;
    weapon.projectileSpeed = 650.0f;
    weapon.damage = damage;
    weapon.lifetime = 2.5f;
    weapon.muzzleOffset = 4.0f;
    world.Emplace<Weapon>(entity, weapon);
    return entity;
}

Entity CreateProjectile(
    World& world,
    const glm::vec3& position,
    const glm::vec3& velocity,
    Faction::Value faction,
    Entity owner,
    float damage,
    float lifetime = 5.0f)
{
    const Entity entity = world.Create();
    Projectile projectile{};
    projectile.previousPosition = position;
    projectile.position = position;
    projectile.velocity = velocity;
    projectile.damage = damage;
    projectile.lifetime = lifetime;
    projectile.hitRadius = 4.0f;
    projectile.faction = faction;
    projectile.owner = owner;
    world.Emplace<Projectile>(entity, projectile);
    world.Emplace<TracerLine>(entity, TracerLine{position, position, glm::vec4{1.0f}});
    return entity;
}

template <typename... Access>
std::size_t CountQuery(Query<Access...>& query)
{
    std::size_t count = 0;
    for (auto chunk : query.Each())
    {
        count += chunk.Count();
    }
    return count;
}

void StepFlight(World& world, Entity player, FlightControlSystem& system, const FlightInput& input, float seconds)
{
    constexpr float kStep = 1.0f / 120.0f;
    world.Get<FlightInputState>(player).input = input;
    for (float elapsed = 0.0f; elapsed < seconds; elapsed += kStep)
    {
        FrameContext frame{world, kStep};
        system.Execute(frame);
    }
}

TEST(FlightControl, FliesStraightAlongForward)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity player = CreatePlayer(world, glm::vec3{0.0f});
    FlightControlSystem system{};
    system.OnRegister(world);
    StepFlight(world, player, system, FlightInput{}, 1.0f);

    const LocalTransform& local = world.Get<LocalTransform>(player);
    const Aircraft& aircraft = world.Get<Aircraft>(player);
    EXPECT_NEAR(aircraft.speed, 139.4f, 5.0f);
    EXPECT_NEAR(local.position.x, 0.0f, kEpsilon);
    EXPECT_NEAR(local.position.z, -130.0f, 10.0f);
    EXPECT_NEAR(Forward(local.rotation).z, -1.0f, kEpsilon);
    EXPECT_NEAR(Right(local.rotation).y, 0.0f, kEpsilon);
}

TEST(FlightControl, PitchUpClimbs)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity player = CreatePlayer(world, glm::vec3{0.0f});
    FlightControlSystem system{};
    system.OnRegister(world);
    FlightInput input{};
    input.pitch = 1.0f;
    StepFlight(world, player, system, input, 0.5f);

    const LocalTransform& local = world.Get<LocalTransform>(player);
    EXPECT_GT(Forward(local.rotation).y, 0.2f);
    EXPECT_GT(local.position.y, 0.0f);
}

TEST(FlightControl, PitchDownDescendsAndSpeedsUp)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity player = CreatePlayer(world, glm::vec3{0.0f});
    FlightControlSystem system{};
    system.OnRegister(world);
    const float initialSpeed = world.Get<Aircraft>(player).speed;
    FlightInput input{};
    input.pitch = -1.0f;
    StepFlight(world, player, system, input, 1.0f);

    EXPECT_LT(world.Get<LocalTransform>(player).position.y, 0.0f);
    EXPECT_GT(world.Get<Aircraft>(player).speed, initialSpeed);
}

TEST(FlightControl, RollBanksThenAutoLevels)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity player = CreatePlayer(world, glm::vec3{0.0f});
    FlightControlSystem system{};
    system.OnRegister(world);
    FlightInput roll{};
    roll.roll = 1.0f;
    StepFlight(world, player, system, roll, 0.25f);
    EXPECT_LT(Right(world.Get<LocalTransform>(player).rotation).y, -0.1f);

    FlightInput level{};
    StepFlight(world, player, system, level, 3.0f);
    const LocalTransform& local = world.Get<LocalTransform>(player);
    EXPECT_NEAR(Right(local.rotation).y, 0.0f, 0.03f);
    EXPECT_NEAR(Forward(local.rotation).y, 0.0f, 0.05f);
}

TEST(FlightControl, BankedTurnChangesHeading)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const glm::quat banked = glm::angleAxis(1.0f, glm::vec3{0.0f, 0.0f, -1.0f});
    const Entity player = CreatePlayer(world, glm::vec3{0.0f}, banked);
    Aircraft& aircraft = world.Get<Aircraft>(player);
    aircraft.speed = 160.0f;
    aircraft.startSpeed = 160.0f;
    FlightControlSystem system{};
    system.OnRegister(world);
    ASSERT_LT(Right(banked).y, -0.1f);

    const glm::vec3 forwardBefore = Forward(banked);
    StepFlight(world, player, system, FlightInput{}, 0.35f);

    const LocalTransform& local = world.Get<LocalTransform>(player);
    EXPECT_GT(Forward(local.rotation).x, forwardBefore.x + 0.01f);
    EXPECT_GT(local.position.x, 0.2f);
}

TEST(FlightControl, RudderYaws)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity player = CreatePlayer(world, glm::vec3{0.0f});
    FlightControlSystem system{};
    system.OnRegister(world);
    FlightInput input{};
    input.yaw = 1.0f;
    StepFlight(world, player, system, input, 0.5f);

    EXPECT_GT(Forward(world.Get<LocalTransform>(player).rotation).x, 0.1f);
}

TEST(FlightControl, ThrottleControlsSpeed)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity slow = CreatePlayer(world, glm::vec3{0.0f});
    const Entity fast = CreatePlayer(world, glm::vec3{0.0f});
    FlightControlSystem system{};
    system.OnRegister(world);
    FlightInput idle{};
    idle.throttle = -1.0f;
    StepFlight(world, slow, system, idle, 3.0f);
    FlightInput open{};
    open.throttle = 1.0f;
    StepFlight(world, fast, system, open, 3.0f);

    EXPECT_LT(world.Get<Aircraft>(slow).speed, world.Get<Aircraft>(fast).speed);
    EXPECT_NEAR(world.Get<Aircraft>(slow).throttle, 0.0f, kEpsilon);
    EXPECT_NEAR(world.Get<Aircraft>(fast).throttle, 1.0f, kEpsilon);
}

TEST(FlightControl, BoostRaisesTargetSpeed)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity player = CreatePlayer(world, glm::vec3{0.0f});
    FlightControlSystem system{};
    system.OnRegister(world);
    FlightInput input{};
    input.throttle = 1.0f;
    input.boost = true;
    StepFlight(world, player, system, input, 12.0f);

    const Aircraft& aircraft = world.Get<Aircraft>(player);
    EXPECT_GT(aircraft.speed, aircraft.settings.maxSpeed + 1.0f);
    EXPECT_TRUE(aircraft.boosting);
}

TEST(FlightInput, BoostHeldEnablesBoostInput)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity player = CreatePlayer(world, glm::vec3{0.0f});
    world.Get<FlightInputState>(player).boostHeld = true;

    FlightInputSystem inputSystem{};
    inputSystem.OnRegister(world);
    FrameContext frame{world, 1.0f / 60.0f};
    inputSystem.Execute(frame);
    EXPECT_TRUE(world.Get<FlightInputState>(player).input.boost);

    world.Get<FlightInputState>(player).boostHeld = false;
    inputSystem.Execute(frame);
    EXPECT_FALSE(world.Get<FlightInputState>(player).input.boost);
}

TEST(FlightWeapon, PlayerRoundsAreHighVelocity)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity player = CreatePlayer(world, glm::vec3{0.0f});
    EXPECT_GE(world.Get<FighterSettings>(player).playerProjectileSpeed, 1800.0f);
    world.Get<FlightInputState>(player).fire = true;

    Scheduler scheduler{world};
    ASSERT_TRUE(scheduler.AddSystem(std::make_unique<WeaponSystem>()));
    ASSERT_TRUE(scheduler.Build()) << scheduler.GetLastBuildError();
    FrameContext frame{world, 0.01f};
    ASSERT_TRUE(scheduler.Execute(frame));

    Query<Read<Projectile>> query{world};
    bool found = false;
    float projectileSpeed = 0.0f;
    for (auto chunk : query.Each())
    {
        const auto projectiles = chunk.Read<Projectile>();
        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            found = true;
            projectileSpeed = glm::length(projectiles[i].velocity);
        }
    }
    ASSERT_TRUE(found);
    EXPECT_GE(projectileSpeed, 1800.0f - 1.0f);
}

TEST(FlightRespawn, ResetRestoresAircraftStartState)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const glm::vec3 startPosition{100.0f, 200.0f, -300.0f};
    const glm::quat startOrientation =
        glm::angleAxis(glm::radians(90.0f), glm::vec3{0.0f, 1.0f, 0.0f});
    const Entity player = CreatePlayer(world, startPosition, startOrientation);
    Aircraft& aircraft = world.Get<Aircraft>(player);
    aircraft.startSpeed = 150.0f;
    aircraft.startThrottle = 0.5f;

    FlightControlSystem control{};
    control.OnRegister(world);
    FlightInput input{};
    input.pitch = 1.0f;
    input.roll = 1.0f;
    StepFlight(world, player, control, input, 1.0f);

    world.Get<FlightInputState>(player).resetRequested = true;
    FlightRespawnSystem respawn{};
    respawn.OnRegister(world);
    FrameContext frame{world, 1.0f / 60.0f};
    respawn.Execute(frame);

    const LocalTransform& local = world.Get<LocalTransform>(player);
    const Aircraft& reset = world.Get<Aircraft>(player);
    EXPECT_NEAR(glm::length(local.position - startPosition), 0.0f, kEpsilon);
    EXPECT_NEAR(std::abs(glm::dot(local.rotation, startOrientation)), 1.0f, kEpsilon);
    EXPECT_NEAR(reset.speed, 150.0f, kEpsilon);
    EXPECT_NEAR(reset.throttle, 0.5f, kEpsilon);
    EXPECT_NEAR(BankRadians(local.rotation), 0.0f, kEpsilon);
}

TEST(FlightRespawn, CrashTimerRespawnsAfterDelay)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity player = CreatePlayer(world, glm::vec3{0.0f, 500.0f, 0.0f});
    world.Get<LocalTransform>(player).position = glm::vec3{50.0f, 0.0f, 0.0f};
    CrashState& crash = world.Get<CrashState>(player);
    crash.crashed = true;
    crash.timer = 0.05f;
    crash.status = "crashed";

    FlightRespawnSystem respawn{};
    respawn.OnRegister(world);
    FrameContext frame{world, 0.1f};
    respawn.Execute(frame);

    EXPECT_FALSE(world.Get<CrashState>(player).crashed);
    EXPECT_NEAR(world.Get<LocalTransform>(player).position.y, 500.0f, kEpsilon);
}

TEST(FlightAi, EnemyAimsAtPlayerAndFiresInsideCone)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity player = CreatePlayer(world, glm::vec3{0.0f});
    const glm::quat facingPlayer = glm::angleAxis(glm::pi<float>(), glm::vec3{0.0f, 1.0f, 0.0f});
    const Entity enemy = CreateEnemy(world, glm::vec3{0.0f, 0.0f, -600.0f}, facingPlayer);

    Scheduler scheduler{world};
    ASSERT_TRUE(scheduler.AddSystem(std::make_unique<EnemyAiSystem>()));
    ASSERT_TRUE(scheduler.Build()) << scheduler.GetLastBuildError();
    FrameContext frame{world, 0.016f};
    ASSERT_TRUE(scheduler.Execute(frame));

    const FlightInputState& state = world.Get<FlightInputState>(enemy);
    EXPECT_TRUE(state.fire);
    EXPECT_TRUE(std::isfinite(state.input.pitch));
    EXPECT_TRUE(std::isfinite(state.input.yaw));
    EXPECT_TRUE(std::isfinite(state.input.roll));

    world.Get<LocalTransform>(enemy).rotation = glm::quat{1.0f, 0.0f, 0.0f, 0.0f}; // now faces away
    ASSERT_TRUE(scheduler.Execute(frame));
    EXPECT_FALSE(world.Get<FlightInputState>(enemy).fire);
}

TEST(FlightAi, EncounterDirectorEngagesOneBanditAndRetargetsOnDamage)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity player = CreatePlayer(world, glm::vec3{0.0f});
    const glm::quat facingPlayer = glm::angleAxis(glm::pi<float>(), glm::vec3{0.0f, 1.0f, 0.0f});
    const Entity nearEnemy = CreateEnemy(world, glm::vec3{0.0f, 0.0f, -500.0f}, facingPlayer);
    const Entity farEnemy = CreateEnemy(world, glm::vec3{0.0f, 0.0f, -800.0f}, facingPlayer);

    EnemyAiSystem ai{};
    ai.OnRegister(world);
    FrameContext frame{world, 0.016f};
    ai.Execute(frame);

    ASSERT_EQ(world.Get<EngagementState>(player).activeEnemy, nearEnemy);
    EXPECT_TRUE(world.Get<FlightInputState>(nearEnemy).fire);
    EXPECT_FALSE(world.Get<FlightInputState>(farEnemy).fire);
    EXPECT_EQ(world.Get<EnemyAi>(nearEnemy).mode, EnemyAiMode::Attack);
    EXPECT_EQ(world.Get<EnemyAi>(farEnemy).mode, EnemyAiMode::Standby);

    // Damaging a standby wingman hands the engagement over to it instead of splitting fire.
    world.Get<Health>(farEnemy).current = 20.0f;
    ai.Execute(frame);
    EXPECT_EQ(world.Get<EngagementState>(player).activeEnemy, farEnemy);
    EXPECT_TRUE(world.Get<FlightInputState>(farEnemy).fire);
    EXPECT_FALSE(world.Get<FlightInputState>(nearEnemy).fire);
    EXPECT_EQ(world.Get<EnemyAi>(nearEnemy).mode, EnemyAiMode::Standby);

    // Losing the engaged bandit starts a short retarget delay before the next one attacks.
    world.Destroy(farEnemy);
    ai.Execute(frame);
    EXPECT_FALSE(world.Get<FlightInputState>(nearEnemy).fire);
    for (int i = 0; i < 120; ++i)
    {
        ai.Execute(frame);
    }
    EXPECT_EQ(world.Get<EngagementState>(player).activeEnemy, nearEnemy);
    EXPECT_TRUE(world.Get<FlightInputState>(nearEnemy).fire);
}

TEST(FlightAi, EngagedBanditBreaksWhenPlayerGetsOnItsTailThenExtends)
{
    World world{};
    RegisterFlightWorldComponents(world);
    // Player is at -Z of the enemy and the enemy flies away toward -Z: the player is on its tail.
    const Entity player = CreatePlayer(world, glm::vec3{0.0f, 0.0f, -400.0f});
    const Entity enemy = CreateEnemy(
        world, glm::vec3{0.0f, 0.0f, -900.0f}, glm::quat{1.0f, 0.0f, 0.0f, 0.0f});

    EnemyAiSystem ai{};
    ai.OnRegister(world);
    FrameContext frame{world, 0.016f};
    ai.Execute(frame);

    ASSERT_EQ(world.Get<EngagementState>(player).activeEnemy, enemy);
    EXPECT_EQ(world.Get<EnemyAi>(enemy).mode, EnemyAiMode::Evade);
    EXPECT_FALSE(world.Get<FlightInputState>(enemy).fire);
}

TEST(FlightWeapon, FiresProjectilesRespectingCooldown)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity player = CreatePlayer(world, glm::vec3{0.0f});
    world.Get<FlightInputState>(player).fire = true;

    Scheduler scheduler{world};
    ASSERT_TRUE(scheduler.AddSystem(std::make_unique<WeaponSystem>()));
    ASSERT_TRUE(scheduler.Build()) << scheduler.GetLastBuildError();

    auto countProjectiles = [&world]()
    {
        Query<Read<Projectile>> query{world};
        return CountQuery(query);
    };

    FrameContext frame{world, 0.01f};
    ASSERT_TRUE(scheduler.Execute(frame));
    EXPECT_EQ(countProjectiles(), 1u);
    ASSERT_TRUE(scheduler.Execute(frame));
    EXPECT_EQ(countProjectiles(), 1u);
    for (int i = 0; i < 25; ++i)
    {
        ASSERT_TRUE(scheduler.Execute(frame));
    }
    EXPECT_GE(countProjectiles(), 2u);
}

TEST(FlightProjectile, HitsEnemyDamagesAndAwardsScore)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity player = CreatePlayer(world, glm::vec3{0.0f});
    const Entity enemy = CreateEnemy(
        world, glm::vec3{0.0f, 0.0f, -100.0f}, glm::quat{1.0f, 0.0f, 0.0f, 0.0f}, 60.0f);

    Scheduler scheduler{world};
    ASSERT_TRUE(scheduler.AddSystem(std::make_unique<ProjectileSystem>()));
    ASSERT_TRUE(scheduler.Build()) << scheduler.GetLastBuildError();

    auto fireAtEnemy = [&world, player]()
    {
        CreateProjectile(
            world, glm::vec3{0.0f, 0.0f, -70.0f}, glm::vec3{0.0f, 0.0f, -3000.0f},
            Faction::Value::Player, player, 25.0f);
    };

    FrameContext frame{world, 1.0f / 60.0f};
    fireAtEnemy();
    ASSERT_TRUE(scheduler.Execute(frame));
    EXPECT_TRUE(world.IsAlive(enemy));
    EXPECT_FLOAT_EQ(world.Get<Health>(enemy).current, 35.0f);
    EXPECT_EQ(world.Get<RoundState>(player).score, 0);

    fireAtEnemy();
    ASSERT_TRUE(scheduler.Execute(frame));
    EXPECT_FLOAT_EQ(world.Get<Health>(enemy).current, 10.0f);

    fireAtEnemy();
    ASSERT_TRUE(scheduler.Execute(frame));
    EXPECT_FALSE(world.IsAlive(enemy));
    EXPECT_EQ(world.Get<RoundState>(player).score, 1);
}

TEST(FlightGameFlow, SpawnsWavesEntersGameOverAndRestartsInPlace)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity player = CreatePlayer(world, glm::vec3{0.0f, 500.0f, 0.0f}, glm::quat{1.0f, 0.0f, 0.0f, 0.0f}, true);

    Scheduler scheduler{world};
    const FlightSystemSet systems = AddFlightSystems(scheduler, nullptr, 1.0f);
    ASSERT_NE(systems.renderExtract, nullptr);
    ASSERT_TRUE(scheduler.Build()) << scheduler.GetLastBuildError();

    auto countEnemies = [&world]()
    {
        Query<Read<EnemyJet>> query{world};
        return CountQuery(query);
    };
    auto countProjectiles = [&world]()
    {
        Query<Read<Projectile>> query{world};
        return CountQuery(query);
    };

    FrameContext frame{world, 1.0f / 60.0f};
    ASSERT_TRUE(scheduler.Execute(frame));
    EXPECT_EQ(countEnemies(), 3u); // baseEnemies(2) + wave 1
    EXPECT_EQ(world.Get<RoundState>(player).wave, 1);
    EXPECT_EQ(world.Get<RoundState>(player).enemiesRemaining, 3);
    EXPECT_TRUE(world.Get<ChaseCamera>(player).valid);

    // Let AI/weapons/projectiles run for a few frames: the engaged bandit opens fire while the
    // standby wingmen hold their orbit.
    for (int i = 0; i < 4; ++i)
    {
        ASSERT_TRUE(scheduler.Execute(frame));
    }
    EXPECT_GT(countProjectiles(), 0u);

    // Killing the player enters GameOver and stops combat.
    world.Get<Health>(player).current = 0.0f;
    ASSERT_TRUE(scheduler.Execute(frame));
    EXPECT_TRUE(world.Get<RoundState>(player).gameOver);
    EXPECT_NE(world.Get<RoundState>(player).status.find("Game Over"), std::string::npos);
    EXPECT_EQ(ReadFlightHud(world, player).gameOver, true);

    // R restarts in place: enemies/projectiles are removed and player/round state resets.
    world.Get<FlightInputState>(player).resetRequested = true;
    ASSERT_TRUE(scheduler.Execute(frame));
    EXPECT_EQ(countEnemies(), 0u);
    EXPECT_EQ(countProjectiles(), 0u);
    EXPECT_FALSE(world.Get<RoundState>(player).gameOver);
    EXPECT_EQ(world.Get<RoundState>(player).score, 0);
    EXPECT_EQ(world.Get<RoundState>(player).wave, 1);
    EXPECT_FLOAT_EQ(world.Get<Health>(player).current, world.Get<FighterSettings>(player).playerHealth);

    // Next frame spawns wave 1 again.
    ASSERT_TRUE(scheduler.Execute(frame));
    EXPECT_EQ(countEnemies(), 3u);
    EXPECT_FALSE(world.Get<RoundState>(player).gameOver);
}

TEST(FlightCamera, DefaultChaseCameraLooksAlongTheGunLineFromFarBehind)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity player = CreatePlayer(world, glm::vec3{0.0f, 500.0f, 0.0f});

    ChaseCameraSystem cameraSystem{};
    FrameContext frame{world, 1.0f / 60.0f};
    cameraSystem.Execute(frame);

    const LocalTransform& local = world.Get<LocalTransform>(player);
    const ChaseCamera& camera = world.Get<ChaseCamera>(player);
    ASSERT_TRUE(camera.valid);
    const glm::vec3 planePosition = local.position;
    const glm::vec3 gunDirection = Forward(local.rotation);
    EXPECT_GT(glm::length(camera.position - planePosition), 150.0f);
    EXPECT_GT(glm::dot(camera.forward, gunDirection), 0.995f);

    const glm::vec3 aimPoint = planePosition + gunDirection * kGunAimDistanceMeters;
    const glm::vec3 toAim = aimPoint - camera.position;
    const float aimDistance = glm::length(toAim);
    ASSERT_GT(aimDistance, 1.0e-3f);
    EXPECT_LT(glm::length(glm::cross(camera.forward, toAim / aimDistance)), 1.0e-4f);
}

TEST(FlightGameFlow, HudReflectsHealthScoreWaveAndEnemies)
{
    World world{};
    RegisterFlightWorldComponents(world);
    const Entity player = CreatePlayer(world, glm::vec3{0.0f, 500.0f, 0.0f}, glm::quat{1.0f, 0.0f, 0.0f, 0.0f}, true);
    world.Get<Health>(player).current = 70.0f;
    RoundState& round = world.Get<RoundState>(player);
    round.score = 5;
    round.wave = 2;
    round.enemiesRemaining = 4;

    const FlightHudData hud = ReadFlightHud(world, player);
    EXPECT_TRUE(hud.hasPlayer);
    EXPECT_FLOAT_EQ(hud.health, 70.0f);
    EXPECT_FLOAT_EQ(hud.maxHealth, 100.0f);
    EXPECT_EQ(hud.score, 5);
    EXPECT_EQ(hud.wave, 2);
    EXPECT_EQ(hud.enemiesRemaining, 4);
    EXPECT_FLOAT_EQ(hud.altitude, 500.0f);
}

TEST(FlightGame, PrepareFlightSceneAddsPlayerComponentsAndReadsAuthoredSettings)
{
    SceneDescription scene{};
    scene.name = "Flight Test";
    SceneObject object{};
    object.name = "Player Plane";
    object.modelPath = "missing-plane.gltf";
    object.position = glm::vec3{10.0f, 600.0f, -20.0f};
    object.components.push_back(SceneComponentData{
        "Flight.FighterSettings", 1u, R"({"playerHealth":150.0,"baseEnemies":1,"enemyHealth":30.0})"});
    scene.objects.push_back(object);
    scene.playerPlane = "Player Plane";

    SceneComponentRegistry registry{};
    RegisterEngineSceneComponents(registry);
    RegisterFlightSceneComponents(registry);
    World world{};
    SceneLoadResult loaded{};
    std::string error{};
    ASSERT_TRUE(SceneLoader::Load(scene, world, registry, loaded, error)) << error;
    EXPECT_EQ(world.Get<FighterSettings>(loaded.playerEntity).playerHealth, 150.0f);

    Entity player = kInvalidEntity;
    ASSERT_TRUE(PrepareFlightScene(scene, loaded, world, nullptr, 1.0f, -2.0f, player, error)) << error;
    EXPECT_EQ(player, loaded.playerEntity);
    EXPECT_TRUE(world.IsAlive(player));
    EXPECT_TRUE(world.Has<PlayerControlled>(player));
    EXPECT_TRUE(world.Has<Aircraft>(player));
    EXPECT_TRUE(world.Has<RoundState>(player));
    EXPECT_TRUE(world.Has<ChaseCamera>(player));
    ASSERT_TRUE(world.Has<Health>(player));
    EXPECT_FLOAT_EQ(world.Get<Health>(player).maximum, 150.0f);
    EXPECT_FLOAT_EQ(world.Get<Aircraft>(player).startPosition.y, 600.0f);
    EXPECT_FLOAT_EQ(world.Get<Aircraft>(player).groundY, -2.0f);

    SceneDescription noPlayer = scene;
    noPlayer.playerPlane.clear();
    Entity missing = kInvalidEntity;
    EXPECT_FALSE(PrepareFlightScene(noPlayer, loaded, world, nullptr, 1.0f, 0.0f, missing, error));
    EXPECT_NE(error.find("playerPlane"), std::string::npos);
}

} // namespace
