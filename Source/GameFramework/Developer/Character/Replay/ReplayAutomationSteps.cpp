/**
 * @file ReplayAutomationSteps.cpp
 * @brief 시나리오가 리플레이 세션(`ReplaySubsystem`)으로 기록 · 재생 · 해시 비교를 하는 단계입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details - `<ReplayRecord file="a.swreplay" ticks="30" keyIntervalTicks="120"/>`: 활성 장면 기록을 시작하고 조종 틱 `ticks` 개를 돌 때까지 시나리오 시계를 붙잡은 뒤
 *            파일에 쓴다(`ReplayFile::writeFile`). 상대 경로는 시나리오 산출물 폴더 아래다.
 *          - `<ReplayPlay file="a.swreplay" seekSeconds="0.25" ticksPerFrame="8"/>`: 파일을 읽어(`ReplayFile::readFile`) 활성 장면에 틀고, 끝날 때까지 붙잡는다. 끝까지 기록과 같아야 통과다.
 *            `seekSeconds` 를 적으면 틀자마자 기록을 시작한 뒤 그 시각의 틱으로 탐색한다. `ticksPerFrame` 은 배속이다(기본 1).
 *          - `<ExpectReplayHashes file="a.swreplay" other="b.swreplay"/>`: 두 기록의 틱 상태 해시를 견주어 갈라진 틱이 있으면 실패다(백엔드끼리 · 프로세스끼리 같은 궤적인지).
 *          기다림은 모두 조건 대기다(`holdUntilReady`). 고정 프레임 수를 기다리지 않는다. 언리얼 `demorec` · `demoplay` 를 자동화 테스트에서 부르는 자리다.
 */
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Foundation/Duration.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Replay/ReplayFile.h"

#include "GameFramework/GameFrameworkExports.h"
#include "GameFramework/Runtime/Character/Replay/ReplayPlayer.h"
#include "GameFramework/Runtime/Character/Replay/ReplaySubsystem.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

#include "EngineDev/Automation/AutomationScenario.h"
#include "EngineDev/Automation/AutomationStepRegistry.h"
#include "EngineDev/Automation/IAutomationStepContext.h"

