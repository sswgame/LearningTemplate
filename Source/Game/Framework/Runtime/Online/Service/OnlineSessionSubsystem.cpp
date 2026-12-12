#include "pch.h"

#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/WallClock.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"
#include "Game/Framework/Runtime/Online/Service/IOnlineLocalServer.h"
#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/IStreamTransport.h"
#include "Foundation/Network/Transport/PlatformSocketUtil.h"

namespace sw
{
    namespace
    {
        struct OnlineSessionSubsystemInternal
        {
            static constexpr const utf8* kPlatformText =
#if defined( SW_PLATFORM_WINDOWS )
                "windows";
#elif defined( SW_PLATFORM_LINUX )
                "linux";
#elif defined( SW_PLATFORM_ANDROID )
                "android";
#elif defined( SW_PLATFORM_WEB )
                "web";
#else
    #error "Unsupported platform"
#endif

            static OnlineSessionInfo makeInfo( const GameSettings& settings )
            {
                OnlineSessionInfo info;
                info._gameBuild = settings._onlineGameBuild;
                info._platform  = kPlatformText;
                return info;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    OnlineSessionSubsystem::OnlineSessionSubsystem( const GameSettings& settings )
        : _settings{ settings }
        , _clock{}
        , _localServer{}
        , _tlsContext{}
        , _transport{}
        , _client{}
        , _listClient{}
        , _bConnected{ SW_FALSE }
    {
    }

    OnlineSessionSubsystem::~OnlineSessionSubsystem()
    {
        disconnect();
    }

    SubsystemInitResult OnlineSessionSubsystem::initializeSubsystem()
    {
        const OnlineSessionInfo                  info        = OnlineSessionSubsystemInternal::makeInfo( _settings );
        const vector<const OnlineClientFactory*> listFactory = OnlineClientFactory::getEntries().getItems(); // 사본 — 만드는 동안 표가 바뀌어도 훑기가 깨지지 않는다
        for ( const OnlineClientFactory* pFactory : listFactory )
        {
            ClientEntry entry;
            entry._client   = pFactory->_pCreate( _client, info );
            entry._typeHash = pFactory->_typeHash;
            if ( entry._client == nullptr || _client.registerClientService( entry._client.get() ) == false )
            {
                SW_LOG_ERROR_ID( "OnlineSessionSubsystem.ClientNotRegistered", "Online client '%#' could not be registered (no client or its method range is taken)", pFactory->_pName );
                return SubsystemInitResult::Failed;
            }
            _listClient.push_back( std::move( entry ) );
        }
        return SubsystemInitResult::Succeeded;
    }

    void OnlineSessionSubsystem::shutdownSubsystem()
    {
        disconnect();
        _listClient.clear();
    }

    expected<void> OnlineSessionSubsystem::connect()
    {
        const string& address = _settings._onlineServerAddress; // 개발 구성의 실행 인자 덮어쓰기는 게임 인스턴스가 이미 넣었다(`IGameSettingsOverride`)
        if ( address.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "no server address (onlineServerAddress in gamesettings)" } );
        if ( _settings._onlineGameBuild.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "no game build text (onlineGameBuild in gamesettings)" } );
        if ( _settings._onlineRequestRetryLimit < 0 )
            return unexpected( Error{ ErrorKind::InvalidArgument, "no request retry limit (onlineRequestRetryLimit in gamesettings)" } );
        NetAddress serverAddress;
        if ( PlatformSocketUtil::resolveAddress( address, OnlineProtocolConstant::kDefaultPort, serverAddress ) == false )
            return unexpected( Error{ ErrorKind::NotFound, "the server address did not resolve", address } );
        // 실패할 수 있는 준비(전송 · TLS)를 모두 마친 뒤에야 지금 연결을 닫는다 — 준비가 지면 연결이 그대로다(`startLocalServer` 와 같은 순서).
        unique_ptr<IStreamTransport> transport = StreamTransportFactory::createPlatformTransport();
        if ( transport == nullptr )
            return unexpected( Error{ ErrorKind::Unsupported, "this platform has no stream transport" } );
        // 서버의 서비스 스트림은 늘 TLS 1.3 이다. 믿을 인증서가 비면 개발 구성만 개발 인증서를 못 박아 믿고, 배포 구성은 여기서 오류다.
        expected<unique_ptr<ITLSContext>> tlsContext = NetSecurity::createClientTLSContext( game::getSubsystem<INetSecurityProvider>(), _settings._onlineTrustFile, "" );
        if ( tlsContext.has_value() == false )
            return unexpected( tlsContext.error() );
        disconnect();
        _transport  = std::move( transport );
        _tlsContext = std::move( *tlsContext );
        return connectTo( _transport.get(), OnlineClientSecurity::tls( *_tlsContext ), serverAddress );
    }

