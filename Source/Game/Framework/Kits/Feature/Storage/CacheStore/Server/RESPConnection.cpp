#include "pch.h"

#include "Game/Framework/Kits/Feature/Storage/CacheStore/Server/RESPConnection.h"

#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        constexpr Duration kRESPFirstBackoff = Duration::fromMilliseconds( 100 ); ///< 두 번째 실패부터의 첫 대기(`ExponentialBackoff`)
    } // namespace

    RESPConnection::RESPConnection( bool bPushMode, ClockReference clock )
        : _clock{ clock }
        , _parser{}
        , _listAwaitTag{}
        , _replyRecordBuffer{}
        , _pushValueBuffer{}
        , _pendingSendBytes{}
        , _plainBytes{}
        , _receivedPlainBytes{}
        , _peer{}
        , _backoff{ ExponentialBackoff::createWithRandomSeed( kRESPFirstBackoff ) }
        , _nextConnectTime{ 0 }
        , _maxBackoff{}
        , _state{ NetConnectionState::Disconnected }
        , _bAnswered{ SW_FALSE }
        , _bPushMode{ static_cast<uint8>( bPushMode ? SW_TRUE : SW_FALSE ) }
        , _bAuthRejected{ SW_FALSE }
    {
    }

    RESPConnection::~RESPConnection() = default;

    bool RESPConnection::beginConnect( IStreamTransport& transport, const NetAddress& address, ITLSContext* pTLSContext, const RESPCommand* pAuthCommand, Duration maxBackoff )
    {
        _maxBackoff = maxBackoff;
        _bAnswered  = SW_FALSE;
        _parser.reset();
        _listAwaitTag.clear();
        _pendingSendBytes.secureZero();
        _peer.reset();
        _state                              = NetConnectionState::Disconnected;
        const StreamConnectionHandle handle = transport.connect( address );
        // 열림 콜백은 소유자의 잠금을 지나므로 피어가 선 뒤에 온다. 세션을 만들지 못하면 평문으로 물러서지 않고 끊는다.
        _peer = StreamPeer::open( handle, pTLSContext );
        if ( _peer == nullptr )
        {
            if ( handle.isValid() )
                transport.close( handle, StreamCloseMode::Abort );
            holdReconnect();
            return false;
        }
        if ( pAuthCommand != nullptr )
        {
            pAuthCommand->appendTo( _pendingSendBytes );
            _listAwaitTag.push_back( RESPCommandTag{ 0, kAuthStep } );
        }
        _state = NetConnectionState::Connecting;
        return true;
    }

    bool RESPConnection::sendCommand( IStreamTransport& transport, const RESPCommand& command, const RESPCommandTag& tag )
    {
        if ( _state == NetConnectionState::Disconnected )
            return false;
        _listAwaitTag.push_back( tag );
        if ( _state == NetConnectionState::Connecting )
        {
            command.appendTo( _pendingSendBytes );
            return true;
        }
        _plainBytes.secureZero();
        command.appendTo( _plainBytes );
        const bool bWritten = IStreamTransport::isQueued( _peer->writePlain( transport, _plainBytes.data(), _plainBytes.size() ) );
        _plainBytes.secureZero(); // TLS 세션 · 전송이 바이트를 옮겼다
        if ( bWritten == false )
        {
            abort( transport, "send failed" );
            return false;
        }
        return true;
    }

    void RESPConnection::abort( IStreamTransport& transport, const utf8* pReason )
    {
        if ( _state == NetConnectionState::Disconnected )
            return;
        SW_LOG_WARNING_ID( "RespConnection.RESPConnectionAborted", "RESP connection %# aborted: %#", static_cast<uint32>( getHandle().index() ), pReason );
        closeForShutdown( transport );
    }

    void RESPConnection::closeForShutdown( IStreamTransport& transport )
    {
        if ( _state == NetConnectionState::Disconnected )
            return;
        const StreamConnectionHandle handle = getHandle();
        _state                              = NetConnectionState::Disconnected;
        failAwaitingTags(); // 피어를 버린다. 이 핸들의 늦은 콜백은 짝이 없다
        holdReconnect();
        transport.close( handle, StreamCloseMode::Abort );
    }

    bool RESPConnection::handleOpened( IStreamTransport& transport, StreamConnectionHandle handle )
    {
        if ( handle != getHandle() || _state != NetConnectionState::Connecting )
            return false;
        _state = NetConnectionState::Connected;
        // TLS 세션은 핸드셰이크 전의 평문을 모았다가 핸드셰이크가 끝나면 보낸다. 클라이언트 Hello 와 함께 지금 넘긴다.
        const SecretBuffer pendingBytes = std::move( _pendingSendBytes ); // 옮기면 원본은 빈다 — 이 함수를 벗어날 때 지운다
        const bool         bWritten     = IStreamTransport::isQueued( pendingBytes.empty() ? _peer->flushHandshake( transport ) : _peer->writePlain( transport, pendingBytes.data(), pendingBytes.size() ) );
        if ( bWritten == false )
            abort( transport, "could not write the queued commands" );
        return true;
    }

    bool RESPConnection::handleReceived( IStreamTransport& transport, StreamConnectionHandle handle, const uint8* pData, int32 size )
    {
        if ( handle != getHandle() || _state != NetConnectionState::Connected )
            return handle == getHandle();
        _receivedPlainBytes.secureZero();
        if ( _peer->readReceived( transport, pData, size, _receivedPlainBytes ) != StreamPeerReadResult::Read )
        {
            abort( transport, _peer->getFailureText() );
            return true;
        }
        _parser.append( _receivedPlainBytes.data(), _receivedPlainBytes.size() );
        _receivedPlainBytes.secureZero();
        if ( pollParsedValues() == false )
            abort( transport, _parser.hasFailed() ? _parser.getFailureText() : "unexpected reply" );
        else if ( _bAuthRejected == SW_TRUE )
            abort( transport, "AUTH was rejected" );
        return true;
    }

    bool RESPConnection::handleClosed( StreamConnectionHandle handle, StreamCloseReason reason )
    {
        if ( handle.isValid() == false || handle != getHandle() )
            return false;
        if ( _state != NetConnectionState::Disconnected )
            SW_LOG_WARNING_ID( "RespConnection.RESPConnectionClosed", "RESP connection %# closed: %#", static_cast<uint32>( handle.index() ), EnumNameCache::getEnumName( reason ) );
        _state = NetConnectionState::Disconnected;
        failAwaitingTags();
        holdReconnect();
        return true;
    }

    void RESPConnection::takeReplyRecords( vector<RESPReplyRecord>& outListRecord )
    {
        _replyRecordBuffer.takeAll( outListRecord );
    }

    void RESPConnection::takePushValues( vector<RESPValue>& outListValue )
    {
        _pushValueBuffer.takeAll( outListValue );
    }

    bool RESPConnection::pollParsedValues()
    {
        for ( ;; )
        {
            RESPValue               value; // 걸음마다 새 값이다 — 앞 걸음이 옮겨 간 값을 다시 읽지 않는다
            const StreamParseResult result = _parser.next( value );
            if ( result == StreamParseResult::NeedMore )
                return true;
            if ( result == StreamParseResult::Failed )
                return false;
            // AUTH 답은 두 모드 모두 첫 태그이다.
            const bool bAuthReply = _listAwaitTag.empty() == false && _listAwaitTag.front()._step == kAuthStep;
            if ( bAuthReply )
            {
                _listAwaitTag.pop_front();
                if ( value.isError() )
                {
                    SW_LOG_ERROR_ID( "RespConnection.RESPAUTHRejected", "RESP AUTH rejected: %# - the cache stays unavailable until the server restarts with the right secret",
                                     string( value.getText() ).c_str() );
                    _bAuthRejected = SW_TRUE;
                    return true;
                }
                _bAnswered = SW_TRUE;
                continue;
            }
            const bool bMessage = _bPushMode == SW_TRUE && value._type == RESPValueType::Array && value._listElement.empty() == false && value._listElement[0].isText( "message" );
            if ( bMessage )
            {
                _bAnswered = SW_TRUE;
                _pushValueBuffer.push( std::move( value ) );
                continue;
            }
            if ( _listAwaitTag.empty() )
                return false; // 보낸 적 없는 답이므로 순서가 어긋난 것이다
            if ( value.isError() == false )
                _bAnswered = SW_TRUE;    // 오류는 거절(-ERR max number of clients · -DENIED)일 수 있다. 거절하고 끊는 서버를 물러서지 않고 두드리지 않는다
            if ( _bPushMode == SW_TRUE ) // 구독 · 해지 확인(또는 거절)이다
            {
                _listAwaitTag.pop_front();
                if ( value.isError() )
                    SW_LOG_ERROR_ID( "RespConnection.RESPSubscriptionRefused", "RESP server refused a subscription command: %#", string( value.getText() ).c_str() );
                continue;
            }
            _replyRecordBuffer.push( RESPReplyRecord{} );
            RESPReplyRecord& record = _replyRecordBuffer.getLast();
            record._tag             = _listAwaitTag.front();
            record._value           = std::move( value );
            _listAwaitTag.pop_front();
        }
    }

    void RESPConnection::holdReconnect()
    {
        if ( _bAnswered == SW_TRUE )
            _backoff.reset();
        _nextConnectTime = _clock.now() + _backoff.takeDelay( _maxBackoff );
    }

    void RESPConnection::failAwaitingTags()
    {
        for ( const RESPCommandTag& tag : _listAwaitTag )
        {
            if ( tag._step == kAuthStep || _bPushMode == SW_TRUE )
                continue; // 구독 확인은 답을 내지 않는다 — 다시 연결하면 채널을 모두 다시 구독한다
            _replyRecordBuffer.push( RESPReplyRecord{} );
            RESPReplyRecord& record = _replyRecordBuffer.getLast();
            record._tag             = tag;
            record._bFailed         = SW_TRUE;
        }
        _listAwaitTag.clear();
        _pendingSendBytes.secureZero();
        _peer.reset();
    }
} // namespace sw
