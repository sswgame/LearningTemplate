/**
 * @file FeatureDemoDevCommands.cpp
 * @brief 기능 시연 컴포넌트(차례 · 경비 · 제작 · 스마트 오브젝트)의 개발 명령입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Samples/Hub/FeatureDemo/CraftingDemoComponent.h"
#include "Game/Samples/Hub/FeatureDemo/GuardDemoComponent.h"
#include "Game/Samples/Hub/FeatureDemo/SmartObjectDemoComponent.h"
#include "Game/Samples/Hub/FeatureDemo/TurnOrderDemoComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 시연 명령이 함께 쓰는 대상 찾기 · 답 글 만들기입니다. */
        struct FeatureDemoCommandInternal
        {
            /** @brief 활성 씬에서 이름 @p objectName 의 열린 시연(@p TDemo)입니다. 없으면 까닭을 담은 실패입니다. */
            template <typename TDemo>
            [[nodiscard]] static expected<TDemo*, DevCommandFailure> findStarted( const string& objectName )
            {
                GameObject* pObject = engine::findActiveObject( hashed_string( objectName ) );
                TDemo*      pDemo   = pObject != nullptr ? pObject->getComponent<TDemo>() : nullptr;
                if ( pDemo != nullptr && pDemo->isStarted() )
                    return pDemo;
                return DevCommandFailure::make( format( "no object named '%#' with a started demo component", objectName ) );
            }

            /** @brief 형식 글로 답 글을 만듭니다. */
            template <typename... TArgs>
            [[nodiscard]] static string format( const utf8* pFormat, const TArgs&... args )
            {
                StringBuilder<constant::buffer::kMax256> builder;
                builder.appendFormat( pFormat, args... );
                return string( builder.view() );
            }
        };

        struct TurnOrderDemoDevCommandsInternal
        {
            /** @brief 명령 인자 `<demo object> <combatant> …` 의 앞 둘을 읽습니다. 시연이 없거나 없는 행위자면 까닭을 담은 실패입니다. */
            [[nodiscard]] static expected<TurnOrderDemoComponent*, DevCommandFailure> findTurnCombatant( const vector<string>& listArgument, int32& outCombatantID )
            {
                if ( StringUtil::parseInt( listArgument[1], outCombatantID ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<TurnOrderDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<TurnOrderDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false || ( *demo )->hasCombatant( outCombatantID ) )
                    return demo;
                return DevCommandFailure::make( FeatureDemoCommandInternal::format( "no actor %# in the turn order", outCombatantID ) );
            }

            [[nodiscard]] static string describeTurn( const TurnOrderDemoComponent& demo )
            {
                return FeatureDemoCommandInternal::format( "turn %#, next %#", demo.getCurrentCombatant(), demo.getOrderText() );
            }

            static DevCommandResult runNext( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                const expected<TurnOrderDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<TurnOrderDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return unexpected<DevCommandFailure>( demo.error() );
                ( *demo )->advanceTurn();
                return DevCommandReply::ok( describeTurn( **demo ) );
            }

            static DevCommandResult runDelay( const vector<string>& listArgument )
            {
                float32 amount      = 0.0f;
                int32   combatantID = 0;
                if ( listArgument.size() != 3 || StringUtil::parseFloat( listArgument[2], amount ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<TurnOrderDemoComponent*, DevCommandFailure> demo = findTurnCombatant( listArgument, combatantID );
                if ( demo.has_value() == false )
                    return unexpected<DevCommandFailure>( demo.error() );
                ( *demo )->delayCombatant( combatantID, amount );
                return DevCommandReply::ok( describeTurn( **demo ) );
            }

            static DevCommandResult runPriority( const vector<string>& listArgument )
            {
                int32 priority    = 0;
                int32 combatantID = 0;
                if ( listArgument.size() != 3 || StringUtil::parseInt( listArgument[2], priority ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<TurnOrderDemoComponent*, DevCommandFailure> demo = findTurnCombatant( listArgument, combatantID );
                if ( demo.has_value() == false )
                    return unexpected<DevCommandFailure>( demo.error() );
                ( *demo )->setPriority( combatantID, priority );
                return DevCommandReply::ok( describeTurn( **demo ) );
            }

            static DevCommandResult runRemove( const vector<string>& listArgument )
            {
                int32 combatantID = 0;
                if ( listArgument.size() != 2 )
                    return DevCommandFailure::invalidArguments();
                const expected<TurnOrderDemoComponent*, DevCommandFailure> demo = findTurnCombatant( listArgument, combatantID );
                if ( demo.has_value() == false )
                    return unexpected<DevCommandFailure>( demo.error() );
                ( *demo )->removeCombatant( combatantID );
                return DevCommandReply::ok( describeTurn( **demo ) );
            }
        };

        struct GuardDemoDevCommandsInternal
        {
            static DevCommandResult runLock( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                const expected<GuardDemoComponent*, DevCommandFailure> guard = FeatureDemoCommandInternal::findStarted<GuardDemoComponent>( listArgument[0] );
                if ( guard.has_value() == false )
                    return unexpected<DevCommandFailure>( guard.error() );
                (void)( *guard )->lockBest(); // 잡을 것이 없으면 풀린 채다 — 답과 상태 칸이 알린다
                return DevCommandReply::ok( FeatureDemoCommandInternal::format( "locked %#", ( *guard )->getLockedTarget() ) );
            }

            static DevCommandResult runCycle( const vector<string>& listArgument )
            {
                const bool bRight = listArgument.size() == 2 && StringUtil::equals( listArgument[1], "right", TextCase::IgnoreCase );
                const bool bLeft  = listArgument.size() == 2 && StringUtil::equals( listArgument[1], "left", TextCase::IgnoreCase );
                if ( bRight == false && bLeft == false )
                    return DevCommandFailure::invalidArguments();
                const expected<GuardDemoComponent*, DevCommandFailure> guard = FeatureDemoCommandInternal::findStarted<GuardDemoComponent>( listArgument[0] );
                if ( guard.has_value() == false )
                    return unexpected<DevCommandFailure>( guard.error() );
                ( *guard )->cycleLock( bRight ? 1 : -1 );
                return DevCommandReply::ok( FeatureDemoCommandInternal::format( "locked %#", ( *guard )->getLockedTarget() ) );
            }

            static DevCommandResult runRelease( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                const expected<GuardDemoComponent*, DevCommandFailure> guard = FeatureDemoCommandInternal::findStarted<GuardDemoComponent>( listArgument[0] );
                if ( guard.has_value() == false )
                    return unexpected<DevCommandFailure>( guard.error() );
                ( *guard )->releaseLock();
                return DevCommandReply::ok( string( "released" ) );
            }

            /** @brief `noise.report <object> <radius>` — 자극 원천이 낸 소리 반경(m)을 겁니다. 0 이면 거둡니다. */
            static DevCommandResult runNoise( const vector<string>& listArgument )
            {
                float32 radius = 0.0f;
                if ( listArgument.size() != 2 || StringUtil::parseFloat( listArgument[1], radius ) == false )
                    return DevCommandFailure::invalidArguments();
                GameObject*                pObject = engine::findActiveObject( hashed_string( listArgument[0] ) );
                AIStimulusSourceComponent* pSource = pObject != nullptr ? pObject->getComponent<AIStimulusSourceComponent>() : nullptr;
                if ( pSource == nullptr )
                    return DevCommandFailure::make( FeatureDemoCommandInternal::format( "no object named '%#' with an AIStimulusSourceComponent", listArgument[0] ) );
                pSource->reportNoise( radius );
                return DevCommandReply::ok( FeatureDemoCommandInternal::format( "%# makes noise of radius %#", listArgument[0], radius ) );
            }
        };

        struct CraftingDemoDevCommandsInternal
        {
            static DevCommandResult runEnqueue( const vector<string>& listArgument )
            {
                int32      count        = 1;
                const bool bBadCount    = listArgument.size() == 3 && StringUtil::parseInt( listArgument[2], count ) == false;
                const bool bSizeInRange = 2 <= listArgument.size() && listArgument.size() <= 3;
                if ( bSizeInRange == false || bBadCount )
                    return DevCommandFailure::invalidArguments();
                const expected<CraftingDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<CraftingDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return unexpected<DevCommandFailure>( demo.error() );
                if ( ( *demo )->enqueue( hashed_string( listArgument[1] ), count ).has_value() == false )
                    return DevCommandFailure::make( "the crafting demo has no character with a bag" );
                return DevCommandReply::ok( FeatureDemoCommandInternal::format( "craft %# x%#: %#", listArgument[1], count, ( *demo )->getLastResult().c_str() ) ); // 거절도 명령의 답이다
            }

            static DevCommandResult runCancel( const vector<string>& listArgument )
            {
                int32 index = 0;
                if ( listArgument.size() != 2 || StringUtil::parseInt( listArgument[1], index ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<CraftingDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<CraftingDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return unexpected<DevCommandFailure>( demo.error() );
                if ( ( *demo )->cancel( index ) == false )
                    return DevCommandFailure::make( "not cancelled (no such job or no room for its inputs)" );
                return DevCommandReply::ok( string( "cancelled" ) );
            }

            static DevCommandResult runLearn( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 2 )
                    return DevCommandFailure::invalidArguments();
                const expected<CraftingDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<CraftingDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return unexpected<DevCommandFailure>( demo.error() );
                ( *demo )->learn( hashed_string( listArgument[1] ) );
                return DevCommandReply::ok( FeatureDemoCommandInternal::format( "learned %#", listArgument[1] ) );
            }

            static DevCommandResult runLevel( const vector<string>& listArgument )
            {
                int32 level = 0;
                if ( listArgument.size() != 2 || StringUtil::parseInt( listArgument[1], level ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<CraftingDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<CraftingDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return unexpected<DevCommandFailure>( demo.error() );
                ( *demo )->setLevel( level );
                return DevCommandReply::ok( FeatureDemoCommandInternal::format( "crafting level %#", level ) );
            }
        };

        struct SmartObjectDemoDevCommandsInternal
        {
            static constexpr int32   kMinutesPerHour = 60;
            static constexpr float32 kMaxHour        = 24.0f; ///< 첫날의 끝

            /** @brief `schedule.advance <demo object> <hour>` — 첫날 그 시각(소수 시간)까지 일정을 흘립니다. */
            static DevCommandResult runAdvance( const vector<string>& listArgument )
            {
                float32 hour = 0.0f;
                if ( listArgument.size() != 2 || DevCommandRegistrySubsystem::readFloatArgument( listArgument[1], 0.0f, kMaxHour, hour ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<SmartObjectDemoComponent*, DevCommandFailure> demo = FeatureDemoCommandInternal::findStarted<SmartObjectDemoComponent>( listArgument[0] );
                if ( demo.has_value() == false )
                    return unexpected<DevCommandFailure>( demo.error() );
                ( *demo )->advanceToMinute( static_cast<int32>( hour * static_cast<float32>( kMinutesPerHour ) ) );
                return DevCommandReply::ok( FeatureDemoCommandInternal::format( "schedule at hour %#", hour ) );
            }
        };
    } // namespace

    SW_DEV_COMMAND( TurnNext, "turn.next", "turn.next <demo object>", "Give the turn to the next actor of a turn order demo", &TurnOrderDemoDevCommandsInternal::runNext );
    SW_DEV_COMMAND( TurnDelay, "turn.delay", "turn.delay <demo object> <actor> <turns>", "Delay an actor of a timeline turn order demo", &TurnOrderDemoDevCommandsInternal::runDelay );
    SW_DEV_COMMAND( TurnPriority, "turn.priority", "turn.priority <demo object> <actor> <priority>", "Set an actor's priority and restart the round of a turn order demo", &TurnOrderDemoDevCommandsInternal::runPriority );
    SW_DEV_COMMAND( TurnRemove, "turn.remove", "turn.remove <demo object> <actor>", "Take an actor out of a turn order demo", &TurnOrderDemoDevCommandsInternal::runRemove );
    SW_DEV_COMMAND( GuardLock, "guard.lock", "guard.lock <guard object>", "Lock on to the best target the guard sees", &GuardDemoDevCommandsInternal::runLock );
    SW_DEV_COMMAND( GuardCycle, "guard.cycle", "guard.cycle <guard object> <left|right>", "Move the guard's lock to the next target on that side", &GuardDemoDevCommandsInternal::runCycle );
    SW_DEV_COMMAND( GuardRelease, "guard.release", "guard.release <guard object>", "Release the guard's lock", &GuardDemoDevCommandsInternal::runRelease );
    SW_DEV_COMMAND( NoiseReport, "noise.report", "noise.report <object> <radius>", "Set the noise radius of a stimulus source (0 clears it)", &GuardDemoDevCommandsInternal::runNoise );
    SW_DEV_COMMAND( CraftEnqueue, "craft.enqueue", "craft.enqueue <demo object> <recipe> [count]", "Queue a recipe at a crafting demo", &CraftingDemoDevCommandsInternal::runEnqueue );
    SW_DEV_COMMAND( CraftCancel, "craft.cancel", "craft.cancel <demo object> <job index>", "Cancel a queued job of a crafting demo and return its inputs", &CraftingDemoDevCommandsInternal::runCancel );
    SW_DEV_COMMAND( CraftLearn, "craft.learn", "craft.learn <demo object> <recipe>", "Learn a recipe at a crafting demo", &CraftingDemoDevCommandsInternal::runLearn );
    SW_DEV_COMMAND( CraftLevel, "craft.level", "craft.level <demo object> <level>", "Set the crafting level of a crafting demo", &CraftingDemoDevCommandsInternal::runLevel );
    SW_DEV_COMMAND( ScheduleAdvance, "schedule.advance", "schedule.advance <demo object> <hour>", "Advance the schedule of a smart object demo to an hour of day 0",
                    &SmartObjectDemoDevCommandsInternal::runAdvance );
} // namespace sw
