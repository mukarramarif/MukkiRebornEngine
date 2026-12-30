#include "Core/Game/GameModule.h"

#include <algorithm>
#include <utility>

#include "Utilities/Assert.h"

namespace mukki
{

namespace
{

const GameInputActionState* FindActionState(const GameInputSnapshot& input, std::string_view action)
{
    for (std::size_t index = 0; index < input.actionNames.size() && index < input.actionStates.size(); ++index)
    {
        if (input.actionNames[index] == action)
        {
            return &input.actionStates[index];
        }
    }
    return nullptr;
}

} // namespace

bool GameInputSnapshot::IsActionDown(std::string_view action) const
{
    const GameInputActionState* state = FindActionState(*this, action);
    return state != nullptr && state->down;
}

bool GameInputSnapshot::IsActionPressed(std::string_view action) const
{
    const GameInputActionState* state = FindActionState(*this, action);
    return state != nullptr && state->pressed;
}

float GameInputSnapshot::GetAxis(std::string_view negativeAction, std::string_view positiveAction) const
{
    return (IsActionDown(positiveAction) ? 1.0f : 0.0f) - (IsActionDown(negativeAction) ? 1.0f : 0.0f);
}

GameRegistry::GameRegistry(SceneComponentRegistry& sceneComponents)
    : m_sceneComponents(&sceneComponents)
{
}

void GameRegistry::RegisterSystemFactory(std::string name, GameSystemFactory factory)
{
    MRE_ASSERT(!name.empty(), "GameRegistry::RegisterSystemFactory requires a name");
    MRE_ASSERT(factory != nullptr, "GameRegistry::RegisterSystemFactory requires a factory");
    if (name.empty() || factory == nullptr)
    {
        return;
    }
    m_systems.push_back(GameSystemDescriptor{std::move(name), factory});
}

void GameRegistry::AddInputBinding(std::string action, GameKey key, bool mouse)
{
    MRE_ASSERT(!action.empty(), "GameRegistry::AddInputBinding requires an action name");
    if (action.empty())
    {
        return;
    }
    if (std::find(m_actionNames.begin(), m_actionNames.end(), action) == m_actionNames.end())
    {
        m_actionNames.push_back(action);
    }
    m_bindings.push_back(GameInputBinding{std::move(action), key, mouse});
}

void GameRegistry::AddInputBindings(std::string action, std::span<const GameInputBinding> bindings)
{
    for (const GameInputBinding& binding : bindings)
    {
        AddInputBinding(binding.action.empty() ? action : binding.action, binding.key, binding.mouse);
    }
}

} // namespace mukki
