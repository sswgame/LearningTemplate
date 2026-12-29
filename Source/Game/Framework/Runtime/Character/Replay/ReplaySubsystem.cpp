#include "pch.h"

#include "Game/Framework/Runtime/Character/Replay/ReplaySubsystem.h"

#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Base/Subsystem/QuitRequestSubsystem.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Replay/ReplayFile.h"
#include "Engine/World/Replay/ReplayLaunchSubsystem.h"
#include "Engine/World/Scene/GameObjectHash.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Base/Save/IGameStateHost.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"
#include "Game/Framework/Runtime/Character/Camera/PhotoModeCamera.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/ControlSceneRewindTarget.h"
#include "Game/Framework/Runtime/Character/Replay/ReplayPlayer.h"
#include "Game/Framework/Runtime/Character/Replay/ReplayRecorder.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Network/DevOnlineExtension.h"

namespace sw
{
    namespace
    {
        struct ReplaySubsystemInternal
        {
            // 탐색 중 프레임 하나에 다시 돌 틱 수의 상한. 되감기 막대(`IntentRewindDesc::_intervalTicks` 기본값)와 같은 60 틱이면 키 간격 하나를 한 프레임에 덮는다.
            static constexpr uint32      kSeekTicksPerFrame = 60;
            static constexpr const utf8* kFreeCameraName    = "ReplayFreeCamera";
            // 명령줄 기록(`-replayRecord`)의 키 간격. 탐색 상한과 같은 60 틱이면 어느 틱이든 한 프레임 안에 닿는다.
            static constexpr uint32 kLaunchKeyIntervalTicks = 60;

            static GameObjectManager* findActiveManager()
            {
                return game::ActiveSceneUtil::findActiveObjectManager();
            }

            /** @brief 명령줄 기록 · 재생의 결과로 프로세스를 끝냅니다. 실패는 앞서 걸린 정상 종료(`quit` · 창 닫기)를 덮고, 먼저 걸린 실패 코드는 그대로 둔다. */
            static void requestQuit( ProcessExitCode exitCode )
            {
                QuitRequestSubsystem* const pQuit = GameInstanceSubsystem::findSubsystem<QuitRequestSubsystem>();
                if ( pQuit != nullptr && pQuit->getExitCode() == ProcessExitCode::Passed )
                    pQuit->replaceRequest( exitCode );
            }
        };

        /**
         * @struct ReplayOtherBuildDevExtension
         * @brief 다른 빌드가 기록한 리플레이를 트는 개발 허용입니다(`DevOnlineExtension.h`). 값이 걸려 있지 않은 구성(배포)은 거절한다.
         * @details 한 기록을 x64 와 ARM64 서버에서 틀어 결정성을 견주는 데 쓴다. 빌드 id 는 링크마다 달라 이 허용이 없으면 견줄 수 없다.
         */
        struct ReplayOtherBuildDevExtension
        {
            static SW_DECLARE_REGISTRATION_SLOT( getDevOnline, const ReplayOtherBuildDevExtension );
        };

        constexpr ReplayOtherBuildDevExtension kReplayOtherBuildDevExtension{};
    } // namespace

    SW_DEFINE_DEV_ONLINE_EXTENSION( ReplayOtherBuildDevExtension, "a replay recorded by another build" )
    SW_REGISTER_DEV_ONLINE_EXTENSION( ReplayOtherBuildDevExtension, kReplayOtherBuildDevExtension );

    struct ReplaySubsystem::Recording
    {
        GameObjectManager&         _manager;
        ControlSceneRewindTarget   _world;
        unique_ptr<ReplayRecorder> _pRecorder;         ///< 세계 주소를 빌린다(이 묶음이 힙에 있어 흔들리지 않는다)
        uint64                     _streamingSerial;   ///< 도착을 마지막으로 거둔 스트리밍 번호(`SceneStreamingSubsystem::getChangeSerial`)
        vector<uint64>             _listArrival;       ///< 거둔 셀 키(프레임마다 다시 쓴다)
        vector<uint8>              _killcamKey;        ///< 킬캠이 돌아올 죽은 자리의 키(킬캠 중이 아니면 비었다)
        vector<GameObjectHash>     _listKillcamObject; ///< 죽은 자리의 오브젝트별 해시(복귀한 자리와 견주고, 다르면 오브젝트 이름을 남긴다)

