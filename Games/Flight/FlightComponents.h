#pragma once

#include <cstdint>
#include <string>

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include "ECS/Component.h"
#include "ECS/Entity.h"
#include "Games/Flight/FlightTypes.h"

namespace mukki::flight
{

struct PlayerControlled
{
};

struct EnemyJet
{
};

struct Faction
{
    enum class Value : std::uint8_t
    {
        Player = 0,
        Enemy = 1,
    };

    Value value = Value::Player;
};

// Per-aircraft flight state. Live pose lives in LocalTransform/WorldTransform; Aircraft stores the
// integration state, tuning and the authored start pose used by respawn/reset.
struct Aircraft
{
    FlightSettings settings{};
    float speed = 120.0f;
    float throttle = 0.6f;
    float startSpeed = 140.0f;
    float startThrottle = 0.6f;
    glm::vec3 startPosition{0.0f};
    glm::quat startOrientation{1.0f, 0.0f, 0.0f, 0.0f};
    float groundY = 0.0f;
    float airspaceRadius = 12000.0f;
    float collisionRadius = 3.0f;
    bool boosting = false; // afterburner input currently applied (drives speed and exhaust VFX)
};

// Raw host input is written into the first fields each frame; FlightInputSystem turns it into the
// smoothed FlightInput / fire flag consumed by gameplay systems.
struct FlightInputState
{
    glm::vec2 mouseDelta{0.0f};
    bool lookEnabled = false;
    float yawAxis = 0.0f;
    float throttleAxis = 0.0f;
    bool fireHeld = false;
    bool boostHeld = false;
    bool resetRequested = false;
    float mouseGain = 0.006f;
    float stickReturn = 2.5f;

    float stickX = 0.0f;
    float stickY = 0.0f;
    FlightInput input{};
    bool fire = false;
};

struct CrashState
{
    bool crashed = false;
    float timer = 0.0f;
    int attempts = 0;
    std::string status{};
};

struct ChaseCamera
{
    float cameraDistance = 160.0f;
    float heightRatio = 0.35f;
    float boundsMargin = 0.75f;
    float followRate = 25.0f;
    float maxDistanceScale = 1.15f;
    glm::vec3 position{0.0f};
    glm::vec3 forward{0.0f, 0.0f, -1.0f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    bool valid = false;
};

struct FighterSettings
{
    float playerHealth = 100.0f;
    float enemyHealth = 40.0f;
    int baseEnemies = 2;           // wave N spawns min(baseEnemies + N, maxEnemiesPerWave)
    int maxEnemiesPerWave = 8;
    float waveSpawnDelay = 1.5f;
    float spawnRadiusMeters = 700.0f;
    float spawnHeightSpreadMeters = 120.0f;
    float enemyThrottle = 0.65f;
    float enemyFireInterval = 1.4f;
    float enemyProjectileSpeed = 650.0f;
    float enemyProjectileDamage = 10.0f;
    float enemyProjectileLifetime = 2.5f;
    float enemyFireRangeMeters = 900.0f;
    float enemyPreferredRangeMeters = 550.0f;
    float enemyMinRangeMeters = 250.0f;
    float enemyFireConeCos = 0.965f;
    float enemySteeringGain = 1.8f;
    float playerFireInterval = 0.18f;
    float playerProjectileSpeed = 1800.0f;
    float playerProjectileDamage = 25.0f;
    float playerProjectileLifetime = 2.5f;
    float projectileHitRadiusMeters = 4.0f;
};

struct Health
{
    float current = 100.0f;
    float maximum = 100.0f;
};

struct Weapon
{
    float fireInterval = 0.2f;
    float cooldown = 0.0f;
    float projectileSpeed = 900.0f;
    float damage = 20.0f;
    float lifetime = 2.5f;
    float muzzleOffset = 4.0f;
};

enum class EnemyAiMode : std::uint8_t
{
    Standby = 0, // not the engaged bandit: orbit away from the player and hold fire
    Attack = 1,  // engaged: pursue and fire when the player is in the gun cone
    Evade = 2,   // timed break turn when the player gets on its tail
};

struct EnemyAi
{
    float fireRange = 900.0f;
    float preferredRange = 550.0f;
    float minRange = 250.0f;
    float fireConeCos = 0.965f;
    float steeringGain = 1.8f;

