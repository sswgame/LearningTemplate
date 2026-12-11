/**
 * @file AbilityWatches.cpp
 * @brief 어빌리티 감시 값 — 대상의 속성(current), 태그(효과가 준 것 포함), 이펙트 스택 수. 값 시나리오가 판정한다(지역 효과의 가라앉음 깊이 · 체력 · 화상 · 버프).
 * @details 읽기만 한다. 속성이 없는 대상은 실패 줄에 까닭을 싣는다(0 을 지어내지 않는다).
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

namespace sw
{
    namespace
    {
        struct AbilityWatchesInternal
        {
            /** @brief 대상의 어빌리티 컴포넌트입니다. 없으면 까닭을 적고 nullptr 입니다. */
            static const AbilitySystemComponent* findAbility( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return query.findTargetComponent<AbilitySystemComponent>( "AbilitySystemComponent", outValue );
            }

            /** @brief 감시 값 `Ability.Attribute` 입니다. 대상 속성(key)의 current 값입니다. */
            [[nodiscard]] static bool tryGetAttribute( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const AbilitySystemComponent* pAbility = findAbility( query, outValue );
                if ( pAbility == nullptr )
                    return false;
                const optional<float32> value = pAbility->getAttributeValue( hashed_string( query._key ) );
                if ( value.has_value() == false )
                {
                    fixed_string<constant::buffer::kMax256> text;
                    text.assignFormatTruncated( "the target has no attribute '%#'", query._key );
                    outValue.setText( text.view() );
                    return false;
                }
                outValue.setNumber( static_cast<float64>( *value ) );
                return true;
            }

            /** @brief 감시 값 `Ability.HasTag` 입니다. 대상이 태그(key, 하위 태그 포함)를 가졌으면 1, 아니면 0 입니다. */
            [[nodiscard]] static bool tryGetHasTag( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const AbilitySystemComponent* pAbility = findAbility( query, outValue );
                if ( pAbility == nullptr )
                    return false;
                const optional<TagID> tag = TagRegistry::find( query._key );
                if ( tag.has_value() == false )
                {
                    fixed_string<constant::buffer::kMax256> text;
                    text.assignFormatTruncated( "tag '%#' is not declared in the tag table", query._key );
                    outValue.setText( text.view() );
                    return false;
                }
                outValue.setNumber( pAbility->getOwnedTagCounts().hasMatchingTag( *tag ) ? 1.0 : 0.0 );
                return true;
            }

            /** @brief 감시 값 `Ability.StackCount` 입니다. 대상에 걸린 이펙트(key = 정의 id)의 스택 수이고, 걸려 있지 않으면 0 입니다. */
            [[nodiscard]] static bool tryGetStackCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const AbilitySystemComponent* pAbility = findAbility( query, outValue );
                if ( pAbility == nullptr )
                    return false;
                const ActiveEffectHandle handle = pAbility->findActiveEffectByID( hashed_string( query._key ) );
                outValue.setNumber( handle.isValid() ? static_cast<float64>( pAbility->getActiveEffectStackCount( handle ) ) : 0.0 );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( abilityAttribute, "Ability.Attribute", "Current value of the target's ability attribute (key = attribute name)", &AbilityWatchesInternal::tryGetAttribute, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( abilityHasTag, "Ability.HasTag", "1 when the target owns the tag (key, child tags match), else 0", &AbilityWatchesInternal::tryGetHasTag, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( abilityStackCount, "Ability.StackCount", "Stacks of the active effect (key = effect id) on the target; 0 when it is not applied", &AbilityWatchesInternal::tryGetStackCount,
                               true, true, Simulation );
} // namespace sw