        // 세계의 고정 dt 는 되감기 세션(`stepTick`)만 쓴다. 기록 · 재생은 틱마다 기록한 dt 로 돈다.
        // 이 세계는 틀 트랙을 읽지 않아(`loadRecording` 을 부르지 않는다) 킬캠 복귀의 키 복원이 폰을 의도 재생에 넘기지 않는다.
        Recording( IGameStateHost& instance, GameObjectManager& manager )
            : _manager{ manager }
            , _world{ instance, manager, constant::time::kDefaultFixedStepSeconds }
            , _pRecorder{}
            , _streamingSerial{ 0 }
            , _listArrival{}
            , _killcamKey{}
            , _listKillcamObject{}
        {
        }
    };

    struct ReplaySubsystem::Playback
    {
        GameObjectManager&       _manager;
        ReplayFile               _file;
        ControlSceneRewindTarget _world;
        ReplayPlayer             _player;             ///< 파일 · 세계 주소를 빌린다(위 칸이 먼저 서고 늦게 사라진다)
        GameObjectHandle         _freeCamera;         ///< 재생 카메라 오브젝트(자유 시점이 꺼져 있으면 빈 핸들)
        Subscription             _freeCameraCut;      ///< 재생 카메라가 쥔 컷 자리
        CameraPose               _freeCameraBase;     ///< 자유 시점을 켤 때 화면 카메라의 렌즈 · 후처리(움직임이 그 위에 자리 · 시선 · 시야각을 덮는다)
        PhotoModeCamera          _freeCameraMotion;   ///< 재생 카메라의 자리 · 시선 · 시야각(키 복원 뒤 다시 세울 값이기도 하다)
        PhotoModeControls        _freeCameraControls; ///< 재생 카메라를 움직이는 포토 모드 조작 맵
        Subscription             _pauseRequest;       ///< 호스트의 게임 시간을 0 으로 붙잡는다. 맨 먼저 풀린다
        Subscription             _sceneUpdateHold;    ///< 호스트 프레임이 재생 중인 씬을 틱하지 않게 한다 — 씬은 재생 세계만 돌린다(`SceneSubsystem::suspendActiveSceneUpdate`)
        uint8                    _bFreeCamera : 1;

        Playback( IGameStateHost& instance, GameObjectManager& manager, ReplayFile file )
            : _manager{ manager }
            , _file{ std::move( file ) }
            , _world{ instance, manager, constant::time::kDefaultFixedStepSeconds }
            , _player{}
            , _freeCamera{}
            , _freeCameraCut{}
            , _freeCameraBase{}
            , _freeCameraMotion{}
            , _freeCameraControls{}
            , _pauseRequest{}
            , _sceneUpdateHold{}
            , _bFreeCamera{ SW_FALSE }
        {
        }
    };

    ReplaySubsystem::ReplaySubsystem( IGameStateHost& instance, const GameSceneSubsystem& sceneFlow )
        : _instance{ instance }
        , _sceneFlow{ sceneFlow }
        , _pRecording{}
        , _pPlayback{}
        , _seedSink{ SW_DELEGATE_METHOD( WorldSeedSink::DrawnDelegate, &ReplaySubsystem::recordSeed, this ) }
        , _launchRecordPath{}
        , _launchRecordTickLimit{ 0 }
        , _lastPlaybackEnd{ ReplayPlaybackEnd::None }
        , _lastDivergedObjects{}
        , _bLaunchPending{ SW_TRUE }
        , _bExitAfterPlay{ SW_FALSE }
    {
    }

    ReplaySubsystem::~ReplaySubsystem() = default;

