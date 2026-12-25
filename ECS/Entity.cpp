#include "ECS/Entity.h"

namespace mukki
{

bool IsValid(Entity entity) noexcept
{
    return entity.generation != 0;
}

} // namespace mukki
