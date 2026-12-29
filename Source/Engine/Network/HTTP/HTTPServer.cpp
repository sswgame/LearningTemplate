#include "pch.h"

#include "Engine/Network/HTTP/HTTPServer.h"

namespace sw
{
    HTTPServer::HTTPServer( ClockReference clock )
        : _clock{ clock }
        , _mutex{}
        , _mapPeer{}
        , _listReady{}
        , _transport{}
        , _settings{}
        , _onRequest{}
        , _ioThreadCount{ 0 }
        , _bInitialized{ SW_FALSE }
    {
    }

    HTTPServer::~HTTPServer()
    {
        shutdown();
    }

    bool HTTPServer::initialize( unique_ptr<IStreamTransport> transport, const StreamTransportDesc& transportSettings, const HTTPServerDesc& settings,
                                 const HTTPRequestFunction& onRequest )
    {
        const bool bCannotStart = transport == nullptr || onRequest.isBound() == false || _bInitialized.load( std::memory_order_acquire ) == true;
        if ( bCannotStart )
            return false;
        if ( settings._requestTimeout <= Duration::zero() )
        {
            SW_LOG_ERROR_ID( "HTTPServer.RequestTimeoutMissing", "HTTP server needs _requestTimeout above 0 (the request deadline is a policy value from config)" );
            return false;
        }
        _transport.set( std::move( transport ) );
        _settings.set( settings );
        _onRequest.set( onRequest );
        _ioThreadCount = transportSettings._ioThreadCount;
        if ( _transport->initialize( this, transportSettings ) == false || _transport->listen( settings._listenAddress ) == false )
        {
            SW_LOG_ERROR_ID( "HTTPServer.HTTPServerCouldNot", "HTTP server could not listen" );
            _transport->shutdown();
            _transport.reset();
            _settings.reset();
            _onRequest.reset();
            return false;
        }
        _bInitialized.store( true, std::memory_order_release );
        return true;
    }

    void HTTPServer::shutdown()
    {
        if ( _bInitialized.load( std::memory_order_acquire ) == false )
            return;
        _transport->shutdown();
        _transport.reset();
        _settings.reset(); // initialize 가 한 번 정한다 — 다시 시작할 수 있게 비운다
        scoped_lock<mutex> lock{ _mutex };
        _mapPeer.clear();
        _listReady.clear();
        _onRequest.reset();
        _bInitialized.store( false, std::memory_order_release );
    }

    void HTTPServer::update()
    {
        if ( _bInitialized.load( std::memory_order_acquire ) == false )
            return;
        if ( _ioThreadCount == 0 )
            (void)_transport->pollIO( 0 );
        vector<ReadyRequest> listReady;
        {
            scoped_lock<mutex> lock{ _mutex };
            listReady.swap( _listReady );
            collectExpiredLocked( listReady );
        }
        for ( ReadyRequest& ready : listReady )
        {
            respond( ready );
        }
    }

    void HTTPServer::respond( ReadyRequest& ready )
    {
        HTTPServerResponse response;
        if ( ready._failureStatus != 0 )
            response._statusCode = ready._failureStatus;
        else
            _onRequest.get()( ready._request, response );
        vector<uint8> bytes;
        if ( HTTPServerResponse::write( response, bytes ) == false )
        {
            SW_LOG_ERROR_ID( "HTTPServer.ResponseHeaderRejected", "HTTP server: a response header has a line break or is not a token - answered 500 instead" );
            HTTPServerResponse failure;
            failure._statusCode = HTTPConstant::kStatusServerError;
            (void)HTTPServerResponse::write( failure, bytes ); // 사용자 머리가 없어 늘 쓴다
        }
        scoped_lock<mutex> lock{ _mutex };
        const auto         peerIt = _mapPeer.find( ready._handle.getPacked() );
        if ( peerIt == _mapPeer.end() )
            return; // 그새 끊겼다
        StreamPeer& link     = *peerIt->second->_link;
        const bool  bWritten = IStreamTransport::isQueued( link.writePlain( *_transport.get(), bytes.data(), bytes.size() ) );
        if ( bWritten )
            (void)link.sendCloseNotify( *_transport.get() ); // 싣지 못해도 응답은 줄에 있다 — 우아하게 닫아 내보낸다
        _transport->close( ready._handle, bWritten ? StreamCloseMode::Graceful : StreamCloseMode::Abort );
    }