namespace sw
{
    /** @brief `ReplayRecord` 의 인자입니다. */
    REFLECT()
    struct ReplayRecordStepParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _file{};
        PROPERTY( Required, Min = 1 )
        uint32 _ticks{ 0 };
        PROPERTY( Min = 1 )
        uint32 _keyIntervalTicks{ 60 };
        PROPERTY( Min = 1 )
        uint32 _timeoutFrames{ 1800 };
    };

    /** @brief `ReplayPlay` 의 인자입니다. `seekSeconds` 를 적지 않으면 탐색하지 않습니다. */
    REFLECT()
    struct ReplayPlayStepParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _file{};
        PROPERTY( Min = 0 )
        optional<Duration> _seekSeconds{};
        PROPERTY( Min = 1 )
        uint32 _ticksPerFrame{ 1 }; ///< 렌더 프레임마다 도는 기록 틱 수(배속, `replay.speed`)
        PROPERTY( Min = 1 )
        uint32 _timeoutFrames{ 1800 };
    };

    /** @brief `ExpectReplayHashes` 의 인자입니다. */
    REFLECT()
    struct ReplayHashesStepParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _file{};
        PROPERTY( Required )
        string _other{};
    };

    namespace
    {
        struct ReplayAutomationStepsInternal
        {
            /** @brief 붙잡은 단계가 일을 시작했다는 표시입니다. 단계가 놓이면 실행기가 지운다. */
            struct StartedStep final : IAutomationStepState
            {
            };

            static bool runNothing( IAutomationStepContext& context, const AutomationStep& step )
            {
                (void)context;
                (void)step;
                return true; // 일은 붙잡기 함수가 했다
            }

            static void recordError( IAutomationStepContext& context, const AutomationStep& step, const utf8* pVerb, const Error& error )
            {
                StringBuilder<constant::buffer::kMax1024> message;
                message.appendFormat( "could not %#: %# (%#)", pVerb, error.message(), error.detail() );
                context.recordFailure( step, message.view() );
            }

            static ReplaySubsystem* findReplay( IAutomationStepContext& context, const AutomationStep& step )
            {
                ReplaySubsystem* const pReplay = game::findSubsystem<ReplaySubsystem>();
                if ( pReplay == nullptr )
                    context.recordFailure( step, "there is no game instance with a replay session" );
                return pReplay;
            }

            /** @brief 산출물 폴더 기준 @p file 을 이 빌드의 리플레이로 읽습니다. 못 읽으면 실패를 적고 false 입니다(까닭은 읽는 경계가 남겼다). */
            static bool readReplay( IAutomationStepContext& context, const AutomationStep& step, string_view file, ReplayFile& outFile )
            {
                const AbsolutePath     path    = context.resolveOutputPath( file );
                const optional<uint64> buildID = ModuleRegistrationHostSubsystem::findThisBuildID();
                if ( buildID.has_value() && outFile.readFile( path, *buildID ) )
                    return true;
                StringBuilder<constant::buffer::kMax1024> message;
                message.appendFormat( "could not read the replay '%#'%#", path.c_str(), buildID.has_value() ? " (see the error above)" : ": this build has no build id" );
                context.recordFailure( step, message.view() );
                return false;
            }

            static AutomationStepHold holdRecord( IAutomationStepContext& context, const AutomationStep& step, InputSubsystem& input )
            {
                const ReplayRecordStepParams params  = step.readValidatedProperties<ReplayRecordStepParams>();
                ReplaySubsystem* const       pReplay = findReplay( context, step );
                if ( pReplay == nullptr )
                    return AutomationStepHold::Run;
                if ( context.findHeldStepState( step ) == nullptr )
                {
                    const expected<void> started = pReplay->startRecording( params._keyIntervalTicks );
                    if ( started.has_value() == false )
                    {
                        recordError( context, step, "start recording", started.error() );
                        return AutomationStepHold::Run;
                    }
                    (void)context.setHeldStepState( step, make_unique<StartedStep>() );
                }
                // 기록이 끊겨도(장면이 바뀜 · 내려감) 기다림을 놓는다. 끊긴 까닭은 세션이 남겼다.
                const bool                               bReady = pReplay->isRecording() == false || pReplay->getRecordedTickCount() >= params._ticks;
                StringBuilder<constant::buffer::kMax256> waitingFor;
                waitingFor.appendFormat( "the replay recording to reach %# tick(s)", params._ticks );
                const AutomationStepHold hold = context.holdUntilReady( step, input, bReady, params._timeoutFrames, waitingFor.view() );
                if ( hold == AutomationStepHold::Skip )
                    pReplay->stopRecording();
                if ( hold != AutomationStepHold::Run )
                    return hold;
                if ( pReplay->isRecording() == false )
                {
                    context.recordFailure( step, "the recording stopped before it reached its ticks (see the log)" );
                    return hold;
                }
                if ( bReady == false )
                {
                    pReplay->stopRecording();
                    context.recordFailure( step, "the recording did not reach its ticks within timeoutFrames" );
                    return hold;
                }
                const expected<ReplayFile> finished = pReplay->finishRecording();
                const expected<void>       written  = finished.has_value() ? finished->writeFile( context.resolveOutputPath( params._file ) ) : expected<void>( unexpected( finished.error() ) );
                if ( written.has_value() == false )
                    recordError( context, step, "write the replay", written.error() );
                return hold;
            }

            static AutomationStepHold holdPlay( IAutomationStepContext& context, const AutomationStep& step, InputSubsystem& input )
            {
                const ReplayPlayStepParams params  = step.readValidatedProperties<ReplayPlayStepParams>();
                ReplaySubsystem* const     pReplay = findReplay( context, step );
                if ( pReplay == nullptr )
                    return AutomationStepHold::Run;
                if ( context.findHeldStepState( step ) == nullptr )
                {
                    ReplayFile file;
                    if ( readReplay( context, step, params._file, file ) == false )
                        return AutomationStepHold::Run;
                    expected<void> played = pReplay->startPlayback( std::move( file ) );
                    if ( played.has_value() )
                        played = pReplay->setPlaybackTicksPerFrame( params._ticksPerFrame );
                    if ( played.has_value() && params._seekSeconds.has_value() )
                        played = pReplay->seekPlayback( pReplay->findPlayer()->findTickAtTime( *params._seekSeconds ) );
                    if ( played.has_value() == false )
                    {
                        pReplay->stopPlayback();
                        recordError( context, step, "play the replay", played.error() );
                        return AutomationStepHold::Run;
                    }
                    (void)context.setHeldStepState( step, make_unique<StartedStep>() );
                }
                const bool               bReady = pReplay->isPlaying() == false;
                const AutomationStepHold hold   = context.holdUntilReady( step, input, bReady, params._timeoutFrames, "the replay to play to its end" );
                if ( hold == AutomationStepHold::Skip )
                    pReplay->stopPlayback();
                if ( hold != AutomationStepHold::Run )
                    return hold;
                if ( bReady == false )
                {
                    pReplay->stopPlayback();
                    context.recordFailure( step, "the replay did not reach its end within timeoutFrames" );
                    return hold;
                }
                switch ( pReplay->getLastPlaybackEnd() )
                {
                    case ReplayPlaybackEnd::Finished:
                    {
                        break;
                    }
                    case ReplayPlaybackEnd::Diverged:
                    {
                        StringBuilder<constant::buffer::kMax1024> message;
                        message.appendFormat( "the replay diverged from its record, differing objects: %# (see Replay.Diverged in the log)", pReplay->getLastDivergedObjects().c_str() );
                        context.recordFailure( step, message.view() );
                        break;
                    }
                    case ReplayPlaybackEnd::SceneChanged:
                    {
                        context.recordFailure( step, "the active scene changed while the replay played" );
                        break;
                    }
                    case ReplayPlaybackEnd::None:
                    case ReplayPlaybackEnd::Stopped:
                    {
                        context.recordFailure( step, "the replay was stopped before its end" );
                        break;
                    }
                }
                return hold;
            }

            static bool runExpectHashes( IAutomationStepContext& context, const AutomationStep& step )
            {
                const ReplayHashesStepParams params = step.readValidatedProperties<ReplayHashesStepParams>();
                ReplayFile                   left;
                ReplayFile                   right;
                if ( readReplay( context, step, params._file, left ) == false || readReplay( context, step, params._other, right ) == false )
                    return true;
                const expected<optional<uint32>> mismatch = ReplayPlayer::findFirstHashMismatch( left, right );
                if ( mismatch.has_value() == false )
                {
                    recordError( context, step, "compare the state hashes", mismatch.error() );
                    return true;
                }
                if ( mismatch->has_value() )
                {
                    StringBuilder<constant::buffer::kMax256> message;
                    message.appendFormat( "the records first differ at tick %# (replay.diff names the objects)", **mismatch );
                    context.recordFailure( step, message.view() );
                }
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_STEP( replayRecord, "ReplayRecord", &ReplayAutomationStepsInternal::runNothing, &AutomationStep::validateProperties<ReplayRecordStepParams>,
                        AutomationStepDesc{}.withHold( &ReplayAutomationStepsInternal::holdRecord ), Simulation );
    SW_AUTOMATION_STEP( replayPlay, "ReplayPlay", &ReplayAutomationStepsInternal::runNothing, &AutomationStep::validateProperties<ReplayPlayStepParams>,
                        AutomationStepDesc{}.withHold( &ReplayAutomationStepsInternal::holdPlay ), Simulation );
    SW_AUTOMATION_STEP( replayExpectHashes, "ExpectReplayHashes", &ReplayAutomationStepsInternal::runExpectHashes, &AutomationStep::validateProperties<ReplayHashesStepParams>,
                        AutomationStepDesc{}, Simulation );
} // namespace sw

#include "ReplayAutomationSteps.cpp.gen.inl"
