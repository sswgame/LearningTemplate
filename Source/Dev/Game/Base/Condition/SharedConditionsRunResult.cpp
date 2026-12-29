/**
 * @file SharedConditionsRunResult.cpp
 * @brief 공통 조건 · 동작의 개발 명령 `sharedconditions.run <폴더>` 와 감시 값 `SharedConditions.Flag` 입니다. 행동 트리 · 스케줄 · 대화를 한 플래그 표 위에서 차례로 돌립니다.
 * @details 폴더에는 `guard.bt.xml` · `watch.schedules.xml` · `report.dialogue.xml` 이 있다. 실행기는 합치지 않으므로 셋을 각자의 실행기로 돌리고, 문맥(플래그 칸)만 같이 넘긴다.
 *          시나리오 `game.gameplay.shared_conditions` 가 쓴다 — 조건 · 동작이 실행기마다 따로면 앞 실행기가 쓴 값을 뒤 실행기가 읽지 못한다.
 */
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/FormatString.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/AI/BehaviorTreeAsset.h"
#include "Game/Framework/Runtime/Character/AI/Blackboard.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

namespace sw
{
    /**
     * @struct SharedConditionsRunResult
     * @brief 마지막 `sharedconditions.run` 의 플래그 표입니다. 감시 값이 읽는다(게임 스레드만).
     * @details GameFramework 의 모듈 부분(`SW_MODULE_PROVIDER( Engine, … )`)이라 엔진 범위와 함께 생기고 사라진다 — 정적 칸이면 엔진을 다시 세워도 지난 점검이 남는다.
     */
    struct SharedConditionsRunResult
    {
        static constexpr const utf8* kModuleProviderName = "SharedConditionsRunResult";

        GameFlags _flags;
    };

    SW_MODULE_PROVIDER( Engine, SharedConditionsRunResult, SharedConditionsRunResult );

    namespace
    {
        struct SharedConditionsRunResultInternal
        {

            static DevCommandResult run( const vector<string>& listArgument )
            {
                SharedConditionsRunResult* const pResult = GameInstanceSubsystem::findSubsystem<SharedConditionsRunResult>();
                if ( pResult == nullptr )
                    return DevCommandFailure::make( "no game services in this process" );
                const string& folder = listArgument[0];
                GameFlags&    flags  = pResult->_flags;
                flags.clear();
                GameplayContext world;
                world.set<GameFlagsContextKey>( &flags );
                world.set<GameFlagsWriteContextKey>( &flags );

                // 1) 행동 트리: 경보가 꺼져 있으면 켠다.
                StringBuilder<constant::buffer::kMax512> treePath;
                treePath.appendFormat( "%#/guard.bt.xml", folder );
                const shared_ptr<const BehaviorTreeAsset> pTree = SharedAssetCache<BehaviorTreeAsset>::load( treePath.view() ).snapshot();
                if ( pTree == nullptr )
                    return DevCommandFailure::make( "the behavior tree could not be read (see the log)" );
                BehaviorTreeRunner runner;
                runner.initialize( &pTree->getTree() );
                runner.setGameplayContext( world );
                Blackboard blackboard;
                (void)runner.tick( blackboard, nullptr, 0.0f ); // 결과는 플래그로 본다

                // 2) 스케줄: 경보가 켜진 날에만 문으로 가고, 도착하면 visits 를 올린다.
                StringBuilder<constant::buffer::kMax512> schedulePath;
                schedulePath.appendFormat( "%#/watch.schedules.xml", folder );
                const shared_ptr<const ScheduleCatalog> pCatalog = SharedAssetCache<ScheduleCatalog>::load( schedulePath.view() ).snapshot();
                if ( pCatalog == nullptr )
                    return DevCommandFailure::make( "the schedule could not be read (see the log)" );
                ScheduleSimulation schedules;
                schedules.setFlags( &flags );
                schedules.setActionContext( world );
                if ( schedules.initialize( *pCatalog, ScheduleSimulationRules{}, 7 * constant::time::kMinutesPerHour ) == false )
                    return DevCommandFailure::make( "the schedule system did not start" );
                schedules.advanceTo( 9 * constant::time::kMinutesPerHour );

                // 3) 대화: 둘을 모두 봤으면 보고를 남긴다.
                GameObject                               dialogueOwner;
                DialogueRunnerComponent                  dialogue{ dialogueOwner };
                StringBuilder<constant::buffer::kMax512> dialoguePath;
                dialoguePath.appendFormat( "%#/report.dialogue.xml", folder );
                if ( dialogue.loadGraphFile( AssetID{ dialoguePath.view() } ) == false )
                    return DevCommandFailure::make( "the dialogue could not be read (see the log)" );
                dialogue.setFlags( &flags );
                (void)dialogue.startDialogue(); // 결과는 플래그로 본다

                const optional<FlagName> alarmFlag      = FlagRegistry::find( "alarm" );
                const optional<FlagName> visitFlag      = FlagRegistry::find( "visits" );
                const optional<FlagName> reportFlag     = FlagRegistry::find( "reported" );
                const bool               bFlagsDeclared = alarmFlag.has_value() && visitFlag.has_value() && reportFlag.has_value();
                if ( bFlagsDeclared == false )
                    return DevCommandFailure::make( "the flags alarm, visits and reported are not declared (see the folder's pack *.flags.xml)" );
                return DevCommandReply::okFormat( "alarm=%# visits=%# reported=%#", flags.getFlag( *alarmFlag ), flags.getFlag( *visitFlag ), flags.getFlag( *reportFlag ) );
            }

            /** @brief 감시 값 `SharedConditions.Flag` 입니다. 마지막 `sharedconditions.run` 의 플래그 `key` 값입니다. 선언되지 않은 플래그면 읽지 못한다. */
            [[nodiscard]] static bool tryGetFlag( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SharedConditionsRunResult* const pResult = GameInstanceSubsystem::findSubsystem<SharedConditionsRunResult>();
                const GameFlags                        noRun{}; // 아직 돌리지 않았으면 선언된 플래그는 0 이다
                const GameFlags&                       flags = pResult != nullptr ? pResult->_flags : noRun;
                const optional<int32>                  value = flags.findDeclaredFlag( query._key );
                if ( value.has_value() == false )
                {
                    outValue.setText( "the key is not a declared flag (*.flags.xml)" );
                    return false;
                }
                outValue.setNumber( static_cast<float64>( *value ) );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( SharedConditionsRun, "sharedconditions.run", "sharedconditions.run <folder>", "Run a behavior tree, a schedule and a dialogue from the folder on one flag table (shared conditions and actions)",
                    &SharedConditionsRunResultInternal::run );
    SW_AUTOMATION_QUERY_WATCH( sharedConditionsFlag, "SharedConditions.Flag", "Flag key after the last sharedconditions.run", &SharedConditionsRunResultInternal::tryGetFlag, false, true, Simulation );
} // namespace sw
