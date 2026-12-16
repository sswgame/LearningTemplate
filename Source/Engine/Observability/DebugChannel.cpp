#include "pch.h"

#include "Engine/Observability/DebugChannel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/SecureUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include <chrono>

namespace sw
{
    DebugChannel::DebugChannel()
        : _listConnection{}
        , _listRequest{}
        , _settings{}
        , _execute{}
        , _mutex{}
        , _pTransport{}
    {
    }

    DebugChannel::~DebugChannel()
    {
        SW_ASSERT( _pTransport.get() == nullptr );
    }

    bool DebugChannel::initialize( IStreamTransport* pTransport, const StreamTransportDesc& transportSettings, const DebugChannelDesc& settings,
                                   const DebugChannelExecuteDelegate& execute )
    {
        if ( pTransport == nullptr || execute.isBound() == false )
            return false;
        if ( settings._token.empty() )
        {
            SW_LOG_ERROR_ID( "DebugChannel.DebugChannelNeedsToken", "Debug channel needs a token (the caller passes it in DebugChannelDesc::_token) - not started" );
            return false;
        }
        if ( settings._bindAddress.isLoopback() == false )
        {
            SW_LOG_ERROR_ID( "DebugChannel.DebugChannelBindsLoopback", "Debug channel binds to the loopback address only (got %#) - not started", settings._bindAddress.toString().c_str() );
            return false;
        }
        _settings.set( settings );
        _execute.set( execute );
        if ( pTransport->initialize( this, transportSettings ) == false )
        {
            SW_LOG_ERROR_ID( "DebugChannel.DebugChannelCouldNot", "Debug channel could not start its stream transport" );
            _settings.reset();
            _execute.reset();
            return false;
        }
        _pTransport.set( pTransport );
        if ( _pTransport->listen( settings._bindAddress ) == false )
        {
            SW_LOG_ERROR_ID( "DebugChannel.DebugChannelCouldNot2", "Debug channel could not listen on %#", settings._bindAddress.toString().c_str() );
            shutdown();
            return false;
        }
        SW_LOG_INFO_ID( "DebugChannel.DebugChannelListening", "Debug channel listening on 127.0.0.1:%# (loopback only, token required)", static_cast<uint32>( _pTransport->getListenPort() ) );
        return true;
    }

    void DebugChannel::shutdown()
    {
        if ( _pTransport.get() != nullptr )
            _pTransport->shutdown();
        _pTransport.reset();
        _settings.reset(); // initialize 가 한 번 정한다 — 다시 시작할 수 있게 비운다
        _execute.reset();
        ScopedLock<mutex> lock{ _mutex };
        _listConnection.clear();
        _listRequest.clear();
    }

    uint16 DebugChannel::getListenPort() const
    {
        return _pTransport.get() != nullptr ? _pTransport->getListenPort() : 0;
    }

    void DebugChannel::sendReply( uint64 packedHandle, bool bOk, string_view body ) const
    {
        string reply = bOk ? "OK " : "ERR ";
        StringUtil::appendNumber( reply, body.size() );
        reply += '\n';
        reply += body;
        (void)_pTransport->send( StreamConnectionHandle::fromPacked( packedHandle ), reinterpret_cast<const uint8*>( reply.data() ), static_cast<int32>( reply.size() ) );
    }

    uint32 DebugChannel::poll()
    {
        vector<Request> listRequest;
        {
            ScopedLock<mutex> lock{ _mutex };
            listRequest.swap( _listRequest );
        }
        for ( const Request& request : listRequest )
        {
            const DebugChannelReply reply = _execute.get()( request._command );
            sendReply( request._packedHandle, reply.has_value(), reply.has_value() ? *reply : reply.error() );
        }
        return static_cast<uint32>( listRequest.size() );
    }

