#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/TimeAbilityComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct TimeAbilityDevEntries
     * @brief `TimeAbilityComponent` 의 감시 값입니다. 값은 그 형식의 공개 함수가 낸다.
     */
    REFLECT()
    struct TimeAbilityDevEntries final : DevEntryExtension<TimeAbilityDevEntries, TimeAbilityComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "TimeAbility.Mode", Tooltip = "Idle, Frozen or Rewinding" )
        string describeMode() const { return string{ EnumNameCache::getEnumName( getTarget().getMode() ) }; }
        FUNCTION( Watch = "TimeAbility.Charge", Tooltip = "Stored impulse magnitude while frozen (N s)" )
        float32 getChargeMagnitude() const { return getTarget().getChargeMagnitude(); }
    };
} // namespace sw

#include "TimeAbilityDevEntries.cpp.gen.inl"
