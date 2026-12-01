#include "pch.h"

#include "GameFramework/Runtime/Character/Replay/ReplaySubsystem.h"

#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Log/Logger.h"

#include "Engine/Config/GameTimeScaleSubsystem.h"
#include "Engine/Foundation/QuitRequestSubsystem.h"
#include "Engine/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Replay/ReplayFile.h"
#include "Engine/Replay/ReplayLaunchSubsystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneStreamingSubsystem.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "GameFramework/Runtime/Character/Control/ControlSystem.h"
#include "GameFramework/Runtime/Character/Control/Controller/ControlSceneRewindWorld.h"
#include "GameFramework/Runtime/Character/Replay/ReplayPlayer.h"
#include "GameFramework/Runtime/Character/Replay/ReplayRecorder.h"
#include "GameFramework/Runtime/Foundation/Flow/GameInstance.h"
#include "GameFramework/Runtime/Foundation/Flow/GameSceneSubsystem.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct ReplaySubsystemInternal
        {
            // 탐색 중 프레임 하나에 다시 돌 틱 수의 상한. 되감기 막대(`IntentRewindConfig::_intervalTicks` 기본값)와 같은 60 틱이면 키 간격 하나를 한 프레임에 덮는다.
            static constexpr uint32 kSeekTicksPerFrame = 60;
            // 명령줄 기록(`-replayRecord`)의 키 간격. 탐색 상한과 같은 60 틱이면 어느 틱이든 한 프레임 안에 닿는다.
            static constexpr uint32 kLaunchKeyIntervalTicks = 60;

            static GameObjectManager* findActiveManager()
            {
                SceneSubsystem* const pSceneManager = game::findSubsystem<SceneSubsystem>();
                Scene* const          pScene        = pSceneManager != nullptr ? pSceneManager->getActiveScene() : nullptr;
                return pScene != nullptr ? pScene->getObjectManager() : nullptr;
            }

            static void requestQuit( ProcessExitCode exitCode )
            {
                if ( QuitRequestSubsystem* const pQuit = game::findSubsystem<QuitRequestSubsystem>() )
                    pQuit->request( exitCode );
            }
        };
    } // namespace

    struct ReplaySubsystem::Recording
    {
        GameObjectManager&         _manager;
        ControlSceneRewindWorld    _world;
        unique_ptr<ReplayRecorder> _pRecorder;       ///< 세계 주소를 빌린다(이 묶음이 힙에 있어 흔들리지 않는다)
        uint64                     _streamingSerial; ///< 도착을 마지막으로 거둔 스트리밍 번호(`SceneStreamingSubsystem::getChangeSerial`)
        vector<uint64>             _listArrival;     ///< 거둔 셀 키(프레임마다 다시 쓴다)

        // 세계의 고정 dt 는 되감기 세션(`stepTick`)만 쓴다. 기록 · 재생은 틱마다 기록한 dt 로 돈다.
        Recording( GameInstance& instance, GameObjectManager& manager )
            : _manager{ manager }
            , _world{ instance, manager, constant::time::kDefaultFixedStepSeconds }
            , _pRecorder{}
            , _streamingSerial{ 0 }
            , _listArrival{}
        {
        }
    };

    struct ReplaySubsystem::Playback
    {
        GameObjectManager&      _manager;
        ReplayFile              _file;
        ControlSceneRewindWorld _world;
        ReplayPlayer            _player;       ///< 파일 · 세계 주소를 빌린다(위 칸이 먼저 서고 늦게 사라진다)
        Subscription            _pauseRequest; ///< 호스트의 씬 틱을 dt 0 으로 붙잡는다. 맨 먼저 풀린다

        Playback( GameInstance& instance, GameObjectManager& manager, ReplayFile file )
            : _manager{ manager }
            , _file{ std::move( file ) }
            , _world{ instance, manager, constant::time::kDefaultFixedStepSeconds }
            , _player{}
            , _pauseRequest{}
        {
        }
    };

    ReplaySubsystem::ReplaySubsystem( GameInstance& instance )
        : _instance{ instance }
        , _pRecording{}
        , _pPlayback{}
        , _seedSink{ SW_DELEGATE_METHOD( WorldSeedSink::DrawnDelegate, &ReplaySubsystem::recordSeed, this ) }
        , _launchRecordPath{}
        , _lastPlaybackEnd{ ReplayPlaybackEnd::None }
        , _bLaunchPending{ SW_TRUE }
        , _bExitAfterPlay{ SW_FALSE }
    {
    }

    ReplaySubsystem::~ReplaySubsystem() = default;

    void ReplaySubsystem::shutdownSubsystem()
    {
        if ( _launchRecordPath.empty() == false )
        {
            const expected<ReplayFile> finished = finishRecording();
            expected<void>             written  = {};
            if ( finished.has_value() )
                written = finished->writeFile( _launchRecordPath );
            else
                written = unexpected( finished.error() ); // 기록이 중간에 끊겼다(씬이 바뀌거나 내려감) — 그 까닭은 앞서 남겼다
            if ( written.has_value() )
                SW_LOG_INFO_ID( "ReplaySubsystem.LaunchRecordWritten", "Replay recording written to '%#' (%# chunks)", _launchRecordPath.c_str(), finished->getChunks().size() );
            else
            {
                SW_LOG_ERROR_ID( "ReplaySubsystem.LaunchRecordNotWritten", "Replay recording requested by -replayRecord was not written to '%#': %# (%#)", _launchRecordPath.c_str(), written.error().message(),
                                 written.error().detail() );
                ReplaySubsystemInternal::requestQuit( ProcessExitCode::Failed );
            }
            _launchRecordPath = AbsolutePath{};
        }
        stopRecording();
        stopPlayback();
    }

    void ReplaySubsystem::startLaunchRequest()
    {
        // 리플레이 하나는 씬 하나다. 첫 씬이 서고 맡긴 이동이 없을 때 건다(곧 내려갈 씬에 걸지 않는다).
        if ( ReplaySubsystemInternal::findActiveManager() == nullptr || _instance.getSubsystem<GameSceneSubsystem>().hasPendingSceneLoad() )
            return;
        _bLaunchPending                      = SW_FALSE;
        const ReplayLaunchSubsystem* pLaunch = game::findSubsystem<ReplayLaunchSubsystem>();
        if ( pLaunch == nullptr )
            return;
        if ( pLaunch->getRecordPath().empty() == false )
        {
            const expected<void> started = startRecording( ReplaySubsystemInternal::kLaunchKeyIntervalTicks );
            if ( started.has_value() == false )
            {
                SW_LOG_ERROR_ID( "ReplaySubsystem.LaunchRecordNotStarted", "-replayRecord could not start recording: %# (%#)", started.error().message(), started.error().detail() );
                ReplaySubsystemInternal::requestQuit( ProcessExitCode::Failed );
                return;
            }
            _launchRecordPath = pLaunch->getRecordPath();
            return;
        }
        if ( pLaunch->getPlayPath().empty() )
            return;
        // 파일은 바깥 입력이다. 크기 · 잘림 · 판 · 빌드는 읽는 경계(`ReplayFile::readFile`)가 보고 거절하면 까닭을 남긴다.
        const optional<uint64> buildID = ModuleRegistrationHostSubsystem::findThisBuildID();
        ReplayFile             file;
        if ( buildID.has_value() == false || file.readFile( pLaunch->getPlayPath(), *buildID ) == false )
        {
            SW_LOG_ERROR_ID( "ReplaySubsystem.LaunchPlayRefused", "-replay could not read '%#'%# - the game quits", pLaunch->getPlayPath().c_str(),
                             buildID.has_value() ? " (see the error above)" : ": this build has no build id to check the replay against" );
            ReplaySubsystemInternal::requestQuit( ProcessExitCode::LoadError );
            return;
        }
        const expected<void> started = startPlayback( std::move( file ) );
        if ( started.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ReplaySubsystem.LaunchPlayNotStarted", "-replay could not start playing '%#': %# (%#) - the game quits", pLaunch->getPlayPath().c_str(), started.error().message(),
                             started.error().detail() );
            ReplaySubsystemInternal::requestQuit( ProcessExitCode::LoadError );
            return;
        }
        _bExitAfterPlay = pLaunch->shouldExitAfterPlay() ? SW_TRUE : SW_FALSE;
    }

    void ReplaySubsystem::finishLaunchPlayback( bool bReachedEnd )
    {
        if ( _bExitAfterPlay == SW_FALSE )
            return;
        _bExitAfterPlay = SW_FALSE;
        ReplaySubsystemInternal::requestQuit( bReachedEnd ? ProcessExitCode::Passed : ProcessExitCode::Failed );
    }

    expected<void> ReplaySubsystem::startRecording( uint32 keyIntervalTicks )
    {
        if ( _pRecording != nullptr )
            return unexpected( Error{ ErrorKind::AlreadyExists, "a replay is already being recorded" } );
        if ( _pPlayback != nullptr )
            return unexpected( Error{ ErrorKind::AlreadyExists, "a replay is playing - the scene is driven by the player" } );
        GameObjectManager* const pManager = ReplaySubsystemInternal::findActiveManager();
        if ( pManager == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "there is no active scene to record" } );
        const optional<uint64> buildID = ModuleRegistrationHostSubsystem::findThisBuildID();
        if ( buildID.has_value() == false )
            return unexpected( Error{ ErrorKind::Unsupported, "this build has no build id to stamp the replay with" } );

        // 세계의 틱은 조종 시스템의 틱이다. 시스템이 없으면 먼저 붙여야 첫 키 틱과 붙이는 틱이 같다.
        ControlSystem&           control    = ControlSystem::getOrCreate( *pManager );
        unique_ptr<Recording>    pRecording = make_unique<Recording>( _instance, *pManager );
        expected<ReplayRecorder> started    = ReplayRecorder::start( *buildID, pRecording->_world, keyIntervalTicks );
        if ( started.has_value() == false )
            return unexpected( started.error() );
        pRecording->_pRecorder = make_unique<ReplayRecorder>( std::move( *started ) );
        if ( control.attachReplayRecorder( *pRecording->_pRecorder ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the control system refused the recorder (see the error above)" } );
        // 이미 올라 있는 조각은 첫 키에 들었다. 도착은 그 뒤에 오른 것만 적는다.
        pRecording->_streamingSerial = pManager->getSubsystem<SceneStreamingSubsystem>().getChangeSerial();
        _pRecording                  = std::move( pRecording );
        return {};
    }

    void ReplaySubsystem::stopRecording()
    {
        // 기록기의 소멸자가 조종 시스템과의 연결을 끊는다. 장면이 이미 내려갔으면 연결은 그때 끊겼다(`ReplayRecorder::isAttached`).
        _pRecording.reset();
    }

    expected<ReplayFile> ReplaySubsystem::finishRecording()
    {
        if ( _pRecording == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "no replay is being recorded" } );
        ReplayFile file = _pRecording->_pRecorder->getFile();
        stopRecording();
        return file;
    }

    expected<void> ReplaySubsystem::startPlayback( ReplayFile file )
    {
        if ( _pRecording != nullptr )
            return unexpected( Error{ ErrorKind::AlreadyExists, "a replay is being recorded - save it before playing one" } );
        GameObjectManager* const pManager = ReplaySubsystemInternal::findActiveManager();
        if ( pManager == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "there is no active scene to play into" } );
        GameTimeScaleSubsystem* const pTimeScale = game::findSubsystem<GameTimeScaleSubsystem>();
        if ( pTimeScale == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "there is no game time service to hold the host's scene tick" } );
        stopPlayback();
        unique_ptr<Playback> pPlayback = make_unique<Playback>( _instance, *pManager, std::move( file ) );
        if ( pPlayback->_player.open( pPlayback->_file, &pPlayback->_world, ReplaySubsystemInternal::kSeekTicksPerFrame ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the replay could not be opened (see the error above)" } );
        pPlayback->_pauseRequest = pTimeScale->addPauseRequest( GamePauseReason::Host );
        _pPlayback               = std::move( pPlayback );
        _lastPlaybackEnd         = ReplayPlaybackEnd::None;
        return {};
    }

    expected<void> ReplaySubsystem::seekPlayback( uint32 tick )
    {
        if ( _pPlayback == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "no replay is playing" } );
        if ( _pPlayback->_player.seek( tick ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the replay could not seek there (see the error above)" } );
        return {};
    }

    void ReplaySubsystem::stopPlayback()
    {
        endPlayback( ReplayPlaybackEnd::Stopped );
    }

    void ReplaySubsystem::endPlayback( ReplayPlaybackEnd end )
    {
        if ( _pPlayback == nullptr )
            return;
        _pPlayback.reset();
        _lastPlaybackEnd = end;
    }

    const ReplayPlayer* ReplaySubsystem::findPlayer() const
    {
        return _pPlayback != nullptr ? &_pPlayback->_player : nullptr;
    }

    void ReplaySubsystem::updatePlayback()
    {
        Playback& playback = *_pPlayback;
        if ( ReplaySubsystemInternal::findActiveManager() != &playback._manager )
        {
            SW_LOG_WARNING_ID( "ReplaySubsystem.PlaybackSceneChanged", "Replay playback stopped: the active scene changed (a replay covers one scene)" );
            endPlayback( ReplayPlaybackEnd::SceneChanged );
            finishLaunchPlayback( false );
            return;
        }
        playback._player.update();
        if ( playback._player.hasDiverged() )
        {
            endPlayback( ReplayPlaybackEnd::Diverged ); // 재생기가 `Replay.Diverged` 를 남겼다
            finishLaunchPlayback( false );
            return;
        }
        if ( playback._player.isFinished() )
        {
            SW_LOG_INFO_ID( "ReplaySubsystem.PlaybackFinished", "Replay playback finished at tick %#", playback._player.getEndTick() );
            endPlayback( ReplayPlaybackEnd::Finished );
            finishLaunchPlayback( true );
        }
    }

    uint32 ReplaySubsystem::getRecordingStartTick() const
    {
        return _pRecording != nullptr ? _pRecording->_pRecorder->getStartTick() : 0;
    }

    size_t ReplaySubsystem::getRecordedChunkCount() const
    {
        return _pRecording != nullptr ? _pRecording->_pRecorder->getFile().getChunks().size() : 0;
    }

    uint32 ReplaySubsystem::getRecordedTickCount() const
    {
        if ( _pRecording == nullptr )
            return 0;
        // 기록 중에는 키 복원이 없어 세계 틱이 시작 틱 아래로 내려가지 않는다. 장면이 내려가 0 이 된 틱은 다음 `update` 가 기록을 멈춘다.
        const uint32 tick      = _pRecording->_world.getTick();
        const uint32 startTick = _pRecording->_pRecorder->getStartTick();
        return tick > startTick ? tick - startTick : 0;
    }

    void ReplaySubsystem::recordSeed( uint32 seed )
    {
        if ( _pRecording != nullptr )
            _pRecording->_pRecorder->recordSeed( seed );
    }

    void ReplaySubsystem::update( float32 deltaSeconds )
    {
        if ( _bLaunchPending != SW_FALSE )
            startLaunchRequest();
        if ( _pPlayback != nullptr )
            updatePlayback();
        if ( _pRecording == nullptr )
            return;
        Recording& recording = *_pRecording;
        // 먼저 본다: 붙어 있으면 조종 시스템이 살아 있으니 그 장면(관리자)도 살아 있다.
        if ( recording._pRecorder->isAttached() == false )
        {
            SW_LOG_ERROR_ID( "ReplaySubsystem.RecorderDropped", "Replay recording stopped: the control system of the scene went away (scene unloaded or system replaced) and no longer feeds the recorder" );
            stopRecording();
            return;
        }
        if ( ReplaySubsystemInternal::findActiveManager() != &recording._manager )
        {
            SW_LOG_WARNING_ID( "ReplaySubsystem.SceneChanged", "Replay recording stopped: the active scene changed (a replay covers one scene)" );
            stopRecording();
            return;
        }
        const SceneStreamingSubsystem& streaming = recording._manager.getSubsystem<SceneStreamingSubsystem>();
        if ( streaming.getChangeSerial() != recording._streamingSerial )
        {
            streaming.collectLoadedCellKeysSince( recording._streamingSerial, recording._listArrival );
            recording._streamingSerial = streaming.getChangeSerial();
            for ( const uint64 cellKey : recording._listArrival )
            {
                recording._pRecorder->recordArrival( cellKey );
            }
        }
        (void)recording._pRecorder->captureKeyIfDue( deltaSeconds ); // 찍지 못하면 기록기가 오류를 남겼다. 기록은 잇는다
    }
} // namespace sw
