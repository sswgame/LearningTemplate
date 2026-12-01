#include "pch.h"

#include "GameFramework/Runtime/Online/Service/OnlineServiceClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogContext.h"
#include "Core/Math/MathUtil.h"
#include "Core/Network/Transport/IStreamTransport.h"
#include "Core/Serialization/ByteReader.h"

#include "GameFramework/Runtime/Online/Service/OnlineMethodTable.h"
#include "GameFramework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct OnlineServiceClientInternal
        {
            static constexpr Duration kFirstBackoff    = Duration::fromMilliseconds( 250 );
            static constexpr Duration kFirstRetryDelay = Duration::fromMilliseconds( 100 ); ///< 요청 재시도의 첫 대기 상한(첫 재시도는 [0, 100] ms)이다
        };
    } // namespace
} // namespace sw

namespace sw
{
    OnlineServiceClient::OnlineServiceClient()
        : _settings{ OnlineClientSecurity::sharedEndpoint(), OnlineRetryPolicy::none() }
        , _listService{}
        , _listQueuedCall{}
        , _listRetryCall{}
        , _listDrainingCall{}
        , _mapPendingCall{}
        , _ownedEndpoint{}
        , _ownedRequestClient{}
        , _pEndpoint{ nullptr }
        , _pRequestClient{ nullptr }
        , _pTransport{ nullptr }
        , _pSendingCall{ nullptr }
        , _connection{}
        , _nowMs{ 0 }
        , _nextConnectMs{ 0 }
        , _backoff{ ExponentialBackoff::createWithRandomSeed( OnlineServiceClientInternal::kFirstBackoff ) }
        , _serverTimeMs{ 0 }
        , _remoteConfigHash{ 0 }
        , _schemaHash{ 0 }
        , _requestIDAllocator{}
        , _state{ OnlineClientState::Disconnected }
        , _bSessionHeld{ SW_FALSE }
        , _bSharedEndpoint{ SW_FALSE }
        , _bInitialized{ SW_FALSE }
    {
    }

    OnlineClientService::~OnlineClientService()
    {
        while ( _listRegisteredClient.empty() == false )
        {
            _listRegisteredClient.back()->unregisterClientService( this ); // 목록에서 자기를 지운다
        }
    }

    OnlineServiceClient::~OnlineServiceClient()
    {
        shutdown();
        for ( OnlineClientService* pService : _listService ) // 키트가 더 오래 살면 그 소멸자가 파괴된 이 객체를 부르지 않게 끊는다
        {
            VectorUtil::removeIf( pService->_listRegisteredClient, [this]( const OnlineServiceClient* pClient )
            { return pClient == this; } );
        }
    }

    uint16 OnlineClientService::getMethodRange() const
    {
        return getProtocol().getMethodRange();
    }

    bool OnlineServiceClient::registerClientService( OnlineClientService* pService )
    {
        SW_ASSERT( pService != nullptr && _bInitialized == SW_FALSE );
        for ( const OnlineClientService* pExisting : _listService )
        {
            if ( pExisting->getMethodRange() == pService->getMethodRange() )
                return false;
        }
        _listService.push_back( pService );
        pService->_listRegisteredClient.push_back( this );
        pService->_registeredRange = pService->getMethodRange();
        return true;
    }

    void OnlineServiceClient::unregisterClientService( OnlineClientService* pService )
    {
        VectorUtil::removeIf( pService->_listRegisteredClient, [this]( const OnlineServiceClient* pClient )
        { return pClient == this; } );
        if ( VectorUtil::removeFirst( _listService, pService ) == 0 )
            return;
        cancelRequests( pService->_registeredRange ); // 기반 소멸자에서 불리므로 getMethodRange(가상)는 부르지 않는다
    }

