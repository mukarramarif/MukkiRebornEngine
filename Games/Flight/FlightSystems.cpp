#include "Games/Flight/FlightSystems.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

#include "Assets/ModelAssetInfo.h"
#include "ECS/CommandBuffer.h"
#include "ECS/World.h"
#include "Scene/SceneComponents.h"

namespace mukki::flight
{

namespace
{

constexpr float kCrashRespawnSeconds = 1.6f;
constexpr float kAircraftMuzzleOffset = 4.0f;
constexpr float kTracerLengthMeters = 14.0f;
constexpr float kChaseMinDistance = 0.5f;
constexpr float kChaseMaxDistance = 250.0f;

// Encounter pacing (arcade dogfight director): one engaged bandit at a time, standby wingmen
// orbiting around the player, and readable attack/evade/extend windows for the pursuer.
constexpr float kEvadeDurationSeconds = 2.4f;
constexpr float kEvadeCooldownSeconds = 5.5f;
constexpr float kRetargetDelaySeconds = 1.2f;
constexpr float kStandOffRadiusMeters = 1350.0f;
constexpr float kStandOffHeightMeters = 90.0f;
constexpr float kStandOffOrbitRate = 0.12f;
constexpr float kAttackLeadFraction = 0.25f;
constexpr float kPlayerOnTailDistanceMeters = 1600.0f;
constexpr float kPlayerOnTailDot = -0.15f;

void ResetAircraftToStart(Aircraft& aircraft, LocalTransform& local, WorldTransform& world)
{
    local.position = aircraft.startPosition;
    local.rotation = glm::normalize(aircraft.startOrientation);
    aircraft.speed = std::clamp(aircraft.startSpeed, aircraft.settings.minSpeed, aircraft.settings.maxSpeed);
    aircraft.throttle = std::clamp(aircraft.startThrottle, 0.0f, 1.0f);
    aircraft.boosting = false;
    world.matrix = local.ToMatrix();
}

float DistanceSquaredPointSegment(const glm::vec3& point, const glm::vec3& a, const glm::vec3& b)
{
    const glm::vec3 ab = b - a;
    const float lengthSquared = glm::dot(ab, ab);
    if (lengthSquared <= 1.0e-8f)
    {
        return glm::dot(point - a, point - a);
    }
    const float t = std::clamp(glm::dot(point - a, ab) / lengthSquared, 0.0f, 1.0f);
    const glm::vec3 closest = a + ab * t;
    return glm::dot(point - closest, point - closest);
}

bool IsRoundOver(Query<Read<RoundState>>& query, World& world)
{
    bool gameOver = false;
    for (auto chunk : query.Each(world))
    {
        const auto rounds = chunk.Read<RoundState>();
        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            gameOver = gameOver || rounds[i].gameOver;
        }
    }
    return gameOver;
}

FlightInput SteeringToward(const LocalTransform& local, const glm::vec3& desiredDirection, float gain)
{
    const glm::vec3 direction =
        glm::length(desiredDirection) > 1.0e-4f ? glm::normalize(desiredDirection) : Forward(local.rotation);
    const glm::vec3 localDirection = glm::inverse(local.rotation) * direction;
    const float bank = BankRadians(local.rotation);
    FlightInput input{};
    input.pitch = std::clamp(localDirection.y * gain, -1.0f, 1.0f);
    input.yaw = std::clamp(localDirection.x * gain, -1.0f, 1.0f);
    input.roll = std::clamp(localDirection.x * gain * 0.85f - bank * 0.55f, -1.0f, 1.0f);
    input.boost = false;
    return input;
}

glm::quat LookRotationToward(const glm::vec3& position, const glm::vec3& target)
{
    const glm::vec3 direction = target - position;
    if (glm::dot(direction, direction) <= 1.0e-8f)
    {
        return glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
    }
    return glm::normalize(glm::quatLookAt(glm::normalize(direction), glm::vec3{0.0f, 1.0f, 0.0f}));
}

void SpawnEnemyWave(
    World& world,
    CommandBuffer& commands,
    Entity player,
    int wave,
    int enemyCount,
    const FighterSettings& settings)
{
    const LocalTransform playerLocal = world.Get<LocalTransform>(player);
    const MeshRenderer playerRenderer = world.Get<MeshRenderer>(player);
    const Aircraft playerAircraft = world.Get<Aircraft>(player);

    const float spawnRadius = std::max(settings.spawnRadiusMeters, 120.0f);
    const float heightSpread = settings.spawnHeightSpreadMeters;
    for (int i = 0; i < enemyCount; ++i)
    {
        const float angle =
            (glm::two_pi<float>() * static_cast<float>(i) / static_cast<float>(std::max(enemyCount, 1))) +
            static_cast<float>(wave) * 0.37f;
        glm::vec3 position = playerLocal.position +
                             glm::vec3{std::cos(angle), 0.0f, std::sin(angle)} * spawnRadius;
        const float layer = static_cast<float>((i % 3) - 1);
        position.y += layer * heightSpread;
        position.y = std::max(position.y, playerAircraft.groundY + 120.0f);

        const glm::quat orientation = LookRotationToward(position, playerLocal.position);

        LocalTransform local{};
        local.position = position;
        local.rotation = orientation;
        local.scale = playerLocal.scale;
        local.modelRotation = playerLocal.modelRotation;

        Aircraft aircraft{};
        aircraft.settings = playerAircraft.settings;
        aircraft.throttle = std::clamp(settings.enemyThrottle, 0.0f, 1.0f);
        aircraft.startThrottle = aircraft.throttle;
        aircraft.startSpeed = glm::mix(aircraft.settings.minSpeed, aircraft.settings.maxSpeed, aircraft.throttle);
        aircraft.speed = aircraft.startSpeed;
        aircraft.startPosition = position;
        aircraft.startOrientation = orientation;
        aircraft.groundY = playerAircraft.groundY;
        aircraft.airspaceRadius = playerAircraft.airspaceRadius;
        aircraft.collisionRadius = playerAircraft.collisionRadius;

        EnemyAi ai{};
        ai.fireRange = settings.enemyFireRangeMeters;
        ai.preferredRange = settings.enemyPreferredRangeMeters;
        ai.minRange = settings.enemyMinRangeMeters;
        ai.fireConeCos = settings.enemyFireConeCos;
        ai.steeringGain = settings.enemySteeringGain;
        ai.standOffPhase = angle;
        ai.standOffRadius = kStandOffRadiusMeters + static_cast<float>(i % 2) * 220.0f;
        ai.standOffHeight = kStandOffHeightMeters;
        ai.orbitDirection = (i % 2 == 0) ? 1.0f : -1.0f;

        Weapon weapon{};
        weapon.fireInterval = settings.enemyFireInterval;
        weapon.cooldown = 0.0f;
        weapon.projectileSpeed = settings.enemyProjectileSpeed;
        weapon.damage = settings.enemyProjectileDamage;
        weapon.lifetime = settings.enemyProjectileLifetime;
        weapon.muzzleOffset = kAircraftMuzzleOffset;

        Health health{};
        health.current = settings.enemyHealth;
        health.maximum = settings.enemyHealth;

        const CommandBuffer::DeferredEntity token = commands.Create();
        commands.Add<NameComponent>(token, NameComponent{"Enemy Jet"});
        commands.Add<LocalTransform>(token, local);
        commands.Add<WorldTransform>(token, WorldTransform{local.ToMatrix()});
        commands.Add<MeshRenderer>(token, MeshRenderer{playerRenderer.modelPath, true});
        commands.Add<RenderObjectId>(token, RenderObjectId{0});
        commands.Add<Aircraft>(token, aircraft);
        commands.Add<FlightInputState>(token, FlightInputState{});
        commands.Add<CrashState>(token, CrashState{});
        commands.Add<Faction>(token, Faction{Faction::Value::Enemy});
        commands.Add<EnemyJet>(token, EnemyJet{});
        commands.Add<EnemyAi>(token, ai);
        commands.Add<Health>(token, health);
        commands.Add<Weapon>(token, weapon);
    }
}

} // namespace

