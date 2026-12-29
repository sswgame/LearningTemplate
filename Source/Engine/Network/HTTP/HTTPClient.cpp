#include "pch.h"

#include "Engine/Network/HTTP/HTTPClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    HTTPClient::HTTPClient( ClockReference clock )
        : _clock{ clock }
        , _mutex{}
        , _mapSession{}
        , _mapKeyToSession{}
        , _mapHandleToSession{}
        , _mapHostToTLSContext{}
        , _uniqueHTTP1Keys{}
        , _doneBuffer{}
        , _progressBroadcast{}
        , _transport{}
        , _settings{}
        , _http2Settings{}
        , _resolver{ "HTTPResolve", SW_DELEGATE_METHOD( HostNameResolver::ResolvedDelegate, &HTTPClient::onHostResolved, this ) }
        , _requestIDAllocator{}
        , _sessionIDAllocator{}
        , _ioThreadCount{ 0 }
        , _bInitialized{ SW_FALSE }
    {
    }

    HTTPClient::~HTTPClient()
    {
        shutdown();
    }

    bool HTTPClient::initialize( unique_ptr<IStreamTransport> transport, const StreamTransportDesc& transportSettings, const HTTPClientDesc& settings, const HTTP2ConnectionDesc& http2Settings )
    {
        if ( transport == nullptr || _bInitialized.load( std::memory_order_acquire ) == true )
            return false;
        if ( http2Settings._maxControlRepliesPerSecond < 1 )
        {
            SW_LOG_ERROR_ID( "HTTPClient.MissingControlReplyLimit", "HTTP client needs _maxControlRepliesPerSecond of at least 1 for its HTTP/2 connections (got %#)", http2Settings._maxControlRepliesPerSecond );
            return false;
        }
        _transport.set( std::move( transport ) );
        _settings.set( settings );
        _http2Settings.set( http2Settings );
        _ioThreadCount = transportSettings._ioThreadCount;
        if ( _transport->initialize( this, transportSettings ) == false )
        {
            SW_LOG_ERROR_ID( "HTTPClient.HTTPClientTransportDid", "HTTP client transport did not start" );
            _transport.reset();
            _settings.reset();
            _http2Settings.reset();
            return false;
        }
        _bInitialized.store( true, std::memory_order_release );
        return true;
    }

    void HTTPClient::shutdown()
    {
        if ( _bInitialized.load( std::memory_order_acquire ) )
        {
            _resolver.stop();       // 풀던 이름 하나는 해석기 시한까지 기다린다. 남은 이름은 풀지 않고 아래에서 끝낸다
            _transport->shutdown(); // 열린 연결은 Shutdown 으로 닫히며 onStreamClosed 가 요청을 끝낸다
            _transport.reset();
            _settings.reset(); // initialize 가 한 번 정한다 — 다시 시작할 수 있게 비운다
            _http2Settings.reset();
        }
        scoped_lock<mutex> lock{ _mutex };
        _mapHostToTLSContext.clear(); // 빌린 컨텍스트다. 소유자가 이 뒤에 지우므로 다시 시작하면 새로 등록한다
        for ( [[maybe_unused]] auto& [sessionID, session] : _mapSession )
        {
            failSessionLocked( *session, "client shut down" );
        }
        _mapSession.clear();
        _mapKeyToSession.clear();
        _mapHandleToSession.clear();
        _uniqueHTTP1Keys.clear();
        _bInitialized.store( false, std::memory_order_release );
    }

    void HTTPClient::registerTLSContext( string_view host, ITLSContext* pTLSContext )
    {
        scoped_lock<mutex> lock{ _mutex };
        _mapHostToTLSContext[string( host )] = pTLSContext;
    }

    bool HTTPClient::hasTLSContext( const string& host ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        return ContainerUtil::contains( _mapHostToTLSContext, host );
    }

    uint64 HTTPClient::submitRequest( const HTTPClientRequest& request )
    {
        scoped_lock<mutex> lock{ _mutex };
        const uint64       requestID     = _requestIDAllocator.allocate();
        const HTTPAddress& url           = request._url.getAddress();
        const bool         bRequireHTTP2 = request._protocolMode == HTTPProtocolMode::RequireHTTP2;
        if ( _bInitialized.load( std::memory_order_acquire ) == false )
        {
            failImmediately( requestID, "client is not running" );
            return requestID;
        }
        if ( request._url.empty() )
        {
            failImmediately( requestID, "the request has no URL (only https, or plain http to a loopback host in a development build, is taken)" );
            return requestID;
        }
        if ( bRequireHTTP2 && url._bSecure == SW_FALSE )
        {
            failImmediately( requestID, "HTTP/2 needs an https:// URL" ); // ALPN 이 있어야 하므로 개발 빌드의 평문 루프백으로도 보내지 않는다
            return requestID;
        }
        if ( countPendingLocked() >= _settings->_maxConcurrentRequests )
        {
            failImmediately( requestID, "too many requests in flight" );
            return requestID;
        }
        ITLSContext* pTLSContext = nullptr;
        if ( url._bSecure == SW_TRUE )
        {
            const auto contextIt = _mapHostToTLSContext.find( url._host );
            if ( contextIt == _mapHostToTLSContext.end() || contextIt->second == nullptr )
            {
                failImmediately( requestID, "no TLS context for this host" );
                return requestID;
            }
            pTLSContext = contextIt->second;
        }
        // 어느 프로토콜로 가든 같은 판정을 지난다. HTTP/2 부호화는 빈 이름만 거절해 값의 줄바꿈이 그대로 실렸다.
        if ( HTTPClientRequest::isWritable( request, url ) == false )
        {
            failImmediately( requestID, "a header or the request target has a line break or control byte - not sent" );
            return requestID;
        }
        StringBuilder<constant::buffer::kMax256> keyBuilder;
        keyBuilder.appendFormat( "%#:%#", url._host, static_cast<int32>( url._port ) );
        const string key      = keyBuilder.toString();
        Session*     pSession = url._bSecure == SW_TRUE ? findAcceptingSessionLocked( key ) : nullptr;

        // 프로토콜이 정해지기 전에는 두 꼴을 모두 써 둔다. 평문은 HTTP/1.1 뿐이고, HTTP/2 만 받는 요청과 이미 HTTP/2 인 연결에는 HTTP/1.1 꼴이 필요 없다.
        Pending pending;
        pending._requestID         = requestID;
        pending._protocolMode      = request._protocolMode;
        const bool bHTTP2Session   = pSession != nullptr && pSession->_state == SessionState::HTTP2;
        const bool bNeedsHTTP1Form = bRequireHTTP2 == false && bHTTP2Session == false;
        bool       bEncoded        = url._bSecure == SW_FALSE || HTTP2Connection::encodeRequest( request, url, pending._http2Request );
        if ( bEncoded && bNeedsHTTP1Form )
            bEncoded = HTTPClientRequest::write( request, url, pending._http1Bytes );
        if ( bEncoded == false )
        {
            failImmediately( requestID, "malformed request header" );
            return requestID;
        }
        if ( pSession == nullptr )
        {
            pSession = createSessionLocked( url, pTLSContext, key );
            if ( pSession == nullptr )
            {
                failImmediately( requestID, "could not connect" );
                return requestID;
            }
            // 평문과 HTTP/1.1 로 알려진 호스트는 요청마다 연결이다. 그 밖에는 뒤 요청이 이 연결에서 프로토콜이 정해지기를 함께 기다린다.
            const bool bShared = url._bSecure == SW_TRUE && ContainerUtil::contains( _uniqueHTTP1Keys, key ) == false;
            if ( bShared )
                _mapKeyToSession[pSession->_key] = pSession->_sessionID;
            else
                pSession->_bAccepting = SW_FALSE;
        }
        pSession->_listWaiting.push_back( std::move( pending ) );
        const Duration timeout = request._timeout > Duration::zero() ? request._timeout : HTTPConstant::kDefaultTimeout;
        pSession->_mapDeadline.insert_or_assign( requestID, _clock.nowMilliseconds() + timeout );
        if ( pSession->_state == SessionState::HTTP2 && sendWaitingLocked( *pSession ) == false )
        {
            failSessionLocked( *pSession, "could not send the request" );
            _transport->close( pSession->getHandle(), StreamCloseMode::Abort );
        }
        return requestID;
    }

    HTTPClient::Session& HTTPClient::addSessionLocked( ITLSContext* pTLSContext, string_view key )
    {
        unique_ptr<Session> session   = make_unique<Session>();
        session->_pTLSContext         = pTLSContext;
        session->_sessionID           = _sessionIDAllocator.allocate();
        session->_key                 = string( key );
        Session& added                = *session;
        _mapSession[added._sessionID] = std::move( session );
        return added;
    }

    HTTPClient::Session* HTTPClient::createSessionLocked( const HTTPAddress& url, ITLSContext* pTLSContext, string_view key )
    {
        Session& session = addSessionLocked( pTLSContext, key );
        if ( NetAddress::parse( url._host, url._port, session._address ) )
        {
            if ( connectSessionLocked( session ) == false )
            {
                removeSessionLocked( session._sessionID );
                return nullptr;
            }
            return &session;
        }
        // 이름이다 — 해석 스레드에 맡기고 `update` 가 연결을 건다. 여기서 풀면 DNS 왕복만큼 주인 스레드와 I/O 콜백이 잠금에 막힌다.
        session._address      = NetAddress::makeAnyInterface( url._port );
        session._state        = SessionState::Resolving;
        session._resolveState = AsyncLoadState::Pending;
        (void)_resolver.submit( session._sessionID, url._host, url._port ); // 못 받아도 요청은 시한이 끝낸다
        return &session;
    }

    bool HTTPClient::connectSessionLocked( Session& session )
    {
        const StreamConnectionHandle handle = _transport->connect( session._address );
        if ( handle.isValid() == false )
            return false;
        session._link = StreamPeer::open( handle, session._pTLSContext );
        if ( session._link == nullptr )
        {
            _transport->close( handle, StreamCloseMode::Abort ); // TLS 세션을 만들지 못했다
            return false;
        }
        session._state                          = SessionState::Connecting;
        _mapHandleToSession[handle.getPacked()] = session._sessionID;
        return true;
    }

    HTTPClient::Session* HTTPClient::findAcceptingSessionLocked( const string& key )
    {
        const auto keyIt = _mapKeyToSession.find( key );
        if ( keyIt == _mapKeyToSession.end() )
            return nullptr;
        Session* const pCandidate = _mapSession[keyIt->second].get();
        const bool     bUsable    = pCandidate->_bAccepting == SW_TRUE && ( pCandidate->_connection == nullptr || pCandidate->_connection->isUsable() );
        return bUsable ? pCandidate : nullptr; // 끊기는 중이거나 GOAWAY 를 받은 연결은 새 요청을 받지 않는다
    }

    void HTTPClient::advanceResolvingLocked()
    {
        vector<uint64> listRemoved;
        for ( auto& [sessionID, session] : _mapSession )
        {
            if ( session->_state != SessionState::Resolving )
                continue;
            if ( session->_resolveState == AsyncLoadState::Ready )
            {
                if ( connectSessionLocked( *session ) == false )
                {
                    failSessionLocked( *session, "could not connect" );
                    listRemoved.push_back( sessionID );
                }
            }
            else if ( session->_resolveState == AsyncLoadState::Failed )
            {
                failSessionLocked( *session, "could not resolve host" );
                listRemoved.push_back( sessionID );
            }
            else if ( session->_mapDeadline.empty() )
            {
                listRemoved.push_back( sessionID ); // 기다리는 요청이 시한으로 모두 끝났다 — 풀린 주소를 쓸 곳이 없다
            }
        }
        for ( const uint64 sessionID : listRemoved )
        {
            removeSessionLocked( sessionID );
        }
    }

    void HTTPClient::onHostResolved( uint64 sessionID, const NetAddress& address, bool bResolved )
    {
        scoped_lock<mutex> lock{ _mutex };
        const auto         sessionIt = _mapSession.find( sessionID );
        if ( sessionIt == _mapSession.end() )
            return; // 그새 정리됐다
        sessionIt->second->_address      = address;
        sessionIt->second->_resolveState = bResolved ? AsyncLoadState::Ready : AsyncLoadState::Failed;
        _progressBroadcast.notifyAll(); // 기다리는 주인이 깨어 `update` 로 연결을 건다
    }

    bool HTTPClient::establishLocked( Session& session )
    {
        // `h2` 는 ALPN 이 고른 때만 쓴다(RFC 9113 3.2). 서버가 ALPN 을 모르거나 `http/1.1` 을 고르면 협상 결과가 `h2` 가 아니다(RFC 7301 3.2).
        if ( session._link->getNegotiatedProtocol() != kHTTP2ProtocolID )
            return establishHTTP1Locked( session );
        // HTTP/1.1 로 알려져 제 연결을 맺은 요청도 `h2` 를 받을 수 있다(서버 설정이 바뀌었거나 부하 분산 뒤 인스턴스마다 다르다).
        // 그 연결은 맡은 요청만 보내고 닫히며(`isSpent`), 호스트를 표에서 지워 뒤 요청이 다시 한 연결에 모이게 한다.
        _uniqueHTTP1Keys.erase( session._key );
        HTTP2ConnectionDesc config   = _http2Settings.get();
        config._maxResponseBodyBytes = _settings->_maxResponseBodyBytes;
        session._connection          = make_unique<HTTP2Connection>( config );
        session._connection->start( session._outBytes );
        session._state = SessionState::HTTP2;
        if ( sendWaitingLocked( session ) == false )
        {
            failSessionLocked( session, "could not send the request" );
            return false;
        }
        return true;
    }

    bool HTTPClient::establishHTTP1Locked( Session& session )
    {
        session._state      = SessionState::HTTP1;
        session._bAccepting = SW_FALSE; // 연결 하나에 요청 하나다(`Connection: close`)
        const auto keyIt    = _mapKeyToSession.find( session._key );
        if ( keyIt != _mapKeyToSession.end() && keyIt->second == session._sessionID )
            _mapKeyToSession.erase( keyIt );
        if ( session._pTLSContext != nullptr )
            _uniqueHTTP1Keys.insert( session._key ); // 뒤 요청은 이 협상을 기다리지 않고 바로 제 연결을 맺는다
        vector<Pending> listWaiting = std::move( session._listWaiting );
        session._listWaiting.clear();
        bool bSent = true;
        for ( Pending& pending : listWaiting )
        {
            const uint64                requestID = pending._requestID;
            const MonotonicMilliseconds deadline  = session._mapDeadline[requestID];
            if ( pending._protocolMode == HTTPProtocolMode::RequireHTTP2 )
            {
                session._mapDeadline.erase( requestID );
                failImmediately( requestID, "server did not negotiate h2" );
                continue;
            }
            if ( session._http1RequestID == 0 )
            {
                session._http1RequestID = requestID;
                session._parser.reset( HTTPMessageType::Response, _settings->_maxResponseBodyBytes );
                session._outBytes = std::move( pending._http1Bytes );
                bSent             = flushOutLocked( session );
                continue;
            }
            // 같은 협상을 기다리던 나머지 요청이다. 이미 푼 주소로 요청마다 연결을 맺는다.
            session._mapDeadline.erase( requestID );
            Session& next = addSessionLocked( session._pTLSContext, session._key );
            next._address = session._address;
            if ( connectSessionLocked( next ) == false )
            {
                removeSessionLocked( next._sessionID );
                failImmediately( requestID, "could not connect" );
                continue;
            }
            next._bAccepting = SW_FALSE;
            next._mapDeadline.insert_or_assign( requestID, deadline );
            next._listWaiting.push_back( std::move( pending ) );
        }
        if ( bSent == false )
            finishHTTP1Locked( session, "could not send the request" );
        return session._http1RequestID != 0; // 실을 요청이 없으면(모두 시한을 넘겼거나 HTTP/2 만 받는다) 부르는 쪽이 닫는다
    }

    void HTTPClient::receiveHTTP1Locked( Session& session )
    {
        if ( session._http1RequestID == 0 )
        {
            session._plainBytes.secureZero(); // 끝난 요청 뒤에 온 바이트다
            return;
        }
        const StreamParseResult state = session._parser.append( session._plainBytes.data(), session._plainBytes.size() );
        session._plainBytes.secureZero();
        if ( state == StreamParseResult::NeedMore )
            return;
        finishHTTP1Locked( session, state == StreamParseResult::Failed ? session._parser.getFailureText().c_str() : nullptr );
        closeFinishedLocked( session );
    }

    void HTTPClient::finishHTTP1Locked( Session& session, const utf8* pFailure )
    {
        if ( session._http1RequestID == 0 )
            return;
        const uint64 requestID = session._http1RequestID;
        session._mapDeadline.erase( requestID );
        session._http1RequestID = 0; // 한 번만 — 닫힘 콜백이 다시 끝내지 않게
        clearOut( session );         // 서버가 본문을 다 받기 전에 거절하면(413) 남은 본문은 보내지 않는다
        if ( pFailure != nullptr )
        {
            failImmediately( requestID, pFailure );
            return;
        }
        HTTPClientResponse response;
        response._requestID = requestID;
        response.setStatusCode( session._parser.getStatusCode() );
        response._listHeader = std::move( session._parser.getHeaders() );
        response._bodyBytes  = std::move( session._parser.getBody() );
        addDoneLocked( std::move( response ) );
    }

    bool HTTPClient::sendWaitingLocked( Session& session )
    {
        for ( Pending& pending : session._listWaiting )
        {
            session._connection->submit( pending._requestID, std::move( pending._http2Request ), session._outBytes );
        }
        session._listWaiting.clear();
        return pollLocked( session );
    }

    bool HTTPClient::pollLocked( Session& session )
    {
        const bool bWritten = flushOutLocked( session );
        collectLocked( session );
        return bWritten;
    }

    bool HTTPClient::flushOutLocked( Session& session )
    {
        // 한 조각은 낮은 물금(64 KiB) 크기다. 줄이 빈 채로 실어도 높은 물금을 넘지 않아, 넘었다는 답 뒤에는 `onStreamWritable` 이 꼭 온다.
        constexpr size_t kSliceBytes = static_cast<size_t>( 64 * constant::memory::kBytesPerKilobyte );
        while ( session._bAwaitingWritable == SW_FALSE && session._outOffset < session._outBytes.size() )
        {
            const size_t           size   = MathUtil::min( session._outBytes.size() - session._outOffset, kSliceBytes );
            const StreamSendResult result = session._link->writePlain( *_transport.get(), session._outBytes.data() + session._outOffset, size );
            if ( IStreamTransport::isQueued( result ) == false )
            {
                clearOut( session );
                return false;
            }
            session._outOffset += size;
            session._bAwaitingWritable = result == StreamSendResult::QueuedAboveHighWatermark ? SW_TRUE : SW_FALSE;
        }
        if ( session._outOffset == session._outBytes.size() )
            clearOut( session );
        return true;
    }

    void HTTPClient::clearOut( Session& session )
    {
        session._outBytes.secureZero();
        session._outOffset = 0;
    }

    void HTTPClient::collectLocked( Session& session )
    {
        if ( session._connection == nullptr )
            return;
        vector<HTTPClientResponse> listResponse;
        (void)session._connection->takeResponses( listResponse );
        for ( HTTPClientResponse& response : listResponse )
        {
            session._mapDeadline.erase( response._requestID );
            addDoneLocked( std::move( response ) );
        }
    }

    void HTTPClient::failSessionLocked( Session& session, const utf8* pFailure )
    {
        session._bAccepting = SW_FALSE;
        if ( session._connection != nullptr )
            session._connection->failAll( pFailure );
        finishHTTP1Locked( session, pFailure );
        for ( const Pending& pending : session._listWaiting )
        {
            failImmediately( pending._requestID, pFailure );
        }
        session._listWaiting.clear();
        collectLocked( session );
        session._mapDeadline.clear();
    }

    void HTTPClient::closeFinishedLocked( Session& session )
    {
        (void)session._link->sendCloseNotify( *_transport.get() ); // 싣지 못하면 상대가 먼저 닫은 연결이다 — 닫기는 같다
        _transport->close( session.getHandle(), StreamCloseMode::Graceful );
    }

    void HTTPClient::removeSessionLocked( uint64 sessionID )
    {
        const auto sessionIt = _mapSession.find( sessionID );
        if ( sessionIt == _mapSession.end() )
            return;
        const Session& session = *sessionIt->second;
        const auto     keyIt   = _mapKeyToSession.find( session._key );
        if ( keyIt != _mapKeyToSession.end() && keyIt->second == sessionID )
            _mapKeyToSession.erase( keyIt );
        if ( session.getHandle().isValid() )
            _mapHandleToSession.erase( session.getHandle().getPacked() );
        _mapSession.erase( sessionIt );
    }

    void HTTPClient::failImmediately( uint64 requestID, const utf8* pFailure )
    {
        addDoneLocked( HTTPClientResponse::makeTransportFailed( requestID, pFailure ) );
    }

    void HTTPClient::addDoneLocked( HTTPClientResponse&& response )
    {
        _doneBuffer.push( std::move( response ) );
        _progressBroadcast.notifyAll(); // 대기자가 없으면 원자 읽기 하나다
    }

    HTTPClient::Session* HTTPClient::findByHandleLocked( StreamConnectionHandle handle )
    {
        const auto handleIt = _mapHandleToSession.find( handle.getPacked() );
        if ( handleIt == _mapHandleToSession.end() )
            return nullptr;
        const auto sessionIt = _mapSession.find( handleIt->second );
        return sessionIt != _mapSession.end() ? sessionIt->second.get() : nullptr;
    }

    void HTTPClient::update()
    {
        const MonotonicMilliseconds now = _clock.nowMilliseconds();
        if ( _bInitialized.load( std::memory_order_acquire ) == false )
            return;
        if ( _ioThreadCount == 0 )
            (void)_transport->pollIO( 0 );
        vector<StreamConnectionHandle> listClose;
        {
            scoped_lock<mutex> lock{ _mutex };
            advanceResolvingLocked();
            for ( auto& [sessionID, session] : _mapSession )
            {
                const bool bKept = expireRequestsLocked( *session, now );
                if ( bKept && isSpent( *session ) == false )
                    continue;
                failSessionLocked( *session, "could not send the request" ); // 새 요청을 받지 않는다. 쓸 일이 끝난 연결에는 끝낼 요청이 없다
                listClose.push_back( session->getHandle() );
            }
        }
        for ( const StreamConnectionHandle handle : listClose )
        {
            _transport->close( handle, StreamCloseMode::Abort );
        }
    }

    bool HTTPClient::expireRequestsLocked( Session& session, MonotonicMilliseconds now )
    {
        vector<uint64> listExpired;
        for ( const auto& [requestID, deadline] : session._mapDeadline )
        {
            if ( now >= deadline )
                listExpired.push_back( requestID );
        }
        if ( listExpired.empty() )
            return true;
        bool bKept = true;
        for ( const uint64 requestID : listExpired )
        {
            if ( VectorUtil::removeSingleBy<&Pending::_requestID>( session._listWaiting, requestID ) != 0 )
            {
                failImmediately( requestID, "timed out" );
                session._mapDeadline.erase( requestID );
                continue;
            }
            if ( session._connection != nullptr )
            {
                session._connection->cancel( requestID, "timed out", session._outBytes ); // 응답으로 모이고 아래 poll 가 회수한다(시한도 거기서 지운다)
            }
            else if ( requestID == session._http1RequestID )
            {
                finishHTTP1Locked( session, "timed out" ); // HTTP/1.1 은 요청만 취소할 길이 없다 — 연결을 끊는다
                bKept = false;
            }
            else
            {
                session._mapDeadline.erase( requestID );
            }
        }
        return bKept && ( session._connection == nullptr || pollLocked( session ) );
    }

    bool HTTPClient::isSpent( const Session& session )
    {
        switch ( session._state )
        {
            case SessionState::Resolving:
            {
                return false; // 연결이 없다 — `advanceResolvingLocked` 가 정리한다
            }
            case SessionState::Connecting:
            case SessionState::Handshaking:
            {
                return session._mapDeadline.empty();
            }
            case SessionState::HTTP1:
            {
                return false; // 요청이 끝난 자리에서 닫는다(`receiveHTTP1Locked` · `expireRequestsLocked`)
            }
            case SessionState::HTTP2:
            {
                // 요청마다 맺은 연결이 `h2` 를 받으면(`establishLocked`) 새 요청을 받지 않으므로 맡은 스트림이 끝난 뒤 닫는다.
                const bool bRetired = session._bAccepting == SW_FALSE || session._connection->isUsable() == false;
                return bRetired && session._connection->getActiveCount() == 0;
            }
        }
        return false;
    }

    void HTTPClient::waitForProgress( const Duration maxWait )
    {
        if ( _bInitialized.load( std::memory_order_acquire ) == false )
            return;
        // 수를 먼저 올리고(`prepareWait`) 잠금 안에서 조건을 본다. 알리는 쪽은 잠금 안에서 바꾸고 `notifyAll` 하므로 둘 중 하나는 상대를 본다.
        const uint32 epoch    = _progressBroadcast.prepareWait();
        Duration     waitTime = maxWait;
        {
            scoped_lock<mutex>          lock{ _mutex };
            bool                        bProgressed = _doneBuffer.isEmpty() == false;
            const MonotonicMilliseconds now         = _clock.nowMilliseconds();
            for ( const auto& [sessionID, session] : _mapSession )
            {
                const bool bResolved = session->_state == SessionState::Resolving && session->_resolveState != AsyncLoadState::Pending;
                bProgressed          = bProgressed || bResolved;
                for ( const auto& [requestID, deadline] : session->_mapDeadline )
                {
                    waitTime = MathUtil::min( waitTime, deadline - now ); // 시한이 지나면 `update` 가 전송 실패로 끝낸다
                }
            }
            if ( bProgressed )
            {
                _progressBroadcast.cancelWait();
                return;
            }
        }
        // 1 ms 아래로 내리지 않는다 — 대기의 0 은 무제한(`commitWait`) · 기다리지 않음(`pollIO`)이라 시한을 지나치거나 헛돈다.
        const uint32 waitMilli = static_cast<uint32>( MathUtil::max( waitTime.toWaitMilliseconds(), 1 ) );
        if ( _ioThreadCount == 0 )
        {
            _progressBroadcast.cancelWait();
            (void)_transport->pollIO( static_cast<int32>( waitMilli ) );
            return;
        }
        _progressBroadcast.commitWait( epoch, waitMilli );
    }

    int32 HTTPClient::pollResponses( vector<HTTPClientResponse>& outListResponse )
    {
        scoped_lock<mutex> lock{ _mutex };
        return static_cast<int32>( _doneBuffer.takeAll( outListResponse ) );
    }

    int32 HTTPClient::countPendingLocked() const
    {
        int32 count = 0;
        for ( const auto& [sessionID, session] : _mapSession )
        {
            count += static_cast<int32>( session->_mapDeadline.size() );
        }
        return count;
    }

    void HTTPClient::onStreamOpened( StreamConnectionHandle handle, const NetAddress& /*remote*/, StreamOpenOrigin /*origin*/ )
    {
        scoped_lock<mutex> lock{ _mutex };
        Session*           pSession = findByHandleLocked( handle );
        if ( pSession == nullptr )
            return;
        pSession->_state = SessionState::Handshaking;
        if ( IStreamTransport::isQueued( pSession->_link->flushHandshake( *_transport.get() ) ) == false )
        {
            failSessionLocked( *pSession, "could not start the TLS handshake" );
            _transport->close( handle, StreamCloseMode::Abort );
            return;
        }
        // 평문 연결은 핸드셰이크가 없어 열리면 곧 선다. TLS 연결은 서버의 답을 받은 뒤(`onStreamReceived`) 선다.
        if ( pSession->_link->isEstablished() && establishLocked( *pSession ) == false )
            _transport->close( handle, StreamCloseMode::Abort );
    }

    void HTTPClient::onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size )
    {
        scoped_lock<mutex> lock{ _mutex };
        Session*           pSession = findByHandleLocked( handle );
        if ( pSession == nullptr )
            return;
        Session& session = *pSession;
        session._plainBytes.secureZero();
        if ( session._link->readReceived( *_transport.get(), pData, size, session._plainBytes ) != StreamPeerReadResult::Read )
        {
            failSessionLocked( session, session._link->getFailureText() );
            _transport->close( handle, StreamCloseMode::Abort );
            return;
        }
        const bool bHandshakeDone = session._state == SessionState::Handshaking && session._link->isEstablished();
        if ( bHandshakeDone && establishLocked( session ) == false )
        {
            _transport->close( handle, StreamCloseMode::Abort );
            return;
        }
        if ( session._state == SessionState::HTTP1 )
        {
            receiveHTTP1Locked( session );
            return;
        }
        if ( session._state != SessionState::HTTP2 || session._plainBytes.empty() )
            return;
        const expected<void> fed = session._connection->feed( session._plainBytes.data(), session._plainBytes.size(), _clock.nowMilliseconds(), session._outBytes );
        session._plainBytes.secureZero();
        const bool bWritten = pollLocked( session ); // 연결 오류로 끝난 요청의 실패 응답도 여기서 회수한다
        if ( fed.has_value() == false || bWritten == false )
        {
            failSessionLocked( session, fed.has_value() ? "could not send the request" : fed.error().messageText() );
            _transport->close( handle, StreamCloseMode::Abort );
            return;
        }
        if ( session._connection->hasGoneAway() )
        {
            session._bAccepting = SW_FALSE; // 새 요청은 새 연결로 간다
            if ( session._connection->getActiveCount() == 0 )
                closeFinishedLocked( session );
        }
    }

    void HTTPClient::onStreamWritable( StreamConnectionHandle handle )
    {
        scoped_lock<mutex> lock{ _mutex };
        Session*           pSession = findByHandleLocked( handle );
        if ( pSession == nullptr )
            return;
        pSession->_bAwaitingWritable = SW_FALSE;
        if ( flushOutLocked( *pSession ) )
            return;
        failSessionLocked( *pSession, "could not send the request" );
        _transport->close( handle, StreamCloseMode::Abort );
    }

    void HTTPClient::onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason )
    {
        scoped_lock<mutex> lock{ _mutex };
        Session*           pSession = findByHandleLocked( handle );
        if ( pSession == nullptr )
            return;
        Session& session = *pSession;
        // 길이가 없는 HTTP/1.1 응답 몸은 연결이 닫힐 때 끝난다.
        if ( session._http1RequestID != 0 && session._parser.finishOnClose() == StreamParseResult::Complete )
            finishHTTP1Locked( session, nullptr );
        failSessionLocked( session, session._state == SessionState::Connecting ? "could not connect" : EnumNameCache::getEnumName( reason ) );
        removeSessionLocked( session._sessionID );
    }
} // namespace sw