    expected<void> OnlineSessionSubsystem::connectTo( IStreamTransport* pTransport, const OnlineClientSecurity& security, const NetAddress& address )
    {
        if ( _settings._onlineRequestRetryLimit < 0 )
            return unexpected( Error{ ErrorKind::InvalidArgument, "no request retry limit (onlineRequestRetryLimit in gamesettings)" } );
        _client.shutdown();
        OnlineServiceClientDesc settings{ security, OnlineRetryPolicy::make( _settings._onlineRequestRetryLimit ) };
        settings._transportSettings._ioThreadCount = 0; // `update` 가 전송을 돌린다
        settings._serverAddress                    = address;
        settings._gameBuild                        = _settings._onlineGameBuild;
        expected<void> result                      = _client.initialize( pTransport, settings );
        _bConnected                                = result.has_value() ? SW_TRUE : SW_FALSE;
        return result;
    }

    expected<void> OnlineSessionSubsystem::startLocalServer( string_view serverConfigPath )
    {
        if ( build::kShipping )
            return unexpected( Error{ ErrorKind::Unsupported, "the in-process online server is a development tool" } );
        IOnlineLocalServerFactory* const pFactory = game::findSubsystem<IOnlineLocalServerFactory>();
        if ( pFactory == nullptr )
            return unexpected( Error{ ErrorKind::Unsupported, "this build target has no online server code (a Client target does not build Server/ folders)", build::kTargetName } );
        if ( _settings._onlineRequestRetryLimit < 0 )
            return unexpected( Error{ ErrorKind::InvalidArgument, "no request retry limit (onlineRequestRetryLimit in gamesettings)" } );
        // 예외 - 서비스 시각의 뿌리다(`OnlineServerService` 와 같은 자리). 새 서버와 전송이 선 뒤에야 지금 연결을 닫는다 - 설정이 틀리거나 전송이 없으면 연결이 그대로다.
        unique_ptr<IStreamTransport> transport = StreamTransportFactory::createPlatformTransport();
        if ( transport == nullptr )
            return unexpected( Error{ ErrorKind::Unsupported, "this platform has no stream transport" } );
        expected<unique_ptr<IOnlineLocalServer>> server = pFactory->createLocalServer( serverConfigPath, _clock, WallClock::nowUnixMilliseconds() );
        if ( server.has_value() == false )
            return unexpected( server.error() );
        disconnect();
        _localServer = std::move( *server );
        _transport   = std::move( transport );
        return connectTo( _transport.get(), OnlineClientSecurity::plaintextLoopback(), NetAddress::makeLoopback( _localServer->getListenPort() ) );
    }

    const string& OnlineSessionSubsystem::getHubServerID() const
    {
        return _settings._onlineHubServerID;
    }

    Duration OnlineSessionSubsystem::getHubReconnectTimeout() const
    {
        return _settings._onlineHubReconnectSeconds;
    }

    void OnlineSessionSubsystem::disconnect()
    {
        _client.shutdown();
        _bConnected = SW_FALSE;
        _transport.reset();
        _tlsContext.reset();
        _localServer.reset(); // 지우면 서버가 내려간다
    }

    void OnlineSessionSubsystem::update()
    {
        if ( _bConnected == SW_TRUE )
            updateAt( _clock.nowMilliseconds() );
    }

    void OnlineSessionSubsystem::updateAt( MonotonicMilliseconds now )
    {
        if ( _bConnected == SW_FALSE )
            return;
        _client.update( now );
        if ( _localServer != nullptr )
            _localServer->update( WallClock::nowUnixMilliseconds() );
    }

    ServiceStore* OnlineSessionSubsystem::findLocalServerStore() const
    {
        return _localServer != nullptr ? _localServer->findStore() : nullptr;
    }

    OnlineClientService* OnlineSessionSubsystem::findByType( uint64 typeHash ) const
    {
        for ( const ClientEntry& entry : _listClient )
        {
            if ( entry._typeHash == typeHash )
                return entry._client.get();
        }
        return nullptr;
    }
} // namespace sw