    void DebugChannel::onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin )
    {
        (void)remote;
        if ( origin != StreamOpenOrigin::Accepted )
            return;
        ScopedLock<mutex> lock{ _mutex };
        Connection&       connection = _listConnection.emplace_back();
        connection._packedHandle     = handle.packed();
    }

    void DebugChannel::onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size )
    {
        bool bReject  = false; // 토큰이 틀리거나 줄이 너무 길다
        bool bTooBusy = false;
        bool bTooLong = false;
        {
            ScopedLock<mutex> lock{ _mutex };
            Connection* const pConnection = VectorUtil::findBy<&Connection::_packedHandle>( _listConnection, handle.packed() );
            if ( pConnection == nullptr )
                return;
            pConnection->_buffer.append( pData, static_cast<size_t>( size ) );
            while ( bReject == false )
            {
                const size_t lineEnd = pConnection->_buffer.view().find( '\n' );
                if ( lineEnd == string::npos )
                {
                    bTooLong = static_cast<int32>( pConnection->_buffer.size() ) > _settings->_maxLineBytes;
                    bReject  = bTooLong;
                    break;
                }
                const string_view line  = StringUtil::trim( pConnection->_buffer.view().substr( 0, lineEnd ) );
                const size_t      space = line.find( ' ' );
                const string_view token = space == string_view::npos ? line : line.substr( 0, space );
                if ( SecureUtil::equalsConstantTime( token, _settings->_token.reveal() ) == false )
                {
                    bReject = true;
                }
                else if ( static_cast<int32>( _listRequest.size() ) >= _settings->_maxQueuedLines )
                {
                    bTooBusy = true;
                }
                else if ( space != string_view::npos )
                {
                    Request& request      = _listRequest.emplace_back();
                    request._packedHandle = handle.packed();
                    request._command      = string( StringUtil::trim( line.substr( space + 1 ) ) );
                }
                pConnection->_buffer.consumeFront( lineEnd + 1 ); // 토큰을 실은 줄이다 — 덜어 낸 자리를 지운다
                if ( bTooBusy )
                    break;
            }
        }
        if ( bReject )
        {
            // 토큰이 틀린 연결에는 아무것도 실행하지 않고 이유를 한 줄 알린 뒤 닫는다.
            sendReply( handle.packed(), false, bTooLong ? "line too long" : "unauthorized" );
            _pTransport->close( handle, StreamCloseMode::Graceful );
            SW_LOG_WARNING_ID( "DebugChannel.DebugChannelRejectedConnection", "Debug channel rejected a connection (%#)", bTooLong ? "line too long" : "wrong token" );
        }
        else if ( bTooBusy )
        {
            sendReply( handle.packed(), false, "busy" );
        }
    }

    void DebugChannel::onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason )
    {
        (void)reason;
        ScopedLock<mutex> lock{ _mutex };
        const uint64      packedHandle = handle.packed();
        if ( const optional<size_t> connectionIndex = VectorUtil::findIndexBy<&Connection::_packedHandle>( _listConnection, packedHandle ) )
            _listConnection.erase( _listConnection.begin() + static_cast<ptrdiff_t>( *connectionIndex ) );
        // 닫힌 연결이 남긴 요청은 답할 곳이 없다.
        VectorUtil::removeIf( _listRequest, [packedHandle]( const Request& request )
        { return request._packedHandle == packedHandle; } );
    }
} // namespace sw

namespace sw
{
    DebugChannelClient::DebugChannelClient()
        : _transport{}
        , _token{}
        , _received{}
        , _mutex{}
        , _stateChanged{}
        , _handle{}
        , _bOpen{ SW_FALSE }
        , _bClosed{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    DebugChannelClient::~DebugChannelClient()
    {
        disconnect();
    }

    optional<NetAddress> DebugChannelClient::parseLoopbackAddress( string_view address )
    {
        NetAddress remote;
        const bool bLoopback = NetAddress::parse( address, 0, remote ) && remote.isValid() && remote.isLoopback();
        return bLoopback ? optional<NetAddress>{ remote } : nullopt;
    }

    bool DebugChannelClient::connect( const NetAddress& remote, string_view token, Duration timeout )
    {
        disconnect();
        _token     = SecretText( token ); // 상태 깃발은 위 disconnect 가 잠금 아래에서 내렸다
        _transport = StreamTransportFactory::createPlatformTransport();
        StreamTransportDesc settings;
        settings._idleTimeout = Duration::zero();
        if ( _transport == nullptr || _transport->initialize( this, settings ) == false )
        {
            _transport.reset();
            return false;
        }
        _handle = _transport->connect( remote );
        if ( _handle.isValid() == false )
        {
            disconnect();
            return false;
        }
        // 열림 · 닫힘은 전송의 I/O 스레드가 콜백에서 적고 깨운다(`_stateChanged`).
        const MonotonicNanoseconds deadline   = MonotonicClock::now() + timeout;
        bool                       bConnected = false;
        {
            UniqueLock<mutex> lock{ _mutex };
            for ( ;; )
            {
                bConnected               = _bOpen == SW_TRUE && _bClosed == SW_FALSE;
                const bool     bResolved = bConnected || _bClosed == SW_TRUE;
                const Duration remaining = deadline - MonotonicClock::now();
                if ( bResolved || remaining <= Duration::zero() )
                    break;
                (void)_stateChanged.wait_for( lock, std::chrono::nanoseconds( remaining.toNanoseconds() ) );
            }
        }
        if ( bConnected )
            return true;
        disconnect();
        return false;
    }

    void DebugChannelClient::disconnect()
    {
        if ( _transport != nullptr )
            _transport->shutdown();
        _transport.reset();
        ScopedLock<mutex> lock{ _mutex };
        _received.clear();
        _handle  = StreamConnectionHandle{};
        _bOpen   = SW_FALSE;
        _bClosed = SW_FALSE;
    }

    bool DebugChannelClient::isConnected() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _bOpen == SW_TRUE && _bClosed == SW_FALSE;
    }

