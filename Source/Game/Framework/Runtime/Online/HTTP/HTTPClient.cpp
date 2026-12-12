#include "pch.h"

#include "Game/Framework/Runtime/Online/HTTP/HTTPClient.h"

#include "Core/Math/MathUtil.h"
#include "Core/Time/IClock.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    HTTPClient::HTTPClient( const IClock& clock )
        : _clock{ clock }
        , _mutex{}
        , _mapCall{}
        , _mapHostToTLSContext{}
        , _listResolvingCall{}
        , _listDone{}
        , _progressBroadcast{}
        , _transport{}
        , _settings{}
        , _resolver{ "HTTPResolve", SW_DELEGATE_METHOD( HostNameResolver::ResolvedDelegate, &HTTPClient::onHostResolved, this ) }
        , _requestIDAllocator{}
        , _ioThreadCount{ 0 }
        , _bInitialized{ SW_FALSE }
    {
    }

    HTTPClient::~HTTPClient()
    {
        shutdown();
    }

    bool HTTPClient::initialize( unique_ptr<IStreamTransport> transport, const StreamTransportDesc& transportSettings, const HTTPClientDesc& settings )
    {
        if ( transport == nullptr || _bInitialized.load( std::memory_order_acquire ) == true )
            return false;
        _transport.set( std::move( transport ) );
        _settings.set( settings );
        _ioThreadCount = transportSettings._ioThreadCount;
        if ( _transport->initialize( this, transportSettings ) == false )
        {
            SW_LOG_ERROR_ID( "HTTPClient.HTTPClientTransportDid", "HTTP client transport did not start" );
            _transport.reset();
            _settings.reset();
            return false;
        }
        _bInitialized.store( true, std::memory_order_release );
        return true;
    }

    void HTTPClient::shutdown()
    {
        if ( _bInitialized.load( std::memory_order_acquire ) == false )
            return;
        _resolver.stop();       // 풀던 이름 하나는 해석기 시한까지 기다린다. 남은 이름은 풀지 않고 아래에서 끝낸다
        _transport->shutdown(); // 열린 연결은 Shutdown 으로 닫히며 onStreamClosed 가 요청을 끝낸다
        _transport.reset();
        _settings.reset(); // initialize 가 한 번 정한다 — 다시 시작할 수 있게 비운다
        ScopedLock<mutex> lock{ _mutex };
        for ( auto& [packed, call] : _mapCall )
        {
            (void)packed;
            finishLocked( *call, "client shut down" );
        }
        for ( unique_ptr<Call>& call : _listResolvingCall )
        {
            finishLocked( *call, "client shut down" );
        }
        _mapCall.clear();
        _listResolvingCall.clear();
        _bInitialized.store( false, std::memory_order_release );
    }

    void HTTPClient::registerTLSContext( string_view host, ITLSContext* pTLSContext )
    {
        ScopedLock<mutex> lock{ _mutex };
        _mapHostToTLSContext[string( host )] = pTLSContext;
    }

    uint64 HTTPClient::submitRequest( const HTTPClientRequest& request )
    {
        ScopedLock<mutex>  lock{ _mutex };
        const uint64       requestID = _requestIDAllocator.allocate();
        const HTTPAddress& url       = request._url.getAddress();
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
        unique_ptr<Call> call = make_unique<Call>();
        if ( HTTPClientRequest::write( request, url, call->_requestBytes ) == false )
        {
            failImmediately( requestID, "a header or the request target has a line break or control byte - not sent" );
            return requestID;
        }
        call->_requestID = requestID;
        call->_deadline  = _clock.nowMilliseconds() + ( request._timeout > Duration::zero() ? request._timeout : HTTPConstant::kDefaultTimeout );
        call->_parser.reset( HTTPMessageKind::Response, _settings->_maxResponseBodyBytes );
        call->_pTLSContext = pTLSContext;
        if ( NetAddress::parse( url._host, url._port, call->_address ) )
        {
            connectLocked( std::move( call ) );
            return requestID;
        }
        // 이름이다 — 해석 스레드에 맡기고 `update` 가 연결을 건다. 여기서 풀면 DNS 왕복만큼 주인 스레드와 I/O 콜백이 잠금에 막힌다.
        call->_address      = NetAddress::makeAnyInterface( url._port );
        call->_resolveState = AsyncLoadState::Pending;
        _listResolvingCall.push_back( std::move( call ) );
        (void)_resolver.submit( requestID, url._host, url._port ); // 못 받아도 요청은 Pending 으로 남아 시한이 끝낸다
        return requestID;
    }

    void HTTPClient::connectLocked( unique_ptr<Call> call )
    {
        const StreamConnectionHandle handle = _transport->connect( call->_address );
        if ( handle.isValid() == false )
        {
            finishLocked( *call, "could not connect" );
            return;
        }
        call->_link = StreamPeer::open( handle, call->_pTLSContext );
        if ( call->_link == nullptr )
        {
            _transport->close( handle, StreamCloseMode::Abort );
            finishLocked( *call, "could not create a TLS session" );
            return;
        }
        _mapCall[handle.packed()] = std::move( call );
    }

    void HTTPClient::advanceResolvingLocked( MonotonicMilliseconds now )
    {
        for ( size_t index = 0; index < _listResolvingCall.size(); )
        {
            unique_ptr<Call>& call     = _listResolvingCall[index];
            const bool        bExpired = now >= call->_deadline;
            if ( call->_resolveState == AsyncLoadState::Pending && bExpired == false )
            {
                ++index;
                continue;
            }
            unique_ptr<Call> finished = std::move( call );
            _listResolvingCall.erase( _listResolvingCall.begin() + static_cast<ptrdiff_t>( index ) );
            if ( finished->_resolveState == AsyncLoadState::Ready && bExpired == false )
                connectLocked( std::move( finished ) );
            else
                finishLocked( *finished, bExpired ? "timed out" : "could not resolve host" );
        }
    }

    void HTTPClient::onHostResolved( uint64 requestID, const NetAddress& address, bool bResolved )
    {
        ScopedLock<mutex> lock{ _mutex }; // 그새 시한으로 끝난 요청은 목록에 없다
        for ( unique_ptr<Call>& call : _listResolvingCall )
        {
            if ( call->_requestID != requestID )
                continue;
            call->_address      = address;
            call->_resolveState = bResolved ? AsyncLoadState::Ready : AsyncLoadState::Failed;
        }
        _progressBroadcast.notifyAll(); // 기다리는 주인이 깨어 `update` 로 연결을 건다
    }

    void HTTPClient::update()
    {
        const MonotonicMilliseconds now = _clock.nowMilliseconds();
        if ( _bInitialized.load( std::memory_order_acquire ) == false )
            return;
        if ( _ioThreadCount == 0 )
            (void)_transport->pollIO( 0 );
        vector<StreamConnectionHandle> listExpired;
        {
            ScopedLock<mutex> lock{ _mutex };
            advanceResolvingLocked( now );
            for ( auto& [packed, call] : _mapCall )
            {
                if ( now >= call->_deadline && call->_requestID != 0 )
                {
                    finishLocked( *call, "timed out" );
                    listExpired.push_back( StreamConnectionHandle::fromPacked( packed ) );
                }
            }
        }
        for ( const StreamConnectionHandle handle : listExpired )
        {
            _transport->close( handle, StreamCloseMode::Abort );
        }
    }

    void HTTPClient::waitForProgress( const Duration maxWait )
    {
        if ( _bInitialized.load( std::memory_order_acquire ) == false )
            return;
        // 수를 먼저 올리고(`prepareWait`) 잠금 안에서 조건을 본다. 알리는 쪽은 잠금 안에서 바꾸고 `notifyAll` 하므로 둘 중 하나는 상대를 본다.
        const uint32 epoch    = _progressBroadcast.prepareWait();
        Duration     waitTime = maxWait;
        {
            ScopedLock<mutex>           lock{ _mutex };
            bool                        bProgressed = _listDone.empty() == false;
            const MonotonicMilliseconds now         = _clock.nowMilliseconds();
            for ( const unique_ptr<Call>& call : _listResolvingCall )
            {
                bProgressed = bProgressed || call->_resolveState != AsyncLoadState::Pending;
                waitTime    = MathUtil::min( waitTime, call->_deadline - now );
            }
            for ( const auto& [packed, call] : _mapCall )
            {
                (void)packed;
                if ( call->_requestID != 0 )
                    waitTime = MathUtil::min( waitTime, call->_deadline - now ); // 시한이 지나면 `update` 가 전송 실패로 끝낸다
            }
            if ( bProgressed )
            {
                _progressBroadcast.cancelWait();
                return;
            }
        }
        // 1 ms 아래로 내리지 않는다 — 대기의 0 은 무제한(`commitWait`) · 기다리지 않음(`pollIO`)이라 시한을 지나치거나 헛돈다.
        const uint32 waitMilli = static_cast<uint32>( MathUtil::max( waitTime.toMilliseconds(), static_cast<int64>( 1 ) ) );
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
        ScopedLock<mutex> lock{ _mutex };
        const int32       count = static_cast<int32>( _listDone.size() );
        for ( HTTPClientResponse& response : _listDone )
        {
            outListResponse.push_back( std::move( response ) );
        }
        _listDone.clear();
        return count;
    }

    int32 HTTPClient::getPendingCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return countPendingLocked();
    }

    int32 HTTPClient::countPendingLocked() const
    {
        // 끝났지만 닫힘 콜백을 기다리는 연결(id 0)은 세지 않는다
        int32 count = static_cast<int32>( _listResolvingCall.size() );
        for ( const auto& [packed, call] : _mapCall )
        {
            (void)packed;
            count += call->_requestID != 0 ? 1 : 0;
        }
        return count;
    }

    void HTTPClient::onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin )
    {
        (void)remote;
        (void)origin;
        ScopedLock<mutex> lock{ _mutex };
        const auto        callIt = _mapCall.find( handle.packed() );
        if ( callIt == _mapCall.end() || callIt->second->_requestID == 0 )
            return;
        Call& call    = *callIt->second;
        call._bOpened = SW_TRUE;
        if ( call._link->writePlain( *_transport.get(), call._requestBytes.data(), call._requestBytes.size() ) == false )
        {
            finishLocked( call, "could not send the request" );
            _transport->close( handle, StreamCloseMode::Abort );
        }
        call._requestBytes.secureZero();
    }

    void HTTPClient::onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size )
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        callIt = _mapCall.find( handle.packed() );
        if ( callIt == _mapCall.end() || callIt->second->_requestID == 0 )
            return;
        Call& call = *callIt->second;
        call._plainBytes.secureZero();
        if ( call._link->readReceived( *_transport.get(), pData, size, call._plainBytes ) == false )
        {
            finishLocked( call, call._link->getFailureText() );
            _transport->close( handle, StreamCloseMode::Abort );
            return;
        }
        const StreamParseResult state = call._parser.append( call._plainBytes.data(), call._plainBytes.size() );
        call._plainBytes.secureZero();
        if ( state == StreamParseResult::NeedMore )
            return;
        finishLocked( call, state == StreamParseResult::Failed ? call._parser.getFailureText().c_str() : nullptr );
        _transport->close( handle, StreamCloseMode::Graceful );
    }

    void HTTPClient::onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason )
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        callIt = _mapCall.find( handle.packed() );
        if ( callIt == _mapCall.end() )
            return;
        Call& call = *callIt->second;
        if ( call._requestID != 0 )
        {
            const StreamParseResult state = call._parser.finishOnClose();
            if ( state == StreamParseResult::Complete )
                finishLocked( call, nullptr );
            else
                finishLocked( call, call._bOpened == SW_TRUE ? getEnumName( reason ) : "could not connect" );
        }
        _mapCall.erase( callIt );
    }

    void HTTPClient::finishLocked( Call& call, const utf8* pFailure )
    {
        if ( call._requestID == 0 )
            return;
        HTTPClientResponse& response = _listDone.emplace_back();
        response._requestID          = call._requestID;
        call._requestID              = 0; // 한 번만 — 닫힘 콜백이 다시 끝내지 않게
        if ( pFailure != nullptr )
        {
            response.setTransportFailed( pFailure );
        }
        else
        {
            response.setStatusCode( call._parser.getStatusCode() );
            response._listHeader = call._parser.getHeaders();
            response._bodyBytes  = std::move( call._parser.getBody() );
        }
        _progressBroadcast.notifyAll(); // 대기자가 없으면 원자 읽기 하나다
    }

    void HTTPClient::failImmediately( uint64 requestID, const utf8* pFailure )
    {
        HTTPClientResponse& response = _listDone.emplace_back();
        response._requestID          = requestID;
        response.setTransportFailed( pFailure );
    }
} // namespace sw
