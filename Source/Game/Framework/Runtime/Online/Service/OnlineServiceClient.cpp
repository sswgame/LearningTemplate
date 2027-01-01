#include "pch.h"

#include "Game/Framework/Runtime/Online/Service/OnlineServiceClient.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogRecord.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimitSettings.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Foundation/Reflection/EnumNameCache.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        constexpr Duration kFirstBackoff                       = Duration::fromMilliseconds( 250 );
        constexpr Duration kOnlineServiceClientFirstRetryDelay = Duration::fromMilliseconds( 100 ); ///< 요청 재시도의 첫 대기 상한(첫 재시도는 [0, 100] ms)이다
        constexpr Duration kHelloTimeout                       = Duration::fromSeconds( 10 );
    } // namespace

    OnlineServiceClient::OnlineServiceClient()
        : _settings{ OnlineClientSecurity::sharedEndpoint(), OnlineServiceClientDesc::RetryPolicy::none() }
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
        , _limit{ make_unique<OnlineLimitSettings>() }
        , _now{ 0 }
        , _nextConnectMs{ 0 }
        , _backoff{ ExponentialBackoff::createWithRandomSeed( kFirstBackoff ) }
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
        if ( _pRegisteredClient != nullptr )
            _pRegisteredClient->unregisterClientService( this );
    }

    OnlineServiceClient::~OnlineServiceClient()
    {
        shutdown();
        for ( OnlineClientService* pService : _listService ) // 키트가 더 오래 살면 그 소멸자가 파괴된 이 객체를 부르지 않게 끊는다
        {
            pService->_pRegisteredClient = nullptr;
        }
    }

    uint16 OnlineClientService::getMethodRange() const
    {
        return getProtocol().getMethodRange();
    }

    bool OnlineServiceClient::registerClientService( OnlineClientService* pService )
    {
        SW_ASSERT( pService != nullptr && _bInitialized == SW_FALSE );
        const uint16 range       = pService->getMethodRange();
        const bool   bRangeTaken = VectorUtil::containsBy<&OnlineClientService::getMethodRange>( _listService, range );
        if ( bRangeTaken || pService->_pRegisteredClient != nullptr )
            return false;
        _listService.push_back( pService );
        pService->_pRegisteredClient = this;
        pService->_registeredRange   = range;
        return true;
    }

    void OnlineServiceClient::unregisterClientService( OnlineClientService* pService )
    {
        if ( pService->_pRegisteredClient != this )
            return;
        pService->_pRegisteredClient = nullptr;
        (void)VectorUtil::removeSingle( _listService, pService );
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
        // 요청 클라이언트의 항목은 남는다 — 응답이 오면 onNetResponse 가 찾지 못해 버린다
        ContainerUtil::removeIf( _mapPendingCall, [methodRange]( const auto& entry )
        { return OnlineMethodRange::getRangeBase( entry.second._method ) == methodRange; } );
    }

    expected<void> OnlineServiceClient::initialize( IStreamTransport* pTransport, const OnlineServiceClientDesc& settings )
    {
        SW_ASSERT( _bInitialized == SW_FALSE );
        if ( settings._security._type == OnlineClientSecurity::Type::SharedEndpoint )
            return unexpected( Error{ Error::Type::InvalidArgument, "online service client owns its endpoint - choose OnlineClientSecurity::tls (or plaintextLoopback), not sharedEndpoint" } );
        // 평문은 같은 기계에만 — 다른 주소로 가는 평문 연결은 맺지 않는다(조용히 TLS 로 바꾸지도 않는다).
        if ( settings._security._type == OnlineClientSecurity::Type::PlaintextLoopback && settings._serverAddress.isLoopback() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "plaintext is only allowed to a loopback address - use OnlineClientSecurity::tls", settings._serverAddress.toString() } );
        _settings                           = settings;
        StreamEndpointDesc endpointSettings = settings._endpointSettings;
        endpointSettings._pTLSContext       = settings._security._pTLSContext;     // 보안 선택이 컨텍스트의 유일한 길이다
        endpointSettings._maxFrameBodySize  = OnlineLimitSettings::kMaxFrameBytes; // 서버가 정한 상한을 받기 전에 선다 — 설정의 최대까지 받는다
        _pTransport                         = pTransport;
        _schemaHash                         = OnlineProtocolRegistry::computeSchemaHash();
        _ownedEndpoint                      = sw::make_unique<StreamMessageEndpoint>();
        _ownedRequestClient                 = sw::make_unique<NetRequestClient>();
        const bool bTransportStartFailed    = pTransport == nullptr || _ownedEndpoint->initialize( pTransport, endpointSettings ) == false ||
                                              pTransport->initialize( _ownedEndpoint.get(), settings._transportSettings ) == false;
        if ( bTransportStartFailed )
            return unexpected( Error{ Error::Type::ExternalFailure, "online service client could not start its stream transport" } );
        _ownedRequestClient->initialize( _ownedEndpoint.get() );
        _pEndpoint      = _ownedEndpoint.get();
        _pRequestClient = _ownedRequestClient.get();
        _bInitialized   = SW_TRUE;
        beginConnect();
        return {};
    }

    bool OnlineServiceClient::initializeOnSharedEndpoint( StreamMessageEndpoint* pEndpoint, NetRequestClient* pRequestClient, StreamConnectionHandle handle,
                                                          const OnlineServiceClientDesc& settings )
    {
        SW_ASSERT( _bInitialized == SW_FALSE );
        const bool bInvalidClientArguments = pEndpoint == nullptr || pRequestClient == nullptr || handle.isValid() == false;
        if ( bInvalidClientArguments || settings._security._type != OnlineClientSecurity::Type::SharedEndpoint )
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
        // 이쪽에서 닫으면 엔드포인트의 닫힘 알림이 오지 않는다. 연결이 있던 키트에 여기서 알려야 로그인 상태가 남지 않는다
        const bool bNotifyDisconnected = _connection.isValid() && isStopped() == false;
        _connection                    = StreamConnectionHandle{};
        _state                         = OnlineClientState::Disconnected;
        if ( bNotifyDisconnected )
            notifyServices( &OnlineClientService::onClientDisconnected );
    }

    void OnlineServiceClient::update( MonotonicMilliseconds now )
    {
        if ( _bInitialized == SW_FALSE )
            return;
        _now = now;
        if ( _bSharedEndpoint == SW_FALSE )
        {
            if ( _settings._transportSettings._ioThreadCount == 0 )
                (void)_pTransport->pollIO( 0 );
            (void)_pEndpoint->poll( *this );
            _pRequestClient->update();
            if ( _state == OnlineClientState::Disconnected && now >= _nextConnectMs )
                beginConnect();
        }
        updateRetries();
        // 모은 요청의 시한 — 맡긴 때부터 센다(연결을 기다리다 시한을 넘기면 DeadlineExceeded).
        // 지난 요청을 먼저 빼고 알린다 — 콜백이 모은 목록에 새 요청을 넣어도 반복이 어긋나지 않는다.
        vector<QueuedCall> listExpired = VectorUtil::extractIf( _listQueuedCall, [now]( const QueuedCall& call )
        { return call._deadline <= now; } );
        _listDrainingCall.push_back( &listExpired ); // 콜백이 키트를 파괴하면 cancelRequests 가 남은 항목을 표시한다
        for ( const QueuedCall& call : listExpired )
        {
            if ( call._bCancelled == SW_TRUE )
                continue;
            NetResponse response;
            response._method = call._method;
            response._status = NetRequestStatus::DeadlineExceeded;
            deliver( call._onResponse, call._requestID, response );
        }
        _listDrainingCall.pop_back();
    }

    uint64 OnlineServiceClient::sendRequest( uint16 method, const BitWriter& body, const RequestParams& params, const ResponseDelegate& onResponse )
    {
        QueuedCall call;
        call._bodyBytes.assign( body.getBytes().data(), static_cast<size_t>( body.getByteCount() ) );
        call._params = static_cast<const NetRequestParams&>( params );
        if ( call._params._traceID.isValid() == false )
            call._params._traceID = LogContext::getCurrent()._traceID; // Hello 전에 모았다 보내도 부른 쪽의 추적 id 로
        call._onResponse       = onResponse;
        call._requestID        = _requestIDAllocator.allocate();
        call._deadline         = _now + params._timeout;
        call._method           = method;
        call._type             = params._type;
        const uint64 requestID = call._requestID;
        if ( _bInitialized == SW_FALSE )
        {
            deliverFailure( onResponse, requestID, NetRequestStatus::ConnectionLost, OnlineError::kUnavailable );
            return requestID;
        }
        if ( isStopped() )
        {
            const uint16 stopCode = _state == OnlineClientState::VersionMismatch ? OnlineError::kVersionMismatch : OnlineError::kInvalidRequest;
            deliverFailure( onResponse, requestID, NetRequestStatus::ApplicationError, stopCode );
            return requestID;
        }
        if ( _state != OnlineClientState::Ready || isHeld( call._type ) )
        {
            _listQueuedCall.push_back( std::move( call ) );
            return requestID;
        }
        sendQueuedCall( std::move( call ) );
        return requestID;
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
            for ( QueuedCall& call : listCall )
            {
                if ( call._bCancelled == SW_TRUE )
                    continue;
                if ( call._type == OnlineRequestType::Anonymous || _state != OnlineClientState::Ready )
                {
                    _listQueuedCall.push_back( std::move( call ) );
                    continue;
                }
                deliverFailure( call._onResponse, call._requestID, NetRequestStatus::ApplicationError, failureCode );
            }
            _listDrainingCall.pop_back();
            return;
        }
        if ( _state == OnlineClientState::Ready )
            flushQueuedCalls();
    }

    bool OnlineServiceClient::isHeld( OnlineRequestType type ) const
    {
        return _bSessionHeld == SW_TRUE && type == OnlineRequestType::Session;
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

    void OnlineServiceClient::handleFrame( StreamFrameType type, const uint8* pBody, int32 bodySize )
    {
        if ( type == StreamFrameType::Message )
            dispatchPush( pBody, bodySize );
    }

    void OnlineServiceClient::handleClosed( StreamCloseReason /*reason*/ )
    {
        if ( isStopped() == false )
            _state = OnlineClientState::Disconnected;
        failQueuedCalls( NetRequestStatus::ConnectionLost, OnlineError::kUnavailable ); // 공유 모드는 다시 연결하지 않는다
    }

    void OnlineServiceClient::onEndpointOpened( StreamConnectionHandle handle, const NetAddress& /*remote*/, StreamOpenOrigin /*origin*/ )
    {
        if ( handle != _connection )
            return;
        _state = OnlineClientState::Negotiating;
        sendHello();
    }

    void OnlineServiceClient::onEndpointFrame( StreamConnectionHandle handle, StreamFrameType type, const uint8* pBody, int32 bodySize )
    {
        if ( _pRequestClient->handleFrame( handle, type, pBody, bodySize ) )
            return;
        if ( handle == _connection )
            handleFrame( type, pBody, bodySize );
    }

    void OnlineServiceClient::onEndpointClosed( StreamConnectionHandle handle, StreamCloseReason /*reason*/ )
    {
        _pRequestClient->onConnectionClosed( handle ); // 날아가던 요청은 ConnectionLost
        if ( handle != _connection )
            return;
        _connection = StreamConnectionHandle{};
        if ( isStopped() )
            return; // 다시 연결하지 않는다
        notifyServices( &OnlineClientService::onClientDisconnected );
        _state         = OnlineClientState::Disconnected;
        _nextConnectMs = _now + _backoff.takeDelay( _settings._maxBackoff );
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
        NetRequestParams params;
        params._timeout = kHelloTimeout;
        (void)_pRequestClient->sendRequest( _connection, OnlineMethodRange::kHello, helloBytes.data(), static_cast<int32>( helloBytes.size() ), params,
                                            SW_DELEGATE_METHOD( Delegate<void( const NetResponse& )>, &OnlineServiceClient::onHelloResponse, this ) );
    }

    void OnlineServiceClient::sendQueuedCall( QueuedCall&& call )
    {
        if ( call._bodyBytes.size() > static_cast<size_t>( _limit->_maxRequestBytes ) )
        {
            // 서버는 이 본문을 거절하고 연결을 닫는다. 다른 요청까지 끊기지 않게 보내기 전에 끝낸다
            SW_LOG_WARNING_ID( "OnlineClient.RequestTooLarge", "온라인 요청 %# 의 본문 %# 바이트가 서버의 상한 %# 를 넘는다 - 보내지 않는다", static_cast<uint32>( call._method ), static_cast<uint64>( call._bodyBytes.size() ), _limit->_maxRequestBytes );
            deliverFailure( call._onResponse, call._requestID, NetRequestStatus::TooLarge, OnlineError::kInvalidRequest );
            return;
        }
        NetRequestParams params   = call._params;
        params._timeout           = MathUtil::max( Duration::fromMilliseconds( 1 ), call._deadline - _now );
        _pSendingCall             = &call;
        const uint64 netRequestID = _pRequestClient->sendRequest( _connection, call._method, call._bodyBytes.data(), static_cast<int32>( call._bodyBytes.size() ),
                                                                  params, SW_DELEGATE_METHOD( Delegate<void( const NetResponse& )>, &OnlineServiceClient::onNetResponse, this ) );
        _pSendingCall             = nullptr;
        if ( netRequestID == 0 )
            return;
        QueuedCall& pending = _mapPendingCall[netRequestID];
        pending             = std::move( call ); // 몸(로그인 비밀번호 · 티켓)의 사본을 두지 않는다
        if ( _settings._retryPolicy._maxRetryCount <= 0 )
            pending._bodyBytes.secureZero(); // 다시 보내지 않으므로 몸을 쥐지 않는다
    }

    void OnlineServiceClient::flushQueuedCalls()
    {
        vector<QueuedCall> listCall = std::move( _listQueuedCall );
        _listQueuedCall.clear();
        _listDrainingCall.push_back( &listCall ); // 콜백이 키트를 파괴하면 cancelRequests 가 남은 항목을 표시한다
        for ( QueuedCall& call : listCall )
        {
            if ( call._bCancelled == SW_TRUE )
                continue;
            if ( _state == OnlineClientState::Ready && isHeld( call._type ) == false )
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
        for ( const QueuedCall& call : listCall )
        {
            if ( call._bCancelled == SW_FALSE )
                deliverFailure( call._onResponse, call._requestID, status, errorCode );
        }
        _listDrainingCall.pop_back();
    }

    void OnlineServiceClient::beginConnect()
    {
        _connection = _pEndpoint->connect( _settings._serverAddress );
        _state      = _connection.isValid() ? OnlineClientState::Connecting : OnlineClientState::Disconnected;
        if ( _connection.isValid() == false )
            _nextConnectMs = _now + MathUtil::max( _backoff.getNextDelay(), _backoff.getFirstDelay() );
    }

    void OnlineServiceClient::onHelloResponse( const NetResponse& response )
    {
        if ( response._status == NetRequestStatus::Ok )
        {
            // 답의 몸은 서버의 바이트 상한이다. 스키마 해시가 같으므로 못 읽는 몸은 결함이다 — 제 기본값으로 물러나지 않는다
            const LayoutReadResult read = LayoutSerializer::read( response._pBody, response._bodySize, *_limit );
            if ( read != LayoutReadResult::Ok )
            {
                SW_LOG_ERROR_ID( "OnlineClient.HelloLimitUnreadable", "Hello 답의 바이트 상한(%# 바이트)을 읽지 못했다(%#) - 접속을 멈춘다", response._bodySize, static_cast<uint32>( read ) );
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
            SW_LOG_WARNING_ID( "OnlineClient.HelloNoAnswer", "Online service Hello got no answer (%#) - reconnecting after a backoff", EnumNameCache::getEnumName( response._status ) );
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
        SW_LOG_ERROR_ID( "OnlineClient.HelloRefused", "Online service Hello was refused (%#, error %#, %# bytes) - the handshake failed", EnumNameCache::getEnumName( response._status ), static_cast<uint32>( errorCode ),
                         response._bodySize );
        stopAfterHello( OnlineClientState::HandshakeFailed, OnlineError::kInvalidRequest );
    }

    void OnlineServiceClient::onNetResponse( const NetResponse& response )
    {
        const auto pendingIt = _mapPendingCall.find( response._requestID );
        if ( pendingIt != _mapPendingCall.end() )
        {
            QueuedCall pending = std::move( pendingIt->second );
            _mapPendingCall.erase( pendingIt );
            if ( scheduleRetry( pending, response ) )
                return;
            deliver( pending._onResponse, pending._requestID, response );
            return;
        }
        if ( _pSendingCall != nullptr ) // 보내지도 못했다(끊김 · 과부하) — sendRequest 안에서 불렸다
            deliver( _pSendingCall->_onResponse, _pSendingCall->_requestID, response );
    }

    bool OnlineServiceClient::scheduleRetry( QueuedCall& inoutCall, const NetResponse& response )
    {
        const bool bHasErrorBody = response._status == NetRequestStatus::ApplicationError && response._bodySize >= 2;
        if ( bHasErrorBody == false || inoutCall._retryCount >= _settings._retryPolicy._maxRetryCount )
            return false;
        const uint16 errorCode   = ByteReader( response._pBody, static_cast<size_t>( response._bodySize ) ).readUint16();
        const bool   bNotApplied = errorCode == OnlineError::kBusy || errorCode == OnlineError::kRateLimited;
        const bool   bKeyed      = errorCode == OnlineError::kUnavailable && inoutCall._params._idempotencyKey.isValid(); // 적용됐는지 모르므로 멱등 키가 있어야 같은 결과를 받는다
        if ( bNotApplied == false && bKeyed == false )
            return false;
        if ( inoutCall._retryCount == 0 )
            inoutCall._retryBackoff = ExponentialBackoff::createWithRandomSeed( kOnlineServiceClientFirstRetryDelay ); // 클라이언트마다 지터 수열이 다르다
        Duration delay = inoutCall._retryBackoff.takeDelay( _settings._maxBackoff );
        if ( errorCode == OnlineError::kRateLimited )
            delay += OnlineError::readRetryAfter( response._pBody + 2, response._bodySize - 2 ); // 창이 닫히기 전에 보내면 또 거절된다. 지터는 그 뒤에 더해 한꺼번에 돌아오지 않게 한다
        const MonotonicMilliseconds retryAt = _now + delay;
        if ( retryAt >= inoutCall._deadline )
            return false; // 시한 안에 다시 할 수 없다 — 받은 답으로 끝낸다
        ++inoutCall._retryCount;
        inoutCall._retryAtMs = retryAt;
        _listRetryCall.push_back( std::move( inoutCall ) );
        return true;
    }

    void OnlineServiceClient::updateRetries()
    {
        const MonotonicMilliseconds now     = _now;
        vector<QueuedCall>          listDue = VectorUtil::extractIf( _listRetryCall, [now]( const QueuedCall& call )
        { return call._retryAtMs <= now; } );
        const bool                  bMoved  = listDue.empty() == false;
        for ( QueuedCall& call : listDue )
        {
            _listQueuedCall.push_back( std::move( call ) ); // 연결 · 세션 보류를 다른 요청과 같이 따른다
        }
        if ( bMoved && _state == OnlineClientState::Ready )
            flushQueuedCalls();
    }

    void OnlineServiceClient::deliver( const ResponseDelegate& onResponse, uint64 requestID, const NetResponse& response )
    {
        if ( onResponse.isBound() == false )
            return;
        Response answer;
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

    void OnlineServiceClient::deliverFailure( const ResponseDelegate& onResponse, uint64 requestID, NetRequestStatus status, uint16 errorCode )
    {
        if ( onResponse.isBound() == false )
            return;
        Response response;
        response._requestID = requestID;
        response._status    = status;
        response._errorCode = errorCode;
        onResponse( response );
    }

    void OnlineServiceClient::dispatchPush( const uint8* pBody, int32 bodySize )
    {
        if ( bodySize < 2 )
            return;
        const uint16         type     = ByteReader( pBody, static_cast<size_t>( bodySize ) ).readUint16();
        const uint16         range    = OnlineMethodRange::getRangeBase( type );
        OnlineClientService* pService = VectorUtil::findBy<&OnlineClientService::getMethodRange>( _listService, range );
        if ( pService == nullptr )
            return;
        BitReader reader( pBody + 2, bodySize - 2 );
        pService->onServicePush( type, reader );
    }

    void OnlineServiceClient::notifyAccountChanged()
    {
        for ( OnlineClientService* pService : _listService )
        {
            ++pService->_accountRevision;
        }
        notifyServices( &OnlineClientService::onClientAccountChanged );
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
