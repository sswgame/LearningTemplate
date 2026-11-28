#include "pch.h"

#include "GameFramework/Runtime/Character/Replay/ReplaySubsystem.h"

#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Replay/ReplayFile.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneStreamingSubsystem.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "GameFramework/Runtime/Character/Control/ControlSystem.h"
#include "GameFramework/Runtime/Character/Control/Controller/ControlSceneRewindWorld.h"
#include "GameFramework/Runtime/Character/Replay/ReplayRecorder.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct ReplaySubsystemInternal
        {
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

    ReplaySubsystem::ReplaySubsystem( GameInstance& instance )
        : _instance{ instance }
        , _pRecording{}
        , _seedSink{ SW_DELEGATE_METHOD( WorldSeedSink::DrawnDelegate, &ReplaySubsystem::recordSeed, this ) }
    {
    }

    ReplaySubsystem::~ReplaySubsystem() = default;

    expected<void> ReplaySubsystem::startRecording( uint32 keyIntervalTicks )
    {
        if ( _pRecording != nullptr )
            return unexpected( Error{ ErrorKind::AlreadyExists, "a replay is already being recorded" } );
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
        if ( _pRecording == nullptr )
            return;
        // shortcut: 활성 장면이 바뀐 뒤에는 옛 관리자를 건드리지 않는다(이미 사라졌을 수 있다). 옛 장면이 살아 남는 흐름(추가 장면)이 생기면 장면 무효화 알림으로 뗀다.
        if ( ReplaySubsystemInternal::findActiveManager() == &_pRecording->_manager )
        {
            ControlSystem* const pControl = ControlSystem::find( _pRecording->_manager );
            if ( pControl != nullptr && pControl->findReplayRecorder() == _pRecording->_pRecorder.get() )
                pControl->detachReplayRecorder();
        }
        _pRecording.reset();
    }

    expected<void> ReplaySubsystem::saveRecording( const AbsolutePath& path )
    {
        if ( _pRecording == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "no replay is being recorded" } );
        const ReplayFile file = _pRecording->_pRecorder->getFile();
        stopRecording();
        if ( file.saveToFile( path ) == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "the replay file could not be written", path.c_str() } );
        return {};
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
        if ( _pRecording == nullptr )
            return;
        Recording& recording = *_pRecording;
        if ( ReplaySubsystemInternal::findActiveManager() != &recording._manager )
        {
            SW_LOG_WARNING_ID( "ReplaySubsystem.SceneChanged", "Replay recording stopped: the active scene changed (a replay covers one scene)" );
            stopRecording();
            return;
        }
        const ControlSystem* const pControl = ControlSystem::find( recording._manager );
        if ( pControl == nullptr || pControl->findReplayRecorder() != recording._pRecorder.get() )
        {
            SW_LOG_ERROR_ID( "ReplaySubsystem.RecorderDropped", "Replay recording stopped: the control system of the scene was replaced and no longer feeds the recorder" );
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
