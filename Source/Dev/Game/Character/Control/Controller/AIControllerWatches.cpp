/**
 * @file AIControllerWatches.cpp
 * @brief AI 조종자의 자동화 감시 값 `AI.Blackboard`(key) 입니다. `AI.State` · `AI.MoveStatus` 는 `AIControllerComponent` 의 `FUNCTION( Watch )` 다.
 * @details 반사 감시 값은 인자를 받지 않아서 키를 받는 이 값은 질의 감시 값으로 둔다.
 */
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Navigation/INavMover.h"
#include "Engine/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Character/AI/Blackboard.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 감시 값 `AI.Blackboard` 입니다. 키 `key` 의 수치(실수 · 정수 · 참거짓은 0/1 · 오브젝트는 0/1)이고, 벡터는 길이입니다. 없는 키는 값이 없습니다. */
        [[nodiscard]] bool tryGetAIBlackboard( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            const AIControllerComponent* pAI = query.findTargetComponent<AIControllerComponent>( "AI controller", outValue );
            if ( pAI == nullptr )
                return false;
            const BlackboardValue* pValue = pAI->getBlackboard().findValue( hashed_string( query._key ) );
            if ( pValue == nullptr || pValue->_type == BlackboardValueKind::None )
            {
                fixed_string<constant::buffer::kMax128> text;
                text.assignFormatTruncated( "blackboard key '%#' is not set", query._key );
                outValue.setText( text.view() );
                return false;
            }
            outValue.setNumber( pValue->_type == BlackboardValueKind::Vector ? static_cast<float64>( pValue->_vector.getLength() ) : static_cast<float64>( pValue->computeNumeric() ) );
            return true;
        }
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( aiBlackboard, "AI.Blackboard", "Numeric value of blackboard key on the AI controller on target (vector: length)", &tryGetAIBlackboard, true, true, Simulation );
} // namespace sw
