#include "Games/Flight/FlightHud.h"

#include "ECS/World.h"
#include "Games/Flight/FlightComponents.h"
#include "Games/Flight/FlightTypes.h"
#include "Scene/SceneComponents.h"

namespace mukki::flight
{

FlightHudData ReadFlightHud(const World& world, Entity player)
{
    FlightHudData hud{};
    if (!world.IsAlive(player) || !world.Has<PlayerControlled>(player))
    {
        return hud;
    }

    hud.hasPlayer = true;
    if (world.Has<Health>(player))
    {
        const Health& health = world.Get<Health>(player);
        hud.health = health.current;
        hud.maxHealth = health.maximum;
    }
    if (world.Has<RoundState>(player))
    {
        const RoundState& round = world.Get<RoundState>(player);
        hud.gameOver = round.gameOver;
        hud.score = round.score;
        hud.wave = round.wave;
        hud.enemiesRemaining = round.enemiesRemaining;
        hud.attempts = round.attempts;
        hud.status = round.status;
    }
    if (world.Has<CrashState>(player))
    {
        const CrashState& crash = world.Get<CrashState>(player);
        hud.crashed = crash.crashed;
        hud.attempts = crash.attempts;
        if (!crash.status.empty())
        {
            hud.status = crash.status;
        }
    }
    if (world.Has<Aircraft>(player))
    {
        const Aircraft& aircraft = world.Get<Aircraft>(player);
        hud.speed = aircraft.speed;
        hud.throttle = aircraft.throttle;
        hud.boosting = aircraft.boosting;
    }
    if (world.Has<LocalTransform>(player))
    {
        const LocalTransform& local = world.Get<LocalTransform>(player);
        hud.altitude = local.position.y;
        hud.bankRadians = BankRadians(local.rotation);
    }
    return hud;
}

} // namespace mukki::flight