    // Runtime behaviour state (initialised by SpawnEnemyWave, not serialised).
    EnemyAiMode mode = EnemyAiMode::Standby;
    float stateTimer = 0.0f;     // remaining evade time
    float evadeCooldown = 0.0f;  // delay before another break turn is allowed
    float standOffPhase = 0.0f;  // orbit angle around the player while on standby
    float standOffRadius = 1350.0f;
    float standOffHeight = 90.0f;
    float orbitDirection = 1.0f; // +1/-1: orbit and break-turn side, alternated per wingman
};

// Lives on the player entity. The enemy AI acts as a lightweight encounter director: only
// activeEnemy is allowed to engage at full aggression/fire; the other wingmen hold an orbit. A
// short retargetDelay gives the player breathing room after a kill before the next jet engages.
struct EngagementState
{
    Entity activeEnemy = kInvalidEntity;
    float retargetDelay = 0.0f;
};

struct Projectile
{
    glm::vec3 previousPosition{0.0f};
    glm::vec3 position{0.0f};
    glm::vec3 velocity{0.0f};
    float damage = 0.0f;
    float lifetime = 0.0f;
    float hitRadius = 4.0f;
    Faction::Value faction = Faction::Value::Player;
    Entity owner = kInvalidEntity;
};

// Minimal round state shared by the game-flow systems and the HUD.
struct RoundState
{
    bool gameOver = false;
    int score = 0;
    int wave = 1;
    int enemiesRemaining = 0;
    int attempts = 0;
    float waveDelay = 0.0f;
    bool wavePending = true;
    bool waveActive = false;
    std::string status{"flying"};
};

// World-space AABB of a static obstacle (buildings/towers) for aircraft collision tests.
struct StaticObstacle
{
    glm::vec3 min{0.0f};
    glm::vec3 max{0.0f};
};

} // namespace mukki::flight

#define MRE_FLIGHT_COMPONENT_TRAITS(Type, Name) \
    namespace mukki \
    { \
    template <> \
    struct ComponentTraits<Type> \
    { \
        static constexpr std::string_view kName = Name; \
    }; \
    }

MRE_FLIGHT_COMPONENT_TRAITS(mukki::flight::PlayerControlled, "Flight.PlayerControlled")
MRE_FLIGHT_COMPONENT_TRAITS(mukki::flight::EnemyJet, "Flight.EnemyJet")
MRE_FLIGHT_COMPONENT_TRAITS(mukki::flight::Faction, "Flight.Faction")
MRE_FLIGHT_COMPONENT_TRAITS(mukki::flight::Aircraft, "Flight.Aircraft")
MRE_FLIGHT_COMPONENT_TRAITS(mukki::flight::FlightInputState, "Flight.FlightInputState")
MRE_FLIGHT_COMPONENT_TRAITS(mukki::flight::CrashState, "Flight.CrashState")
MRE_FLIGHT_COMPONENT_TRAITS(mukki::flight::ChaseCamera, "Flight.ChaseCamera")
MRE_FLIGHT_COMPONENT_TRAITS(mukki::flight::FighterSettings, "Flight.FighterSettings")
MRE_FLIGHT_COMPONENT_TRAITS(mukki::flight::Health, "Flight.Health")
MRE_FLIGHT_COMPONENT_TRAITS(mukki::flight::Weapon, "Flight.Weapon")
MRE_FLIGHT_COMPONENT_TRAITS(mukki::flight::EnemyAi, "Flight.EnemyAi")
MRE_FLIGHT_COMPONENT_TRAITS(mukki::flight::EngagementState, "Flight.EngagementState")
MRE_FLIGHT_COMPONENT_TRAITS(mukki::flight::Projectile, "Flight.Projectile")
MRE_FLIGHT_COMPONENT_TRAITS(mukki::flight::RoundState, "Flight.RoundState")
MRE_FLIGHT_COMPONENT_TRAITS(mukki::flight::StaticObstacle, "Flight.StaticObstacle")

#undef MRE_FLIGHT_COMPONENT_TRAITS