    void HTTPServer::collectExpiredLocked( vector<ReadyRequest>& outListExpired )
    {
        const MonotonicNanoseconds now = _clock.now();
        for ( auto& entry : _mapPeer )
        {
            Peer& peer = *entry.second;
            if ( peer._bComplete == SW_TRUE || now < peer._deadline )
                continue;
            peer._bComplete = SW_TRUE;
            ReadyRequest expired;
            expired._handle        = peer._link->getHandle();
            expired._failureStatus = HTTPConstant::kStatusRequestTimeout;
            outListExpired.push_back( std::move( expired ) );
        }
    }

    uint16 HTTPServer::getListenPort() const
    {
        return _transport.get() != nullptr ? _transport->getListenPort() : 0;
    }

    void HTTPServer::onStreamOpened( StreamConnectionHandle handle, const NetAddress& /*remote*/, StreamOpenOrigin origin )
    {
        if ( origin != StreamOpenOrigin::Accepted )
            return;
        scoped_lock<mutex> lock{ _mutex };
        unique_ptr<Peer>   peer = make_unique<Peer>();
        peer->_link             = StreamPeer::open( handle, _settings->_pTLSContext );
        if ( peer->_link == nullptr )
        {
            _transport->close( handle, StreamCloseMode::Abort );
            return;
        }
        peer->_parser.reset( HTTPMessageType::Request, _settings->_maxRequestBodyBytes, _settings->_maxRequestHeadBytes );
        peer->_deadline              = _clock.now() + _settings->_requestTimeout;
        _mapPeer[handle.getPacked()] = std::move( peer );
    }

    void HTTPServer::onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size )
    {
        ReadyRequest ready;
        {
            scoped_lock<mutex> lock{ _mutex };
            const auto         peerIt = _mapPeer.find( handle.getPacked() );
            if ( peerIt == _mapPeer.end() || peerIt->second->_bComplete == SW_TRUE )
                return;
            Peer& peer = *peerIt->second;
            // 조금씩 흘리는 연결은 바이트가 올 때마다 idle 시한을 되살리므로 받을 때도 마감을 본다(조용한 연결은 `update` 가 본다)
            const bool        bExpired = _clock.now() >= peer._deadline;
            StreamParseResult state    = StreamParseResult::Failed;
            if ( bExpired == false )
            {
                peer._plainBytes.secureZero();
                if ( peer._link->readReceived( *_transport.get(), pData, size, peer._plainBytes ) != StreamPeerReadResult::Read )
                {
                    _transport->close( handle, StreamCloseMode::Abort );
                    return;
                }
                state = peer._parser.append( peer._plainBytes.data(), peer._plainBytes.size() );
                peer._plainBytes.secureZero();
                if ( state == StreamParseResult::NeedMore )
                    return;
            }
            peer._bComplete = SW_TRUE;
            ready._handle   = handle;
            if ( bExpired )
                ready._failureStatus = HTTPConstant::kStatusRequestTimeout;
            else if ( state == StreamParseResult::Failed )
                ready._failureStatus = peer._parser.getFailureStatus();
            else if ( peer._parser.takeRequest( ready._request ) == false )
                ready._failureStatus = HTTPConstant::kStatusBadRequest;
            if ( _settings->_dispatch == HTTPServerDispatch::OnUpdate )
            {
                _listReady.push_back( std::move( ready ) );
                return;
            }
        }
        respond( ready );
    }

    void HTTPServer::onStreamClosed( StreamConnectionHandle handle, StreamCloseReason /*reason*/ )
    {
        scoped_lock<mutex> lock{ _mutex };
        _mapPeer.erase( handle.getPacked() );
    }
} // namespace sw