// ---------------------------------------------------------------------------------------------
// FlightInputSystem

void FlightInputSystem::Describe(SystemDesc& desc)
{
    desc.phase = SystemPhase::Input;
    desc.Reads<PlayerControlled>();
    desc.Reads<RoundState>();
    desc.Writes<FlightInputState>();
}

void FlightInputSystem::OnRegister(World& world)
{
    m_query.Bind(world);
}

void FlightInputSystem::Execute(FrameContext& frame)
{
    for (auto chunk : m_query.Each(frame.world))
    {
        const auto rounds = chunk.Read<RoundState>();
        auto states = chunk.Write<FlightInputState>();
        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            FlightInputState& state = states[i];
            if (rounds[i].gameOver)
            {
                state.input = FlightInput{};
                state.fire = false;
                continue;
            }

            if (state.lookEnabled)
            {
                state.stickX = std::clamp(state.stickX + state.mouseDelta.x * state.mouseGain, -1.0f, 1.0f);
                state.stickY = std::clamp(state.stickY - state.mouseDelta.y * state.mouseGain, -1.0f, 1.0f);
            }
            const float returnFactor = std::exp(-state.stickReturn * frame.deltaTime);
            state.stickX *= returnFactor;
            state.stickY *= returnFactor;

            state.input.roll = state.stickX;
            state.input.pitch = state.stickY;
            state.input.yaw = std::clamp(state.yawAxis, -1.0f, 1.0f);
            state.input.throttle = std::clamp(state.throttleAxis, -1.0f, 1.0f);
            state.input.boost = state.boostHeld;
            state.fire = state.fireHeld;
        }
    }
}

// ---------------------------------------------------------------------------------------------
// EnemyAiSystem

void EnemyAiSystem::Describe(SystemDesc& desc)
{
    desc.phase = SystemPhase::FixedUpdate;
    desc.Reads<PlayerControlled>();
    desc.Reads<RoundState>();
    desc.Reads<EnemyJet>();
    desc.Reads<LocalTransform>();
    desc.Reads<Aircraft>();
    desc.Reads<Health>();
    desc.Reads<Weapon>();
    desc.Writes<EnemyAi>();
    desc.Writes<FlightInputState>();
    desc.Writes<EngagementState>();
}

void EnemyAiSystem::OnRegister(World& world)
{
    m_playerQuery.Bind(world);
    m_roundQuery.Bind(world);
    m_enemyQuery.Bind(world);
}

