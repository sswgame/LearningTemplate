#include "pch.h"

#include "Dev/Tools/DevToolsHostSubsystem.h"

#include "Core/Base/BuildConfig.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/AssetReload/ConfigHotReloadSubsystem.h"
#include "Dev/Tools/AssetReload/ContentFolderWatcher.h"
#include "Dev/Tools/AssetReload/HotReloadTrackerSubsystem.h"
#include "Dev/Tools/Console/DebugKeyActionsSubsystem.h"
#include "Dev/Tools/Console/DevConsoleHost.h"
#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"
#include "Dev/Tools/DevToolsArguments.h"
#include "Dev/Tools/DevToolsVariables.h"
#include "Dev/Tools/Diagnostics/FileReadDiagnostics.h"
#include "Dev/Tools/Diagnostics/ReflectionReport.h"
#include "Dev/Tools/Feature/Interface/DevFeatureRegistrySubsystem.h"
#include "Dev/Tools/FileWatch/FileChangeWatcher.h"
#include "Dev/Tools/IDevToolsClientSubsystem.h"
#include "Dev/Tools/Maintenance/OutputCleanupSubsystem.h"
#include "Dev/Tools/Network/NetEmulationSubsystem.h"
#include "Dev/Tools/Network/NetListenLaunchSubsystem.h"
#include "Dev/Tools/Network/ServerPoseOverlaySubsystem.h"
#include "Dev/Tools/Profiling/AssetLoadProfilerSubsystem.h"
#include "Dev/Tools/Profiling/FrameProfileSessionSubsystem.h"
#include "Dev/Tools/Profiling/Memory/MemoryExportSubsystem.h"
#include "Dev/Tools/Profiling/ProfilerLaunchSubsystem.h"
#include "Dev/Tools/RenderDoc/RenderDocCapture.h"

#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Launch/Engine.h"
#include "Engine/World/Scene/SceneSubsystem.h"
#include "Engine/World/Scene/StateHashHistorySubsystem.h"

