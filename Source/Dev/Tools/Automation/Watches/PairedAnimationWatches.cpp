/**
 * @file PairedAnimationWatches.cpp
 * @brief 짝 애니메이션의 자동화 감시 값입니다. 감시 값 레지스트리(`Engine/Automation/Watch`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Character/PairedAnimation/PairedAnimationComponent.h"
#include "Engine/Object/GameObject/GameObject.h"

namespace sw
{
    namespace
    {
        /** @brief 감시 값 `PairedAnimation.SessionState` — 대상 오브젝트의 `PairedAnimationComponent` 가 마지막으로 시작한 세션의 상태(0 Idle · 1 Playing · 2 Finished · 3 Aborted). */
        [[nodiscard]] bool tryGetPairedSessionState( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            const PairedAnimationComponent* pComponent = query.findTargetComponent<PairedAnimationComponent>( "PairedAnimationComponent", outValue );
            if ( pComponent == nullptr )
                return false;
            outValue.setEnum( pComponent->getSessionState() );
            return true;
        }
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( pairedSessionState, "PairedAnimation.SessionState",
                               "PairedAnimationSessionState name of the last session the target's PairedAnimationComponent started",
                               &tryGetPairedSessionState, true, false, Simulation );
} // namespace sw
