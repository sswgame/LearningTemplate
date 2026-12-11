/**
 * @file InteractableWatches.cpp
 * @brief 상호작용 대상이 쥔 정의 객체의 주소를 내는 자동화 감시 값 `Interaction.HeldDefinition` 입니다. 같은 경로를 쥔 둘이 한 벌을 나누는지 본다.
 * @details 캐시에서 표를 찾지 않고 쓰는 쪽이 쥔 객체를 읽는다 — 캐시를 새로 읽는 감시는 다시 읽기가 쥔 쪽에 닿지 않아도 새 값을 보여 거짓 통과가 된다
 *          (시나리오 `editor/catalogshared` · `editor/catalogcascade`). 주소를 수로 내는 것은 개발 전용 계산이라 런타임 반사 함수로 옮기지 않는다.
 *          사거리 `Interaction.HeldMaxDistance` 는 `InteractableComponent`, 하는 쪽의 감시 값은 `InteractorComponent` 의 `FUNCTION( Watch )` 다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionCatalog.h"

namespace sw
{
    namespace
    {
        /** @brief 감시 값 `Interaction.HeldDefinition` — 대상(target = 오브젝트 이름)의 상호작용 대상이 쥔 정의 객체의 주소입니다. 같은 경로를 쥔 둘이 같은 값이면 한 벌을 나눈다(사본이면 다르다). */
        [[nodiscard]] bool tryGetHeldDefinition( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            const InteractableComponent* pInteractable = query.findTargetComponent<InteractableComponent>( "interactable", outValue );
            if ( pInteractable == nullptr )
                return false;
            const InteractionDef* pDef = pInteractable->getDefinition();
            if ( pDef == nullptr )
            {
                outValue.setText( "the interactable holds no definition" );
                return false;
            }
            // 사용자 공간 주소는 48 비트 안이라 배정밀도 수에 그대로 든다 — 같고 다름만 본다.
            outValue.setNumber( static_cast<float64>( reinterpret_cast<uintptr_t>( pDef ) ) );
            return true;
        }
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( interactionHeldDefinition, "Interaction.HeldDefinition", "Address of the interaction definition the interactable on target holds (equal on two holders = one shared copy)",
                               &tryGetHeldDefinition, true, false, Simulation );
} // namespace sw