void EnemyAiSystem::Execute(FrameContext& frame)
{
    if (IsRoundOver(m_roundQuery, frame.world))
    {
        for (auto chunk : m_enemyQuery.Each(frame.world))
        {
            auto inputs = chunk.Write<FlightInputState>();
            for (std::size_t i = 0; i < chunk.Count(); ++i)
            {
                inputs[i].input = FlightInput{};
                inputs[i].fire = false;
            }
        }
        return;
    }

    Entity player = kInvalidEntity;
    glm::vec3 playerPosition{0.0f};
    glm::vec3 playerForward{0.0f, 0.0f, -1.0f};
    float playerSpeed = 0.0f;
    for (auto chunk : m_playerQuery.Each(frame.world))
    {
        const auto locals = chunk.Read<LocalTransform>();
        const auto aircrafts = chunk.Read<Aircraft>();
        if (chunk.Count() > 0)
        {
            player = chunk.Entities()[0];
            playerPosition = locals[0].position;
            playerForward = Forward(locals[0].rotation);
            playerSpeed = aircrafts[0].speed;
            break;
        }
    }
    if (!IsValid(player))
    {
        return;
    }

    // Encounter director: keep one bandit engaged; standby wingmen orbit the player and hold fire.
    EngagementState engagement = frame.world.Get<EngagementState>(player);
    const bool hadActive = IsValid(engagement.activeEnemy) && frame.world.IsAlive(engagement.activeEnemy);
    if (IsValid(engagement.activeEnemy) && !hadActive)
    {
        engagement.activeEnemy = kInvalidEntity;
        engagement.retargetDelay = kRetargetDelaySeconds;
    }

    Entity damagedCandidate = kInvalidEntity;
    float damagedDistanceSq = std::numeric_limits<float>::max();
    Entity nearestCandidate = kInvalidEntity;
    float nearestDistanceSq = std::numeric_limits<float>::max();
    for (auto chunk : m_enemyQuery.Each(frame.world))
    {
        const auto locals = chunk.Read<LocalTransform>();
        const auto healths = chunk.Read<Health>();
        const auto entities = chunk.Entities();
        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            if (healths[i].current <= 0.0f)
            {
                continue;
            }
            const glm::vec3 offset = locals[i].position - playerPosition;
            const float distanceSq = glm::dot(offset, offset);
            if (distanceSq < nearestDistanceSq)
            {
                nearestDistanceSq = distanceSq;
                nearestCandidate = entities[i];
            }
            if (healths[i].current < healths[i].maximum && distanceSq < damagedDistanceSq)
            {
                damagedDistanceSq = distanceSq;
                damagedCandidate = entities[i];
            }
        }
    }

    if (hadActive)
    {
        // The player chose a different target by hitting it: switch the focus to that wingman.
        if (IsValid(damagedCandidate) && damagedCandidate != engagement.activeEnemy)
        {
            engagement.activeEnemy = damagedCandidate;
        }
    }
    else
    {
        if (engagement.retargetDelay > 0.0f)
        {
            engagement.retargetDelay = std::max(0.0f, engagement.retargetDelay - frame.deltaTime);
        }
        if (engagement.retargetDelay <= 0.0f)
        {
            engagement.activeEnemy = IsValid(damagedCandidate) ? damagedCandidate : nearestCandidate;
        }
    }
    frame.world.Get<EngagementState>(player) = engagement;
    const bool hasActive = IsValid(engagement.activeEnemy) && frame.world.IsAlive(engagement.activeEnemy);

    for (auto chunk : m_enemyQuery.Each(frame.world))
    {
        const auto locals = chunk.Read<LocalTransform>();
        const auto weapons = chunk.Read<Weapon>();
        auto ais = chunk.Write<EnemyAi>();
        auto inputs = chunk.Write<FlightInputState>();
        const auto entities = chunk.Entities();
        const float dt = std::max(frame.deltaTime, 0.0f);

        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            const LocalTransform& local = locals[i];
            EnemyAi& ai = ais[i];
            FlightInputState& state = inputs[i];
            const Entity enemy = entities[i];

            ai.evadeCooldown = std::max(0.0f, ai.evadeCooldown - dt);
            if (ai.mode == EnemyAiMode::Evade)
            {
                ai.stateTimer -= dt;
                if (ai.stateTimer <= 0.0f)
                {
                    ai.mode = EnemyAiMode::Attack;
                    ai.stateTimer = 0.0f;
                }
            }

            const bool isActive = hasActive && enemy == engagement.activeEnemy;
            const glm::quat orientation = glm::normalize(local.rotation);
            const glm::vec3 enemyForward = Forward(orientation);
            const glm::vec3 toPlayer = playerPosition - local.position;
            const float distance = glm::length(toPlayer);
            const glm::vec3 directionToPlayer = distance > 1.0e-4f ? toPlayer / distance : enemyForward;
            const float facingDot = glm::dot(enemyForward, directionToPlayer);
            const bool playerOnTail = distance < kPlayerOnTailDistanceMeters && facingDot < kPlayerOnTailDot;

            if (!isActive)
            {
                if (ai.mode != EnemyAiMode::Standby)
                {
                    ai.mode = EnemyAiMode::Standby;
                    ai.stateTimer = 0.0f;
                }
                state.fire = false;
                ai.standOffPhase += dt * kStandOffOrbitRate * ai.orbitDirection;
                const float layer = static_cast<float>(static_cast<int>(enemy.index % 3u) - 1);
                const float radius = ai.standOffRadius > 100.0f ? ai.standOffRadius : kStandOffRadiusMeters;
                const glm::vec3 orbitTarget =
                    playerPosition + glm::vec3{std::cos(ai.standOffPhase) * radius, layer * ai.standOffHeight,
                                               std::sin(ai.standOffPhase) * radius};
                const glm::vec3 desiredDirection = orbitTarget - local.position;
                FlightInput input = SteeringToward(local, desiredDirection, 1.0f);
                input.throttle = glm::length(desiredDirection) > 250.0f ? 0.6f : 0.15f;
                state.input = input;
                continue;
            }

            if (ai.mode == EnemyAiMode::Standby)
            {
                // Newly promoted by the encounter director.
                ai.mode = EnemyAiMode::Attack;
            }
            if (playerOnTail && ai.mode == EnemyAiMode::Attack && ai.evadeCooldown <= 0.0f)
            {
                ai.mode = EnemyAiMode::Evade;
                ai.stateTimer = kEvadeDurationSeconds;
                ai.evadeCooldown = kEvadeCooldownSeconds;
            }

            if (ai.mode == EnemyAiMode::Evade)
            {
                state.fire = false;
                const glm::vec3 breakDirection = enemyForward * 0.35f +
                                                 Right(orientation) * ai.orbitDirection * 0.9f +
                                                 Up(orientation) * 0.25f;
                FlightInput input = SteeringToward(local, breakDirection, 1.2f);
                input.throttle = 1.0f;
                state.input = input;
                continue;
            }

            if (playerOnTail)
            {
                // Evade is cooling down: extend away instead of reversing into the player. This
                // keeps the bandit in front of a pursuing player and gives a readable firing window.
                state.fire = false;
                const glm::vec3 extendDirection = enemyForward + Up(orientation) * 0.06f;
                FlightInput input = SteeringToward(local, extendDirection, 1.0f);
                input.throttle = 0.85f;
                state.input = input;
                continue;
            }

            // Attack run: modest lead pursuit on the player's velocity, with throttle management
            // to avoid constant nose-to-nose merges.
            const float projectileSpeed = std::max(weapons[i].projectileSpeed, 1.0f);
            const float leadTime =
                std::min(distance / projectileSpeed, 1.5f) * kAttackLeadFraction;
            const glm::vec3 leadPoint = playerPosition + playerForward * playerSpeed * leadTime;
            glm::vec3 desiredDirection = leadPoint - local.position;
            if (glm::length(desiredDirection) < 1.0e-4f)
            {
                desiredDirection = directionToPlayer;
            }
            FlightInput input =
                SteeringToward(local, desiredDirection, std::clamp(ai.steeringGain, 0.5f, 2.2f));
            if (distance > ai.preferredRange + 120.0f)
            {
                input.throttle = 0.8f;
            }
            else if (distance < ai.minRange)
            {
                input.throttle = -0.6f;
            }
            else
            {
                input.throttle = 0.2f;
            }
            state.input = input;
            state.fire = distance <= ai.fireRange && facingDot >= ai.fireConeCos && distance > 80.0f;
        }
    }
}

