#include "Scene/SceneComponents.h"

#include <glm/gtc/matrix_transform.hpp>

namespace mukki
{

glm::mat4 LocalTransform::ToMatrix() const
{
    glm::mat4 transform = glm::translate(glm::mat4{1.0f}, position);
    transform *= glm::mat4_cast(rotation);
    transform *= glm::mat4_cast(modelRotation);
    transform = glm::scale(transform, scale);
    return transform;
}

} // namespace mukki