    DebugChannelReply DebugChannelClient::request( string_view commandLine, Duration timeout )
    {
        if ( _transport == nullptr || isConnected() == false )
            return unexpected<string>( "not connected to a debug channel" );
        {
            ScopedLock<mutex> lock{ _mutex };
            _received.clear();
        }
        string line( _token.reveal() );
        line += ' ';
        line += commandLine;
        line += '\n';
        (void)_transport->send( _handle, reinterpret_cast<const uint8*>( line.data() ), static_cast<int32>( line.size() ) );
        StringUtil::wipeSecret( line ); // 토큰을 실은 줄 — 보낸 뒤 지운다
        // 받은 바이트 · 닫힘은 전송의 I/O 스레드가 콜백에서 적고 깨운다(`_stateChanged`). 답이 다 왔는지는 잠금 안에서 보고 잠든다.
        const MonotonicNanoseconds deadline = MonotonicClock::now() + timeout;
        UniqueLock<mutex>          lock{ _mutex };
        for ( ;; )
        {
            const size_t headEnd = _received.find( '\n' );
            if ( headEnd != string::npos )
            {
                const string_view head      = string_view( _received ).substr( 0, headEnd );
                const size_t      space     = head.find( ' ' );
                uint64            bodySize  = 0;
                const bool        bHasSize  = space != string_view::npos && StringUtil::parseUint64( head.substr( space + 1 ), bodySize );
                const bool        bComplete = bHasSize && _received.size() >= headEnd + 1 + bodySize;
                if ( bComplete )
                {
                    string body = _received.substr( headEnd + 1, static_cast<size_t>( bodySize ) );
                    if ( head.substr( 0, space ) == "OK" )
                        return body;
                    return unexpected<string>( body.empty() ? string( "the debug channel answered ERR without a reason" ) : std::move( body ) );
                }
            }
            if ( _bClosed == SW_TRUE )
                return unexpected<string>( "the debug channel closed the connection" );
            const Duration remaining = deadline - MonotonicClock::now();
            if ( remaining <= Duration::zero() )
                break;
            (void)_stateChanged.wait_for( lock, std::chrono::nanoseconds( remaining.toNanoseconds() ) );
        }
        return unexpected<string>( "no answer within the request timeout" );
    }

    void DebugChannelClient::onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin )
    {
        (void)handle;
        (void)remote;
        (void)origin;
        {
            ScopedLock<mutex> lock{ _mutex };
            _bOpen = SW_TRUE;
        }
        _stateChanged.notify_all(); // `connect` 가 기다린다
    }

    void DebugChannelClient::onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size )
    {
        (void)handle;
        {
            ScopedLock<mutex> lock{ _mutex };
            _received.append( reinterpret_cast<const utf8*>( pData ), static_cast<size_t>( size ) );
        }
        _stateChanged.notify_all(); // `request` 가 기다린다
    }

    void DebugChannelClient::onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason )
    {
        (void)handle;
        (void)reason;
        {
            ScopedLock<mutex> lock{ _mutex };
            _bClosed = SW_TRUE;
        }
        _stateChanged.notify_all(); // `connect` · `request` 가 기다린다
    }
} // namespace sw
