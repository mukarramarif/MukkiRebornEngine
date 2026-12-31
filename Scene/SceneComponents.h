#pragma once

#include <cstdint>
#include <string>

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include "ECS/Component.h"
#include "Renderer/Lighting/Light.h"
#include "Scene/SceneDescription.h"

namespace mukki
{

// Engine components shared by scene loading, gameplay, physics and render extraction.

struct NameComponent
{
    std::string name{};
};

struct LocalTransform
{
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
    // Extra local model alignment rotation (inside the object rotation, before scale).
    glm::quat modelRotation{1.0f, 0.0f, 0.0f, 0.0f};

    [[nodiscard]] glm::mat4 ToMatrix() const;
};

struct WorldTransform
{
    glm::mat4 matrix{1.0f};
};

struct MeshRenderer
{
    std::string modelPath{}; // resolved path used by the renderer for model loading
    bool visible = true;
};

struct LightComponent
{
    Light light{};
};

struct GiProbeComponent
{
    glm::vec3 position{0.0f};
    float radius = 0.5f;
    bool enabled = true;
};

// Authored rigid-body parameters plus a runtime-only Box3D body handle managed by PhysicsSystem.
struct RigidBody
{
    ScenePhysicsBody body = ScenePhysicsBody::None;
    float density = 1000.0f;
    float friction = 0.5f;
    float restitution = 0.0f;
    std::uint32_t bodyHandle = 0;
};

struct Collider
{
    ScenePhysicsShape shape = ScenePhysicsShape::Box;
    glm::vec3 halfExtents{0.0f}; // zero = fit from model bounds
    float radius = 0.0f;         // zero = fit from model bounds
    float height = 0.0f;         // zero = fit from model bounds
    glm::vec3 offset{0.0f};
};

// Stable id used by the render extraction bridge to associate ECS entities with renderer instances.
struct RenderObjectId
{
    std::uint64_t value = 0;
};

// Short-lived tracer segment emitted by gameplay (projectiles) and forwarded to the render snapshot.
struct TracerLine
{
    glm::vec3 from{0.0f};
    glm::vec3 to{0.0f};
    glm::vec4 color{1.0f, 0.75f, 0.25f, 1.0f};
};

#define MRE_ENGINE_COMPONENT_TRAITS(Type, Name) \
    template <> \
    struct ComponentTraits<Type> \
    { \
        static constexpr std::string_view kName = Name; \
    }

MRE_ENGINE_COMPONENT_TRAITS(NameComponent, "Engine.Name");
MRE_ENGINE_COMPONENT_TRAITS(LocalTransform, "Engine.LocalTransform");
MRE_ENGINE_COMPONENT_TRAITS(WorldTransform, "Engine.WorldTransform");
MRE_ENGINE_COMPONENT_TRAITS(MeshRenderer, "Engine.MeshRenderer");
MRE_ENGINE_COMPONENT_TRAITS(LightComponent, "Engine.Light");
MRE_ENGINE_COMPONENT_TRAITS(GiProbeComponent, "Engine.GiProbe");
MRE_ENGINE_COMPONENT_TRAITS(RigidBody, "Engine.RigidBody");
MRE_ENGINE_COMPONENT_TRAITS(Collider, "Engine.Collider");
MRE_ENGINE_COMPONENT_TRAITS(RenderObjectId, "Engine.RenderObjectId");
MRE_ENGINE_COMPONENT_TRAITS(TracerLine, "Engine.TracerLine");

#undef MRE_ENGINE_COMPONENT_TRAITS

} // namespace mukki
