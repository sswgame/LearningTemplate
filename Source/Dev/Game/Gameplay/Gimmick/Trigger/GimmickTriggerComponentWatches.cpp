/**
 * @file GimmickTriggerComponentWatches.cpp
 * @brief `GimmickTriggerComponent` 의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectEvents.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Physics/Component/RigidBody2DComponent.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"

namespace sw
{
    namespace
    {
        struct GimmickTriggerWatchesDevInternal
        {
            /** @brief 감시 값 `Gimmick.OccupantWeight` 입니다. 대상 트리거에 겹친 것들의 무게 합(kg — `TriggerWeightOverrideComponent`, 강체 질량, 기본 무게 순)입니다. 눌림판이 읽는 값과 같다. */
            [[nodiscard]] static bool tryGetOccupantWeight( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const GimmickTriggerComponent* pTrigger = query.findTargetComponent<GimmickTriggerComponent>( "gimmick trigger", outValue );
                if ( pTrigger == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pTrigger->computeOccupantWeight() ) );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( gimmickOccupantWeight, "Gimmick.OccupantWeight", "Weight of what overlaps the target's gimmick trigger (kg, the pressure plate's reading)",
                               &GimmickTriggerWatchesDevInternal::tryGetOccupantWeight, true, false, Simulation );
} // namespace sw