    void OnlineServiceClient::cancelRequests( uint16 methodRange )
    {
        VectorUtil::removeIf( _listQueuedCall, [methodRange]( const QueuedCall& call )
        { return OnlineMethodRange::getRangeBase( call._method ) == methodRange; } );
        VectorUtil::removeIf( _listRetryCall, [methodRange]( const QueuedCall& call )
        { return OnlineMethodRange::getRangeBase( call._method ) == methodRange; } );
        for ( vector<QueuedCall>* pDraining : _listDrainingCall ) // 꺼내 도는 목록은 지우지 않고 표시만 — 도는 쪽의 인덱스를 지킨다
        {
            for ( QueuedCall& call : *pDraining )
            {
                if ( OnlineMethodRange::getRangeBase( call._method ) == methodRange )
                    call._bCancelled = SW_TRUE;
            }
        }
        for ( auto pendingIt = _mapPendingCall.begin(); pendingIt != _mapPendingCall.end(); )
        {
            if ( OnlineMethodRange::getRangeBase( pendingIt->second._call._method ) == methodRange )
                pendingIt = _mapPendingCall.erase( pendingIt ); // 요청 클라이언트의 항목은 남는다 — 응답이 오면 onNetResponse 가 찾지 못해 버린다
            else
                ++pendingIt;
        }
    }

