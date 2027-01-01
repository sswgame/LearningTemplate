#include "pch.h"

#include "Editor/Base/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/atomic.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/LogRecord.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/SecureRandom.h"
#include "Core/Process/Process.h"
#include "Core/String/FormatString.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/WallClock.h"

#include "Dev/Tools/DevToolsVariables.h"
#include "Dev/Tools/Profiling/ProfilerTraceFile.h"
#include "Dev/Tools/World/GameObjectHashReport.h"
#include "Dev/Tools/World/StateHashHistoryReport.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/EditorThreadAccess.h"
#include "Editor/Base/Job/EditorBackgroundJob.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/NetPlay/EditorNetProfilerHistory.h"
#include "Editor/Base/Workspace/NetPlay/EditorRemoteInspector.h"
#include "Editor/Base/Workspace/NetPlay/EditorStateHashComparer.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/Platform/Window/FramePacer.h"
#include "Engine/System/Config/DevOnlyArguments.h"
#include "Engine/World/Scene/SceneLaunchVariables.h"

#include "Foundation/Network/Transport/Datagram/UDPNetTransport.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    /** @brief 자식 프로세스 하나입니다. 읽기 스레드가 로그 줄을 쌓고, 게임 스레드가 `update` 에서 꺼냅니다. */
    struct EditorNetPlaySessionSubsystem::ChildProcess
    {
        Process                         _process{};
        sw::thread                      _reader{};
        EventCount*                     _pActivity{ nullptr }; ///< 세션의 `_childActivity` — 읽기 스레드가 줄을 쌓거나 끝남을 적은 뒤 알린다(세션이 읽기 스레드보다 오래 산다)
        mutex                           _mutex{};
        vector<string> _listPendingLine SW_GUARDED_BY( _mutex ){}; ///< 읽기 스레드가 넣는다(_mutex)
        /// 패널이 읽는 상태(게임 스레드가 쓴다). `getProcessStatus` 는 이 칸을 빌려준다 — 프로세스마다 이력 수천 칸을 프레임마다 복사하지 않는다.
        EditorNetPlayProcessStatus _status{};
        uint64                     _objectHashMinTick{ 0 };    ///< `requestObjectHashes` 가 바란 가장 이른 틱 — 이보다 이른 답은 받지 않고 다시 묻는다
        uint32                     _objectHashRetryCount{ 0 }; ///< 그 요청에서 다시 물은 수(`kMaxObjectHashRetry` 에서 멈춘다)
        atomic<int32>              _exitCode{ 0 };
        atomic<uint32>             _exited{ 0 }; ///< 읽기 스레드가 파이프 끝을 봤다 — 1 이면 종료 코드를 거뒀고(`_exitCode`), 2 면 기다리지 못했다(까닭은 마지막 출력 줄)
        bool                       _bExitReported{ false };
    };

    namespace
    {
        struct EditorNetPlaySessionSubsystemInternal
        {
            /** @brief 로그 출력이 사건 줄 다음에 붙이는 소스 위치 줄의 머리입니다. */
            static constexpr const utf8* kSourceLocationPrefix = " -> ";
            /** @brief 창 배치를 켠 구성의 크기와 열 수가 쓸 수 있는 값이면 true 입니다. 아니면 이유를 오류로 남깁니다. */
            static bool isWindowLayoutValid( const EditorNetPlayParams& playParams )
            {
                const bool bValid = playParams._bArrangeWindows == false ||
                                    ( playParams._windowColumnCount >= 1 && playParams._windowWidth >= EditorNetPlayParams::kMinWindowSide && playParams._windowHeight >= EditorNetPlayParams::kMinWindowSide );
                if ( bValid == false )
                {
                    SW_LOG_ERROR_ID( "NetPlay.WindowLayoutXColumn", "Window layout %#x%# in %# column(s) is not usable - each side needs at least %# pixels and one column", playParams._windowWidth,
                                     playParams._windowHeight, playParams._windowColumnCount, EditorNetPlayParams::kMinWindowSide );
                }
                return bValid;
            }

            /** @brief 디버그 채널 토큰을 운영체제 난수로 만듭니다 — 같은 PC 의 다른 프로세스가 짐작해 붙지 못하게 세션마다 새로. */
            static SecretText makeDebugChannelToken()
            {
                constexpr string_view kPrefix         = "netplay-";
                constexpr size_t      kHexDigitsPer64 = sizeof( uint64 ) * 2; // 바이트마다 16 진 숫자 둘
                string                token;
                token.reserve( kPrefix.size() + kHexDigitsPer64 * 2 ); // 64 비트 난수 둘. 늘며 옮긴 사본이 남지 않게 크기를 먼저 잡는다
                token += kPrefix;
                HexUtil::appendUint64( token, SecureRandom::nextUint64() );
                HexUtil::appendUint64( token, SecureRandom::nextUint64() );
                SecretText secret{ token };
                StringUtil::wipeSecret( token );
                return secret;
            }

            /** @brief 빈 TCP 포트를 고르는 동안만 쓰는 처리기입니다 — 받기만 열고 연결은 받지 않는다. */
            struct NullStreamHandler final : IStreamHandler
            {
                void onStreamOpened( StreamConnectionHandle /*handle*/, const NetAddress& /*remote*/, StreamOpenOrigin /*origin*/ ) override {}
                void onStreamReceived( StreamConnectionHandle /*handle*/, const uint8* /*pData*/, int32 /*size*/ ) override {}
                void onStreamClosed( StreamConnectionHandle /*handle*/, StreamCloseReason /*reason*/ ) override {}
            };

            /** @brief 이 플랫폼의 기본 실행 파일 경로입니다. 에디터 실행 파일 옆이며, Windows 에서는 @p pBaseName 에 `.exe` 를 붙입니다. */
            static AbsolutePath makeDefaultExecutablePath( const utf8* pBaseName )
            {
#if defined( SW_PLATFORM_WINDOWS )
                StringBuilder<constant::buffer::kMax64> fileNameBuilder;
                fileNameBuilder.appendFormat( "%#.exe", pBaseName );
                const string_view fileName = fileNameBuilder.view();
#else
                const string_view fileName = pBaseName;
#endif
                return ProcessRoots::get()._binary.join( fileName );
            }

            /**
             * @brief `App` 창 @p windowIndex 번째(0 부터 — 리슨 호스트가 있으면 호스트가 0)의 창 크기 · 바둑판 칸 인자(`-W=… -H=… -WinTile=… -WinTileColumns=…`)입니다.
             * @details 창은 왼쪽 위부터 `_windowColumnCount` 개씩 한 줄에 놓고 다음 줄로 내려간다. 셀 사이는 창 틀(제목 줄 · 테두리)만큼 띄우는데, 그 두께는
             *          자식 창이 제 틀에서 읽는다(`GenericWindow::createMainWindow`). 창 배치를 끈 구성이면 빈 목록이다.
             */
            static vector<string> makeWindowArguments( const EditorNetPlayParams& playParams, int32 windowIndex )
            {
                if ( playParams._bArrangeWindows == false )
                    return {};
                SW_ASSERT( playParams._windowColumnCount > 0 ); // `start` 가 막는다(`isWindowLayoutValid`)
                // 칸 간격(클라이언트 크기 + 틀 두께)은 자식 창이 제 틀로 정한다(`GenericWindow::createMainWindow`) — 틀은 창 스타일 · DPI · 창 관리자가 정해 에디터는 모른다.
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "-%#=%#", DevOnlyArguments::kWindowTileColumns._pSpelling, playParams._windowColumnCount );
                StringBuilder<constant::buffer::kMax256> textBuilder2;
                textBuilder2.appendFormat( "-%#=%#", DevOnlyArguments::kWindowTile._pSpelling, windowIndex );
                StringBuilder<constant::buffer::kMax256> textBuilder3;
                textBuilder3.appendFormat( "-H=%#", playParams._windowHeight );
                StringBuilder<constant::buffer::kMax256> textBuilder4;
                textBuilder4.appendFormat( "-W=%#", playParams._windowWidth );
                return { textBuilder4.toString(), textBuilder3.toString(),
                         textBuilder2.toString(),
                         textBuilder.toString() };
            }

            /** @brief 비어 있는 UDP 포트 하나를 고릅니다. 포트를 잠깐 열었다 닫으므로 고른 뒤에 다른 프로세스가 가져갈 수 있습니다. 고르지 못하면 0 입니다. */
            static uint16 findFreeUDPPort()
            {
                UDPNetTransport probe;
                if ( probe.open( 0, true ) == false )
                    return 0;
                const uint16 port = probe.getLocalAddress()._port;
                probe.close();
                return port;
            }

            /** @brief 루프백의 비어 있는 TCP 포트 하나를 고릅니다(디버그 채널). 고른 뒤에 다른 프로세스가 가져갈 수 있는 것은 UDP 와 같습니다. 고르지 못하면 0 입니다. */
            static uint16 findFreeStreamPort()
            {
                unique_ptr<IStreamTransport>                             probe = StreamTransportFactory::createPlatformTransport();
                EditorNetPlaySessionSubsystemInternal::NullStreamHandler handler;
                if ( probe == nullptr || probe->initialize( &handler, StreamTransportDesc{} ) == false )
                    return 0;
                uint16 port = 0;
                if ( probe->listen( NetAddress::makeLoopback( 0 ) ) )
                    port = probe->getListenPort();
                probe->shutdown();
                return port;
            }
        };
    } // namespace

    /** @brief 트레이스를 남겼을 프로세스 하나(이름 · 파일)입니다. */
    struct EditorNetPlayTraceSource
    {
        string       _label;
        AbsolutePath _tracePath;
    };

    /** @brief 멈춤 잡의 결과입니다. */
    struct EditorNetPlayStopResult
    {
        AbsolutePath _mergedTracePath; ///< 합친 트레이스(없으면 빈 글)
    };

    /**
     * @brief 멈춤 잡의 입력입니다. UI 스레드가 만들어 넘긴다 - 워커는 이 사본만 본다.
     * @details 잡은 끝난 자식의 읽기 스레드를 합류하고 트레이스를 합친다(`EditorNetPlaySessionSubsystem::advanceStop` 이 낸다).
     *          자식이 모두 끝난 뒤에만 낸다 - 합류는 파이프가 닫힌 읽기 스레드를 기다릴 뿐이라 워커를 오래 잡지 않는다. 합치기는 트레이스 파일 읽기 · JSON 합치기 · 쓰기(IO + CPU)다.
     */
    struct EditorNetPlayStopInput
    {
        vector<sw::thread*>              _listReader;      ///< 합류할 읽기 스레드(주인은 세션의 `_listStoppingProcess` - 잡이 끝날 때까지 산다)
        vector<EditorNetPlayTraceSource> _listTraceSource; ///< 트레이스를 켠 세션이면 프로세스마다 하나
        AbsolutePath                     _traceFolder;     ///< 비면 합치지 않는다

        /** @brief 합류와 합치기입니다. 워커 잡과 이 스레드에서 끝까지 기다리는 길(`stopAndWait`)이 같이 쓴다. */
        static EditorNetPlayStopResult runSession( const EditorNetPlayStopInput& input )
        {
            for ( sw::thread* const pReader : input._listReader )
            {
                if ( pReader->joinable() )
                    pReader->join();
            }
            EditorNetPlayStopResult result;
            result._mergedTracePath = mergeTraces( input );
            return result;
        }

        /** @brief 워커 본문(`EditorBackgroundJob::start`)입니다. 종료 신호가 올라도 합류는 끝까지 한다 - 세션이 읽기 스레드를 남긴 채 사라지면 안 된다(합치기만 건너뛴다). */
        static optional<EditorNetPlayStopResult> runJob( const EditorNetPlayStopInput& input, const StopToken& stopToken )
        {
            if ( stopToken.isStopRequested() == false )
                return runSession( input );
            EditorNetPlayStopInput joinOnly = input;
            joinOnly._traceFolder           = {};
            return runSession( joinOnly );
        }

        /** @brief 트레이스를 남긴 프로세스의 파일을 모아 합칩니다. 둘 미만이면 빈 문자열입니다. */
        static AbsolutePath mergeTraces( const EditorNetPlayStopInput& input )
        {
            AbsolutePath mergedPath;
            if ( input._traceFolder.empty() )
                return mergedPath;
            vector<ProfilerTraceFile::MergeInput> listInput;
            for ( const EditorNetPlayTraceSource& source : input._listTraceSource )
            {
                ProfilerTraceFile::MergeInput mergeInput;
                mergeInput._label     = source._label;
                const bool bTraceRead = source._tracePath.empty() == false && FileUtil::readOptionalTextFile( source._tracePath, mergeInput._json ) == ReadResult::Read; // 자식이 죽어 파일이 없으면 아래 경고 하나로 알린다
                if ( bTraceRead )
                    listInput.push_back( std::move( mergeInput ) );
                else
                    SW_LOG_WARNING_ID( "NetPlay.NoTrace", "No trace from %# (%#)", source._label, source._tracePath.str() );
            }
            if ( listInput.size() < 2 )
                return mergedPath;
            const expected<ProfilerTraceFile::Merged> merged = ProfilerTraceFile::mergeTraceJSON( listInput );
            if ( merged.has_value() == false )
            {
                SW_LOG_WARNING_ID( "NetPlay.TracesCouldNotMerged", "Traces could not be merged: %#", merged.error() );
                return mergedPath;
            }
            mergedPath = input._traceFolder.join( EditorNetPlaySessionSubsystem::kMergedTraceFileName );
            if ( FileUtil::writeFile( mergedPath, merged->_json ).has_value() == false )
            {
                SW_LOG_WARNING_ID( "NetPlay.MergedTraceCouldNot", "Merged trace could not be written to %#", mergedPath.str() );
                mergedPath = {};
                return mergedPath;
            }
            SW_LOG_INFO_ID( "NetPlay.TracesMerged", "Traces merged: %# traces (%# events) -> %#", listInput.size(), merged->_eventCount, mergedPath.str() );
            return mergedPath;
        }
    };

    EditorNetPlaySessionSubsystem::EditorNetPlaySessionSubsystem()
        : _childActivity{}
        , _processes{ *this }
        , _listChildProcess{}
        , _listStoppingProcess{}
        , _pStopJob{ make_unique<EditorBackgroundJob<EditorNetPlayStopInput, EditorNetPlayStopResult>>() }
        , _pRemoteInspector{ make_unique<EditorRemoteInspector>() }
        , _pProfilerHistory{ make_unique<EditorNetProfilerHistory>() }
        , _pStateHashCompare{ make_unique<EditorStateHashComparer>() }
        , _listLogLine{}
        , _logSerial{ 0 }
        , _traceFolder{}
        , _mergedTracePath{}
        , _debugChannelToken{}
        , _activePlayParams{}
        , _pendingPlayParams{}
        , _presetStore{}
        , _stopDeadline{ Deadline::after( ClockReference::realTime(), Duration::fromMilliseconds( 0 ) ) }
        , _sessionSerial{ 0 }
        , _port{ 0 }
        , _debugChannelPort{ 0 }
        , _stopPhase{ StopPhase::Idle }
        , _bReplayServer{ SW_FALSE }
        , _bMergedTraceUnopened{ SW_FALSE }
    {
    }

    SubsystemInitResult EditorNetPlaySessionSubsystem::initializeSubsystem()
    {
        // 사용자 파일이라 깨졌어도 기동은 계속한다. 깨진 파일을 치우고 오류를 남기는 일은 `load` 가 이미 했다(`EditorUserFile`).
        // 고른 프리셋은 읽은 파일에만 있다. 파일이 없거나 치웠으면 빈 목록이므로, 읽었을 때만 다음 세션의 구성으로 적용한다.
        const EditorUserFileResult loadResult = _presetStore.load( PresetStore::getDefaultFilePath() );
        const EditorNetPlayParams* pSelected  = loadResult == EditorUserFileResult::Loaded ? _presetStore.findSelectedPreset() : nullptr;
        if ( pSelected != nullptr )
        {
            _pendingPlayParams = *pSelected;
            SW_LOG_INFO_ID( "NetPlay.MultiplayerPresetRestoredPlayer", "Multiplayer preset '%#' restored - %#, %# player(s)", _presetStore.getSelectedPresetName(), EnumNameCache::getEnumName( _pendingPlayParams._mode ), _pendingPlayParams._clientCount );
        }
        return SubsystemInitResult::Succeeded;
    }

    void EditorNetPlaySessionSubsystem::resetToFreshEditor()
    {
        stopAndWait(); // 다음 단계는 새 프로세스와 같은 자리다 - 남은 멈춤까지 끝낸다. 합친 트레이스는 아래에서 버린다
        _pendingPlayParams    = EditorNetPlayParams{};
        _bMergedTraceUnopened = SW_FALSE;
        _mergedTracePath      = {};
        _listLogLine.clear(); // 앞 단계 세션의 로그 창 줄
        ++_logSerial;
        _pRemoteInspector  = make_unique<EditorRemoteInspector>();
        _pProfilerHistory  = make_unique<EditorNetProfilerHistory>();
        _pStateHashCompare = make_unique<EditorStateHashComparer>();
    }

    AbsolutePath EditorNetPlaySessionSubsystem::takeUnopenedMergedTrace()
    {
        if ( _bMergedTraceUnopened == false )
            return {};
        _bMergedTraceUnopened = SW_FALSE;
        return _mergedTracePath;
    }

    EditorNetPlaySessionSubsystem::~EditorNetPlaySessionSubsystem()
    {
        stopAndWait(); // 읽기 스레드를 남긴 채 사라지지 않는다. 합친 경로는 쓸 곳이 없다 - 로그에 남는다
    }

    void EditorNetPlaySessionSubsystem::readChildOutput( ChildProcess* pChild )
    {
        string line;
        // 줄 · 끝남을 적을 때마다 기다리는 게임 스레드(`updateUntil` · `stopAndWait`)를 깨운다. 잠든 쪽이 없으면 원자 변수 하나를 읽고 끝난다.
        while ( pChild->_process.readOutputLine( line ) )
        {
            {
                scoped_lock<mutex> lock{ pChild->_mutex };
                pChild->_listPendingLine.push_back( line );
            }
            pChild->_pActivity->notifyAll();
        }
        const expected<int32> waited = pChild->_process.waitForExit();
        if ( waited.has_value() )
        {
            pChild->_exitCode.store( *waited );
            pChild->_exited.store( 1 );
            pChild->_pActivity->notifyAll();
            return;
        }
        // 기다리지 못한 자식은 종료 코드가 없다 — 숫자로 꾸미지 않고 그 까닭을 출력 줄로 남겨 패널 · 끝 로그가 보이게 한다.
        {
            scoped_lock<mutex>                       lock{ pChild->_mutex };
            StringBuilder<constant::buffer::kMax512> lineBuilder;
            lineBuilder.appendFormat( "[net play] could not wait for the process: %#", waited.error() );
            pChild->_listPendingLine.push_back( lineBuilder.toString() );
        }
        pChild->_exited.store( 2 );
        pChild->_pActivity->notifyAll();
    }

    AbsolutePath EditorNetPlaySessionSubsystem::makeTracePath( const string& fileStem ) const
    {
        if ( _traceFolder.empty() )
            return {};
        return _traceFolder.join( fileStem ).appendSuffix( ProfilerTimeline::kTraceFileExtension );
    }

    vector<string> EditorNetPlaySessionSubsystem::makeDedicatedServerArguments( uint16 listenPort, uint16 debugChannelPort, bool bStartPaused, string_view firstSceneArgument )
    {
        vector<string> listArgument;
        StringBuilder<>::emplaceFormatTo( listArgument, "-%#=%#", SW_GLOBAL_VARIABLE_NAME( gv_netListenPort ), listenPort );
        StringBuilder<>::emplaceFormatTo( listArgument, "-%#=%#", SW_GLOBAL_VARIABLE_NAME( gv_debugChannelPort ), debugChannelPort );
        StringBuilder<>::emplaceFormatTo( listArgument, "-%#=%#", SW_GLOBAL_VARIABLE_NAME( gv_stateHashHistory ), kServerStateHashHistoryTicks );
        if ( bStartPaused )
            StringBuilder<>::emplaceFormatTo( listArgument, "-%#=1", SW_GLOBAL_VARIABLE_NAME( gv_serverStartPaused ) );
        if ( firstSceneArgument.empty() == false )
            listArgument.push_back( string( firstSceneArgument ) );
        return listArgument;
    }

    SecretText EditorNetPlaySessionSubsystem::makeDebugChannelTokenCommand( string_view token )
    {
        // 토큰 생성(`makeDebugChannelToken`)과 같이 크기를 먼저 잡은 힙 글에 짓고 지운다 — 고정 버퍼에 지으면 지우지 않은 사본이 스택에 남는다.
        constexpr string_view kSetCommand = "set ";
        constexpr string_view kVariable   = SW_GLOBAL_VARIABLE_NAME( gv_debugChannelToken );
        string                command;
        command.reserve( kSetCommand.size() + kVariable.size() + 1 + token.size() );
        command += kSetCommand;
        command += kVariable;
        command += ' ';
        command += token;
        SecretText secret{ command };
        StringUtil::wipeSecret( command );
        return secret;
    }

    bool EditorNetPlaySessionSubsystem::launchChild( const string& label, const AbsolutePath& executablePath, vector<string> listArgument, const AbsolutePath& tracePath )
    {
        if ( FileUtil::exists( executablePath ) == false )
        {
            SW_LOG_ERROR_ID( "NetPlay.ExecutableMissing", "%# 실행 파일이 없다: %#", label, executablePath.str() );
            return false;
        }
        unique_ptr<ChildProcess> pChild = make_unique<ChildProcess>();
        pChild->_pActivity              = &_childActivity;
        pChild->_status._label          = label;
        pChild->_status._tracePath      = tracePath;
        if ( tracePath.empty() == false )
            StringBuilder<>::emplaceFormatTo( listArgument, "-%#=%#", SW_GLOBAL_VARIABLE_NAME( gv_traceSaveOnExit ), tracePath.str() );
        // 자동화 실행의 자식도 자동화 실행이다(Process::Command::forEngineChild) — 빠지면 약한 GPU 의 클라이언트가 품질 low 를 골라 서버와 합성이 갈려 접속이 끊겼다(editor.net_asset_digest, Linux).
        const Process::Command command     = Process::Command::forEngineChild( editor::EditorSubsystem::getSubsystem<CommandLine>(), executablePath, std::move( listArgument ) );
        const string           commandText = command.toCommandLine(); // 로그용 — 비밀 값(디버그 채널 토큰)은 명령줄에 없다(표준 입력으로 넘긴다)
        Process::Params        params;
        params._bPipeStandardInput = SW_TRUE; // `quit` 과 `pause` 를 보내는 채널
        params._bEndWithParent     = SW_TRUE; // 에디터가 죽으면 서버 · 클라이언트도 끝난다 — 고아가 포트를 쥐고 남지 않게(감사 E-15, 언리얼 PIE 별도 프로세스와 같다)
        if ( pChild->_process.launch( command, params ) == false )
        {
            SW_LOG_ERROR_ID( "NetPlay.CouldNotLaunch", "Could not launch %#: %#", label, commandText );
            return false;
        }
        pChild->_status._processID = pChild->_process.getProcessID();
        pChild->_status._bRunning  = true; // 끝남은 다음 `pollChildLines` 가 옮긴다
        SW_LOG_INFO_ID( "NetPlay.LaunchedPid", "Launched %# (pid %#): %#", label, pChild->_status._processID, commandText );
        pChild->_reader = sw::thread( EditorThreadAccess::getKey(), "NetPlayChildOutput", &EditorNetPlaySessionSubsystem::readChildOutput, pChild.get() );
        _listChildProcess.push_back( std::move( pChild ) );
        return true;
    }

    bool EditorNetPlaySessionSubsystem::startReplayServer( const string& intentFilePath )
    {
        if ( intentFilePath.empty() )
        {
            SW_LOG_WARNING_ID( "NetPlay.ReplayServerNeedsIntent", "A replay server needs an intent recording (.swreplay) path" );
            return false;
        }
        EditorNetPlayParams playParams = _pendingPlayParams;
        playParams._mode               = EditorNetMode::DedicatedServer;
        playParams._clientCount        = 0; // 클라이언트 없이 서버 하나만 — 의도 재생이 폰을 움직이고 에디터는 그 서버만 본다
        _bReplayServer                 = SW_TRUE;
        const bool bStarted            = start( playParams, {} );
        _bReplayServer                 = SW_FALSE;
        if ( bStarted == false )
            return false;
        // 서버는 멈춘 채 떴다(`-gv_serverStartPaused`). 틱 0 에서 재생을 건다 — 다음 `step N` 이 목표 틱까지 정확히 진행한다.
        string playCommand{ "intent.play" };
        StringUtil::appendQuotedToken( playCommand, intentFilePath ); // 경로에 공백이 있어도 인자 하나다
        if ( sendServerCommand( playCommand ) == false )
        {
            SW_LOG_ERROR_ID( "NetPlay.CouldNotSendIntent", "Could not send intent.play to the replay server" );
            requestStop();
            return false;
        }
        return true;
    }

    bool EditorNetPlaySessionSubsystem::start( const EditorNetPlayParams& playParams, string_view firstScenePath )
    {
        if ( isRunning() )
        {
            SW_LOG_WARNING_ID( "NetPlay.MultiplayerSessionAlreadyRunning", "A multiplayer session is already running - stop it first" );
            return false;
        }
        // 앞 세션의 프로세스를 아직 거두는 중이다 - 같은 트레이스 폴더 · 로그 줄 · 포트 조사를 겹치지 않는다(끝은 `Editor.NetPlayStopping` == 0).
        if ( isStopping() )
        {
            SW_LOG_WARNING_ID( "NetPlay.PreviousMultiplayerSessionStill", "The previous multiplayer session is still stopping - start again when it has finished" );
            return false;
        }
        const bool bNoClient = playParams._clientCount < 1 && _bReplayServer == false;
        if ( playParams._mode == EditorNetMode::Standalone || bNoClient )
        {
            SW_LOG_WARNING_ID( "NetPlay.NetModePlayerNeeds", "Net mode %# with %# player(s) needs no processes - play in the editor instead", EnumNameCache::getEnumName( playParams._mode ), playParams._clientCount );
            return false;
        }
        // 프리셋 파일 · 명령은 바깥 입력이다 — 손으로 고친 수만큼 프로세스를 띄우지 않는다(위젯 · 명령줄 읽기와 같은 상한).
        const bool bOverLimit = playParams._clientCount > EditorNetPlayParams::kMaxPlayerCount || playParams._windowColumnCount > EditorNetPlayParams::kMaxPlayerCount;
        if ( bOverLimit )
        {
            SW_LOG_ERROR_ID( "NetPlay.PlayerCountOverLimit", "플레이어 %# 명 · 창 열 %# 개는 시작하지 않는다 — 둘 다 %# 이하여야 한다", playParams._clientCount, playParams._windowColumnCount,
                             EditorNetPlayParams::kMaxPlayerCount );
            return false;
        }
        if ( EditorNetPlaySessionSubsystemInternal::isWindowLayoutValid( playParams ) == false )
            return false;
        ++_sessionSerial; // 고정 포트로 다시 선 세션도 다른 세션이다(`getSessionSerial`)
        _activePlayParams = playParams;
        _listLogLine.clear();
        ++_logSerial;
        _mergedTracePath      = {};
        _bMergedTraceUnopened = SW_FALSE;
        _traceFolder          = {};
        _port                 = playParams._port != 0 ? playParams._port : EditorNetPlaySessionSubsystemInternal::findFreeUDPPort();
        if ( _port == 0 )
        {
            SW_LOG_ERROR_ID( "NetPlay.NoFreeUDPPort", "No free UDP port for the multiplayer session" );
            return false;
        }
        if ( playParams._bRecordTraces )
        {
            if ( playParams._traceFolder.empty() )
            {
                fixed_string<constant::buffer::kMax64> folderName;
                formatstring( folderName, "netplay_%#", WallClock::nowUnixMilliseconds().count() );
                _traceFolder = ProcessRoots::get()._output.join( constant::path::kOutputFolders._pTraces ).join( folderName.view() );
            }
            else
            {
                _traceFolder = FileUtil::toDiskPath( playParams._traceFolder );
            }
            if ( FileUtil::ensureFolderExists( _traceFolder ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "NetPlay.TraceFolderCouldNot", "Trace folder %# could not be created - the multiplayer session was not started", _traceFolder.str() );
                _traceFolder = {};
                return false;
            }
        }
        const AbsolutePath serverPath = playParams._serverExecutablePath.empty() ? EditorNetPlaySessionSubsystemInternal::makeDefaultExecutablePath( "Server" ) : FileUtil::toDiskPath( playParams._serverExecutablePath );
        const AbsolutePath clientPath = playParams._clientExecutablePath.empty() ? EditorNetPlaySessionSubsystemInternal::makeDefaultExecutablePath( "App" ) : FileUtil::toDiskPath( playParams._clientExecutablePath );
        // 사용자가 적은 추가 인자(백엔드 스위치)는 공백으로 나눈다 — 셸이 아니므로 그 글이 명령을 늘리지 못한다.
        const vector<string> listUserClientArgument = StringUtil::splitQuotedTokens( playParams._clientArguments );
        // 클라이언트도 서버 틱 번호로 해시를 남긴다. 포커스는 한 창만 가지므로 나머지 클라이언트가 배경 상한에 걸리지 않게 전속을 명시로 고른다
        // (`FramePacingState::FullSpeed`). 리슨 호스트는 넷 역할로 이미 전속(`Server`)이다.
        vector<string> listClientArgument;
        StringBuilder<>::emplaceFormatTo( listClientArgument, "-%#=127.0.0.1:%#", SW_GLOBAL_VARIABLE_NAME( gv_netConnectAddress ), _port );
        StringBuilder<>::emplaceFormatTo( listClientArgument, "-%#=1", SW_GLOBAL_VARIABLE_NAME( gv_standardInputCommands ) );
        StringBuilder<>::emplaceFormatTo( listClientArgument, "-%#=%#", SW_GLOBAL_VARIABLE_NAME( gv_stateHashHistory ), kServerStateHashHistoryTicks );
        StringBuilder<>::emplaceFormatTo( listClientArgument, "-%#=%#", SW_GLOBAL_VARIABLE_NAME( gv_framePacing ), EnumNameCache::getEnumName( FramePacingRequest::FullSpeed ) );
        listClientArgument.insert( listClientArgument.end(), listUserClientArgument.begin(), listUserClientArgument.end() );
        // 모든 프로세스가 같은 씬으로 시작한다 — 서버와 클라이언트가 다른 씬을 열면 복제할 것이 맞지 않는다.
        StringBuilder<constant::buffer::kMax256> sceneArgument;
        if ( firstScenePath.empty() == false )
            sceneArgument.appendFormat( "-%#=%#", SW_GLOBAL_VARIABLE_NAME( gv_firstScene ), firstScenePath );
        const string firstSceneArgument = sceneArgument.toString();
        if ( firstSceneArgument.empty() == false )
            listClientArgument.push_back( firstSceneArgument );

        // 서버를 먼저 띄운다. 클라이언트는 서버가 늦게 떠도 연결 시한 안에서 다시 시도하지만, 서버가 먼저 떠 있으면 첫 시도에 연결된다.
        // `App` 창은 띄우는 순서대로 나란히 놓는다. 리슨 호스트가 첫 위치이고, 전용 서버는 창이 없다.
        const bool bDedicated = playParams._mode == EditorNetMode::DedicatedServer;
        // 전용 서버는 디버그 채널을 늘 연다 — Inspector 탭이 붙는 곳이다. 고르지 못하면 채널 없는 서버로 띄우지 않는다.
        _debugChannelPort = bDedicated ? EditorNetPlaySessionSubsystemInternal::findFreeStreamPort() : 0;
        _debugChannelToken.secureZero();
        if ( bDedicated && _debugChannelPort == 0 )
        {
            SW_LOG_ERROR_ID( "NetPlay.NoFreeTCPPort", "No free TCP port for the dedicated server's debug channel" );
            return false;
        }
        int32 windowIndex = 0;
        bool  bLaunched   = false;
        if ( bDedicated )
        {
            _debugChannelToken = EditorNetPlaySessionSubsystemInternal::makeDebugChannelToken();
            bLaunched          = launchChild( "Server", serverPath, makeDedicatedServerArguments( _port, _debugChannelPort, _bReplayServer == SW_TRUE, firstSceneArgument ), makeTracePath( "server" ) );
            // 토큰은 명령줄에 두지 않고 이 프로세스만 쥔 표준 입력 파이프로 넘긴다 — 명령줄은 같은 기계의 다른 사용자도 읽는다(Linux `/proc/<pid>/cmdline`, 프로세스 목록).
            // 서버는 토큰이 올 때 채널을 연다(`ServerDebugControl::poll`).
            if ( bLaunched && sendServerCommand( makeDebugChannelTokenCommand( _debugChannelToken.reveal() ).reveal() ) == false )
            {
                SW_LOG_ERROR_ID( "NetPlay.DebugChannelTokenNotSent", "Could not hand the debug channel token to the dedicated server - the session was not started" );
                bLaunched = false;
            }
        }
        else
        {
            vector<string> listHostArgument;
            StringBuilder<>::emplaceFormatTo( listHostArgument, "-%#=%#", SW_GLOBAL_VARIABLE_NAME( gv_netListenPort ), _port );
            StringBuilder<>::emplaceFormatTo( listHostArgument, "-%#=1", SW_GLOBAL_VARIABLE_NAME( gv_standardInputCommands ) );
            listHostArgument.insert( listHostArgument.end(), listUserClientArgument.begin(), listUserClientArgument.end() );
            if ( firstSceneArgument.empty() == false )
                listHostArgument.push_back( firstSceneArgument );
            const vector<string> listWindowArgument = EditorNetPlaySessionSubsystemInternal::makeWindowArguments( playParams, windowIndex++ );
            listHostArgument.insert( listHostArgument.end(), listWindowArgument.begin(), listWindowArgument.end() );
            bLaunched = launchChild( "Host", clientPath, std::move( listHostArgument ), makeTracePath( "host" ) );
        }
        const int32 clientCount = bDedicated ? playParams._clientCount : playParams._clientCount - 1;
        for ( int32 clientIndex = 1; bLaunched && clientIndex <= clientCount; ++clientIndex )
        {
            StringBuilder<constant::buffer::kMax32> labelBuilder;
            labelBuilder.appendFormat( "Client%#", clientIndex );
            StringBuilder<constant::buffer::kMax32> traceStem;
            traceStem.appendFormat( "client%#", clientIndex );
            vector<string>       listArgument       = listClientArgument;
            const vector<string> listWindowArgument = EditorNetPlaySessionSubsystemInternal::makeWindowArguments( playParams, windowIndex++ );
            listArgument.insert( listArgument.end(), listWindowArgument.begin(), listWindowArgument.end() );
            bLaunched = launchChild( labelBuilder.toString(), clientPath, std::move( listArgument ), makeTracePath( traceStem.toString() ) );
        }
        if ( bLaunched == false )
        {
            requestStop(); // 띄운 프로세스는 끈다(거두기는 프레임마다 `update` 가 잇는다). 합칠 트레이스는 없다
            return false;
        }
        SW_LOG_INFO_ID( "NetPlay.MultiplayerSessionStartedPlayer", "Multiplayer session started - %#, %# player(s), UDP port %#, traces %#", EnumNameCache::getEnumName( playParams._mode ), playParams._clientCount, _port,
                        _traceFolder.empty() ? string( "off" ) : _traceFolder.str() );
        return true;
    }

    void EditorNetPlaySessionSubsystem::update()
    {
        for ( size_t processIndex = 0; processIndex < _listChildProcess.size(); ++processIndex )
        {
            ChildProcess& child = *_listChildProcess[processIndex];
            pollChildLines( child, static_cast<int32>( processIndex ) );
            if ( child._exited.load() != 0 && child._bExitReported == false )
            {
                child._bExitReported = true;
                if ( child._exited.load() == 1 )
                    SW_LOG_WARNING_ID( "NetPlay.ExitedCodeDuringSession", "%# exited with code %# during the session - last line: %#", child._status._label, child._exitCode.load(), child._status._lastLine );
                else
                    SW_LOG_WARNING_ID( "NetPlay.ExitedUnwaitedDuringSession", "%# stopped during the session and could not be waited for - last line: %#", child._status._label, child._status._lastLine );
            }
        }
        // 거두는 중인 프로세스의 줄도 옮긴다(끝날 때까지 나오는 줄 - 서버의 끊김 줄 등). 번호는 멈추기 전과 같다(목록을 통째로 옮겼다).
        for ( size_t processIndex = 0; processIndex < _listStoppingProcess.size(); ++processIndex )
        {
            pollChildLines( *_listStoppingProcess[processIndex], static_cast<int32>( processIndex ) );
        }
        advanceStop( TaskExecutionThread::Worker );
        if ( _listLogLine.size() > kMaxLogLine )
            _listLogLine.erase( _listLogLine.begin(), _listLogLine.begin() + static_cast<ptrdiff_t>( _listLogLine.size() - kMaxLogLine ) );
    }

    void EditorNetPlaySessionSubsystem::pollChildLines( ChildProcess& child, int32 processIndex )
    {
        // 끝남은 읽기 스레드가 atomic 에 적는다. 상태 칸은 이 프레임 갱신에서만 옮긴다(`getProcessStatus` 는 사본 없이 이 칸을 빌려준다).
        const uint32 exited     = child._exited.load();
        child._status._bRunning = exited == 0;
        if ( exited == 1 )
            child._status._exitCode = child._exitCode.load(); // 2(기다리지 못함) · 0(돈다)은 종료 코드가 없다
        vector<string> listLine;
        {
            scoped_lock<mutex> lock{ child._mutex };
            listLine.swap( child._listPendingLine );
        }
        for ( string& line : listLine )
        {
            // 자식 로그의 소스 위치 줄(` -> 파일:줄`)은 옮기지 않는다. 옮기면 한 사건이 두 줄이 되어 Output Log 를 채운다.
            if ( line.rfind( EditorNetPlaySessionSubsystemInternal::kSourceLocationPrefix, 0 ) == 0 )
                continue;
            // Profiler 탭의 주기 질의 응답은 보관만 한다. 0.5 초마다 프로세스 수만큼 오므로, 출력하면 Output Log 와 마지막 줄을 채운다.
            if ( NetStatsReport::tryParseLine( line, child._status._statsReport ) )
            {
                ++child._status._statsReportCount;
                continue;
            }
            // Sync 탭이 물은 이력(한 줄)도 보관만 한다 — 수천 틱이 한 줄이라 Output Log 에 옮기지 않는다. 형식이 틀린 줄은 버리지 않고 로그로 넘긴다.
            if ( StateHashHistoryReport::tryParseReportLine( line, child._status._listStateHash ) )
            {
                ++child._status._stateHashReportCount;
                continue;
            }
            // Sync 탭이 물은 오브젝트별 해시(한 줄)도 보관만 한다 — 오브젝트 수만큼 길다.
            if ( GameObjectHashReport::tryParseObjectReportLine( line, child._status._objectHashTick, child._status._listObjectHash ) )
            {
                // 바란 틱보다 이른 답(서버는 멈췄고 클라이언트가 아직 따라오는 중)은 답으로 세지 않고 다시 묻는다 — 비교는 두 쪽이 같은 틱이어야 한다.
                // 상한에 닿으면 이른 답을 그대로 넘긴다: 비교가 "틱이 다르다" 로 실패해 드러난다(숨기지 않는다).
                const bool                              bEarly = child._status._objectHashTick < child._objectHashMinTick && child._objectHashRetryCount < EditorNetPlaySessionSubsystem::kMaxObjectHashRetry;
                StringBuilder<constant::buffer::kMax64> hashCommand;
                hashCommand.appendFormat( "%#\n", EditorNetPlaySessionSubsystem::kObjectHashCommand );
                if ( bEarly && child._process.writeInput( hashCommand.view() ) )
                {
                    ++child._objectHashRetryCount;
                    continue;
                }
                child._objectHashMinTick = 0;
                ++child._status._objectHashReportCount;
                continue;
            }
            // 자식의 로그 줄은 그 수준 · id 로 다시 쓴다 — 시나리오 · 게이트가 자식 줄도 id 로 센다(`ParsedLogLine` 이 쓰는 쪽과 같은 모양으로 읽는다).
            // 자식의 오류 줄은 경고로 남긴다. 에디터 로그의 오류 수는 에디터 자신의 오류만 센다. 로그 줄이 아닌 출력은 `NetPlay.ChildOutput` 이다.
            ParsedLogLine parsed;
            if ( ParsedLogLine::tryParse( line, parsed ) )
            {
                // id 는 정적 글자여야 한다(`LogEntry::_pID`) — intern 한 이름의 글자는 프로세스가 끝날 때까지 산다.
                const utf8*    pID   = parsed._id.empty() ? "NetPlay.ChildOutput" : hashed_string( parsed._id ).c_str();
                const LogLevel level = parsed._level == LogLevel::Error ? LogLevel::Warning : parsed._level;
                SW_LOG_WRITE( level, pID, "[%#] %#", child._status._label, parsed._message );
                if ( processIndex > 0 )
                    child._status.applyClientLogID( parsed._id ); // 0 번은 서버(전용 서버나 리슨 호스트)다
            }
            else
            {
                SW_LOG_INFO_ID( "NetPlay.ChildOutput", "[%#] %#", child._status._label, line );
            }
            if ( NetEmulationReport::tryParseLine( line, child._status._emulationReport ) )
                ++child._status._emulationReportCount;
            child._status._lastLine = line;
            _listLogLine.push_back( EditorNetPlayLogLine{ std::move( line ), processIndex } );
            ++_logSerial;
        }
    }

    bool EditorNetPlaySessionSubsystem::sendServerCommand( string_view command )
    {
        return sendProcessCommand( EditorNetPlayParams::kServerProcessIndex, command );
    }

    bool EditorNetPlaySessionSubsystem::sendProcessCommand( int32 processIndex, string_view command )
    {
        if ( processIndex < 0 || processIndex >= getProcessCount() )
            return false;
        ChildProcess& child = *_listChildProcess[static_cast<size_t>( processIndex )];
        if ( child._exited.load() != 0 )
            return false;
        // 줄을 스택 버퍼에 다시 짓지 않는다 — 명령이 디버그 채널 토큰일 때 지우지 않은 사본이 남는다.
        return child._process.writeInput( command ) && child._process.writeInput( "\n" );
    }

    bool EditorNetPlaySessionSubsystem::requestObjectHashes( int32 processIndex, uint64 minTick )
    {
        if ( processIndex < 0 || processIndex >= getProcessCount() )
            return false;
        ChildProcess& child         = *_listChildProcess[static_cast<size_t>( processIndex )];
        child._objectHashMinTick    = minTick;
        child._objectHashRetryCount = 0;
        return sendProcessCommand( processIndex, kObjectHashCommand );
    }

    int32 EditorNetPlaySessionSubsystem::getConnectedClientCount() const
    {
        return ContainerUtil::countIf( _listChildProcess, []( const unique_ptr<ChildProcess>& pChild )
        { return pChild->_status._bConnected; } );
    }

    int32 EditorNetPlaySessionSubsystem::getReadyClientCount() const
    {
        return ContainerUtil::countIf( _listChildProcess, []( const unique_ptr<ChildProcess>& pChild )
        { return pChild->_status.isReady(); } );
    }

    void EditorNetPlayProcessStatus::applyClientLogID( string_view logID )
    {
        // 접속 줄과 월드 줄은 순서가 정해져 있지 않다(세션이 접속 결과를 읽기 전에 라우터가 월드 알림을 읽을 수 있다) — 한 줄이 다른 칸을 지우지 않는다.
        // shortcut: 씬을 옮겨 월드를 떠난 것은 줄이 없어 `_bInServerWorld` 가 남는다. 실행 중 씬을 옮긴 뒤 다시 기다리는 시나리오가 생기면 떠남 줄을 더한다.
        if ( logID == SW_LOG_ID_NET_SESSION_CONNECTED )
        {
            _bConnected = true;
        }
        else if ( logID == SW_LOG_ID_NET_SESSION_WORLD_ENTERED )
        {
            _bInServerWorld = true;
        }
        else if ( logID == SW_LOG_ID_NET_SESSION_LOST_SERVER )
        {
            // 서버가 끊었다(합성 대조 거절 · 시한) — 붙은 수가 줄어야 시나리오가 끊김을 기다린다
            _bConnected     = false;
            _bInServerWorld = false;
        }
    }

    const EditorNetPlayProcessStatus& EditorNetPlaySessionSubsystem::getProcessStatus( int32 processIndex ) const
    {
        static const EditorNetPlayProcessStatus s_noProcess{}; // 불변 — 없는 번호의 빈 상태
        if ( processIndex < 0 || processIndex >= getProcessCount() )
            return s_noProcess;
        return _listChildProcess[static_cast<size_t>( processIndex )]->_status;
    }

    void EditorNetPlaySessionSubsystem::requestStop()
    {
        // 디버그 채널은 프로세스가 하나도 뜨지 않은 실패한 시작(`start` 의 첫 `launchChild`)에서도 내놓는다 — 쓰지 않을 토큰을 메모리에 남기지 않는다.
        _debugChannelPort = 0;
        _debugChannelToken.secureZero();
        if ( _listChildProcess.empty() )
            return;
        SW_ASSERT( _stopPhase == StopPhase::Idle ); // 거두는 중이면 `_listChildProcess` 는 비어 있다(`start` 가 거절한다)
        // 정상 종료한다. 클라이언트부터 끄면 서버 로그에 끊김이 남아 접속과 끊김을 한 줄로 확인할 수 있다. 이미 끝난 프로세스는 건너뛴다.
        for ( size_t processIndex = _listChildProcess.size(); processIndex-- > 0; )
        {
            ChildProcess& child  = *_listChildProcess[processIndex];
            child._bExitReported = true; // 끄는 중의 끝남은 알리지 않는다
            if ( child._exited.load() == 0 && child._process.writeInput( "quit\n" ) == false )
                SW_LOG_WARNING_ID( "NetPlay.CouldNotSendQuit", "Could not send quit to %# - it is terminated after the timeout", child._status._label );
        }
        // 프로세스는 거둘 때까지 따로 둔다 - 이때부터 세션은 돌지 않는다(`isRunning` 거짓 · 명령을 보내지 않는다 · 디버그 채널을 내놓는다).
        _listStoppingProcess = std::move( _listChildProcess );
        _listChildProcess.clear();
        _stopDeadline = Deadline::after( ClockReference::realTime(), _activePlayParams._stopTimeout );
        _stopPhase    = StopPhase::WaitingForExit;
        SW_LOG_INFO_ID( "NetPlay.MultiplayerSessionStoppingProcess", "Multiplayer session stopping - %# process(es)", _listStoppingProcess.size() );
    }

    void EditorNetPlaySessionSubsystem::advanceStop( const TaskExecutionThread placement )
    {
        switch ( _stopPhase )
        {
            case StopPhase::Idle:
            {
                return;
            }
            case StopPhase::WaitingForExit:
            {
                bool bAllExited = true;
                for ( const unique_ptr<ChildProcess>& pChild : _listStoppingProcess )
                {
                    bAllExited = bAllExited && pChild->_exited.load() != 0;
                }
                if ( bAllExited == false && _stopDeadline.isExpired() == false )
                    return;
                EditorNetPlayStopInput input;
                for ( const unique_ptr<ChildProcess>& pChild : _listStoppingProcess )
                {
                    if ( pChild->_exited.load() == 0 )
                    {
                        SW_LOG_WARNING_ID( "NetPlay.DidNotExitWithin", "%# did not exit within %# s - terminating it (its trace is lost) - last line: %#", pChild->_status._label, _activePlayParams._stopTimeout.toSeconds(),
                                           pChild->_status._lastLine );
                        (void)pChild->_process.terminate( 1 ); // 죽으면 파이프가 닫혀 읽기 스레드가 끝난다
                    }
                    input._listReader.push_back( &pChild->_reader );
                    input._listTraceSource.push_back( EditorNetPlayTraceSource{ pChild->_status._label, pChild->_status._tracePath } );
                }
                input._traceFolder = _traceFolder;
                if ( placement == TaskExecutionThread::CallingThread )
                {
                    finishStop( EditorNetPlayStopInput::runSession( input )._mergedTracePath );
                    return;
                }
                _pStopJob->start<&EditorNetPlayStopInput::runJob>( "EditorNetPlayStop", std::move( input ) );
                _stopPhase = StopPhase::Merging;
                return;
            }
            case StopPhase::Merging:
            {
                EditorNetPlayStopResult result;
                if ( _pStopJob->take( result ) == AsyncLoadState::Ready )
                    finishStop( result._mergedTracePath );
                return;
            }
        }
    }

    void EditorNetPlaySessionSubsystem::stopAndWait()
    {
        requestStop();
        // 기다리는 동안에도 줄을 옮긴다(`update`). 끝남 기다리기는 이 스레드에서 끝까지 하고(`CallingThread`), 이미 낸 합치기 잡이 있으면 그 결과를 기다린다.
        while ( _stopPhase == StopPhase::WaitingForExit )
        {
            // 세대를 먼저 읽고 줄 · 끝남을 본다 — 그 뒤에 읽기 스레드가 적은 것은 세대를 올려 아래 대기가 바로 돌아온다.
            const uint32 epoch = _childActivity.prepareWait();
            for ( size_t processIndex = 0; processIndex < _listStoppingProcess.size(); ++processIndex )
            {
                pollChildLines( *_listStoppingProcess[processIndex], static_cast<int32>( processIndex ) );
            }
            advanceStop( TaskExecutionThread::CallingThread );
            if ( _stopPhase == StopPhase::WaitingForExit )
                // 자식 줄 · 끝남이 깨우고, 없으면 강제 종료 시한에 깬다. 위 판정 뒤 시한이 지났어도 1 ms 로 깬다 — 음수를 uint32 로 바꾸면 사실상 끝없는 대기였다
                _childActivity.commitWait( epoch, static_cast<uint32>( MathUtil::max( _stopDeadline.getRemaining().toWaitMilliseconds(), 1 ) ) );
            else
                _childActivity.cancelWait();
        }
        if ( _stopPhase == StopPhase::Merging )
        {
            // 합치기 잡의 완료를 기다린다(돕는다) — 결과를 주기적으로 묻고 잠들지 않는다.
            EditorNetPlayStopResult result;
            if ( _pStopJob->waitAndTake( result ) == AsyncLoadState::Ready )
                finishStop( result._mergedTracePath );
        }
    }

    void EditorNetPlaySessionSubsystem::finishStop( const AbsolutePath& mergedTracePath )
    {
        // 읽기 스레드는 합류했다 - 남은 줄은 모두 쌓여 있다.
        for ( size_t processIndex = 0; processIndex < _listStoppingProcess.size(); ++processIndex )
        {
            pollChildLines( *_listStoppingProcess[processIndex], static_cast<int32>( processIndex ) );
        }
        for ( const unique_ptr<ChildProcess>& pChild : _listStoppingProcess )
        {
            SW_LOG_INFO_ID( "NetPlay.ChildExited", "%# exited with code %#", pChild->_status._label, pChild->_exitCode.load() );
        }
        _listStoppingProcess.clear();
        _mergedTracePath      = mergedTracePath;
        _bMergedTraceUnopened = _mergedTracePath.empty() == false;
        _stopPhase            = StopPhase::Idle;
        SW_LOG_INFO_ID( "NetPlay.SessionStopped", "Multiplayer session stopped%#%#", _mergedTracePath.empty() ? "" : " - merged trace ", _mergedTracePath.str() );
    }

    SW_EDITOR_SUBSYSTEM( EditorNetPlaySessionSubsystem );
} // namespace sw::editor
