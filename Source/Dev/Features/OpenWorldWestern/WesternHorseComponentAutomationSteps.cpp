/**
 * @file WesternHorseComponentAutomationSteps.cpp
 * @brief `WesternHorseComponent` 의 시나리오 단계입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다. 감시 값은 컴포넌트의 `FUNCTION( Watch )` 다.
 */
#include "pch.h"

#include "Core/String/fixed_string.h"

#include "Dev/Engine/Automation/AutomationScenario.h"
#include "Dev/Engine/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Automation/IAutomationStepContext.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternGameModeComponent.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternHorseComponent.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternHorseMountComponent.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"

namespace sw
{
    namespace
    {
        struct WesternHorseComponentAutomationStepsInternal
        {
            static expected<void> validateFeedHorse( const AutomationStep& step ) { return step.validateRequiredAttributes( { "horse", "food" }, { "horse", "food" } ); }

            static bool runFeedHorse( IAutomationStepContext& context, const AutomationStep& step )
            {
                const string&               horseName = *step.findAttribute( "horse" );
                const string&               foodID    = *step.findAttribute( "food" );
                const expected<GameObject*> found     = AutomationTarget::find( context.findActiveObjectManager(), horseName );
                WesternHorseComponent*      pHorse    = found.has_value() ? ( *found )->getComponent<WesternHorseComponent>() : nullptr;
                if ( found.has_value() == false )
                {
                    context.recordFailure( step, AutomationTarget::describe( found.error() ) );
                }
                else if ( pHorse == nullptr )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    message.assignFormatTruncated( "object '%#' has no Western Horse", horseName );
                    context.recordFailure( step, message.view() );
                }
                else if ( pHorse->feed( hashed_string{ foodID.c_str() } ) == false )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    message.assignFormatTruncated( "'%#' did not take '%#' (horse not opened or food not in the western catalog)", horseName, foodID );
                    context.recordFailure( step, message.view() );
                }
                return true;
            }
        };
    } // namespace

    // 키트 단계도 엔진 단계와 같은 레지스트리에 제 .cpp 가 올린다(언리얼 Functional Test 의 게임 쪽 액션과 같은 자리). 씬 틱 뒤에 돈다 — 다음 틱의 탈것이 회복한 스태미나를 본다.
    SW_AUTOMATION_STEP( westernFeedHorse, "FeedHorse", &WesternHorseComponentAutomationStepsInternal::runFeedHorse, &WesternHorseComponentAutomationStepsInternal::validateFeedHorse, AutomationStepDesc{}, Simulation );
} // namespace sw