// ---------------------------------------------------------------------------------------------
// FlightControlSystem

void FlightControlSystem::Describe(SystemDesc& desc)
{
    desc.phase = SystemPhase::Update;
    desc.Reads<FlightInputState>();
    desc.Reads<CrashState>();
    desc.Reads<RoundState>();
    desc.Writes<Aircraft>();
    desc.Writes<LocalTransform>();
}

void FlightControlSystem::OnRegister(World& world)
{
    m_query.Bind(world);
    m_roundQuery.Bind(world);
}

void FlightControlSystem::Execute(FrameContext& frame)
{
    if (IsRoundOver(m_roundQuery, frame.world) || frame.deltaTime <= 0.0f)
    {
        return;
    }
    const float deltaTime = frame.deltaTime;

    for (auto chunk : m_query.Each(frame.world))
    {
        const auto states = chunk.Read<FlightInputState>();
        const auto crashes = chunk.Read<CrashState>();
        auto aircrafts = chunk.Write<Aircraft>();
        auto locals = chunk.Write<LocalTransform>();
        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            if (crashes[i].crashed)
            {
                aircrafts[i].boosting = false;
                continue;
            }

            Aircraft& aircraft = aircrafts[i];
            LocalTransform& local = locals[i];
            const FlightInput& input = states[i].input;
            const FlightSettings& settings = aircraft.settings;
            float speed = aircraft.speed;
            float throttle = aircraft.throttle;
            glm::quat orientation = glm::normalize(local.rotation);
            glm::vec3 position = local.position;

            const float authority = std::clamp(
                speed / std::max(settings.referenceSpeed, 1.0f), settings.minAuthority, 1.0f);

            float rollInput = std::clamp(input.roll, -1.0f, 1.0f);
            const float bank = BankRadians(orientation);
            if (std::abs(rollInput) < 0.05f)
            {
                rollInput = std::clamp(-bank * settings.autoLevelGain, -1.0f, 1.0f);
            }

            const glm::quat roll =
                glm::angleAxis(rollInput * settings.rollRate * authority * deltaTime, kLocalForward);
            const glm::quat pitch = glm::angleAxis(
                std::clamp(input.pitch, -1.0f, 1.0f) * settings.pitchRate * authority * deltaTime, kLocalRight);
            const glm::quat rudder = glm::angleAxis(
                -std::clamp(input.yaw, -1.0f, 1.0f) * settings.yawRate * authority * deltaTime, kLocalUp);
            orientation = glm::normalize(orientation * roll * pitch * rudder);

            const float bankClamped = std::clamp(bank, -1.3f, 1.3f);
            const float turnRate = 9.81f * std::tan(bankClamped) / std::max(speed, 20.0f);
            orientation = glm::normalize(
                orientation * glm::angleAxis(-turnRate * settings.turnCoupling * deltaTime, kLocalUp));

            throttle = std::clamp(throttle + input.throttle * settings.throttleRate * deltaTime, 0.0f, 1.0f);
            const float targetSpeed = glm::mix(settings.minSpeed, settings.maxSpeed, throttle) *
                                      (input.boost ? settings.boostMultiplier : 1.0f);
            const float approach = std::clamp(
                settings.acceleration * deltaTime / std::max(targetSpeed, 1.0f), 0.0f, 1.0f);
            speed += (targetSpeed - speed) * approach;
            speed -= Forward(orientation).y * settings.gravityPitchCoupling * deltaTime;
            speed = std::clamp(
                speed, settings.minSpeed * 0.4f, settings.maxSpeed * settings.boostMultiplier);

            position += Forward(orientation) * speed * deltaTime;

            aircraft.speed = speed;
            aircraft.throttle = throttle;
            aircraft.boosting = input.boost;
            local.rotation = orientation;
            local.position = position;
        }
    }
}

