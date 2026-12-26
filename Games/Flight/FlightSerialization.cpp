#include "Games/Flight/FlightSerialization.h"

#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include "Games/Flight/FlightComponents.h"

namespace mukki
{

template <>
struct ComponentJsonTraits<flight::FighterSettings>
{
    static constexpr std::uint32_t kVersion = 1;

    static std::string ToJson(const flight::FighterSettings& value)
    {
        nlohmann::json node;
        node["playerHealth"] = value.playerHealth;
        node["enemyHealth"] = value.enemyHealth;
        node["baseEnemies"] = value.baseEnemies;
        node["maxEnemiesPerWave"] = value.maxEnemiesPerWave;
        node["waveSpawnDelay"] = value.waveSpawnDelay;
        node["spawnRadiusMeters"] = value.spawnRadiusMeters;
        node["spawnHeightSpreadMeters"] = value.spawnHeightSpreadMeters;
        node["enemyThrottle"] = value.enemyThrottle;
        node["enemyFireInterval"] = value.enemyFireInterval;
        node["enemyProjectileSpeed"] = value.enemyProjectileSpeed;
        node["enemyProjectileDamage"] = value.enemyProjectileDamage;
        node["enemyProjectileLifetime"] = value.enemyProjectileLifetime;
        node["enemyFireRangeMeters"] = value.enemyFireRangeMeters;
        node["enemyPreferredRangeMeters"] = value.enemyPreferredRangeMeters;
        node["enemyMinRangeMeters"] = value.enemyMinRangeMeters;
        node["enemyFireConeCos"] = value.enemyFireConeCos;
        node["enemySteeringGain"] = value.enemySteeringGain;
        node["playerFireInterval"] = value.playerFireInterval;
        node["playerProjectileSpeed"] = value.playerProjectileSpeed;
        node["playerProjectileDamage"] = value.playerProjectileDamage;
        node["playerProjectileLifetime"] = value.playerProjectileLifetime;
        node["projectileHitRadiusMeters"] = value.projectileHitRadiusMeters;
        return node.dump();
    }

    static bool FromJson(std::string_view json, flight::FighterSettings& value, std::string& error)
    {
        const nlohmann::json node = nlohmann::json::parse(json.begin(), json.end(), nullptr, false);
        if (node.is_discarded() || !node.is_object())
        {
            error = "FighterSettings payload must be a JSON object";
            return false;
        }
        const auto read = [&node](const char* key, float& target)
        {
            if (node.contains(key) && node[key].is_number())
            {
                target = node[key].get<float>();
            }
        };
        const auto readInt = [&node](const char* key, int& target)
        {
            if (node.contains(key) && node[key].is_number_integer())
            {
                target = node[key].get<int>();
            }
        };

        read("playerHealth", value.playerHealth);
        read("enemyHealth", value.enemyHealth);
        readInt("baseEnemies", value.baseEnemies);
        readInt("maxEnemiesPerWave", value.maxEnemiesPerWave);
        read("waveSpawnDelay", value.waveSpawnDelay);
        read("spawnRadiusMeters", value.spawnRadiusMeters);
        read("spawnHeightSpreadMeters", value.spawnHeightSpreadMeters);
        read("enemyThrottle", value.enemyThrottle);
        read("enemyFireInterval", value.enemyFireInterval);
        read("enemyProjectileSpeed", value.enemyProjectileSpeed);
        read("enemyProjectileDamage", value.enemyProjectileDamage);
        read("enemyProjectileLifetime", value.enemyProjectileLifetime);
        read("enemyFireRangeMeters", value.enemyFireRangeMeters);
        read("enemyPreferredRangeMeters", value.enemyPreferredRangeMeters);
        read("enemyMinRangeMeters", value.enemyMinRangeMeters);
        read("enemyFireConeCos", value.enemyFireConeCos);
        read("enemySteeringGain", value.enemySteeringGain);
        read("playerFireInterval", value.playerFireInterval);
        read("playerProjectileSpeed", value.playerProjectileSpeed);
        read("playerProjectileDamage", value.playerProjectileDamage);
        read("playerProjectileLifetime", value.playerProjectileLifetime);
        read("projectileHitRadiusMeters", value.projectileHitRadiusMeters);

        if (value.playerHealth <= 0.0f || value.enemyHealth <= 0.0f || value.maxEnemiesPerWave < 1 ||
            value.baseEnemies < 1 || value.playerFireInterval <= 0.0f || value.enemyFireInterval <= 0.0f ||
            value.spawnRadiusMeters <= 0.0f)
        {
            error = "FighterSettings contains an invalid non-positive tuning value";
            return false;
        }
        return true;
    }
};

} // namespace mukki

namespace mukki::flight
{

void RegisterFlightSceneComponents(SceneComponentRegistry& registry)
{
    registry.Register<FighterSettings>();
}

} // namespace mukki::flight
