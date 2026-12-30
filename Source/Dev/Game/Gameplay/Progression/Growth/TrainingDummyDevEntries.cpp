#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/CharacterGrowthComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/TrainingComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct TrainingDummyDevEntries
     * @brief `TrainingDummyComponent` 의 개발 명령 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct TrainingDummyDevEntries final : DevEntryExtension<TrainingDummyDevEntries, TrainingDummyComponent>
    {
        REFLECT_BODY();

        /** @brief 개발 명령 `dummy.strike <object> <amount>` — 체력 어트리뷰트를 깎아 한 대 때립니다. */
        FUNCTION( DevCommand = "dummy.strike", Tooltip = "Strike the dummy once for the given damage" )
        bool strike( float32 amount )
        {
            AbilitySystemComponent* const pAbility = getTarget().getOwner().getComponent<AbilitySystemComponent>();
            if ( pAbility == nullptr || amount <= 0.0f )
                return false;
            const optional<float32> health = pAbility->attributes().findBaseValue( pAbility->getHealthAttribute() );
            return health.has_value() && pAbility->setAttributeBaseValue( pAbility->getHealthAttribute(), *health - amount );
        }
    };
} // namespace sw

#include "TrainingDummyDevEntries.cpp.gen.inl"