// ---------------------------------------------------------------------------------------------
// WeaponSystem

void WeaponSystem::Describe(SystemDesc& desc)
{
    desc.phase = SystemPhase::LateUpdate;
    desc.Reads<FlightInputState>();
    desc.Reads<LocalTransform>();
    desc.Reads<Faction>();
    desc.Writes<Weapon>();
    desc.WritesStructure();
}

void WeaponSystem::OnRegister(World& world)
{
    m_query.Bind(world);
}

void WeaponSystem::Execute(FrameContext& frame)
{
    for (auto chunk : m_query.Each(frame.world))
    {
        const auto states = chunk.Read<FlightInputState>();
        const auto locals = chunk.Read<LocalTransform>();
        const auto factions = chunk.Read<Faction>();
        auto weapons = chunk.Write<Weapon>();
        const auto entities = chunk.Entities();

        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            Weapon& weapon = weapons[i];
            weapon.cooldown = std::max(0.0f, weapon.cooldown - frame.deltaTime);
            if (!states[i].fire || weapon.cooldown > 0.0f)
            {
                continue;
            }

            const LocalTransform& local = locals[i];
            const glm::vec3 forward = Forward(local.rotation);
            const glm::vec3 spawnPosition = local.position + forward * weapon.muzzleOffset;

            Projectile projectile{};
            projectile.previousPosition = spawnPosition;
            projectile.position = spawnPosition;
            projectile.velocity = forward * weapon.projectileSpeed;
            projectile.damage = weapon.damage;
            projectile.lifetime = weapon.lifetime;
            projectile.hitRadius = 4.0f;
            projectile.faction = factions[i].value;
            projectile.owner = entities[i];

            const glm::vec4 color = projectile.faction == Faction::Value::Player
                                        ? glm::vec4{1.0f, 0.75f, 0.25f, 1.0f}
                                        : glm::vec4{1.0f, 0.25f, 0.2f, 1.0f};
            const TracerLine tracer{spawnPosition, spawnPosition + forward * kTracerLengthMeters, color};

            const CommandBuffer::DeferredEntity token = frame.Commands().Create();
            frame.Commands().Add<Projectile>(token, projectile);
            frame.Commands().Add<TracerLine>(token, tracer);
            weapon.cooldown = weapon.fireInterval;
        }
    }
}

// ---------------------------------------------------------------------------------------------
// ProjectileSystem

void ProjectileSystem::Describe(SystemDesc& desc)
{
    desc.phase = SystemPhase::LateUpdate;
    desc.Reads<LocalTransform>();
    desc.Reads<Aircraft>();
    desc.Reads<Faction>();
    desc.Reads<PlayerControlled>();
    desc.Writes<Projectile>();
    desc.Writes<TracerLine>();
    desc.Writes<Health>();
    desc.Writes<RoundState>();
    desc.WritesStructure();
}

void ProjectileSystem::OnRegister(World& world)
{
    m_projectileQuery.Bind(world);
    m_targetQuery.Bind(world);
    m_roundQuery.Bind(world);
}

