#include "Renderer/Deferred/Frustum.h"

#include <glm/gtc/matrix_transform.hpp>

#include <gtest/gtest.h>

namespace mukki
{
namespace
{

constexpr float kAspect = 16.0f / 9.0f;
constexpr float kNearPlane = 0.1f;
constexpr float kFarPlane = 100.0f;

glm::mat4 MakeViewProjection(const glm::vec3& eye, const glm::vec3& target)
{
    const glm::mat4 view = glm::lookAt(eye, target, glm::vec3{0.0f, 1.0f, 0.0f});
    const glm::mat4 projection =
        glm::perspective(glm::radians(60.0f), kAspect, kNearPlane, kFarPlane);
    return projection * view;
}

} // namespace

TEST(Frustum, KeepsPointsInsideTheViewVolume)
{
    const Frustum frustum = ExtractFrustum(MakeViewProjection(
        glm::vec3{0.0f, 0.0f, 0.0f},
        glm::vec3{0.0f, 0.0f, -1.0f}));

    EXPECT_TRUE(FrustumIntersectsSphere(frustum, glm::vec3{0.0f, 0.0f, -10.0f}, 0.0f));
    EXPECT_TRUE(FrustumIntersectsSphere(frustum, glm::vec3{1.0f, 0.5f, -2.0f}, 0.0f));
}

TEST(Frustum, RejectsPointsBehindTheCameraOrBeyondTheFarPlane)
{
    const Frustum frustum = ExtractFrustum(MakeViewProjection(
        glm::vec3{0.0f, 0.0f, 0.0f},
        glm::vec3{0.0f, 0.0f, -1.0f}));

    EXPECT_FALSE(FrustumIntersectsSphere(frustum, glm::vec3{0.0f, 0.0f, 5.0f}, 0.0f));
    EXPECT_FALSE(FrustumIntersectsSphere(frustum, glm::vec3{0.0f, 0.0f, -(kFarPlane + 10.0f)}, 0.0f));
    EXPECT_FALSE(FrustumIntersectsSphere(frustum, glm::vec3{0.0f, 0.0f, -0.01f}, 0.0f));
}

TEST(Frustum, RejectsPointsOutsideTheSidePlanes)
{
    const Frustum frustum = ExtractFrustum(MakeViewProjection(
        glm::vec3{0.0f, 0.0f, 0.0f},
        glm::vec3{0.0f, 0.0f, -1.0f}));

    // At z = -1 the 60 degree vertical FOV spans +/-0.577 and the horizontal one +/-1.026, so a
    // point 20 units to the side is clearly outside.
    EXPECT_FALSE(FrustumIntersectsSphere(frustum, glm::vec3{20.0f, 0.0f, -1.0f}, 0.0f));
    EXPECT_FALSE(FrustumIntersectsSphere(frustum, glm::vec3{0.0f, 20.0f, -1.0f}, 0.0f));
}

TEST(Frustum, SphereStraddlingAPlaneStillIntersects)
{
    const Frustum frustum = ExtractFrustum(MakeViewProjection(
        glm::vec3{0.0f, 0.0f, 0.0f},
        glm::vec3{0.0f, 0.0f, -1.0f}));

    const glm::vec3 outside{100.0f, 0.0f, -1.0f};
    EXPECT_FALSE(FrustumIntersectsSphere(frustum, outside, 0.0f));
    EXPECT_TRUE(FrustumIntersectsSphere(frustum, outside, 200.0f));

    // A sphere behind the camera touches the view volume once it reaches the near plane.
    EXPECT_FALSE(FrustumIntersectsSphere(frustum, glm::vec3{0.0f, 0.0f, 5.0f}, 4.0f));
    EXPECT_TRUE(FrustumIntersectsSphere(frustum, glm::vec3{0.0f, 0.0f, 5.0f}, 6.0f));
}

TEST(Frustum, HandlesTranslatedViews)
{
    const glm::vec3 eye{100.0f, 25.0f, 50.0f};
    const glm::vec3 target = eye + glm::vec3{0.0f, 0.0f, -1.0f};
    const Frustum frustum = ExtractFrustum(MakeViewProjection(eye, target));

    EXPECT_TRUE(FrustumIntersectsSphere(frustum, eye + glm::vec3{0.0f, 0.0f, -10.0f}, 1.0f));
    EXPECT_FALSE(FrustumIntersectsSphere(frustum, eye + glm::vec3{0.0f, 0.0f, 10.0f}, 1.0f));
    EXPECT_FALSE(FrustumIntersectsSphere(frustum, glm::vec3{0.0f, 0.0f, -10.0f}, 1.0f));
}

} // namespace mukki
