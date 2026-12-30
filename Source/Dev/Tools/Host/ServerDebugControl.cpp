#include "pch.h"

#include "Dev/Tools/Host/ServerDebugControl.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Dev/Tools/DevToolsVariables.h"

#include "Engine/Diagnostics/Observability/DebugChannel.h"
#include "Engine/Network/Server/ShutdownSignal.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"

// 개발 구성에만 있다 — 배포는 짓지 않고 `ServerApp` 이 `build::kShipping` 이 아닐 때만 만든다.

namespace sw
{
    /** @brief `-gv_debugChannelPort=N`: 디버그 채널(개발 명령 원격 실행, 루프백 TCP)을 이 포트에 엽니다(0=끄기). 토큰(`gv_debugChannelToken`)이 있어야 열립니다. Shipping 에는 없습니다. */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_debugChannelPort, 0, "디버그 채널 포트 (0=끄기, 루프백 전용, 토큰 필요)", 0, constant::network::kMaxPort );
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalSecret, gv_debugChannelToken, "", "디버그 채널 접속 토큰" );
    /**
     * @brief `-gv_serverStartPaused=1`: 첫 틱을 돌기 전에 멈춘 채로 기동합니다(되감기).
     * @details 명령(`intent.play` · `step N`)은 기동 뒤 표준 입력이나 디버그 채널로 오므로 그 사이 틱이 돌면 목표 틱에서 정확히 멈출 수 없다. 멈춘 채 뜨면 틱 0 에서
     *          재생을 걸고 `step` 으로 한 틱씩 진행할 수 있다(언리얼 `-pause` · 유니티 Play Mode 의 Pause On Start 와 같은 쓰임). Shipping 에는 없다.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_serverStartPaused, false, "첫 틱 전에 멈춘 채 기동 (재생 서버를 틱 0 에서 잡는다)" );
    /** @brief `-gv_serverExitAfterTicks=N`: N 틱을 돈 뒤 스스로 정상 종료합니다(기동과 종료 테스트 · 스크립트의 서버 짝 실행). 배포 서버는 운영과 같은 종료 신호로 끝낸다. */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_serverExitAfterTicks, 0, "이 틱 수를 돈 뒤 정상 종료 (0=끄기)" );

    ServerDebugControl::ServerDebugControl( ServerTickCountDelegate tickCount )
        : _tickCount{ std::move( tickCount ) }
        , _loopRegistry{}
        , _listLoopRegistration{}
        , _listLoopSubscription{}
        , _helpSuffix{}
        , _console{}
        , _transport{}
        , _channel{}
        , _bPaused{ SW_FALSE }
        , _bChannelPending{ SW_FALSE }
    {
        registerLoopCommands();
    }

    ServerDebugControl::~ServerDebugControl() = default;

    const utf8* ServerDebugControl::getHelpSuffix() const
    {
        return _helpSuffix.c_str();
    }

    void ServerDebugControl::registerLoopCommands()
    {
        _listLoopRegistration = {
            DevCommandRegistration{ "pause",          "pause",                        "Pause the server loop",  &ServerDebugControl::runPause, this},
            DevCommandRegistration{"resume",         "resume",                       "Resume the server loop", &ServerDebugControl::runResume, this},
            DevCommandRegistration{  "step", "step [<ticks>]", "Pause, then run <ticks> ticks (1 if omitted)",   &ServerDebugControl::runStep, this},
        };
        _helpSuffix = " (Dev: ";
        for ( const DevCommandRegistration& registration : _listLoopRegistration )
        {
            _listLoopSubscription.push_back( _loopRegistry.subscribeEntry( &registration ) );
            _helpSuffix += registration._pUsage;
            _helpSuffix += " | ";
        }
        _helpSuffix += "dev commands and gv_* variables too)";
    }

    void ServerDebugControl::startConsole()
    {
        _console.emplace( nullptr, &_loopRegistry );
        if ( gv_serverStartPaused )
        {
            _bPaused = SW_TRUE;
            SW_LOG_INFO_ID( "Server.ServerStartsPausedTick", "Server starts paused at tick %# (-gv_serverStartPaused)", _tickCount() );
        }
    }

    void ServerDebugControl::stopConsole()
    {
        stopChannel();
        _console.reset();
    }

    bool ServerDebugControl::startChannel()
    {
        if ( gv_debugChannelPort <= 0 )
            return true;
        if ( _console.has_value() == false )
        {
            SW_LOG_ERROR_ID( "Server.DebugChannelRequestedGv", "The debug channel was requested (-gv_debugChannelPort=%#) before the dev console started", static_cast<int32>( gv_debugChannelPort ) );
            return false;
        }
        // 토큰은 표준 입력으로 온다(`set gv_debugChannelToken …` — 명령줄은 같은 기계의 다른 사용자도 프로세스 목록으로 읽는다). 오면 `poll` 이 연다. 토큰 없이는 열지 않는다.
        if ( gv_debugChannelToken.isEmpty() )
        {
            SW_LOG_INFO_ID( "Server.DebugChannelWaitsForToken", "The debug channel (port %#) opens when gv_debugChannelToken arrives on standard input", static_cast<int32>( gv_debugChannelPort ) );
            _bChannelPending = SW_TRUE;
            return true;
        }
        return openChannel();
    }

    bool ServerDebugControl::openChannel()
    {
        // 토큰 변수 이름은 이 개발 파일만 안다 — 채널(관리 채널과 함께 쓰는 배포 코드)은 이름 없이 거절만 한다.
        const uint16 port = static_cast<uint16>( gv_debugChannelPort );
        _transport        = StreamTransportFactory::createPlatformTransport();
        _channel          = make_unique<DebugChannel>();
        DebugChannel::Desc settings;
        settings._bindAddress = NetAddress::makeLoopback( port );
        settings._token       = SecretText( gv_debugChannelToken.reveal().view() );
        StreamTransportDesc transportSettings;
        transportSettings._idleTimeout = Duration::zero(); // 에디터는 서버가 멈춰 있는 동안에도 붙어 있다
        const bool bStarted            = _channel->initialize( _transport.get(), transportSettings, settings,
                                                               SW_DELEGATE_LAMBDA( DebugChannelExecuteDelegate, [this]( string_view line ) -> DebugChannelReply
        {
            DevConsole::Reply executed = _console->execute( line );
            if ( executed.has_value() == false )
                return unexpected<string>( std::move( executed.error()._reason ) );
            return std::move( *executed );
        } ) );
        if ( bStarted == false )
        {
            SW_LOG_ERROR_ID( "Server.DebugChannelRequestedGv2", "The debug channel was requested (-gv_debugChannelPort=%#) but could not start", static_cast<int32>( gv_debugChannelPort ) );
            _channel.reset();
            _transport.reset();
            return false;
        }
        return true;
    }

    void ServerDebugControl::stopChannel()
    {
        _bChannelPending = SW_FALSE;
        if ( _channel != nullptr )
            _channel->shutdown();
        _channel.reset();
        _transport.reset();
    }

    void ServerDebugControl::poll()
    {
        const bool bChannelCanOpen = _console.has_value() && gv_debugChannelToken.isEmpty() == false;
        if ( _bChannelPending == SW_TRUE && bChannelCanOpen )
        {
            _bChannelPending = SW_FALSE;
            (void)openChannel(); // 열지 못하면 openChannel 이 알린다 — 에디터의 채널 붙기가 시한에 진다
        }
        if ( _channel != nullptr )
            (void)_channel->poll();
    }

    bool ServerDebugControl::executeCommand( string_view command )
    {
        // Dev 는 개발 콘솔과 같은 명령(개발 명령 · gv_* 전역 변수 · 서버 루프 명령)을 받는다. Shipping 서버는 ServerApp 의 네 가지만 받는다.
        if ( _console.has_value() == false )
            return false;
        (void)_console->submit( command ); // 응답과 실패는 DevConsole 이 로그에 남긴다
        return true;
    }

    void ServerDebugControl::onTickFinished()
    {
        const uint64 tickCount = _tickCount();
        const bool   bStepping = _bPaused && _pendingStepCount > 0;
        if ( bStepping )
            --_pendingStepCount;
        const bool bLastStepDone = bStepping && _pendingStepCount == 0;
        if ( bLastStepDone )
            SW_LOG_INFO_ID( "Server.ServerSteppedTickPaused", "Server stepped to tick %# (paused)", tickCount );
        if ( gv_serverExitAfterTicks > 0 && tickCount >= static_cast<uint64>( gv_serverExitAfterTicks ) )
            ShutdownSignal::request( ShutdownCause::TickLimit );
    }

    DevCommandResult ServerDebugControl::runPause( const DevCommandRegistration& command, const vector<string>& /*listArgument*/ )
    {
        ServerDebugControl& control = getControl( command );
        control._bPaused            = SW_TRUE;
        control._pendingStepCount   = 0;
        SW_LOG_INFO_ID( "Server.ServerPausedTick", "Server paused at tick %#", control._tickCount() );
        return control.makeStateReply();
    }

    DevCommandResult ServerDebugControl::runResume( const DevCommandRegistration& command, const vector<string>& /*listArgument*/ )
    {
        ServerDebugControl& control = getControl( command );
        control._bPaused            = SW_FALSE;
        control._pendingStepCount   = 0;
        SW_LOG_INFO_ID( "Server.ServerResumedTick", "Server resumed at tick %#", control._tickCount() );
        return control.makeStateReply();
    }

    DevCommandResult ServerDebugControl::runStep( const DevCommandRegistration& command, const vector<string>& listArgument )
    {
        ServerDebugControl& control   = getControl( command );
        int32               stepCount = 1;
        if ( listArgument.empty() == false && DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 1, MathUtil::kMaxInt32, stepCount ) == false )
            return DevCommandFailure::makeFormat( "step takes a positive tick count - got '%#'", listArgument[0] );
        if ( control._bPaused == false )
            SW_LOG_INFO_ID( "Server.ServerPausedTick", "Server paused at tick %#", control._tickCount() );
        control._bPaused          = SW_TRUE; // 도는 중에 step 이면 멈추고 그만큼만 돈다.
        control._pendingStepCount = static_cast<uint32>( stepCount );
        return control.makeStateReply();
    }

    ServerDebugControl& ServerDebugControl::getControl( const DevCommandRegistration& command )
    {
        // 루프 명령 줄의 문맥은 올린 조종 자신이다(`registerLoopCommands`). 문맥 칸이 const 라 여기서 푼다.
        return *static_cast<ServerDebugControl*>( const_cast<void*>( command._pContext ) );
    }

    DevCommandReply ServerDebugControl::makeStateReply() const
    {
        return DevCommandReply::okFormat( "%#tick %#", _bPaused ? "paused " : "running ", _tickCount() );
    }
} // namespace sw
