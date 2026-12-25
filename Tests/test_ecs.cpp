#include "ECS/Entity.h"

#include <gtest/gtest.h>

#include <type_traits>

namespace
{

TEST(EcsEntity, DefaultHandleIsInvalid)
{
    const mukki::Entity entity{};
    EXPECT_FALSE(mukki::IsValid(entity));
    EXPECT_EQ(entity, mukki::kInvalidEntity);
}

TEST(EcsEntity, SlotAndGenerationBothParticipateInIdentity)
{
    const mukki::Entity first{1u, 1u};
    const mukki::Entity same{1u, 1u};
    const mukki::Entity otherSlot{2u, 1u};
    const mukki::Entity otherGeneration{1u, 2u};

    EXPECT_TRUE(mukki::IsValid(first));
    EXPECT_EQ(first, same);
    EXPECT_NE(first, otherSlot);
    EXPECT_NE(first, otherGeneration);
}

TEST(EcsEntity, HandleIsAnEightByteTriviallyCopyableValue)
{
    EXPECT_EQ(sizeof(mukki::Entity), 8u);
    EXPECT_TRUE(std::is_trivially_copyable_v<mukki::Entity>);
}

} // namespace