    expected<void> OnlineServiceClient::initialize( IStreamTransport* pTransport, const OnlineServiceClientConfig& settings )
    {
        SW_ASSERT( _bInitialized == SW_FALSE );
        if ( settings._security._kind == OnlineClientSecurity::Kind::SharedEndpoint )
            return unexpected( Error{ ErrorKind::InvalidArgument, "online service client owns its endpoint - choose OnlineClientSecurity::tls (or plaintextLoopback), not sharedEndpoint" } );
        // 평문은 같은 기계에만 — 다른 주소로 가는 평문 연결은 맺지 않는다(조용히 TLS 로 바꾸지도 않는다).
        if ( settings._security._kind == OnlineClientSecurity::Kind::PlaintextLoopback && settings._serverAddress.isLoopback() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "plaintext is only allowed to a loopback address - use OnlineClientSecurity::tls", settings._serverAddress.toString() } );
        _settings                               = settings;
        StreamEndpointConfig endpointSettings   = settings._endpointSettings;
        endpointSettings._security._pTLSContext = settings._security._pTLSContext; // 보안 선택이 컨텍스트의 유일한 길이다
        _pTransport                             = pTransport;
        _schemaHash                             = OnlineProtocolRegistry::computeSchemaHash();
        _ownedEndpoint                          = sw::make_unique<StreamMessageEndpoint>();
        _ownedRequestClient                     = sw::make_unique<NetRequestClient>();
        const bool bTransportStartFailed        = pTransport == nullptr || _ownedEndpoint->initialize( pTransport, endpointSettings ) == false ||
                                           pTransport->initialize( _ownedEndpoint.get(), settings._transportSettings ) == false;
        if ( bTransportStartFailed )
            return unexpected( Error{ ErrorKind::ExternalFailure, "online service client could not start its stream transport" } );
        _ownedRequestClient->initialize( _ownedEndpoint.get() );
        _pEndpoint      = _ownedEndpoint.get();
        _pRequestClient = _ownedRequestClient.get();
        _bInitialized   = SW_TRUE;
        beginConnect();
        return {};
    }

    bool OnlineServiceClient::initializeOnSharedEndpoint( StreamMessageEndpoint* pEndpoint, NetRequestClient* pRequestClient, StreamConnectionHandle handle,
                                                          const OnlineServiceClientConfig& settings )
    {
        SW_ASSERT( _bInitialized == SW_FALSE );
        const bool bInvalidClientArguments = pEndpoint == nullptr || pRequestClient == nullptr || handle.isValid() == false;
        if ( bInvalidClientArguments || settings._security._kind != OnlineClientSecurity::Kind::SharedEndpoint )
            return false;
        _settings        = settings;
        _schemaHash      = OnlineProtocolRegistry::computeSchemaHash();
        _pEndpoint       = pEndpoint;
        _pRequestClient  = pRequestClient;
        _connection      = handle;
        _bSharedEndpoint = SW_TRUE;
        _bInitialized    = SW_TRUE;
        _state           = OnlineClientState::Negotiating;
        sendHello();
        return true;
    }

    void OnlineServiceClient::shutdown()
    {
        if ( _bInitialized == SW_FALSE )
            return;
        _bInitialized = SW_FALSE;
        failQueuedCalls( NetRequestStatus::Cancelled, OnlineError::kUnavailable );
        if ( _bSharedEndpoint == SW_FALSE )
        {
            _ownedRequestClient->shutdown(); // 날아가던 요청은 Cancelled
            _pTransport->shutdown();
            _ownedEndpoint->shutdown();
        }
        _mapPendingCall.clear();
        _state = OnlineClientState::Disconnected;
    }

    void OnlineServiceClient::update( MonotonicMilliseconds nowMs )
    {
        if ( _bInitialized == SW_FALSE )
            return;
        _nowMs = nowMs;
        if ( _bSharedEndpoint == SW_FALSE )
        {
            if ( _settings._transportSettings._ioThreadCount == 0 )
                (void)_pTransport->pollIO( 0 );
            (void)_pEndpoint->poll( *this );
            _pRequestClient->update();
            if ( _state == OnlineClientState::Disconnected && nowMs >= _nextConnectMs )
                beginConnect();
        }
        updateRetries();
        // 모은 요청의 시한 — 맡긴 때부터 센다(연결을 기다리다 시한을 넘기면 DeadlineExceeded).
        for ( size_t index = 0; index < _listQueuedCall.size(); )
        {
            if ( _listQueuedCall[index]._deadlineMs > nowMs )
            {
                ++index;
                continue;
            }
            const QueuedCall call = std::move( _listQueuedCall[index] );
            _listQueuedCall.erase( _listQueuedCall.begin() + static_cast<ptrdiff_t>( index ) );
            NetResponse response;
            response._method = call._method;
            response._status = NetRequestStatus::DeadlineExceeded;
            deliver( call._onResponse, call._requestID, response );
        }
    }

    uint64 OnlineServiceClient::sendRequest( uint16 method, const BitWriter& body, const OnlineRequestOptions& options, const OnlineResponseDelegate& onResponse )
    {
        QueuedCall call;
        call._bodyBytes.assign( body.getBytes().data(), static_cast<size_t>( body.getByteCount() ) );
        call._options = options;
        if ( call._options._traceID.isValid() == false )
            call._options._traceID = LogContext::getCurrent()._traceID; // Hello 전에 모았다 보내도 부른 쪽의 추적 id 로
        call._onResponse       = onResponse;
        call._requestID        = _requestIDAllocator.allocate();
        call._deadlineMs       = _nowMs + static_cast<int64>( options._timeoutSeconds * constant::time::kMillisecondsPerSecond );
        call._method           = method;
        call._kind             = options._kind;
        const uint64 requestID = call._requestID;
        if ( _bInitialized == SW_FALSE || isStopped() )
        {
            const bool     bStopped = isStopped();
            const uint16   stopCode = _state == OnlineClientState::VersionMismatch ? OnlineError::kVersionMismatch : OnlineError::kInvalidRequest;
            OnlineResponse response;
            response._requestID = requestID;
            response._status    = bStopped ? NetRequestStatus::ApplicationError : NetRequestStatus::ConnectionLost;
            response._errorCode = bStopped ? stopCode : OnlineError::kUnavailable;
            if ( onResponse.isBound() )
                onResponse( response );
            return requestID;
        }
        if ( _state != OnlineClientState::Ready || isHeld( call._kind ) )
        {
            _listQueuedCall.push_back( std::move( call ) );
            return requestID;
        }
        sendQueuedCall( std::move( call ) );
        return requestID;
    }

    uint64 OnlineServiceClient::rejectRequest( uint16 errorCode, const OnlineResponseDelegate& onResponse )
    {
        OnlineResponse response;
        response._requestID = _requestIDAllocator.allocate();
        response._status    = NetRequestStatus::ApplicationError;
        response._errorCode = errorCode;
        if ( onResponse.isBound() )
            onResponse( response );
        return response._requestID;
    }

    void OnlineServiceClient::holdSessionRequests()
    {
        _bSessionHeld = SW_TRUE;
    }

    void OnlineServiceClient::releaseSessionRequests( uint16 failureCode )
    {
        _bSessionHeld = SW_FALSE;
        if ( failureCode != OnlineError::kOk )
        {
            // 세션이 돌아오지 않았다. 모은 세션 요청은 보내도 "로그인 안 됨" 이므로 그 이유로 바로 끝낸다. 익명 요청과 Hello 전의 요청은 그대로 둔다
            vector<QueuedCall> listCall = std::move( _listQueuedCall );
            _listQueuedCall.clear();
            _listDrainingCall.push_back( &listCall );
            for ( size_t index = 0; index < listCall.size(); ++index )
            {
                QueuedCall& call = listCall[index];
                if ( call._bCancelled == SW_TRUE )
                    continue;
                if ( call._kind == OnlineRequestKind::Anonymous || _state != OnlineClientState::Ready )
                {
                    _listQueuedCall.push_back( std::move( call ) );
                    continue;
                }
                OnlineResponse response;
                response._requestID = call._requestID;
                response._status    = NetRequestStatus::ApplicationError;
                response._errorCode = failureCode;
                if ( call._onResponse.isBound() )
                    call._onResponse( response );
            }
            _listDrainingCall.pop_back();
            return;
        }
        if ( _state == OnlineClientState::Ready )
            flushQueuedCalls();
    }

    bool OnlineServiceClient::isHeld( OnlineRequestKind kind ) const
    {
        return _bSessionHeld == SW_TRUE && kind == OnlineRequestKind::Session;
    }

    bool OnlineServiceClient::isStopped() const
    {
        return _state == OnlineClientState::VersionMismatch || _state == OnlineClientState::HandshakeFailed;
    }

    void OnlineServiceClient::stopAfterHello( OnlineClientState state, uint16 errorCode )
    {
        _state = state;
        failQueuedCalls( NetRequestStatus::ApplicationError, errorCode );
        if ( _connection.isValid() )
            _pEndpoint->close( _connection, StreamCloseMode::Graceful ); // 서버도 닫지만 이쪽에서도 연결을 남기지 않는다. 닫힘 알림은 멈춘 상태라 다시 연결하지 않는다
    }

    void OnlineServiceClient::handleFrame( StreamFrameKind kind, const uint8* pBody, int32 bodySize )
    {
        if ( kind == StreamFrameKind::Message )
            dispatchPush( pBody, bodySize );
    }

    void OnlineServiceClient::handleClosed( StreamCloseReason reason )
    {
        (void)reason;
        if ( isStopped() == false )
            _state = OnlineClientState::Disconnected;
        failQueuedCalls( NetRequestStatus::ConnectionLost, OnlineError::kUnavailable ); // 공유 모드는 다시 연결하지 않는다
    }

    void OnlineServiceClient::onEndpointOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin )
    {
        (void)remote;
        (void)origin;
        if ( handle != _connection )
            return;
        _state = OnlineClientState::Negotiating;
        sendHello();
    }

    void OnlineServiceClient::onEndpointFrame( StreamConnectionHandle handle, StreamFrameKind kind, const uint8* pBody, int32 bodySize )
    {
        if ( _pRequestClient->handleFrame( handle, kind, pBody, bodySize ) )
            return;
        if ( handle == _connection )
            handleFrame( kind, pBody, bodySize );
    }

    void OnlineServiceClient::onEndpointClosed( StreamConnectionHandle handle, StreamCloseReason reason )
    {
        _pRequestClient->onConnectionClosed( handle ); // 날아가던 요청은 ConnectionLost
        if ( handle != _connection )
            return;
        (void)reason;
        _connection = StreamConnectionHandle{};
        if ( isStopped() )
            return; // 다시 연결하지 않는다
        notifyServices( &OnlineClientService::onClientDisconnected );
        _state         = OnlineClientState::Disconnected;
        _nextConnectMs = _nowMs + _backoff.takeDelay( Duration::fromMilliseconds( _settings._maxBackoffMs ) );
    }

    void OnlineServiceClient::sendHello()
    {
        // 몸: [스키마 해시 u64 리틀 엔디언][게임 빌드 blob][플랫폼 u8]. 해시는 B 가 아닌 고정 형식이라 스키마가 바뀌어도 서버가 늘 읽는다.
        BitWriter    rest;
        const size_t buildSize = MathUtil::min( _settings._gameBuild.size(), static_cast<size_t>( OnlineProtocolConstant::kMaxBuildTextSize ) );
        rest.writeBlob( reinterpret_cast<const uint8*>( _settings._gameBuild.data() ), static_cast<int32>( buildSize ) );
        rest.writeBits( _settings._platform, 8 );
        vector<uint8> helloBytes;
        ByteOrderCodec::appendUint64( helloBytes, _schemaHash );
        helloBytes.insert( helloBytes.end(), rest.getBytes().begin(), rest.getBytes().begin() + rest.getByteCount() );
        NetRequestOptions options;
        options._timeoutSeconds = 10.0;
        (void)_pRequestClient->sendRequest( _connection, OnlineHostMethod::kHello, helloBytes.data(), static_cast<int32>( helloBytes.size() ), options,
                                            SW_DELEGATE_METHOD( Delegate<void( const NetResponse& )>, &OnlineServiceClient::onHelloResponse, this ) );
    }

    void OnlineServiceClient::sendQueuedCall( QueuedCall&& call )
    {
        const int64       remainingMs = MathUtil::max<int64>( 1, ( call._deadlineMs - _nowMs ).toMilliseconds() );
        NetRequestOptions options     = call._options;
        options._timeoutSeconds       = static_cast<float64>( remainingMs ) / constant::time::kMillisecondsPerSecond;
        _pSendingCall                 = &call;
        const uint64 netRequestID     = _pRequestClient->sendRequest( _connection, call._method, call._bodyBytes.data(), static_cast<int32>( call._bodyBytes.size() ),
                                                                      options, SW_DELEGATE_METHOD( Delegate<void( const NetResponse& )>, &OnlineServiceClient::onNetResponse, this ) );
        _pSendingCall                 = nullptr;
        if ( netRequestID == 0 )
            return;
        PendingCall& pending = _mapPendingCall[netRequestID];
        pending._call        = std::move( call ); // 몸(로그인 비밀번호 · 티켓)의 사본을 두지 않는다
        if ( _settings._retryPolicy._maxRetryCount <= 0 )
            pending._call._bodyBytes.wipe(); // 다시 보내지 않으므로 몸을 쥐지 않는다
    }

    void OnlineServiceClient::flushQueuedCalls()
    {
        vector<QueuedCall> listCall = std::move( _listQueuedCall );
        _listQueuedCall.clear();
        _listDrainingCall.push_back( &listCall ); // 콜백이 키트를 파괴하면 cancelRequests 가 남은 항목을 표시한다
        for ( size_t index = 0; index < listCall.size(); ++index )
        {
            QueuedCall& call = listCall[index];
            if ( call._bCancelled == SW_TRUE )
                continue;
            if ( _state == OnlineClientState::Ready && isHeld( call._kind ) == false )
                sendQueuedCall( std::move( call ) );
            else
                _listQueuedCall.push_back( std::move( call ) ); // 보내는 도중 끊겼다 · 문이 닫혔다 — 다음 Hello · 문 열림을 기다린다
        }
        _listDrainingCall.pop_back();
    }

    void OnlineServiceClient::failQueuedCalls( NetRequestStatus status, uint16 errorCode )
    {
        for ( QueuedCall& retryCall : _listRetryCall ) // 백오프를 기다리던 요청도 같은 까닭으로 끝난다
        {
            _listQueuedCall.push_back( std::move( retryCall ) );
        }
        _listRetryCall.clear();
        vector<QueuedCall> listCall = std::move( _listQueuedCall );
        _listQueuedCall.clear();
        _listDrainingCall.push_back( &listCall ); // 콜백이 키트를 파괴하면 cancelRequests 가 남은 항목을 표시한다
        for ( size_t index = 0; index < listCall.size(); ++index )
        {
            const QueuedCall& call = listCall[index];
            if ( call._bCancelled == SW_TRUE )
                continue;
            OnlineResponse response;
            response._requestID = call._requestID;
            response._status    = status;
            response._errorCode = errorCode;
            if ( call._onResponse.isBound() )
                call._onResponse( response );
        }
        _listDrainingCall.pop_back();
    }

    void OnlineServiceClient::beginConnect()
    {
        _connection = _pEndpoint->connect( _settings._serverAddress );
        _state      = _connection.isValid() ? OnlineClientState::Connecting : OnlineClientState::Disconnected;
        if ( _connection.isValid() == false )
            _nextConnectMs = _nowMs + MathUtil::max( _backoff.getNextDelay(), _backoff.getFirstDelay() );
    }

    void OnlineServiceClient::onHelloResponse( const NetResponse& response )
    {
        if ( response._status == NetRequestStatus::Ok )
        {
            BitReader reader( response._pBody, response._bodySize );
            _remoteConfigHash = reader.readVarUint();
            _serverTimeMs     = reader.readVarInt();
            if ( reader.hasOverflowed() )
            {
                SW_LOG_ERROR_ID( "OnlineClient.HelloMalformed", "Online service Hello answer is malformed - the handshake failed" );
                stopAfterHello( OnlineClientState::HandshakeFailed, OnlineError::kInvalidRequest );
                return;
            }
            _state = OnlineClientState::Ready;
            _backoff.reset();
            notifyServices( &OnlineClientService::onClientReady ); // 재접속 요청이 모은 요청보다 먼저 나간다
            flushQueuedCalls();
            return;
        }
        // 연결이 닫혔거나 이쪽이 취소했으면 닫힘 처리가 다시 연결을 맡는다.
        const bool bClosing = response._status == NetRequestStatus::ConnectionLost || response._status == NetRequestStatus::Cancelled;
        if ( bClosing )
            return;
        // 시한 초과 · 과부하는 지나가는 일이다. 연결을 닫아 물러남 뒤 다시 연결하게 한다.
        const bool bTransient = response._status == NetRequestStatus::DeadlineExceeded || response._status == NetRequestStatus::Overloaded;
        if ( bTransient )
        {
            SW_LOG_WARNING_ID( "OnlineClient.HelloNoAnswer", "Online service Hello got no answer (%#) - reconnecting after a backoff", toString( response._status ) );
            if ( _connection.isValid() )
                _pEndpoint->close( _connection, StreamCloseMode::Graceful );
            return;
        }
        const bool   bApplicationError = response._status == NetRequestStatus::ApplicationError && response._bodySize >= 2;
        ByteReader   body( response._pBody, response._bodySize > 0 ? static_cast<size_t>( response._bodySize ) : 0 );
        const uint16 errorCode = bApplicationError ? body.readUint16() : OnlineError::kOk;
        const bool   bMismatch = errorCode == OnlineError::kVersionMismatch && response._bodySize == 2 + OnlineProtocolConstant::kSchemaHashSize;
        if ( bMismatch )
        {
            const uint64 serverHash = body.readUint64(); // 오류 코드 2 바이트 뒤다(길이는 위에서 맞췄다)
            SW_LOG_WARNING_ID( "OnlineClient.SchemaMismatch", "Online schema hash %# differs from the server's %# - an update is required", _schemaHash, serverHash );
            stopAfterHello( OnlineClientState::VersionMismatch, OnlineError::kVersionMismatch );
            return;
        }
        // 그 밖의 답(다른 오류 코드, 서버 해시가 없는 거절, 모르는 메서드)은 같은 빌드에서 나오지 않는다. 기다리지 않고 멈춘다.
        SW_LOG_ERROR_ID( "OnlineClient.HelloRefused", "Online service Hello was refused (%#, error %#, %# bytes) - the handshake failed", toString( response._status ), static_cast<uint32>( errorCode ),
                         response._bodySize );
        stopAfterHello( OnlineClientState::HandshakeFailed, OnlineError::kInvalidRequest );
    }

    void OnlineServiceClient::onNetResponse( const NetResponse& response )
    {
        const auto pendingIt = _mapPendingCall.find( response._requestID );
        if ( pendingIt != _mapPendingCall.end() )
        {
            PendingCall pending = std::move( pendingIt->second );
            _mapPendingCall.erase( pendingIt );
            if ( scheduleRetry( pending._call, response ) )
                return;
            deliver( pending._call._onResponse, pending._call._requestID, response );
            return;
        }
        if ( _pSendingCall != nullptr ) // 보내지도 못했다(끊김 · 과부하) — sendRequest 안에서 불렸다
            deliver( _pSendingCall->_onResponse, _pSendingCall->_requestID, response );
    }

    bool OnlineServiceClient::scheduleRetry( QueuedCall& inoutCall, const NetResponse& response )
    {
        if ( response._status != NetRequestStatus::ApplicationError || response._bodySize < 2 || inoutCall._retryCount >= _settings._retryPolicy._maxRetryCount )
            return false;
        const uint16 errorCode   = ByteReader( response._pBody, static_cast<size_t>( response._bodySize ) ).readUint16();
        const bool   bNotApplied = errorCode == OnlineError::kBusy || errorCode == OnlineError::kRateLimited;
        const bool   bKeyed      = errorCode == OnlineError::kUnavailable && inoutCall._options._idempotencyKey.isValid(); // 적용됐는지 모르므로 멱등 키가 있어야 같은 결과를 받는다
        if ( bNotApplied == false && bKeyed == false )
            return false;
        if ( inoutCall._retryCount == 0 )
            inoutCall._retryBackoff = ExponentialBackoff::createWithRandomSeed( OnlineServiceClientInternal::kFirstRetryDelay ); // 클라이언트마다 지터 수열이 다르다
        const MonotonicMilliseconds retryAtMs = _nowMs + inoutCall._retryBackoff.takeDelay( Duration::fromMilliseconds( _settings._maxBackoffMs ) );
        if ( retryAtMs >= inoutCall._deadlineMs )
            return false; // 시한 안에 다시 할 수 없다 — 받은 답으로 끝낸다
        ++inoutCall._retryCount;
        inoutCall._retryAtMs = retryAtMs;
        _listRetryCall.push_back( std::move( inoutCall ) );
        return true;
    }

    void OnlineServiceClient::updateRetries()
    {
        bool bMoved = false;
        for ( size_t index = 0; index < _listRetryCall.size(); )
        {
            if ( _listRetryCall[index]._retryAtMs > _nowMs )
            {
                ++index;
                continue;
            }
            _listQueuedCall.push_back( std::move( _listRetryCall[index] ) ); // 연결 · 세션 보류를 다른 요청과 같이 따른다
            _listRetryCall.erase( _listRetryCall.begin() + static_cast<ptrdiff_t>( index ) );
            bMoved = true;
        }
        if ( bMoved && _state == OnlineClientState::Ready )
            flushQueuedCalls();
    }

    void OnlineServiceClient::deliver( const OnlineResponseDelegate& onResponse, uint64 requestID, const NetResponse& response )
    {
        if ( onResponse.isBound() == false )
            return;
        OnlineResponse answer;
        answer._requestID = requestID;
        answer._status    = response._status;
        answer._pBody     = response._pBody;
        answer._bodySize  = response._bodySize;
        if ( response._status == NetRequestStatus::ApplicationError && response._bodySize >= 2 )
        {
            answer._errorCode = ByteReader( response._pBody, static_cast<size_t>( response._bodySize ) ).readUint16();
            answer._pBody     = response._pBody + 2;
            answer._bodySize  = response._bodySize - 2;
        }
        else if ( response._status != NetRequestStatus::Ok )
        {
            answer._errorCode = OnlineError::kUnavailable;
        }
        onResponse( answer );
    }

    void OnlineServiceClient::dispatchPush( const uint8* pBody, int32 bodySize )
    {
        if ( bodySize < 2 )
            return;
        const uint16 kind  = ByteReader( pBody, static_cast<size_t>( bodySize ) ).readUint16();
        const uint16 range = OnlineMethodRange::getRangeBase( kind );
        for ( OnlineClientService* pService : _listService )
        {
            if ( pService->getMethodRange() != range )
                continue;
            BitReader reader( pBody + 2, bodySize - 2 );
            pService->onServicePush( kind, reader ); // 하나만 부르고 곧 나간다 — 콜백이 목록을 바꿔도 순회를 잇지 않는다
            return;
        }
    }

    void OnlineServiceClient::notifyServices( void ( OnlineClientService::*pNotify )( OnlineServiceClient& ) )
    {
        // 콜백이 키트를 파괴하면 소멸자가 _listService 에서 지우므로 사본을 돈다(키트 수는 몇 개뿐).
        // 부르기 직전에 아직 등록돼 있는지 본다. 순회 중 새로 등록되는 키트는 없다 — registerClientService 는 초기화 전에만 된다.
        const vector<OnlineClientService*> listService = _listService;
        for ( OnlineClientService* pService : listService )
        {
            if ( VectorUtil::contains( _listService, pService ) == false )
                continue;
            ( pService->*pNotify )( *this );
        }
    }
} // namespace sw
