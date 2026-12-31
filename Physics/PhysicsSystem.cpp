#include "Physics/PhysicsSystem.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <unordered_set>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

#include "Assets/ModelAssetInfo.h"
#include "ECS/CommandBuffer.h"
#include "ECS/World.h"

namespace mukki
{

PhysicsSystem::PhysicsSystem() = default;

PhysicsSystem::~PhysicsSystem()
{
    Shutdown();
}

bool PhysicsSystem::Init(const PhysicsSettings& settings)
{
    return m_physics.Init(settings);
}

void PhysicsSystem::Shutdown()
{
    m_ownedHandles.clear();
    m_physics.Shutdown();
}

bool PhysicsSystem::IsInitialized() const
{
    return m_physics.IsInitialized();
}

void PhysicsSystem::Describe(SystemDesc& desc)
{
    desc.phase = SystemPhase::Update;
    desc.Reads<Collider>();
    desc.Reads<MeshRenderer>();
    desc.Writes<RigidBody>();
    desc.Writes<LocalTransform>();
    desc.Writes<WorldTransform>();
    desc.WritesResource("PhysicsWorld");
}

void PhysicsSystem::OnRegister(World& world)
{
    m_query.Bind(world);
}

void PhysicsSystem::Execute(FrameContext& frame)
{
    if (!m_physics.IsInitialized())
    {
        return;
    }

    std::unordered_set<std::uint32_t> seenHandles{};

    for (auto chunk : m_query.Each(frame.world))
    {
        const auto colliders = chunk.Read<Collider>();
        const auto renderers = chunk.Read<MeshRenderer>();
        auto bodies = chunk.Write<RigidBody>();
        auto locals = chunk.Write<LocalTransform>();

        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            RigidBody& body = bodies[i];
            if (body.body == ScenePhysicsBody::None)
            {
                if (body.bodyHandle != 0)
                {
                    m_physics.DestroyBody(body.bodyHandle);
                    body.bodyHandle = 0;
                }
                continue;
            }
            if (body.bodyHandle != 0)
            {
                seenHandles.insert(body.bodyHandle);
                continue;
            }

            const Collider& collider = colliders[i];
            BodyDesc desc{};
            desc.type = body.body == ScenePhysicsBody::Dynamic ? BodyType::Dynamic : BodyType::Static;
            desc.position = locals[i].position;
            desc.rotation = glm::normalize(locals[i].rotation);
            desc.collider.density = body.density;
            desc.collider.friction = body.friction;
            desc.collider.restitution = body.restitution;

            glm::vec3 fittedCenter{0.0f};
            glm::vec3 fittedHalfExtents{0.5f, 0.5f, 0.5f};
            bool haveFittedBounds = false;
            if (m_assetInfo != nullptr && !renderers[i].modelPath.empty())
            {
                haveFittedBounds =
                    m_assetInfo->GetFittedBounds(renderers[i].modelPath, fittedCenter, fittedHalfExtents);
            }
            if (!haveFittedBounds)
            {
                fittedHalfExtents = glm::max(fittedHalfExtents, glm::vec3{0.01f});
            }

            const bool authoredExtents = collider.halfExtents.x > 0.0f && collider.halfExtents.y > 0.0f &&
                                         collider.halfExtents.z > 0.0f;
            glm::vec3 fitOffset = collider.offset;
            if (!authoredExtents && haveFittedBounds)
            {
                fitOffset += glm::inverse(desc.rotation) * (fittedCenter - locals[i].position);
            }

            switch (collider.shape)
            {
            case ScenePhysicsShape::Box:
                desc.collider.shape = ColliderShapeType::Box;
                desc.collider.halfExtents = authoredExtents ? collider.halfExtents : fittedHalfExtents;
                desc.collider.offset = fitOffset;
                break;
            case ScenePhysicsShape::Sphere:
                desc.collider.shape = ColliderShapeType::Sphere;
                desc.collider.radius = collider.radius > 0.0f
                                           ? collider.radius
                                           : std::max(fittedHalfExtents.x, std::max(fittedHalfExtents.y, fittedHalfExtents.z));
                desc.collider.offset = fitOffset;
                break;
            case ScenePhysicsShape::Capsule:
                desc.collider.shape = ColliderShapeType::Capsule;
                desc.collider.radius =
                    collider.radius > 0.0f ? collider.radius : std::max(fittedHalfExtents.x, fittedHalfExtents.z);
                desc.collider.height = collider.height > 0.0f
                                           ? collider.height
                                           : std::max(fittedHalfExtents.y * 2.0f, desc.collider.radius * 2.0f + 0.05f);
                desc.collider.offset = fitOffset;
                break;
            }

            const std::uint32_t handle = m_physics.CreateBody(desc);
            if (handle == 0)
            {
                MRE_ASSERT(false, "PhysicsSystem failed to create a rigid body");
                continue;
            }
            body.bodyHandle = handle;
            seenHandles.insert(handle);
        }
    }

    for (auto it = m_ownedHandles.begin(); it != m_ownedHandles.end();)
    {
        if (seenHandles.find(*it) == seenHandles.end())
        {
            m_physics.DestroyBody(*it);
            it = m_ownedHandles.erase(it);
        }
        else
        {
            ++it;
        }
    }
    m_ownedHandles.insert(seenHandles.begin(), seenHandles.end());

    // Preserve the existing single-call PhysicsWorld accumulator: step once per frame, then sync.
    m_physics.Step(frame.deltaTime);

    for (auto chunk : m_query.Each(frame.world))
    {
        auto bodies = chunk.Write<RigidBody>();
        auto locals = chunk.Write<LocalTransform>();
        auto worlds = chunk.Write<WorldTransform>();
        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            if (bodies[i].body == ScenePhysicsBody::Dynamic && bodies[i].bodyHandle != 0)
            {
                glm::vec3 position{0.0f};
                glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
                if (m_physics.GetBodyTransform(bodies[i].bodyHandle, position, rotation))
                {
                    locals[i].position = position;
                    locals[i].rotation = glm::normalize(rotation);
                }
            }
            worlds[i].matrix = locals[i].ToMatrix();
        }
    }
}

} // namespace mukki
