/**
 * @file SmartObjectWatches.cpp
 * @brief 스마트 오브젝트 슬롯의 자동화 감시 값 `SmartObject.SlotOf` 입니다. 빈 슬롯 수 `SmartObject.FreeSlots` 는 `SmartObjectComponent` 의 `FUNCTION( Watch )` 다.
 * @details 차지한 쪽 오브젝트 이름을 key 로 받는다. 반사 감시 값도 key 하나는 받지만 글을 그대로 넘기므로, 옮기면 런타임 컴포넌트가 이름으로 오브젝트를 찾는 개발 전용 함수를 지녀야 해서 여기 남는다.
 */
#include "pch.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/SmartObjectComponent.h"

namespace sw
{
    namespace
    {
        struct SmartObjectWatchesInternal
        {
            /** @brief 감시 값 `SmartObject.SlotOf` — 대상에서 `key` 이름의 오브젝트가 차지한 슬롯 번호입니다. 차지하지 않았으면 `none` 입니다. */
            [[nodiscard]] static bool tryGetSlotOf( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SmartObjectComponent* pSmart = query.findTargetComponent<SmartObjectComponent>( "smart object", outValue );
                if ( pSmart == nullptr )
                    return false;
                const AutomationWatchQuery claimantQuery = AutomationWatchQuery::make( query._pManager, query._key, string_view{} );
                const GameObject*          pClaimant     = claimantQuery.findTargetObject( outValue );
                if ( pClaimant == nullptr )
                    return false;
                const optional<int32> slot = pSmart->findSlotOf( *pClaimant );
                if ( slot.has_value() )
                    outValue.setNumber( static_cast<float64>( *slot ) );
                else
                    outValue.setText( "none" );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( smartObjectSlotOf, "SmartObject.SlotOf", "Slot of the target's smart object held by the object named key; none without one", &SmartObjectWatchesInternal::tryGetSlotOf, true, true, Simulation );
} // namespace sw
