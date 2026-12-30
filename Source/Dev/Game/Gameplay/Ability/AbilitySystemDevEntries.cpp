#include "pch.h"

#include "Core/String/Name/DeclaredNameRegistry.h"
#include "Core/String/Name/TagRegistry.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct AbilitySystemDevEntries
     * @brief `AbilitySystemComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct AbilitySystemDevEntries final : DevEntryExtension<AbilitySystemDevEntries, AbilitySystemComponent>
    {
        REFLECT_BODY();

        /** @brief 태그 @p tag(하위 태그 포함)를 가졌는지입니다. 태그 표에 선언되지 않은 이름이면 값이 없다. */
        FUNCTION( Watch = "Ability.HasTag", Tooltip = "1 when the target's ability system owns the tag named key (child tags count)" )
        optional<bool> findOwnsTag( string_view tag ) const
        {
            const optional<TagID> tagID = TagRegistry::find( tag );
            if ( tagID.has_value() == false )
                return nullopt; // 태그 표에 없는 이름이다 — 없는 태그를 "안 가짐" 으로 답하면 철자 실수가 통과한다
            return getTarget().getOwnedTagCounts().hasMatchingTag( *tagID );
        }
        /** @brief 어빌리티 @p abilityID 의 레벨입니다. 가지지 않았으면 0 입니다. */
        FUNCTION( Watch = "Ability.Level", Tooltip = "Level of the granted ability whose id is key on the target (0 when not granted)" )
        int32 findAbilityLevel( const hashed_string& abilityID ) const
        {
            const auto* const pSpec = getTarget().abilities().find( getTarget().abilities().findHandle( abilityID ) );
            return pSpec != nullptr ? pSpec->_level : 0;
        }
    };
} // namespace sw

#include "AbilitySystemDevEntries.cpp.gen.inl"
