#pragma once

#include <string>

#include "ECS/Entity.h"

namespace mukki
{

class World;

namespace flight
{

// Minimal HUD/readout data derived from the player's ECS components. The host renders this with its
// own UI; the game module does not depend on ImGui or any renderer backend.
struct FlightHudData
{
    bool hasPlayer = false;
    bool gameOver = false;
    bool crashed = false;
    bool boosting = false;
    float health = 0.0f;
    float maxHealth = 0.0f;
    int score = 0;
    int wave = 1;
    int enemiesRemaining = 0;
    int attempts = 0;
    float speed = 0.0f;
    float throttle = 0.0f;
    float altitude = 0.0f;
    float bankRadians = 0.0f;
    std::string status{};
};

[[nodiscard]] FlightHudData ReadFlightHud(const World& world, Entity player);

} // namespace flight
} // namespace mukki
