#include "pch.h"

#include "Engine/Net/Server/ServerAdminChannel.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Serializer/SecretText.h"
#include "Engine/Diagnostics/Observability/DebugChannel.h"
#include "Engine/Net/Server/ServiceHealthRegistry.h"
#include "Engine/System/Config/ServerConfig.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/IStreamTransport.h"
#include "Foundation/Process/ShutdownSignal.h"

namespace sw
{
    ServerAdminChannel::ServerAdminChannel()
        : _transport{ nullptr }
        , _channel{ nullptr }
        , _pHealthRegistry{ nullptr }
        , _status{}
        , _bMaintenance{ SW_FALSE }
    {
    }

    ServerAdminChannel::~ServerAdminChannel() = default;

    bool ServerAdminChannel::readToken( const ServerConfig& config, SecretText& outToken )
    {
        outToken.secureZero();
        if ( config._adminChannelPort <= 0 )
            return true;
        // 토큰은 환경에서만 읽는다(설정 파일 · 명령줄에 두지 않는다). 없거나 비면 채널을 토큰 없이 여는 대신 기동을 멈춘다.
        if ( SecretText::tryReadEnvironmentNonEmpty( config._adminChannelTokenEnvironment, outToken ) )
            return true;
        SW_LOG_ERROR_ID( "Server.AdminChannelEnabledAdminChannelPort", "The admin channel is enabled (_adminChannelPort=%#) but the token environment variable '%#' is not set or empty - the server does not start without a token",
                         config._adminChannelPort, config._adminChannelTokenEnvironment.c_str() );
        return false;
    }

    bool ServerAdminChannel::start( const ServerConfig& config, ServiceHealthRegistry& healthRegistry, const ServerAdminStatusDelegate& status )
    {
        if ( config._adminChannelPort <= 0 )
            return true;
        DebugChannelDesc settings;
        if ( readToken( config, settings._token ) == false )
            return false;
        _pHealthRegistry      = &healthRegistry;
        _status               = status;
        _transport            = StreamTransportFactory::createPlatformTransport();
        _channel              = make_unique<DebugChannel>();
        settings._bindAddress = NetAddress::makeLoopback( static_cast<uint16>( config._adminChannelPort ) );
        StreamTransportDesc transportSettings;
        transportSettings._idleTimeout = config._admin._idleTimeout; // 열어 두고 잊은 연결을 닫는다
        const bool bStarted            = _channel->initialize( _transport.get(), transportSettings, settings,
                                                               SW_DELEGATE_LAMBDA( DebugChannelExecuteDelegate, [this]( string_view line )
        { return executeCommand( line ); } ) );
        if ( bStarted == false )
        {
            SW_LOG_ERROR_ID( "Server.AdminChannelAdminChannelPortCould", "The admin channel (_adminChannelPort=%#) could not start", config._adminChannelPort );
            _channel.reset();
            _transport.reset();
            return false;
        }
        SW_LOG_INFO_ID( "Server.AdminChannelListeningLoopback", "Admin channel listening on loopback port %# (token from environment variable %#)", _channel->getListenPort(), config._adminChannelTokenEnvironment.c_str() );
        return true;
    }

    void ServerAdminChannel::stop()
    {
        if ( _channel != nullptr )
            _channel->shutdown();
        _channel.reset();
        _transport.reset();
        _pHealthRegistry = nullptr;
        _status          = ServerAdminStatusDelegate{};
    }

    void ServerAdminChannel::poll( const ScopedMemoryTag& /*memoryScope*/ )
    {
        if ( _channel != nullptr )
            (void)_channel->poll();
    }

    expected<string, string> ServerAdminChannel::executeCommand( string_view line )
    {
        const string_view command  = StringUtil::trim( line );
        const size_t      space    = command.find( ' ' );
        const string_view name     = space == string_view::npos ? command : command.substr( 0, space );
        const string_view argument = space == string_view::npos ? string_view{} : StringUtil::trim( command.substr( space + 1 ) );
        if ( name == "help" )
            return string( "admin commands: status | maintenance on|off|state | shutdown" );
        if ( name == "status" )
        {
            const ServerAdminStatus                  status = _status();
            StringBuilder<constant::buffer::kMax256> reply;
            reply.appendFormat( "tick %# connections %# maintenance %# draining %#", status._tickCount, status._connectionCount, _bMaintenance ? "on" : "off", status._bDraining ? "yes" : "no" );
            return reply.toString();
        }
        if ( name == "maintenance" )
        {
            if ( argument == "state" )
                return string( _bMaintenance ? "maintenance on" : "maintenance off" );
            if ( argument != "on" && argument != "off" )
                return unexpected<string>( "usage: maintenance on|off|state" );
            if ( _status()._bDraining )
                return unexpected<string>( "the server is draining for shutdown - maintenance mode cannot change" );
            _bMaintenance = argument == "on";
            _pHealthRegistry->setDraining( _bMaintenance ); // /readyz 503 이면 부하 분산기가 새 접속을 보내지 않는다. 이미 접속한 사람은 그대로다.
            SW_LOG_INFO_ID( "Server.AdminChannelMaintenanceMode", "Admin channel: maintenance mode %#", _bMaintenance ? "on" : "off" );
            return string( _bMaintenance ? "maintenance on" : "maintenance off" );
        }
        if ( name == "shutdown" )
        {
            SW_LOG_INFO_ID( "Server.AdminChannelGracefulShutdown", "Admin channel: graceful shutdown requested" );
            ShutdownSignal::request( ShutdownCause::Terminate ); // 종료 신호(SIGTERM)와 같은 길 - 드레인 뒤 정상 종료
            return string( "shutdown requested" );
        }
        return unexpected<string>( "unknown admin command (help lists them)" );
    }
} // namespace sw
