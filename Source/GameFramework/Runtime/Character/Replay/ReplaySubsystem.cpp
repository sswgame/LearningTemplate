#include "pch.h"

#include "GameFramework/Runtime/Character/Replay/ReplaySubsystem.h"

#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Log/Logger.h"

#include "Engine/Config/GameTimeScaleSubsystem.h"
#include "Engine/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Replay/ReplayFile.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneStreamingSubsystem.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "GameFramework/Runtime/Character/Control/ControlSystem.h"
#include "GameFramework/Runtime/Character/Control/Controller/ControlSceneRewindWorld.h"
#include "GameFramework/Runtime/Character/Replay/ReplayPlayer.h"
#include "GameFramework/Runtime/Character/Replay/ReplayRecorder.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct ReplaySubsystemInternal
        {
            // 탐색 중 프레임 하나에 다시 돌 틱 수의 상한. 되감기 막대(`IntentRewindConfig::_intervalTicks` 기본값)와 같은 60 틱이면 키 간격 하나를 한 프레임에 덮는다.
            static constexpr uint32 kSeekTicksPerFrame = 60;

            static GameObjectManager* findActiveManager()
            {
                SceneSubsystem* const pSceneManager = game::findSubsystem<SceneSubsystem>();
                Scene* const          pScene        = pSceneManager != nullptr ? pSceneManager->getActiveScene() : nullptr;
                return pScene != nullptr ? pScene->getObjectManager() : nullptr;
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
    {
    }

    ReplaySubsystem::~ReplaySubsystem() = default;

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
        _pPlayback.reset();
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
            stopPlayback();
            return;
        }
        playback._player.update();
        if ( playback._player.hasDiverged() )
        {
            stopPlayback(); // 재생기가 `Replay.Diverged` 를 남겼다
            return;
        }
        if ( playback._player.isFinished() )
        {
            SW_LOG_INFO_ID( "ReplaySubsystem.PlaybackFinished", "Replay playback finished at tick %#", playback._player.getEndTick() );
            stopPlayback();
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

    void ReplaySubsystem::recordSeed( uint32 seed )
    {
        if ( _pRecording != nullptr )
            _pRecording->_pRecorder->recordSeed( seed );
    }

    void ReplaySubsystem::update( float32 deltaSeconds )
    {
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
