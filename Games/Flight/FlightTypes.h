#pragma once

#include <algorithm>
#include <cmath>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

namespace mukki::flight
{

// Arcade flight input. Pitch/roll/yaw are stick deflections in [-1, 1]; throttle is the per second
// change of the throttle lever (the lever itself lives in Aircraft).
struct FlightInput
{
    float pitch = 0.0f;    // +1 nose up
    float roll = 0.0f;     // +1 roll right
    float yaw = 0.0f;      // +1 yaw right (rudder)
    float throttle = 0.0f; // +1 open, -1 close (per second)
    bool boost = false;
};

struct FlightSettings
{
    float minSpeed = 60.0f;              // m/s at throttle 0
    float maxSpeed = 280.0f;             // m/s at throttle 1
    float boostMultiplier = 1.5f;        // afterburner target speed multiplier
    float throttleRate = 0.8f;           // throttle lever units per second
    float acceleration = 60.0f;          // m/s^2 toward the target speed
    float pitchRate = 1.35f;             // rad/s at full stick and full control authority
    float rollRate = 2.6f;               // rad/s
    float yawRate = 0.7f;                // rad/s
    float autoLevelGain = 0.5f;          // roll correction per second at full bank
    float turnCoupling = 1.0f;           // bank -> coordinated turn scale
    float gravityPitchCoupling = 7.0f;   // m/s^2 climb/descent speed change at full pitch
    float minAuthority = 0.25f;          // control authority at zero speed
    float referenceSpeed = 90.0f;        // speed at which authority reaches 1
};

inline constexpr glm::vec3 kLocalForward{0.0f, 0.0f, -1.0f};
inline constexpr glm::vec3 kLocalUp{0.0f, 1.0f, 0.0f};
inline constexpr glm::vec3 kLocalRight{1.0f, 0.0f, 0.0f};

// Distance along the aircraft's forward axis used as the gun-aim convergence point for both the
// chase camera's look direction and the projected aiming reticle.
inline constexpr float kGunAimDistanceMeters = 1500.0f;

[[nodiscard]] inline glm::vec3 Forward(const glm::quat& orientation)
{
    return orientation * kLocalForward;
}

[[nodiscard]] inline glm::vec3 Up(const glm::quat& orientation)
{
    return orientation * kLocalUp;
}

[[nodiscard]] inline glm::vec3 Right(const glm::quat& orientation)
{
    return orientation * kLocalRight;
}

[[nodiscard]] inline float BankRadians(const glm::quat& orientation)
{
    // Positive when rolled right (the right wing drops below the horizon).
    return std::asin(std::clamp(-Right(orientation).y, -1.0f, 1.0f));
}

} // namespace mukki::flight
