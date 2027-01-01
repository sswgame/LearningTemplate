/**
 * @file ReplayAutomationSteps.cpp
 * @brief 시나리오가 리플레이 세션(`ReplaySubsystem`)으로 기록 · 재생 · 해시 비교를 하는 단계입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 시작과 끝을 따로 둔 짝이다(언리얼 `UGameInstance::StartRecordingReplay` · `StopRecordingReplay` · `PlayReplay` 자리). 사이에 시나리오가 조작하고 조건으로 기다린다.
 *          - `<ReplayStartRecording keyIntervalTicks="60"/>`: 활성 장면 기록을 시작한다. 틱 수만큼 기록하려면 `<WaitUntil watch="Replay.RecordedTicks" atLeast="30"/>` 로 기다린다.
 *          - `<ReplayStopRecording file="a.swreplay"/>`: 기록을 끝내 파일에 쓴다(`ReplayFile::writeFile`). 상대 경로는 시나리오 산출물 폴더 아래다. 기록이 끊겼으면 실패다.
 *          - `<ReplayStartPlayback file="a.swreplay" seek="0.25" ticksPerFrame="8"/>`: 파일을 읽어(`ReplayFile::readFile`) 활성 장면에 틀기 시작한다.
 *            `seek` 를 적으면 틀자마자 기록을 시작한 뒤 그 시각의 틱으로 탐색한다. `ticksPerFrame` 은 배속이다(기본 1).
 *          - `<ExpectReplayFinished timeoutFrames="3600"/>`: 재생이 멈출 때까지 붙잡고, 끝 틱까지 기록과 같았어야 통과다(갈라짐 · 장면 바뀜 · 멈춤은 실패).
 *          - `<ExpectReplayHashes file="a.swreplay" other="b.swreplay"/>`: 두 기록의 틱 상태 해시를 견주어 갈라진 틱이 있으면 실패다(백엔드끼리 · 프로세스끼리 같은 궤적인지).
 *          기다림은 조건 대기다(`waitUntilReady`). 고정 프레임 수를 기다리지 않는다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/Duration.h"

#include "Dev/Tools/Automation/Interface/AutomationScenario.h"
#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"
#include "Dev/Tools/Automation/Interface/IAutomationStepContext.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Replay/ReplayFile.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Replay/ReplayPlayer.h"
#include "Game/Framework/Runtime/Character/Replay/ReplaySubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kReplayAutomationStepsField{};
        template <>
        constexpr PrivateField<&ReplaySubsystem::_lastPlaybackEnd> kReplayAutomationStepsField<struct LastPlaybackEnd>{};
        template <>
        constexpr PrivateField<&ReplaySubsystem::_lastDivergedObjects> kReplayAutomationStepsField<struct LastDivergedObjects>{};
    } // namespace

    /** @brief `ReplayStartRecording` 의 인자입니다. */
    REFLECT()
    struct ReplayStartRecordingStepParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 1 )
        uint32 _keyIntervalTicks{ 60 };
    };

    /** @brief `ReplayStopRecording` 의 인자입니다. */
    REFLECT()
    struct ReplayStopRecordingStepParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _file{};
    };

    /** @brief `ReplayStartPlayback` 의 인자입니다. `seek` 를 적지 않으면 탐색하지 않습니다. */
    REFLECT()
    struct ReplayStartPlaybackStepParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _file{};
        PROPERTY( Min = 0, Units = s )
        optional<Duration> _seek{};
        PROPERTY( Min = 1 )
        uint32 _ticksPerFrame{ 1 }; ///< 렌더 프레임마다 도는 기록 틱 수(배속, `replay.speed`)
    };

    /** @brief `ExpectReplayFinished` 의 인자입니다. */
    REFLECT()
    struct ReplayFinishedStepParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 1 )
        optional<uint32> _timeoutFrames{}; ///< 비우면 `kDefaultPlaybackTimeoutFrames`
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
            static constexpr uint32 kDefaultPlaybackTimeoutFrames = 1800;

            static bool runNothing( IAutomationStepContext& /*context*/, const AutomationStep& /*step*/ )
            {
                return true; // 일은 붙잡기 함수가 했다
            }

            static void recordError( IAutomationStepContext& context, const AutomationStep& step, const utf8* pVerb, const Error& error )
            {
                context.recordFailureFormat( step, "could not %#: %#", pVerb, error );
            }

            static ReplaySubsystem* findReplay( IAutomationStepContext& context, const AutomationStep& step )
            {
                ReplaySubsystem* const pReplay = GameInstanceSubsystem::findSubsystem<ReplaySubsystem>();
                if ( pReplay == nullptr )
                    context.recordFailure( step, "there is no game instance with a replay session" );
                return pReplay;
            }

            /** @brief 산출물 폴더 기준 @p file 을 리플레이로 읽습니다(개발 명령과 같은 `ReplaySubsystem::readFile`). 못 읽으면 실패를 적고 false 입니다. */
            static bool readReplay( IAutomationStepContext& context, const AutomationStep& step, string_view file, ReplayFile& outFile )
            {
                expected<ReplayFile> read = ReplaySubsystem::readFile( context.resolveOutputPath( file ) );
                if ( read.has_value() == false )
                {
                    recordError( context, step, "read the replay", read.error() );
                    return false;
                }
                outFile = std::move( *read );
                return true;
            }

            static bool runStartRecording( IAutomationStepContext& context, const AutomationStep& step )
            {
                const ReplayStartRecordingStepParams params  = step.readValidatedProperties<ReplayStartRecordingStepParams>();
                ReplaySubsystem* const               pReplay = findReplay( context, step );
                if ( pReplay == nullptr )
                    return true;
                const expected<void> started = pReplay->startRecording( params._keyIntervalTicks );
                if ( started.has_value() == false )
                    recordError( context, step, "start recording", started.error() );
                return true;
            }

            static bool runStopRecording( IAutomationStepContext& context, const AutomationStep& step )
            {
                const ReplayStopRecordingStepParams params  = step.readValidatedProperties<ReplayStopRecordingStepParams>();
                ReplaySubsystem* const              pReplay = findReplay( context, step );
                if ( pReplay == nullptr )
                    return true;
                // 기록이 끊겼으면(장면이 바뀜 · 내려감) 끝낼 기록이 없어 실패다. 끊긴 까닭은 세션이 로그에 남겼다.
                const expected<ReplayFile> finished = pReplay->finishRecording();
                const expected<void>       written  = finished.has_value() ? finished->writeFile( context.resolveOutputPath( params._file ) ) : expected<void>( unexpected( finished.error() ) );
                if ( written.has_value() == false )
                    recordError( context, step, "write the replay", written.error() );
                return true;
            }

            static bool runStartPlayback( IAutomationStepContext& context, const AutomationStep& step )
            {
                const ReplayStartPlaybackStepParams params  = step.readValidatedProperties<ReplayStartPlaybackStepParams>();
                ReplaySubsystem* const              pReplay = findReplay( context, step );
                ReplayFile                          file;
                if ( pReplay == nullptr || readReplay( context, step, params._file, file ) == false )
                    return true;
                expected<void> played = pReplay->startPlayback( std::move( file ) );
                if ( played.has_value() )
                    played = pReplay->setPlaybackTicksPerFrame( params._ticksPerFrame );
                if ( played.has_value() && params._seek.has_value() )
                    played = pReplay->seekPlayback( pReplay->findPlayer()->findTickAtTime( *params._seek ) );
                if ( played.has_value() == false )
                {
                    pReplay->stopPlayback();
                    recordError( context, step, "play the replay", played.error() );
                }
                return true;
            }

            static AutomationStepReadiness waitUntilPlaybackEnds( IAutomationStepContext& context, const AutomationStep& step, InputSubsystem& input )
            {
                ReplaySubsystem* const pReplay = findReplay( context, step );
                if ( pReplay == nullptr )
                    return AutomationStepReadiness::Run;
                const bool                    bReady        = pReplay->isPlaying() == false;
                const uint32                  timeoutFrames = AutomationHeldProperties<ReplayFinishedStepParams>::read( context, step )._timeoutFrames.value_or( kDefaultPlaybackTimeoutFrames );
                const AutomationStepReadiness hold          = context.waitUntilReady( step, input, bReady, timeoutFrames, "the replay to play to its end" );
                if ( hold == AutomationStepReadiness::Skip )
                    pReplay->stopPlayback();
                if ( hold != AutomationStepReadiness::Run )
                    return hold;
                if ( bReady == false )
                {
                    pReplay->stopPlayback();
                    context.recordFailure( step, "the replay did not reach its end within timeoutFrames" );
                    return hold;
                }
                switch ( kReplayAutomationStepsField<LastPlaybackEnd>.read( *pReplay ) )
                {
                    case ReplayPlaybackEnd::Finished:
                    {
                        break;
                    }
                    case ReplayPlaybackEnd::Diverged:
                    {
                        context.recordFailureFormat( step, "the replay diverged from its record, differing objects: %# (see Replay.Diverged in the log)", kReplayAutomationStepsField<LastDivergedObjects>.read( *pReplay ).c_str() );
                        break;
                    }
                    case ReplayPlaybackEnd::SceneChanged:
                    {
                        context.recordFailure( step, "the active scene changed while the replay played" );
                        break;
                    }
                    case ReplayPlaybackEnd::None:
                    {
                        context.recordFailure( step, "no replay has played (ReplayStartPlayback did not start one)" );
                        break;
                    }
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
                    context.recordFailureFormat( step, "the records first differ at tick %# (replay.diff names the objects)", **mismatch );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_STEP( replayStartRecording, "ReplayStartRecording", &ReplayAutomationStepsInternal::runStartRecording, AutomationStepSchema::of<ReplayStartRecordingStepParams>(),
                        AutomationStepDesc{}, Simulation );
    SW_AUTOMATION_STEP( replayStopRecording, "ReplayStopRecording", &ReplayAutomationStepsInternal::runStopRecording, AutomationStepSchema::of<ReplayStopRecordingStepParams>(),
                        AutomationStepDesc{}, Simulation );
    SW_AUTOMATION_STEP( replayStartPlayback, "ReplayStartPlayback", &ReplayAutomationStepsInternal::runStartPlayback, AutomationStepSchema::of<ReplayStartPlaybackStepParams>(),
                        AutomationStepDesc{}, Simulation );
    SW_AUTOMATION_STEP( replayExpectFinished, "ExpectReplayFinished", &ReplayAutomationStepsInternal::runNothing, AutomationStepSchema::of<ReplayFinishedStepParams>(),
                        AutomationStepDesc{}.withReadOnly().withStepReadiness( &ReplayAutomationStepsInternal::waitUntilPlaybackEnds ).withDeclaredWait( &AutomationDeclaredWait::readFrameWait<ReplayFinishedStepParams> ), Simulation );
    SW_AUTOMATION_STEP( replayExpectHashes, "ExpectReplayHashes", &ReplayAutomationStepsInternal::runExpectHashes, AutomationStepSchema::of<ReplayHashesStepParams>(),
                        AutomationStepDesc{}.withReadOnly(), Simulation );
} // namespace sw

#include "ReplayAutomationSteps.cpp.gen.inl"
