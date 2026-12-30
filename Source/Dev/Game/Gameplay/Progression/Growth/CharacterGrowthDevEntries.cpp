#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/CharacterGrowthComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct CharacterGrowthDevEntries
     * @brief `CharacterGrowthComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CharacterGrowthDevEntries final : DevEntryExtension<CharacterGrowthDevEntries, CharacterGrowthComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Growth.StatPoints", Tooltip = "Unspent stat points of the target" )
        int32 getStatPoints() const { return getTarget().getState()._statPoints; }
    };
} // namespace sw

#include "CharacterGrowthDevEntries.cpp.gen.inl"
