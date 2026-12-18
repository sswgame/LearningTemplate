#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Editor/AdminToolConnection.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/IStreamTransport.h"
#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    AdminToolConnection::AdminToolConnection()
        : _tlsContext{}
        , _pTransport{}
        , _client{}
        , _admin{}
        , _login{}
        , _state{ AdminToolConnectionState::Disconnected }
        , _bServiceRegistered{ SW_FALSE }
        , _bReadyReported{ SW_FALSE }
    {
    }

    AdminToolConnection::~AdminToolConnection()
    {
        close();
    }

    expected<void> AdminToolConnection::open( string_view address, string_view gameBuild, string_view tlsTrustFile )
    {
        close();
        NetAddress serverAddress;
        if ( NetAddress::parse( address, 0, serverAddress ) == false || serverAddress.isValid() == false )
        {
            _state = AdminToolConnectionState::Failed;
            return unexpected( Error{ ErrorKind::InvalidArgument, "GM address needs host:port (for example 127.0.0.1:7778)" } );
        }
        _pTransport = StreamTransportFactory::createPlatformTransport();
        if ( _pTransport == nullptr )
        {
            _state = AdminToolConnectionState::Failed;
            return unexpected( Error{ ErrorKind::InvalidArgument, "this platform has no stream transport" } );
        }
        if ( _bServiceRegistered == false )
        {
            _admin.initialize( &_client );
            if ( _client.registerClientService( &_admin ) == false )
            {
                _state = AdminToolConnectionState::Failed;
                return unexpected( Error{ ErrorKind::InvalidArgument, "the GM client could not be registered (method range already taken)" } );
            }
            AccountClientInfo info;
            info._build    = kGMToolBuild;
            info._platform = kGMToolPlatform;
            if ( _login.attach( _client, info ) == false ) // 로그인 없는 반쪽 연결은 열지 않는다
            {
                _state = AdminToolConnectionState::Failed;
                return unexpected( Error{ ErrorKind::InvalidArgument, "the GM account client could not be registered (method range already taken)" } );
            }
            _bServiceRegistered = SW_TRUE;
        }
        expected<unique_ptr<ITLSContext>> tlsContext = NetSecurity::createClientTLSContext( game::getSubsystem<INetSecurityProvider>(), tlsTrustFile, "" );
        if ( tlsContext.has_value() == false )
        {
            _state = AdminToolConnectionState::Failed;
            return unexpected( tlsContext.error() );
        }
        _tlsContext = std::move( *tlsContext );
        OnlineServiceClientDesc settings{ OnlineClientSecurity::tls( *_tlsContext ), OnlineRetryPolicy::none() }; // 운영 도구 — 사람이 오류를 보고 다시 한다
        settings._transportSettings._ioThreadCount = 0;                                                           // 에디터 프레임의 update 가 전송을 돌린다
        settings._serverAddress                    = serverAddress;
        settings._gameBuild                        = string( gameBuild );
        expected<void> started                     = _client.initialize( _pTransport.get(), settings );
        if ( started.has_value() == false )
        {
            _state = AdminToolConnectionState::Failed;
            return started;
        }
        _bReadyReported = SW_FALSE;
        _state          = AdminToolConnectionState::Connecting;
        return {};
    }

    void AdminToolConnection::close()
    {
        _client.shutdown();
        _pTransport.reset();
        _tlsContext.reset();
        _bReadyReported = SW_FALSE;
        _state          = AdminToolConnectionState::Disconnected;
    }

    void AdminToolConnection::update( MonotonicMilliseconds now )
    {
        if ( _state != AdminToolConnectionState::Connecting && _state != AdminToolConnectionState::Ready )
            return;
        _client.update( now );
        _login.update();
        const OnlineClientState clientState = _client.getState();
        if ( clientState == OnlineClientState::VersionMismatch || clientState == OnlineClientState::HandshakeFailed )
        {
            _state = AdminToolConnectionState::Failed; // 같은 빌드끼리 다시 걸어도 같다 — 사용자가 주소나 빌드를 고쳐 다시 연다
            return;
        }
        if ( _client.isReady() == false )
        {
            _state          = AdminToolConnectionState::Connecting;
            _bReadyReported = SW_FALSE; // 끊겼다 다시 붙으면 로그인을 다시 한다
            return;
        }
        _state = AdminToolConnectionState::Ready;
        if ( _bReadyReported == false )
        {
            _bReadyReported = SW_TRUE;
            _login.onReady( _client );
        }
    }

    const utf8* AdminToolConnection::getStateText() const
    {
        return getEnumName( _state );
    }
} // namespace sw::editor