void ProjectileSystem::Execute(FrameContext& frame)
{
    int kills = 0;

    for (auto projectileChunk : m_projectileQuery.Each(frame.world))
    {
        auto projectiles = projectileChunk.Write<Projectile>();
        auto tracers = projectileChunk.Write<TracerLine>();
        const auto projectileEntities = projectileChunk.Entities();

        for (std::size_t p = 0; p < projectileChunk.Count(); ++p)
        {
            Projectile& projectile = projectiles[p];
            TracerLine& tracer = tracers[p];
            const Entity projectileEntity = projectileEntities[p];

            if (projectile.lifetime <= 0.0f)
            {
                frame.Commands().Destroy(projectileEntity);
                continue;
            }

            projectile.previousPosition = projectile.position;
            projectile.position += projectile.velocity * frame.deltaTime;
            projectile.lifetime -= frame.deltaTime;
            tracer.from = projectile.previousPosition;
            tracer.to = projectile.position;
            if (projectile.lifetime <= 0.0f)
            {
                frame.Commands().Destroy(projectileEntity);
                continue;
            }

            bool consumed = false;
            for (auto targetChunk : m_targetQuery.Each(frame.world))
            {
                const auto locals = targetChunk.Read<LocalTransform>();
                const auto aircrafts = targetChunk.Read<Aircraft>();
                const auto factions = targetChunk.Read<Faction>();
                auto healths = targetChunk.Write<Health>();
                const auto targetEntities = targetChunk.Entities();

                for (std::size_t t = 0; t < targetChunk.Count(); ++t)
                {
                    const Entity targetEntity = targetEntities[t];
                    if (targetEntity == projectile.owner || factions[t].value == projectile.faction)
                    {
                        continue;
                    }
                    if (healths[t].current <= 0.0f)
                    {
                        continue;
                    }

                    const float hitRadius = aircrafts[t].collisionRadius + projectile.hitRadius;
                    const float distanceSquared = DistanceSquaredPointSegment(
                        locals[t].position, projectile.previousPosition, projectile.position);
                    if (distanceSquared > hitRadius * hitRadius)
                    {
                        continue;
                    }

                    healths[t].current = std::max(0.0f, healths[t].current - projectile.damage);
                    if (healths[t].current <= 0.0f)
                    {
                        if (factions[t].value == Faction::Value::Enemy)
                        {
                            ++kills;
                            frame.Commands().Destroy(targetEntity);
                        }
                    }
                    frame.Commands().Destroy(projectileEntity);
                    consumed = true;
                    break;
                }
                if (consumed)
                {
                    break;
                }
            }
        }
    }

    if (kills > 0)
    {
        for (auto roundChunk : m_roundQuery.Each(frame.world))
        {
            auto rounds = roundChunk.Write<RoundState>();
            for (std::size_t i = 0; i < roundChunk.Count(); ++i)
            {
                rounds[i].score += kills;
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// FlightCollisionSystem

void FlightCollisionSystem::Describe(SystemDesc& desc)
{
    desc.phase = SystemPhase::LateUpdate;
    desc.Reads<StaticObstacle>();
    desc.Reads<LocalTransform>();
    desc.Reads<Aircraft>();
    desc.Reads<Faction>();
    desc.Writes<CrashState>();
    desc.WritesStructure();
}

void FlightCollisionSystem::OnRegister(World& world)
{
    m_obstacleQuery.Bind(world);
    m_aircraftQuery.Bind(world);
}

void FlightCollisionSystem::Execute(FrameContext& frame)
{
    std::vector<StaticObstacle> obstacles{};
    for (auto chunk : m_obstacleQuery.Each(frame.world))
    {
        const auto spans = chunk.Read<StaticObstacle>();
        obstacles.insert(obstacles.end(), spans.begin(), spans.end());
    }

    for (auto chunk : m_aircraftQuery.Each(frame.world))
    {
        const auto locals = chunk.Read<LocalTransform>();
        const auto aircrafts = chunk.Read<Aircraft>();
        const auto factions = chunk.Read<Faction>();
        auto crashes = chunk.Write<CrashState>();
        const auto entities = chunk.Entities();

        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            CrashState& crash = crashes[i];
            if (crash.crashed)
            {
                continue;
            }

            const LocalTransform& local = locals[i];
            const Aircraft& aircraft = aircrafts[i];
            const glm::vec3 position = local.position;
            const float radius = std::max(aircraft.collisionRadius, 0.1f);

            const char* reason = nullptr;
            if (position.y - radius <= aircraft.groundY)
            {
                reason = "crashed into the ground";
            }
            else if (glm::length(glm::vec2{position.x, position.z}) > aircraft.airspaceRadius)
            {
                reason = "left the airspace";
            }
            else
            {
                for (const StaticObstacle& obstacle : obstacles)
                {
                    const bool inside = position.x + radius >= obstacle.min.x &&
                                        position.x - radius <= obstacle.max.x &&
                                        position.y + radius >= obstacle.min.y &&
                                        position.y - radius <= obstacle.max.y &&
                                        position.z + radius >= obstacle.min.z &&
                                        position.z - radius <= obstacle.max.z;
                    if (inside)
                    {
                        reason = "crashed into a skyscraper";
                        break;
                    }
                }
            }

            if (reason == nullptr)
            {
                continue;
            }

            if (factions[i].value == Faction::Value::Enemy)
            {
                frame.Commands().Destroy(entities[i]);
                continue;
            }

            crash.crashed = true;
            crash.timer = kCrashRespawnSeconds;
            ++crash.attempts;
            crash.status = std::string{reason} + " - respawning";
        }
    }
}

// ---------------------------------------------------------------------------------------------
// FlightRespawnSystem

void FlightRespawnSystem::Describe(SystemDesc& desc)
{
    desc.phase = SystemPhase::PostUpdate;
    desc.Reads<PlayerControlled>();
    desc.Reads<RoundState>();
    desc.Writes<FlightInputState>();
    desc.Writes<CrashState>();
    desc.Writes<Aircraft>();
    desc.Writes<LocalTransform>();
    desc.Writes<WorldTransform>();
}

void FlightRespawnSystem::OnRegister(World& world)
{
    m_query.Bind(world);
}

void FlightRespawnSystem::Execute(FrameContext& frame)
{
    for (auto chunk : m_query.Each(frame.world))
    {
        const auto rounds = chunk.Read<RoundState>();
        auto states = chunk.Write<FlightInputState>();
        auto crashes = chunk.Write<CrashState>();
        auto aircrafts = chunk.Write<Aircraft>();
        auto locals = chunk.Write<LocalTransform>();
        auto worlds = chunk.Write<WorldTransform>();

        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            if (rounds[i].gameOver)
            {
                continue;
            }

            FlightInputState& state = states[i];
            CrashState& crash = crashes[i];
            bool shouldReset = false;

            if (crash.crashed)
            {
                crash.timer -= frame.deltaTime;
                if (crash.timer <= 0.0f)
                {
                    shouldReset = true;
                }
            }
            else if (state.resetRequested)
            {
                shouldReset = true;
            }

            if (state.resetRequested)
            {
                state.resetRequested = false;
            }
            if (!shouldReset)
            {
                continue;
            }

            ResetAircraftToStart(aircrafts[i], locals[i], worlds[i]);
            crash.crashed = false;
            crash.timer = 0.0f;
            crash.status = "flying";
            state.stickX = 0.0f;
            state.stickY = 0.0f;
            state.input = FlightInput{};
            state.fire = false;
        }
    }
}

// ---------------------------------------------------------------------------------------------
// ChaseCameraSystem

void ChaseCameraSystem::Describe(SystemDesc& desc)
{
    desc.phase = SystemPhase::RenderExtract;
    desc.Reads<PlayerControlled>();
    desc.Reads<LocalTransform>();
    desc.Reads<Aircraft>();
    desc.Reads<MeshRenderer>();
    desc.Reads<CrashState>();
    desc.Writes<ChaseCamera>();
}

void ChaseCameraSystem::OnRegister(World& world)
{
    m_query.Bind(world);
}

void ChaseCameraSystem::Execute(FrameContext& frame)
{
    for (auto chunk : m_query.Each(frame.world))
    {
        const auto locals = chunk.Read<LocalTransform>();
        const auto renderers = chunk.Read<MeshRenderer>();
        auto cameras = chunk.Write<ChaseCamera>();

        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            const LocalTransform& local = locals[i];
            ChaseCamera& camera = cameras[i];
            const glm::quat orientation = glm::normalize(local.rotation);
            const glm::vec3 planePosition = local.position;

            const float distance = std::clamp(camera.cameraDistance, kChaseMinDistance, kChaseMaxDistance);
            glm::vec3 localOffset{0.0f, distance * camera.heightRatio, distance};

            if (m_assetInfo != nullptr && !renderers[i].modelPath.empty())
            {
                const std::shared_ptr<const ModelBoundsInfo> info = m_assetInfo->GetOrLoad(renderers[i].modelPath);
                glm::vec3 boundsMin{0.0f};
                glm::vec3 boundsMax{0.0f};
                if (info != nullptr && info->valid &&
                    TransformModelBoundsToWorldAabb(*info, local.ToMatrix(), m_uniformModelScale, boundsMin, boundsMax))
                {
                    const glm::vec3 direction = glm::normalize(orientation * localOffset);
                    const glm::vec3 half = (boundsMax - boundsMin) * 0.5f;
                    const glm::vec3 origin = planePosition - (boundsMin + boundsMax) * 0.5f;
                    float tNear = 0.0f;
                    float tFar = 1.0e30f;
                    bool reached = true;
                    for (int axis = 0; axis < 3; ++axis)
                    {
                        if (std::abs(direction[axis]) < 1.0e-4f)
                        {
                            if (std::abs(origin[axis]) > half[axis])
                            {
                                reached = false;
                                break;
                            }
                            continue;
                        }
                        float t1 = (-half[axis] - origin[axis]) / direction[axis];
                        float t2 = (half[axis] - origin[axis]) / direction[axis];
                        if (t1 > t2)
                        {
                            std::swap(t1, t2);
                        }
                        tNear = std::max(tNear, t1);
                        tFar = std::min(tFar, t2);
                    }
                    if (reached && tFar >= tNear && tFar > 0.0f)
                    {
                        const float clearance = tFar + camera.boundsMargin;
                        if (distance < clearance)
                        {
                            localOffset = glm::normalize(localOffset) * clearance;
                        }
                    }
                }
            }

            const glm::vec3 worldOffset = orientation * localOffset;
            const glm::vec3 desired = planePosition + worldOffset;
            const float offsetLength = glm::length(worldOffset);
            if (!camera.valid ||
                glm::length(camera.position - planePosition) > std::max(offsetLength * 3.0f, 2500.0f))
            {
                camera.position = desired;
            }
            else
            {
                const float blend = 1.0f - std::exp(-camera.followRate * frame.deltaTime);
                camera.position = glm::mix(camera.position, desired, blend);
                const glm::vec3 toCamera = camera.position - planePosition;
                const float currentDistance = glm::length(toCamera);
                const float maxDistance = offsetLength * camera.maxDistanceScale;
                if (currentDistance > maxDistance && currentDistance > 0.0f)
                {
                    camera.position = planePosition + toCamera * (maxDistance / currentDistance);
                }
            }

            // Look along the same gun line the aim reticle projects, far ahead of the aircraft. This
            // keeps the far aim point in view instead of tilting down toward a point just ahead of
            // the plane, which would push the gun cursor toward the top of the screen.
            const glm::vec3 lookTarget = planePosition + Forward(orientation) * kGunAimDistanceMeters;
            const glm::vec3 forward = lookTarget - camera.position;
            if (glm::length(forward) > 1.0e-3f)
            {
                camera.forward = glm::normalize(forward);
                camera.up = orientation * kLocalUp;
                camera.valid = true;
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------
// GameFlowSystem

void GameFlowSystem::Describe(SystemDesc& desc)
{
    desc.phase = SystemPhase::Cleanup;
    desc.Reads<PlayerControlled>();
    desc.Reads<EnemyJet>();
    desc.Reads<Projectile>();
    desc.Reads<FighterSettings>();
    desc.Reads<MeshRenderer>();
    desc.Writes<RoundState>();
    desc.Writes<Health>();
    desc.Writes<FlightInputState>();
    desc.Writes<CrashState>();
    desc.Writes<Aircraft>();
    desc.Writes<Weapon>();
    desc.Writes<LocalTransform>();
    desc.Writes<WorldTransform>();
    desc.Writes<EngagementState>();
    desc.WritesStructure();
}

void GameFlowSystem::OnRegister(World& world)
{
    m_playerQuery.Bind(world);
    m_enemyQuery.Bind(world);
    m_projectileQuery.Bind(world);
}

void GameFlowSystem::Execute(FrameContext& frame)
{
    World& world = frame.world;

    Entity player = kInvalidEntity;
    for (auto chunk : m_playerQuery.Each(world))
    {
        if (chunk.Count() > 0)
        {
            player = chunk.Entities()[0];
            break;
        }
    }
    if (player == kInvalidEntity)
    {
        return;
    }

    int enemyCount = 0;
    for (auto chunk : m_enemyQuery.Each(world))
    {
        enemyCount += static_cast<int>(chunk.Count());
    }

    const FighterSettings settings = world.Get<FighterSettings>(player);
    RoundState& round = world.Get<RoundState>(player);
    Health& health = world.Get<Health>(player);
    FlightInputState& state = world.Get<FlightInputState>(player);
    CrashState& crash = world.Get<CrashState>(player);
    Aircraft& aircraft = world.Get<Aircraft>(player);
    LocalTransform& local = world.Get<LocalTransform>(player);
    WorldTransform& worldTransform = world.Get<WorldTransform>(player);
    Weapon& weapon = world.Get<Weapon>(player);
    EngagementState& engagement = world.Get<EngagementState>(player);

    round.enemiesRemaining = enemyCount;
    round.attempts = crash.attempts;

    if (round.gameOver)
    {
        if (state.resetRequested)
        {
            // Restart the round in place: remove enemies/projectiles via commands, reset player state.
            for (auto chunk : m_enemyQuery.Each(world))
            {
                for (const Entity enemy : chunk.Entities())
                {
                    frame.Commands().Destroy(enemy);
                }
            }
            for (auto chunk : m_projectileQuery.Each(world))
            {
                for (const Entity projectile : chunk.Entities())
                {
                    frame.Commands().Destroy(projectile);
                }
            }

            health.current = settings.playerHealth;
            health.maximum = settings.playerHealth;
            ResetAircraftToStart(aircraft, local, worldTransform);
            weapon.cooldown = 0.0f;
            crash.crashed = false;
            crash.timer = 0.0f;
            crash.attempts = 0;
            crash.status = "flying";
            state.stickX = 0.0f;
            state.stickY = 0.0f;
            state.input = FlightInput{};
            state.fire = false;
            state.resetRequested = false;
            engagement = EngagementState{};
            round = RoundState{};
            round.wave = 1;
            round.wavePending = true;
            round.waveDelay = 0.0f;
            round.waveActive = false;
            round.status = "flying";
        }
        return;
    }

    if (health.current <= 0.0f)
    {
        round.gameOver = true;
        round.status = "Game Over - Press R to restart";
        crash.crashed = true;
        crash.timer = 0.0f;
        crash.status = round.status;
        state.fire = false;
        return;
    }

    if (round.waveActive && enemyCount == 0)
    {
        round.waveActive = false;
        ++round.wave;
        round.wavePending = true;
        round.waveDelay = std::max(settings.waveSpawnDelay, 0.0f);
    }

    if (round.wavePending)
    {
        if (round.waveDelay > 0.0f)
        {
            round.waveDelay = std::max(0.0f, round.waveDelay - frame.deltaTime);
        }
        if (round.waveDelay <= 0.0f)
        {
            const int count = std::clamp(settings.baseEnemies + round.wave, 1, std::max(settings.maxEnemiesPerWave, 1));
            SpawnEnemyWave(world, frame.Commands(), player, round.wave, count, settings);
            round.wavePending = false;
            round.waveActive = true;
            round.enemiesRemaining = count;
        }
    }
}

} // namespace mukki::flight