#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    /**
     * @brief `-gv_userSettingsFile=<경로>`: 사용자 설정 파일 자리입니다(비면 사용자 폴더의 usersettings.json, 무인 실행은 실행마다 새 자리).
     * @details 두 번 띄우는 실행(`Scripts/network_sessions/game_sessions.py`) ·순서 시나리오(`Test/Integration/Scenario/RunStateDirPair.cmake`)가 한 파일을 이어 쓰거나 사람의 파일을 피할 때 쓴다.
     *          배포본에는 없다 — 배포본의 자리를 가를 때는 환경 변수 `SW_USER_DATA_ROOT`(`Core/File/UserDataPath.h`)다.
     */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalDiskPath, gv_userSettingsFile, "", "사용자 설정 파일 경로 (비면 사용자 폴더의 usersettings.json)" );
    /**
     * @brief `-gv_editorStateDir=<경로>`: 에디터 상태 폴더입니다(`EditorPaths::getEditorStateFolder` 가 읽는다).
     * @details 에디터 모듈이 아니라 여기 두는 까닭은 자동화 실행의 상태 자리 검사(`AutomationUserDataSubsystem`)가 에디터 모듈이 서기 전에 값을 읽기 때문이다.
     */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalDiskPath, gv_editorStateDir, "",
                             "에디터 상태 폴더(build/State/Editor 대신, 절대 경로 또는 기동한 셸의 작업 폴더 기준 상대 경로) — 자동화가 빈 폴더로 시작할 때 쓴다 (비우면 build/State/Editor)" );

    /**
     * @brief `-gv_dumpReflection=CameraComponent,CameraRole`: 첫 프레임에 그 타입 · enum 의 등록 내용을 로그로 남깁니다(`ReflectionReport::describeType`).
     * @details 첫 프레임이라 게임 · 에디터 모듈의 타입까지 등록된 뒤다. 한 번 찍고 비운다(언리얼 `obj classes` 자리).
     */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_dumpReflection, "", "첫 프레임에 이 이름들(쉼표로 여럿)의 리플렉션 등록 내용을 로그로 남긴다 — 타입 · enum (비우면 사용 안 함)" );

    /**
     * @brief `-gv_stateHashHistory=N`: 틱마다 씬 상태 해시를 남기고 최근 N 틱을 보관합니다(0=끄기). 개발 명령 `state.hashes` 로 읽습니다.
     * @details 에디터 멀티 프로세스 재생이 전용 서버와 클라이언트 둘 다에 준다(`EditorNetPlaySessionSubsystem`).
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stateHashHistory, 0, "틱별 씬 상태 해시 이력 길이 (0=끄기)" );

    /**
     * @brief `-gv_leakWindowFullStacks`: 기준선 창을 `FullStacks` 로 엽니다(`MemoryProfiler::captureMemoryLeakBaseline`). 종료 누수 보고가 줄마다 첫 프레임(누가 할당했나)을 적습니다.
     * @details 창 안의 모든 할당이 스택을 잡아 Debug 실행이 느려진다 — 누수 출처를 찾을 때만 켠다. 꺼 두면 `TagTotals`(태그별 바이트 · 개수만)다. 값은 기준선을 잡는 순간에 읽는다.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_leakWindowFullStacks, false, "기동 뒤 누수 기준선 창을 FullStacks 로 연다 - 종료 보고가 줄마다 할당한 코드의 첫 프레임을 적는다(Debug 가 느려지므로 누수 출처를 찾을 때만)" );

    namespace
    {
        /**
         * @class StateHashRecorderSubsystem
         * @brief 기동 단계 서브시스템입니다 — 초기화 때 `-gv_stateHashHistory` 가 0 보다 크면 엔진 서비스 `StateHashHistorySubsystem` 의 용량을 그만큼 둡니다.
         * @details 서비스 범위는 기동 단계보다 먼저 서므로 초기화 때 이력이 이미 있다. 배포 호스트는 DevTools 를 링크하지 않아 늘 꺼져 있다.
         */
        class StateHashRecorderSubsystem final : public Subsystem
        {
        public:
            SW_SUBSYSTEM_NAME( "StateHashRecorderSubsystem", MemoryTag::EngineMisc );

            SubsystemInitResult initializeSubsystem() override
            {
                if ( gv_stateHashHistory <= 0 )
                    return SubsystemInitResult::Succeeded;
                StateHashHistorySubsystem* const pHistory = engine::EngineScopeUtil::findSubsystem<StateHashHistorySubsystem>();
                if ( pHistory == nullptr )
                {
                    // 켜 달라는 요청을 조용히 버리지 않는다 — 이 호스트는 이력 서비스를 세우지 않는다.
                    SW_LOG_ERROR_ID( "StateHashRecorderSubsystem.NoHistory", "-gv_stateHashHistory=%# asked for but this host has no StateHashHistorySubsystem service", static_cast<int32>( gv_stateHashHistory ) );
                    return SubsystemInitResult::Succeeded;
                }
                pHistory->setCapacity( static_cast<uint32>( gv_stateHashHistory ) );
                return SubsystemInitResult::Succeeded;
            }
        };

        struct DevToolsHostSubsystemInternal
        {
            /** @brief 누수 기준선 질의의 답입니다 — 스위치를 그 자리에서 읽는다(`MemoryProfiler::registerLeakBaselineDetailQuery`). */
            static LeakSpanDetail queryLeakBaselineDetail()
            { return gv_leakWindowFullStacks ? LeakSpanDetail::FullStacks : LeakSpanDetail::TagTotals; }

            /** @brief `-gv_dumpReflection` 요청이 있으면 그 이름들의 등록 내용을 로그로 남기고 요청을 비웁니다. */
            static void dumpPendingReflection()
            {
                const string nameList = gv_dumpReflection.get();
                if ( nameList.empty() )
                    return;
                const TypeRegistry&    registry = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
                const ReflectionReport report{ registry };
                for ( const string_view part : StringUtil::split( string_view{ nameList }, ",", StringUtil::kSplitDropEmpty ) )
                {
                    const string_view name = StringUtil::trim( part );
                    if ( name.empty() )
                        continue;
                    const hashed_string key( name );
                    const string        text = ( registry.findType( key ) == nullptr && registry.findEnum( key ) != nullptr ) ? report.describeEnum( key ) : report.describeType( key );
                    SW_LOG_INFO_ID( "Engine.ReflectionDump", "[gv_dumpReflection]\n%#", text.c_str() );
                }
                gv_dumpReflection.set( {} ); // 한 번만
            }

            /** @brief 클라이언트 전용 소스가 건 창구의 칸입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_SUBSCRIPTION_TARGET( getClientTarget, IDevToolsClientSubsystem, "DevToolsClientSubsystem" )
        };
    } // namespace

    Subscription IDevToolsClientSubsystem::subscribe( IDevToolsClientSubsystem* pPart )
    {
        return RegistrationUtil::bindOrLogError( DevToolsHostSubsystemInternal::getClientTarget(), pPart, "Dev tools client part" );
    }

    DevToolsHostSubsystem::DevToolsHostSubsystem( FileChangeWatcher& fileWatch )
        : _fileWatch{ fileWatch }
        , _pConsole{}
        , _pContentFolderWatcher{ make_unique<ContentFolderWatcher>( fileWatch ) }
        , _pFileReadDiagnostics{ make_unique<FileReadDiagnostics>() }
        , _leakBaselineDetailQuery{ MemoryProfiler::registerLeakBaselineDetailQuery( &DevToolsHostSubsystemInternal::queryLeakBaselineDetail ) } // 기동 기준선(엔진 초기화 끝 · 헤드리스 진입)보다 먼저다 — 호스트 범위가 엔진보다 먼저 선다
        , _frameHitchInjection{}
        , _sessionInputBeginFrame{ 0 }
        , _sceneLoadLeakCheck{}
        , _sessionInput{}
        , _sessionInputPlayback{}
        , _pDevFeatures{ nullptr }
    {
    }

    bool DevToolsHostSubsystem::playSessionInput( InputSubsystem& input, const AbsolutePath& filePath )
    {
        if ( _sessionInput.loadFromFile( filePath ) == false )
            return false;
        _sessionInputPlayback.reset(); // 앞 재생이 아직 붙어 있으면 처음부터 다시. 붙이기보다 먼저 푼다(풀면 위 붙임도 함께 떨어진다)
        _sessionInputPlayback = input.attachVirtualInput( _sessionInput, VirtualInputMode::Exclusive );
        return true;
    }

    void DevToolsHostSubsystem::updateSessionInput( InputSubsystem& input, RealSeconds deltaTime )
    {
        if ( _sessionInput.isRecording() && input.getBeginFrameCount() != _sessionInputBeginFrame )
            _sessionInput.recordFrame( deltaTime, input.getLastFrameEvents() );
        _sessionInputBeginFrame = input.getBeginFrameCount();
        // 재생은 끝 프레임이 맵까지 흐른 프레임의 끝에서 뗀다(떼면 장치 상태를 지운다).
        if ( input.findTopVirtualInput() == &_sessionInput && _sessionInput.isFinished( input.getVirtualFrameIndex( _sessionInput ) ) )
            _sessionInputPlayback.reset();
    }

    DevToolsHostSubsystem::~DevToolsHostSubsystem() = default; // 질의 토큰이 걷혀 기본 `TagTotals` 로 돌아간다

    EngineStartupExtensionDelegate DevToolsHostSubsystem::makeStartupExtension()
    {
        return SW_DELEGATE_METHOD( EngineStartupExtensionDelegate, &DevToolsHostSubsystem::addStartupSubsystems, this );
    }

    EngineFrameListener DevToolsHostSubsystem::makeFrameListener()
    {
        EngineFrameListener listener{};
        listener._onFrameBegin     = SW_DELEGATE_METHOD( EngineFrameDelegate, &DevToolsHostSubsystem::onFrameBegin, this );
        listener._onAfterSceneTick = SW_DELEGATE_METHOD( EngineFrameDelegate, &DevToolsHostSubsystem::onAfterSceneTick, this );
        listener._onFrameEnd       = SW_DELEGATE_METHOD( EngineFrameExitDelegate, &DevToolsHostSubsystem::onFrameEnd, this );
        listener._onWindowClosed   = SW_DELEGATE_METHOD( EngineFrameExitDelegate, &DevToolsHostSubsystem::onWindowClosed, this );
        return listener;
    }

    void DevToolsHostSubsystem::attachDevFeatures()
    {
        // 등록부는 DevTools 이미지의 모듈 서브시스템(프로세스 범위)이라 엔진이 묶인 뒤 범위를 올라가 찾는다(`INetSecurityProvider` 와 같은 길).
        _pDevFeatures = engine::EngineScopeUtil::findSubsystem<DevFeatureRegistrySubsystem>();
        if ( _pDevFeatures == nullptr )
        {
            SW_LOG_ERROR_ID( "DevToolsHostSubsystem.DevFeatureRegistryMissing", "The dev feature registry is not in the process scope - dev feature modules stay off" );
            return;
        }
        _pDevFeatures->setEngineRunning( true );
    }

    void DevToolsHostSubsystem::detachDevFeatures()
    {
        if ( _pDevFeatures == nullptr )
            return;
        _pDevFeatures->setEngineRunning( false );
        _pDevFeatures = nullptr;
    }

    IDevToolsClientSubsystem* DevToolsHostSubsystem::findClientSubsystem() const
    {
        return DevToolsHostSubsystemInternal::getClientTarget().get();
    }

    void DevToolsHostSubsystem::startConsole( HostType hostType )
    {
        stopConsole();
        _pConsole = make_unique<DevConsoleHost>();
        _pConsole->initialize( hostType, findClientSubsystem() );
    }

    void DevToolsHostSubsystem::stopConsole()
    {
        if ( _pConsole == nullptr )
            return;
        _pConsole->shutdown();
        _pConsole.reset();
    }

    void DevToolsHostSubsystem::onFrameBegin( [[maybe_unused]] const EngineFrameContext& context )
    {
        if ( ProfilerLaunchSubsystem* const pProfilerLaunch = engine::EngineScopeUtil::findSubsystem<ProfilerLaunchSubsystem>() )
            pProfilerLaunch->onFrameBegin(); // 느린 프레임 판정의 시작 시각
        // 로드 워커가 읽는 에셋 로드 기록 켜짐의 사본을 게임 스레드에서 다시 뜬다(콘솔이 바꾼 값이 이번 프레임의 로드 기록부터 든다).
        if ( AssetLoadProfilerSubsystem* const pAssetLoadProfiler = engine::EngineScopeUtil::findSubsystem<AssetLoadProfilerSubsystem>() )
            pAssetLoadProfiler->refreshEnabled();
        // 시작 명령(`-gv_devConsoleExec`)은 시작 씬이 열린 뒤 한 번 — 이 프레임의 입력 재생 앞이다.
        if ( _pConsole != nullptr )
            _pConsole->runPendingExec();
        DevToolsHostSubsystemInternal::dumpPendingReflection(); // `-gv_dumpReflection` — 첫 프레임이라 게임 · 에디터 모듈의 타입까지 등록된 뒤다
    }

    void DevToolsHostSubsystem::addStartupSubsystems( SubsystemCollection& startup )
    {
        // 엔진이 방금 넣은 서브시스템은 범위에서 타입으로 찾는다 — 서지 않는 것(전용 서버의 렌더러)은 nullptr 다.
        IEngineRenderer* const   pEngineRenderer = startup.find<IEngineRenderer>();
        const CommandLine* const pCommandLine    = ISubsystemLocator::findSubsystemFrom<CommandLine>( &startup );
        // RenderDoc — 그래픽 API 를 만들 때 끼어들므로 RHI 디바이스보다 먼저 올린다(기동 단계는 아직 초기화 전이다). `-renderdoc` 이면 설치 경로에서 로드한다.
        if ( pEngineRenderer != nullptr ) // 엔진 렌더러는 RHI 와 같은 조건으로 선다
            RenderDocCapture::initialize( pCommandLine != nullptr && pCommandLine->isArgumentProvided( DevToolsArguments::kRenderdoc ) );
        // 오래된 실행 산출물(자동화 실행 · 로그 · 스크린샷 · 트레이스 …)을 자기 스레드에서 지운다.
        (void)startup.emplaceSubsystem<OutputCleanupSubsystem>();
        // 리로드 결과 집계 — 설정 · 셰이더 · 에디터 에셋 리로드가 결과를 적는다(`reload.status`). 리로드 주인보다 먼저 선다(셰이더 라이브 리로드는 클라이언트 부분 `IDevToolsClientSubsystem` 가 세운다).
        (void)startup.emplaceSubsystem<HotReloadTrackerSubsystem>();
        // 설정 파일 리로드는 서버에도 선다. 헤드리스 작업은 프레임을 돌지 않아 리로드할 자리가 없다 — `Config/` 감시를 걸지 않는다.
        const bool             bHeadless      = pCommandLine != nullptr && CommandletRegistration::isAnyRequested( *pCommandLine );
        ConfigSubsystem* const pConfigManager = startup.find<ConfigSubsystem>();
        if ( pConfigManager != nullptr && bHeadless == false )
            (void)startup.emplaceSubsystem<ConfigHotReloadSubsystem>( *pConfigManager, _fileWatch );
        // 회선 흉내 — 세션이 열기 전에 샤드 전송 데코레이터를 건다(실행 중 조건은 `net.emulation`).
        // 리슨 포트 덮어쓰기(`-gv_netListenPort`) — 세션이 기동 역할을 정하기 전에 건다.
        if ( NetSessionSubsystem* const pNetSession = startup.find<NetSessionSubsystem>() )
        {
            (void)startup.emplaceSubsystem<NetEmulationSubsystem>( *pNetSession );
            (void)startup.emplaceSubsystem<NetListenLaunchSubsystem>( *pNetSession );
        }
        // 프로파일러 출력의 실행 인자(Tracy · 종료 트레이스 · 느린 프레임 캡처) — 서비스 범위의 프레임 프로파일러가 이미 섰다.
        // 엔진 창구(`engine::EngineScopeUtil`)는 아직 묶이지 않아 범위를 올라가 찾는다.
        ProfilerLaunchSubsystem& profilerLaunch = startup.emplaceSubsystem<ProfilerLaunchSubsystem>( ISubsystemLocator::getSubsystemFrom<FrameProfilerSubsystem>( &startup ) );
        // 프레임 프로파일 실행(`-gv_profileFrames` · `-gv_profileSeconds`, 부하 시나리오의 측정 창) — 프레임 끝 훅이 돌린다. GPU 메모리 표는 렌더러 창구로 묻는다(전용 서버는 없다).
        (void)startup.emplaceSubsystem<FrameProfileSessionSubsystem>( pEngineRenderer, profilerLaunch.getTraceRecorder() );
        // 메모리 스냅숏 내보내기 — 개발 명령 `memory.export` 의 워커 쓰기와 `-memory-export` 의 루프 끝 쓰기의 주인이다.
        (void)startup.emplaceSubsystem<MemoryExportSubsystem>();
        // 틱별 상태 해시 이력(`-gv_stateHashHistory`) — 이력 서비스는 서비스 범위라 이미 섰다. 초기화 때 용량을 건다.
        (void)startup.emplaceSubsystem<StateHashRecorderSubsystem>();
        // 서버 포즈 고스트 — 서버가 가진 위치를 클라이언트 씬에 겹친다(`-gv_serverPoseOverlayPort` 가 0 이면 아무 일도 없다).
        (void)startup.emplaceSubsystem<ServerPoseOverlaySubsystem>();
        // 디버그 HUD 설정 — 사용자 파일보다 먼저 읽어야 저장된 HUD 값이 버려지지 않는다(설정 매니저는 아직 초기화 전이다).
        // 사용자 설정 파일 자리(`-gv_userSettingsFile`)도 초기화 전에 정한다 — 초기화가 그 자리를 읽는다.
        if ( UserSettingsSubsystem* const pUserSettings = startup.find<UserSettingsSubsystem>() )
        {
            pUserSettings->addStartupSchema( &EngineDefaultAssets::_debugHUDSettingsSchema );
            if ( gv_userSettingsFile.get().empty() == false )
                pUserSettings->setUserFilePath( gv_userSettingsFile.getPath() );
        }
        // 클라이언트 전용 부분(셰이더 라이브 리로드 · 디버그 HUD) — 전용 서버는 그 소스를 짓지 않아 창구가 없다.
        if ( IDevToolsClientSubsystem* const pClientSubsystem = findClientSubsystem() )
            pClientSubsystem->addStartupSubsystems( startup );
    }

    void DevToolsHostSubsystem::onAfterSceneTick( [[maybe_unused]] const EngineFrameContext& context )
    {
        // 디버그 HUD — 씬 틱 뒤 · 런타임 UI 앞(HUD 화면이 UI 갱신의 틱에서 섹션을 부른다). 꺼져 있으면 디버그 키 맵 액션 하나를 읽고 끝난다.
        // 개발 명령 `profile.stall` 이 건 지연 — 엔진의 `GT.Frame` 구간 안이다(스파이크를 프레임 비용에 기대지 않고 만든다).
        _frameHitchInjection.consume();
        // 서버 포즈 고스트 — 씬 틱 · 디버그 그리기 뒤(이번 프레임에 넣은 선이 프레임 끝에 확정된다).
        if ( ServerPoseOverlaySubsystem* const pServerPose = engine::EngineScopeUtil::findSubsystem<ServerPoseOverlaySubsystem>() )
        {
            if ( SceneSubsystem* const pSceneManager = engine::EngineScopeUtil::findSubsystem<SceneSubsystem>() )
                pServerPose->update( pSceneManager->getActiveScene(), engine::EngineScopeUtil::getSubsystem<DebugDrawQueueSubsystem>() );
        }
        InputMap* const pShellMap = engine::EngineScopeUtil::getSubsystem<DebugKeyActionsSubsystem>().getInputMap(); // 호스트 루프가 처음 돌리기 전에는 nullptr
        if ( IDevToolsClientSubsystem* const pClientSubsystem = findClientSubsystem() )
            pClientSubsystem->onAfterSceneTick( pShellMap ); // 디버그 HUD(클라이언트 전용)
        // 게임 창 콘솔 — 호스트가 이번 프레임의 디버그 키 액션을 갱신한 뒤다(App 루프가 `beginFrame` 뒤에 갱신한다).
        if ( _pConsole != nullptr )
            _pConsole->update( pShellMap );
    }

    EngineFrameExit DevToolsHostSubsystem::onFrameEnd( const EngineFrameContext& context )
    {
        // 긴 캡처(`profile.trace record`)의 끝과 느린 프레임 자동 캡처(`-gv_traceSlowTickMs`) — 루프가 `FrameProfilerSubsystem` 프레임을 마감한 뒤, 측정 창보다 먼저다(끝난 캡처가 새 측정 창의 기록을 막지 않게).
        if ( ProfilerLaunchSubsystem* const pProfilerLaunch = engine::EngineScopeUtil::findSubsystem<ProfilerLaunchSubsystem>() )
            pProfilerLaunch->onFrameEnd();
        // 세션 입력 기록(`bugreport.input.start`) — 입력 프레임을 닫기 전이라 이번 `beginFrame` 의 이벤트가 아직 있다.
        if ( context._pInput != nullptr )
            updateSessionInput( *context._pInput, context._unscaledDeltaTime );
        // 씬 로드 누수 곡선(`scene.leakcurve`) — 패킷을 낸 뒤라 빈 씬으로 바꾼 프레임부터 세는 기다림이 옛 씬의 마지막 패킷부터의 프레임 수다. 활성 씬이 없는 프레임에도 진행한다(로드 사이).
        if ( _sceneLoadLeakCheck.isRunning() )
            _sceneLoadLeakCheck.update( engine::EngineScopeUtil::getSubsystem<SceneSubsystem>() );
        // 프레임 프로파일 측정 — 루프가 `FrameProfilerSubsystem` 프레임을 마감한 뒤다. 목표를 채우면 보고하고 통과 코드로 끝낸다(창 닫힘의 관찰자 코드가 이긴다).
        EngineFrameExit exitCode = kEngineFrameRunning;
        if ( FrameProfileSessionSubsystem* const pProfileSession = engine::EngineScopeUtil::findSubsystem<FrameProfileSessionSubsystem>() )
            exitCode = pProfileSession->onFrameEnd( context._activeSceneID );
        // 셰이더 재컴파일 · 강제 리로드 단축키(`gv_shaderHotReload`) · 시작 인자 사진 — 클라이언트 전용 부분이 한다. 먼저 끝난 쪽의 종료 코드를 돌려준다.
        if ( IDevToolsClientSubsystem* const pClientSubsystem = findClientSubsystem() )
            exitCode = EngineFrameListenerList::keepFirstExit( exitCode, pClientSubsystem->onFrameEnd() );
        // 파일 감시 — 프로세스의 감시(설정 · 데이터 폴더 · 에디터 에셋 · 모듈 빌드 스탬프)를 여기서 한 번 나눠 준다.
        _fileWatch.update( MonotonicClock::now() );
        _pContentFolderWatcher->update(); // 기능 · 게임이 건 데이터 폴더 감시(외형 데이터 등)
        // 부모 프로세스(에디터의 멀티 프로세스 재생)가 표준 입력으로 보낸 줄 — 프레임마다 처리하고(종료 아닌 줄은 콘솔 명령), 종료 낱말은 정상 종료다. 먼저 낸 코드(측정 실패)를 덮지 않는다.
        const bool bQuitRequested = _pConsole != nullptr && _pConsole->pollStandardInputCommands();
        return EngineFrameListenerList::keepFirstExit( exitCode, bQuitRequested ? EngineFrameExit{ ProcessExitCode::Passed } : kEngineFrameRunning );
    }

    EngineFrameExit DevToolsHostSubsystem::onWindowClosed( [[maybe_unused]] const EngineFrameContext& context )
    {
        // 메모리 스냅숏 내보내기(`-memory-export`) — 엔진 서비스가 아직 살아 있는 마지막 자리다(언리얼 `-csvExitOnCompletion` 자리).
        if ( MemoryExportSubsystem* const pMemoryExport = engine::EngineScopeUtil::findSubsystem<MemoryExportSubsystem>() )
            pMemoryExport->exportOnLoopEnd();
        return kEngineFrameRunning;
    }
} // namespace sw