    void ReplaySubsystem::shutdownSubsystem()
    {
        if ( _launchRecordPath.empty() == false && writeLaunchRecord() == false )
            ReplaySubsystemInternal::requestQuit( ProcessExitCode::Failed );
        stopRecording();
        stopPlayback();
    }

    bool ReplaySubsystem::writeLaunchRecord()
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
            SW_LOG_ERROR_ID( "ReplaySubsystem.LaunchRecordNotWritten", "Replay recording requested by -replayRecord was not written to '%#': %#", _launchRecordPath.c_str(), written.error() );
        _launchRecordPath      = AbsolutePath{};
        _launchRecordTickLimit = 0;
        return written.has_value();
    }

    void ReplaySubsystem::startLaunchRequest()
    {
        // 리플레이 하나는 씬 하나다. 첫 씬이 서고 맡긴 이동이 없을 때 건다(곧 내려갈 씬에 걸지 않는다).
        const GameObjectManager* const pManager = ReplaySubsystemInternal::findActiveManager();
        if ( pManager == nullptr || _sceneFlow.hasPendingSceneLoad() )
            return;
        // 메시 · 클립은 워커가 읽어 도착하는 틱이 실행마다 다르다. 덜 온 씬에서 시작하면 기록에 그 틱이 들고, 이미 다 읽은 재생의 첫 틱이 갈린다.
        if ( pManager->getPrimitiveRegistry().countAssetWaiters() > 0 || pManager->getSubsystem<SceneNavigationSubsystem>().getWaitingMeshCount() > 0 )
            return;
        _bLaunchPending                = SW_FALSE;
        ReplayLaunchSubsystem* pLaunch = GameInstanceSubsystem::findSubsystem<ReplayLaunchSubsystem>();
        if ( pLaunch == nullptr )
        {
            SW_LOG_ERROR_ID( "ReplaySubsystem.LaunchSubsystemMissing", "ReplayLaunchSubsystem is not visible from the game scope - command-line replay requests cannot be honoured" );
            return;
        }
        if ( pLaunch->readCommandLine() == false )
        {
            ReplaySubsystemInternal::requestQuit( ProcessExitCode::Failed ); // 읽기가 까닭을 남겼다
            return;
        }
        if ( pLaunch->getRecordPath().empty() == false )
        {
            const expected<void> started = startRecording( ReplaySubsystemInternal::kLaunchKeyIntervalTicks );
            if ( started.has_value() == false )
            {
                SW_LOG_ERROR_ID( "ReplaySubsystem.LaunchRecordNotStarted", "-replayRecord could not start recording: %#", started.error() );
                ReplaySubsystemInternal::requestQuit( ProcessExitCode::Failed );
                return;
            }
            _launchRecordPath      = pLaunch->getRecordPath();
            _launchRecordTickLimit = pLaunch->getRecordTickLimit();
            SW_LOG_INFO_ID( "ReplaySubsystem.LaunchRecordStarted", "Replay recording requested by -replayRecord started (written to '%#' when the game ends)", _launchRecordPath.c_str() );
            return;
        }
        if ( pLaunch->getPlayPath().empty() )
            return;
        expected<ReplayFile> read = readFile( pLaunch->getPlayPath() );
        if ( read.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ReplaySubsystem.LaunchPlayRefused", "-replay could not read '%#': %# - the game quits", pLaunch->getPlayPath().c_str(), read.error() );
            ReplaySubsystemInternal::requestQuit( ProcessExitCode::LoadError );
            return;
        }
        const expected<void> started = startPlayback( std::move( *read ) );
        if ( started.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ReplaySubsystem.LaunchPlayNotStarted", "-replay could not start playing '%#': %# - the game quits", pLaunch->getPlayPath().c_str(), started.error() );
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
            return unexpected( Error{ ErrorType::AlreadyExists, "a replay is already being recorded" } );
        if ( _pPlayback != nullptr )
            return unexpected( Error{ ErrorType::AlreadyExists, "a replay is playing - the scene is driven by the player" } );
        GameObjectManager* const pManager = ReplaySubsystemInternal::findActiveManager();
        if ( pManager == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "there is no active scene to record" } );
        const optional<uint64> buildID = ModuleRegistrationHostSubsystem::findThisBuildID();
        if ( buildID.has_value() == false )
            return unexpected( Error{ ErrorType::Unsupported, "this build has no build id to stamp the replay with" } );

        // 세계의 틱은 조종 시스템의 틱이다. 시스템이 없으면 먼저 붙여야 첫 키 틱과 붙이는 틱이 같다.
        ControlSystem&           control    = ControlSystem::getOrCreate( *pManager );
        unique_ptr<Recording>    pRecording = make_unique<Recording>( _instance, *pManager );
        expected<ReplayRecorder> started    = ReplayRecorder::start( *buildID, pRecording->_world, keyIntervalTicks );
        if ( started.has_value() == false )
            return unexpected( started.error() );
        pRecording->_pRecorder = make_unique<ReplayRecorder>( std::move( *started ) );
        if ( control.attachReplayRecorder( *pRecording->_pRecorder ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the control system refused the recorder (see the error above)" } );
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
            return unexpected( Error{ ErrorType::NotFound, "no replay is being recorded" } );
        if ( isKillcam() )
            return unexpected( Error{ ErrorType::AlreadyExists, "a killcam is playing - the recording resumes when it returns" } );
        ReplayFile file = _pRecording->_pRecorder->takeFile(); // 기록기는 바로 버려진다
        stopRecording();
        return file;
    }

    expected<void> ReplaySubsystem::startPlayback( ReplayFile file )
    {
        if ( _pRecording != nullptr )
            return unexpected( Error{ ErrorType::AlreadyExists, "a replay is being recorded - save it before playing one" } );
        GameObjectManager* const pManager = ReplaySubsystemInternal::findActiveManager();
        if ( pManager == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "there is no active scene to play into" } );
        stopPlayback();
        return openPlayback( *pManager, std::move( file ) );
    }

    expected<void> ReplaySubsystem::openPlayback( GameObjectManager& manager, ReplayFile file )
    {
        GameTimeScaleSubsystem* const pTimeScale = GameInstanceSubsystem::findSubsystem<GameTimeScaleSubsystem>();
        if ( pTimeScale == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "there is no game time service to hold the host's scene tick" } );
        unique_ptr<Playback> pPlayback = make_unique<Playback>( _instance, manager, std::move( file ) );
        if ( pPlayback->_player.open( pPlayback->_file, &pPlayback->_world, ReplaySubsystemInternal::kSeekTicksPerFrame ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the replay could not be opened (see the error above)" } );
        pPlayback->_pauseRequest      = pTimeScale->addPauseRequest( GamePauseReason::Host );
        SceneSubsystem* const pScenes = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
        if ( pScenes != nullptr )
            pPlayback->_sceneUpdateHold = pScenes->suspendActiveSceneUpdate();
        _pPlayback       = std::move( pPlayback );
        _lastPlaybackEnd = ReplayPlaybackEnd::None;
        return {};
    }

    expected<void> ReplaySubsystem::startKillcam( Duration length )
    {
        if ( _pRecording == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "no replay is being recorded - the killcam replays the recording" } );
        if ( _pPlayback != nullptr )
            return unexpected( Error{ ErrorType::AlreadyExists, "a killcam is already playing" } );
        Recording& recording = *_pRecording;
        if ( recording._pRecorder->isAttached() == false || ReplaySubsystemInternal::findActiveManager() != &recording._manager )
            return unexpected( Error{ ErrorType::NotFound, "the recorded scene went away (the recording stops this frame)" } );

        // 죽은 자리를 키로 찍고 표시한다. 재생기도 이 틱에서 같은 키로 돌아가므로 기록은 복귀 뒤로 그대로 이어진다.
        ControlSystem::collectStateObjects( recording._manager, recording._listKillcamObject );
        if ( recording._pRecorder->captureRestorePoint( recording._killcamKey ) == false )
            return unexpected( Error{ ErrorType::ExternalFailure, "the key of the death tick could not be captured" } );
        // 킬캠은 지난 틱을 다시 돈다. 그 틱들이 기록에 다시 들지 않게 기록기를 먼저 뗀다(뗀 틱에 다시 붙는다, `ReplayRecorder::getAttachTick`).
        ControlSystem::getOrCreate( recording._manager ).detachReplayRecorder();
        expected<void> opened = openPlayback( recording._manager, recording._pRecorder->getFile() );
        if ( opened.has_value() )
        {
            ReplayPlayer& player = _pPlayback->_player;
            if ( player.seek( player.findTickBeforeEnd( length ) ) == false )
                opened = unexpected( Error{ ErrorType::InvalidArgument, "the killcam could not seek into the recording (see the error above)" } );
        }
        if ( opened.has_value() == false )
        {
            // 열다 만 재생도 장면을 지난 키로 되돌렸을 수 있다. 죽은 자리로 돌아가 기록을 잇는다.
            if ( _pPlayback != nullptr )
                stopPlayback();
            else
                returnFromKillcam();
        }
        return opened;
    }

    void ReplaySubsystem::returnFromKillcam()
    {
        Recording& recording = *_pRecording;
        if ( ReplaySubsystemInternal::findActiveManager() != &recording._manager )
        {
            SW_LOG_WARNING_ID( "ReplaySubsystem.SceneChanged", "Replay recording stopped: the active scene changed during the killcam (a replay covers one scene)" );
            stopRecording();
            return;
        }
        const uint32  deathTick = recording._pRecorder->getAttachTick();
        vector<uint8> key       = std::move( recording._killcamKey );
        recording._killcamKey.clear();
        if ( recording._world.restoreKey( deathTick, key ) == false )
        {
            SW_LOG_ERROR_ID( "ReplaySubsystem.KillcamKeyNotRestored", "Replay killcam: the key of death tick %# could not be restored - the recording stops", deathTick );
            stopRecording();
            return;
        }
        // 재생기는 이 틱에서 같은 키로 돌아가므로 해시가 달라도 기록은 맞다. 다르면 키 복원이 상태를 잃는 것이라 플레이어가 본 게임이 바뀐다.
        // 두 목록이 한 프로세스에 다 있으므로 리플레이 요약(이름 해시) 대신 이름 그대로 견준다.
        vector<GameObjectHash> listRestored;
        ControlSystem::collectStateObjects( recording._manager, listRestored );
        const uint64   restoredHash = GameObjectHash::fold( listRestored );
        const uint64   deathHash    = GameObjectHash::fold( recording._listKillcamObject );
        vector<string> listDiffering;
        if ( GameObjectHash::tryGetDifferingObjects( recording._listKillcamObject, listRestored, listDiffering ) )
        {
            const string differing = StringUtil::join( listDiffering, ", " );
            SW_LOG_ERROR_ID( "ReplaySubsystem.KillcamStateDiffers", "Replay killcam: the state restored at death tick %# hashes %# but was %# before the killcam, differing objects: %# - the key snapshot loses state",
                             deathTick, restoredHash, deathHash, differing.c_str() );
        }
        recording._listKillcamObject.clear();
        if ( ControlSystem::getOrCreate( recording._manager ).attachReplayRecorder( *recording._pRecorder ) == false )
        {
            stopRecording(); // 조종 시스템이 까닭을 남겼다
            return;
        }
        // 킬캠 동안 오른 조각은 지난 틱을 돈 장면의 것이다. 도착은 복귀한 뒤에 오른 것만 적는다.
        recording._streamingSerial = recording._manager.getSubsystem<SceneStreamingSubsystem>().getChangeSerial();
        SW_LOG_INFO_ID( "ReplaySubsystem.KillcamReturned", "Replay killcam: returned to death tick %# (state hash %#), recording resumes", deathTick, restoredHash );
    }

    expected<void> ReplaySubsystem::seekPlayback( uint32 tick )
    {
        if ( _pPlayback == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "no replay is playing" } );
        if ( _pPlayback->_player.seek( tick ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the replay could not seek there (see the error above)" } );
        return {};
    }

    expected<void> ReplaySubsystem::setPlaybackTicksPerFrame( uint32 ticksPerFrame )
    {
        if ( _pPlayback == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "no replay is playing" } );
        _pPlayback->_player.setTicksPerFrame( ticksPerFrame );
        return {};
    }

    expected<void> ReplaySubsystem::setFreeCamera( bool bFreeCamera )
    {
        if ( _pPlayback == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "no replay is playing" } );
        Playback& playback = *_pPlayback;
        if ( bFreeCamera == ( playback._bFreeCamera != SW_FALSE ) )
            return {};
        if ( bFreeCamera == false )
        {
            destroyFreeCamera();
            playback._bFreeCamera = SW_FALSE;
            return {};
        }
        const CameraRegistry&  cameras = playback._manager.getCameraRegistry();
        const CameraComponent* pView   = cameras.getCutCamera();
        if ( pView == nullptr )
            pView = cameras.selectCamera( CameraRole::Game );
        if ( pView == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "the scene has no game camera to start the free camera from" } );
        // 조작 맵이 없으면 움직이지 못하는 자유 시점을 켜지 않는다(까닭은 조작이 남겼다).
        if ( playback._freeCameraControls.start() == false )
            return unexpected( Error{ ErrorType::ExternalFailure, "the photo mode controls could not start (see the error above)" } );
        playback._freeCameraBase = CameraPose::makePoseFromCamera( *pView ); // 월드 값이라 부모에 붙은 뷰 카메라도 같은 시선이다
        playback._freeCameraMotion.begin( playback._freeCameraBase );
        playback._bFreeCamera = SW_TRUE;
        spawnFreeCamera();
        if ( playback._bFreeCamera == SW_FALSE )
            return unexpected( Error{ ErrorType::ExternalFailure, "the free camera object could not be created (see the error above)" } );
        return {};
    }

    expected<void> ReplaySubsystem::setFreeCameraPose( const float3& position, const float3& rotation )
    {
        if ( _pPlayback == nullptr || _pPlayback->_bFreeCamera == SW_FALSE )
            return unexpected( Error{ ErrorType::NotFound, "the free camera is off" } );
        Playback&  playback = *_pPlayback;
        CameraPose pose     = playback._freeCameraMotion.makePose( playback._freeCameraBase );
        pose._position      = position;
        pose._rotation      = quaternion::makeFromYawPitchRoll( rotation._y, rotation._x, rotation._z ); // 회전 칸은 `getEulerAngles` 차례(피치 · 요 · 롤)다
        playback._freeCameraMotion.begin( pose );
        applyFreeCameraPose();
        return {};
    }

    void ReplaySubsystem::applyFreeCameraPose()
    {
        Playback&              playback = *_pPlayback;
        GameObject* const      pObject  = playback._manager.resolveGameObject( playback._freeCamera );
        CameraComponent* const pCamera  = pObject != nullptr ? pObject->getComponent<CameraComponent>() : nullptr;
        if ( pCamera != nullptr )
            CameraPose::applyToCamera( *pCamera, playback._freeCameraMotion.makePose( playback._freeCameraBase ) );
    }

    void ReplaySubsystem::moveFreeCamera()
    {
        Playback& playback = *_pPlayback;
        if ( playback._bFreeCamera == SW_FALSE )
            return;
        // 재생 중에는 게임 시간이 멈춰 있으니(호스트 정지) 실제 경과로 움직인다. 포토 모드와 같은 규칙이다.
        const float32 unscaledDeltaTime = GameInstanceSubsystem::getSubsystem<GameTimeScaleSubsystem>().getUnscaledDeltaTime().count();
        playback._freeCameraMotion.applyInput( playback._freeCameraControls.read( unscaledDeltaTime ), unscaledDeltaTime );
        applyFreeCameraPose();
    }

    bool ReplaySubsystem::isFreeCamera() const
    {
        return _pPlayback != nullptr && _pPlayback->_bFreeCamera != SW_FALSE;
    }

    void ReplaySubsystem::spawnFreeCamera()
    {
        Playback& playback = *_pPlayback;
        if ( playback._bFreeCamera == SW_FALSE || playback._manager.resolveGameObject( playback._freeCamera ) != nullptr )
            return;
        GameObject* const      pObject = playback._manager.createGameObject( hashed_string( ReplaySubsystemInternal::kFreeCameraName ) );
        CameraComponent* const pCamera = pObject != nullptr ? pObject->addComponent<CameraComponent>() : nullptr;
        if ( pCamera == nullptr )
        {
            SW_LOG_ERROR_ID( "ReplaySubsystem.FreeCameraNotCreated", "Replay free camera: the camera object could not be created - the free camera is off" );
            playback._manager.destroyGameObject( pObject );
            playback._freeCameraControls.stop();
            playback._freeCameraMotion.end();
            playback._bFreeCamera = SW_FALSE;
            return;
        }
        // 파생 오브젝트라 상태 해시 · 키 스냅샷 · 세이브가 건너뛴다. 재생 카메라가 기록과 견주는 상태에 끼면 재생이 거짓으로 갈라진다.
        pObject->setTransient( true );
        pCamera->setRole( CameraRole::Game );
        CameraPose::applyToCamera( *pCamera, playback._freeCameraMotion.makePose( playback._freeCameraBase ) );
        playback._manager.getCameraRegistry().setCutCamera( playback._freeCameraCut, pCamera );
        playback._freeCamera = pObject->getHandle();
    }

    void ReplaySubsystem::destroyFreeCamera()
    {
        Playback& playback = *_pPlayback;
        playback._freeCameraControls.stop();
        playback._freeCameraMotion.end();
        playback._freeCameraCut.reset();
        // 장면이 바뀌었으면 그 장면의 오브젝트는 만지지 않는다(내려갔으면 함께 사라졌다).
        if ( ReplaySubsystemInternal::findActiveManager() == &playback._manager )
            playback._manager.destroyGameObject( playback._freeCamera );
        playback._freeCamera = GameObjectHandle{};
    }

    void ReplaySubsystem::stopPlayback()
    {
        endPlayback( ReplayPlaybackEnd::Stopped );
    }

    void ReplaySubsystem::endPlayback( ReplayPlaybackEnd end )
    {
        if ( _pPlayback == nullptr )
            return;
        destroyFreeCamera();
        _pPlayback.reset();
        _lastPlaybackEnd = end;
        if ( end != ReplayPlaybackEnd::Diverged )
            _lastDivergedObjects.clear();
        if ( _pRecording != nullptr )
            returnFromKillcam(); // 기록 중의 재생은 킬캠뿐이다
    }

    bool ReplaySubsystem::isPlayingInGame()
    {
        const ReplaySubsystem* const pReplay = GameInstanceSubsystem::findSubsystem<ReplaySubsystem>();
        return pReplay != nullptr && pReplay->isPlaying();
    }

    const ReplayPlayer* ReplaySubsystem::findPlayer() const
    {
        return _pPlayback != nullptr ? &_pPlayback->_player : nullptr;
    }

    optional<uint32> ReplaySubsystem::findPlaybackTick() const
    {
        if ( _pPlayback == nullptr )
            return nullopt;
        return _pPlayback->_player.getTick() - _pPlayback->_player.getFirstTick();
    }

    bool ReplaySubsystem::isSeeking() const
    {
        return _pPlayback != nullptr && _pPlayback->_player.isSeeking();
    }

    expected<ReplayFile> ReplaySubsystem::readFile( const AbsolutePath& path )
    {
        // 파일은 바깥 입력이다. 크기 · 잘림 · 판 · 빌드는 읽는 경계(`ReplayFile::readFile`)가 보고 거절하면 까닭을 남긴다.
        const optional<uint64> buildID = ModuleRegistrationHostSubsystem::findThisBuildID();
        if ( buildID.has_value() == false )
            return unexpected( Error{ ErrorType::Unsupported, "this build has no build id to check the replay against" } );
        // 배포는 다른 빌드의 기록을 거절한다. 개발 구성은 알리고 튼다 — 재생기가 틱마다 기록한 상태 해시와 견주어 갈라지면 멈춘다(`Replay.Diverged`).
        const optional<uint64> expectedBuildID = DevOnlineExtension<ReplayOtherBuildDevExtension>::isRegistered() ? optional<uint64>{} : buildID;
        ReplayFile             file;
        if ( file.readFile( path, expectedBuildID ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the replay file was refused (see the error above)", path.c_str() } );
        if ( file.getBuildID() != *buildID )
        {
            SW_LOG_WARNING_ID( "ReplaySubsystem.OtherBuild", "Replay '%#' was recorded by build %# and this build is %# - a divergence may come from code changes between the two builds", path.c_str(),
                               file.getBuildID(), *buildID );
        }
        return file;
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
        spawnFreeCamera(); // 탐색의 키 복원이 장면을 다시 지었으면 재생 카메라를 다시 세운다
        moveFreeCamera();
        if ( playback._player.hasDiverged() )
        {
            _lastDivergedObjects = playback._player.getDivergedObjects(); // 재생기는 아래에서 사라진다
            endPlayback( ReplayPlaybackEnd::Diverged );                   // 재생기가 `Replay.Diverged` 를 남겼다
            finishLaunchPlayback( false );
            return;
        }
        if ( playback._player.isFinished() )
        {
            if ( isKillcam() == false ) // 킬캠은 복귀가 `ReplaySubsystem.KillcamReturned` 를 남긴다
                SW_LOG_INFO_ID( "ReplaySubsystem.PlaybackFinished", "Replay playback finished at tick %#", playback._player.getEndTick() );
            endPlayback( ReplayPlaybackEnd::Finished );
            finishLaunchPlayback( true );
        }
    }

    uint32 ReplaySubsystem::getRecordingStartTick() const
    {
        return _pRecording != nullptr ? _pRecording->_pRecorder->getStartTick() : 0;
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
        // 킬캠이 지난 틱을 다시 돌며 뽑은 씨앗은 이미 그 틱에 적혀 있다.
        if ( _pRecording != nullptr && _pPlayback == nullptr )
            _pRecording->_pRecorder->recordSeed( seed );
    }

    void ReplaySubsystem::update( GameSeconds deltaTime )
    {
        if ( _bLaunchPending != SW_FALSE )
            startLaunchRequest();
        if ( _pPlayback != nullptr )
            updatePlayback();
        // 킬캠 중에는 기록기가 떨어져 있고 장면이 지난 틱을 돈다. 끊김 검사 · 도착 · 키 찍기는 복귀한 뒤에 한다.
        if ( _pRecording == nullptr || _pPlayback != nullptr )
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
        (void)recording._pRecorder->captureKeyIfDue( deltaTime ); // 찍지 못하면 기록기가 오류를 남겼다. 기록은 잇는다
        // 틱 수로 끝내는 명령줄 기록(`-replayRecordTicks`) — 벽시계가 아니라 돈 틱으로 끝나 기동이 느린 기계에서도 같은 길이다.
        const bool bLimitReached = _launchRecordTickLimit != 0 && recording._world.getTick() - recording._pRecorder->getStartTick() >= _launchRecordTickLimit;
        if ( bLimitReached )
            ReplaySubsystemInternal::requestQuit( writeLaunchRecord() ? ProcessExitCode::Passed : ProcessExitCode::Failed );
    }
} // namespace sw
