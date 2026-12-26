#include "ECS/Component.h"

namespace mukki
{

const ComponentTypeInfo* ComponentRegistry::Find(ComponentId id) const
{
    const auto it = m_types.find(id);
    return it == m_types.end() ? nullptr : &it->second;
}

bool ComponentRegistry::IsRegistered(ComponentId id) const
{
    return m_types.find(id) != m_types.end();
}

} // namespace mukki
