/**
 * @file GameplayAutomationSteps.cpp
 * @brief 자동화 시나리오의 영역을 넘는 게임 로직 단계입니다. 등록은 이 .cpp 의 정적 등록자가 한다(개발 전용 모듈 GameFrameworkDev 라 배포에는 없다).
 * @details - 게임 시간: `AdvanceGameTime`(minutes · hours · toHour) — 활성 씬의 판 상태(`GameStateComponent`) 시계를 감는다.
 *          - 빙의 · 탑승: 단계 `Mount` · `Dismount`(`VehicleSeatComponent`). 빙의 단계 `Possess` 는 조종 층(`ControlAutomationSteps`)에 있다.
 *          - 오브젝트 대상(`rider` · `vehicle`)은 `AutomationTarget` 규칙으로 고른다 — 같은 이름이 여럿이면 `Name[N]`.
 *          감시 값은 이 파일에 두지 않는다. 컴포넌트 · 서브시스템의 값은 그 헤더의 `FUNCTION( Watch )` 다(`Clock.*` · `Session.Money` 는 `GameStateComponent` · `WalletComponent`,
 *          `AI.*` 는 `AIControllerComponent`, `Pawn.Controller` 는 `PawnComponent`). 손 등록은 각 영역 폴더의 .cpp 에 있다: `Quest.Status`(`GameStateWatches.cpp`),
 *          `Schedule.*`(`ScheduleWatches.cpp`), `Pawn.Seat`(`VehicleWatches.cpp`). 이 파일에는 영역을 넘는 단계만 둔다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Automation/AutomationScenario.h"
#include "Dev/Engine/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Automation/IAutomationStepContext.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `AdvanceGameTime` 칸의 "적지 않음" 입니다 — `Min` 은 적힌 값만 보므로 음수 초기값이 곧 적지 않음입니다. */
    inline constexpr float32 kAdvanceGameTimeUnset = -1.0f;

    /**
     * @brief `AdvanceGameTime` 의 인자입니다. 셋 중 정확히 하나를 적습니다.
     * @details 감기는 한 해(366 일)까지다. `WorldClock::advanceGameSeconds` 는 시 경계마다 한 번 돌며 알림을 쌓으므로, 상한이 없으면 `hours="1e9"` 같은 오타가 한 단계 안에서 끝나지 않는다.
     */
    REFLECT()
    struct AdvanceGameTimeParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Max = 527040 )
        float32 _minutes{ kAdvanceGameTimeUnset };
        PROPERTY( Min = 0, Max = 8784 )
        float32 _hours{ kAdvanceGameTimeUnset };
        PROPERTY( Min = 0, Max = 24 )
        float32 _toHour{ kAdvanceGameTimeUnset };
    };

    /** @brief `Mount` 의 인자입니다. */
    REFLECT()
    struct MountStepParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _rider{};
        PROPERTY( Required )
        string _vehicle{};
    };

    /** @brief `Dismount` 의 인자입니다. */
    REFLECT()
    struct DismountStepParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _rider{};
    };

    namespace
    {
        struct GameplayAutomationStepsInternal
        {
            /** @brief `AdvanceGameTime` 은 `minutes` · `hours` · `toHour`(다음 그 시각, 0..24) 중 정확히 하나를 받습니다. */
            static expected<void> validateAdvanceGameTime( const AutomationStep& step )
            {
                const expected<AdvanceGameTimeParams> read = step.readProperties<AdvanceGameTimeParams>();
                if ( read.has_value() == false )
                    return unexpected( read.error() );
                const AdvanceGameTimeParams& params = *read;
                const uint32                 count  = ( params._minutes >= 0.0f ? 1u : 0u ) + ( params._hours >= 0.0f ? 1u : 0u ) + ( params._toHour >= 0.0f ? 1u : 0u );
                if ( count == 1 )
                    return {};
                return unexpected( Error{ ErrorKind::InvalidArgument, "needs exactly one of minutes · hours · toHour" } );
            }

            /**
             * @brief 활성 씬의 판 상태(씬에 하나)의 시계를 감는다. 지나간 시 · 날 경계는 알림으로 남아 다음 틱의 디렉터 · 일정이 받는다(잠 · 빨리 감기와 같은 길).
             * @details 씬 틱 뒤에 돌므로 같은 프레임의 틱은 감기 전 시각을 봤다. 감시 값은 감은 시각을 바로 보지만 몸(일정을 따르는 오브젝트)은 다음 틱에 옮겨진다.
             */
            static bool runAdvanceGameTime( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const AdvanceGameTimeParams params = step.readValidatedProperties<AdvanceGameTimeParams>();
                GameStateComponent* const   pState = GameStateComponent::findOpen( runner.findActiveObjectManager() ); // 씬에 하나다
                if ( pState == nullptr )
                {
                    runner.recordFailure( step, "the active scene has no open GameStateComponent (game clock)" );
                    return true;
                }
                WorldClock& clock = pState->getClock();
                if ( params._toHour >= 0.0f )
                    clock.advanceToHour( params._toHour );
                else
                    clock.advanceMinutes( params._hours >= 0.0f ? params._hours * ( static_cast<float32>( constant::time::kSecondsPerHour ) / static_cast<float32>( constant::time::kSecondsPerMinute ) ) : params._minutes );
                return true;
            }

            /** @brief 대상 고르기 규칙(`AutomationTarget` — `Name` · `Name[N]`)으로 찾은 오브젝트입니다. 없으면 실패를 적고 nullptr 입니다. */
            static GameObject* findObject( IAutomationStepContext& runner, const AutomationStep& step, const string& objectName )
            {
                const expected<GameObject*> found = AutomationTarget::find( runner.findActiveObjectManager(), objectName );
                if ( found.has_value() == false )
                {
                    runner.recordFailure( step, AutomationTarget::describe( found.error() ) );
                    return nullptr;
                }
                return *found;
            }

            /** @brief 이름의 오브젝트의 폰입니다. 없으면 실패를 적고 nullptr 입니다. */
            static PawnComponent* findPawn( IAutomationStepContext& runner, const AutomationStep& step, const string& objectName )
            {
                GameObject*    pObject = findObject( runner, step, objectName );
                PawnComponent* pPawn   = pObject != nullptr ? pObject->getComponent<PawnComponent>() : nullptr;
                if ( pObject != nullptr && pPawn == nullptr )
                {
                    fixed_string<constant::buffer::kMax256> text;
                    text.assignFormatTruncated( "object '%#' has no pawn", objectName );
                    runner.recordFailure( step, text.view() );
                }
                return pPawn;
            }

            /** @brief 탑승자 폰을 탈것 오브젝트의 빈 좌석(운전석 먼저)에 태운다. 탈 수 없으면 그 까닭(`TooFar` 등)을 실패로 적는다. */
            static bool runMountStep( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const MountStepParams params      = step.readValidatedProperties<MountStepParams>();
                const string&         riderName   = params._rider;
                const string&         vehicleName = params._vehicle;
                PawnComponent*        pRider      = findPawn( runner, step, riderName );
                GameObject*           pVehicle    = pRider != nullptr ? findObject( runner, step, vehicleName ) : nullptr;
                if ( pVehicle == nullptr )
                    return true;
                VehicleSeatComponent* pSeat = nullptr;
                pVehicle->forEachComponentOfType<VehicleSeatComponent>( [&pSeat]( VehicleSeatComponent* pCandidate )
                {
                    const bool bFree      = pCandidate->getOccupant().isValid() == false;
                    const bool bPreferred = pSeat == nullptr || pCandidate->isDriverSeat();
                    if ( bFree && bPreferred )
                        pSeat = pCandidate;
                } );
                if ( pSeat == nullptr )
                {
                    fixed_string<constant::buffer::kMax256> text;
                    text.assignFormatTruncated( "vehicle '%#' has no free seat", vehicleName );
                    runner.recordFailure( step, text.view() );
                    return true;
                }
                const MountResult result = VehicleSeatComponent::mount( *pRider, *pSeat );
                if ( result != MountResult::Mounted )
                {
                    fixed_string<constant::buffer::kMax256> text;
                    text.assignFormatTruncated( "'%#' could not mount '%#': %#", riderName, vehicleName, getEnumName( result ) );
                    runner.recordFailure( step, text.view() );
                }
                return true;
            }

            static bool runDismountStep( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const string   riderName = step.readValidatedProperties<DismountStepParams>()._rider;
                PawnComponent* pRider    = findPawn( runner, step, riderName );
                if ( pRider != nullptr && VehicleSeatComponent::dismount( *pRider, false ) == false )
                {
                    fixed_string<constant::buffer::kMax256> text;
                    text.assignFormatTruncated( "'%#' is not seated", riderName );
                    runner.recordFailure( step, text.view() );
                }
                return true;
            }
        };
    } // namespace

    // 시간 감기는 씬 틱 뒤에 돈다 — 감은 시각의 알림은 다음 틱의 디렉터 · 일정이 받는다.
    SW_AUTOMATION_STEP( worldAdvanceGameTime, "AdvanceGameTime", &GameplayAutomationStepsInternal::runAdvanceGameTime, &GameplayAutomationStepsInternal::validateAdvanceGameTime, AutomationStepDesc{}, Simulation );

    // 탈것 단계는 씬 틱 뒤(틱 밖)에 돈다 — `VehicleSeatComponent` 은 틱 안에서 부르지 않는다.
    SW_AUTOMATION_STEP( controlMount, "Mount", &GameplayAutomationStepsInternal::runMountStep, &AutomationStep::validateProperties<MountStepParams>, AutomationStepDesc{}, Simulation );
    SW_AUTOMATION_STEP( controlDismount, "Dismount", &GameplayAutomationStepsInternal::runDismountStep, &AutomationStep::validateProperties<DismountStepParams>, AutomationStepDesc{}, Simulation );
} // namespace sw

#include "GameplayAutomationSteps.cpp.gen.inl"
