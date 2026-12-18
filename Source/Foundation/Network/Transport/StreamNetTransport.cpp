#include "pch.h"

#include "Foundation/Network/Transport/StreamNetTransport.h"

#include "Core/Base/Duration.h"
#include "Core/Concurrency/ScopedLock.h"

#include "Foundation/Network/NetProtocol.h"

#include <chrono>

namespace sw
{
    namespace
    {
        struct StreamNetTransportInternal
        {
            /** @brief 편지함이 드는 데이터그램 상한입니다 — 넘으면 버린다(UDP 소켓의 받는 버퍼가 차면 커널이 버리는 것과 같다). */
            static constexpr size_t kMaxInboxPackets = 4096;
            /**
             * @brief 연결 하나가 편지함에 둘 수 있는 데이터그램 몫입니다. 넘는 것은 그 연결의 것만 버린다.
             * @details 전체 상한만 두면 한 연결이 몰아 보내 편지함을 채워 다른 연결의 데이터그램이 버려졌다(UDP 는 소켓이 하나라도 상대마다 커널 버퍼를 나눠 다투지 않는
             *          대신 받는 쪽이 매 틱 비운다). 몫은 신뢰 창(256)과 같은 크기라 한 틱에 정상 연결이 보내는 양을 넘는다.
             */
            static constexpr int32 kMaxInboxPacketsPerConnection = 256;
        };
    } // namespace

    StreamNetTransport::StreamNetTransport( unique_ptr<IStreamTransport> pStream )
        : _handler{ *this }
        , _mutex{}
        , _receivedCondition{}
        , _mapHandleByAddress{}
        , _mapPeer{}
        , _listInbox{}
        , _mapInboxCountByAddress{}
        , _localAddress{}
        , _serverAddress{}
        , _bOpen{ SW_FALSE }
        , _bConnecting{ SW_FALSE }
        , _bWakeRequested{ SW_FALSE }
        , _pStream{ std::move( pStream ) }
    {
    }

    StreamNetTransport::~StreamNetTransport()
    {
        close();
    }

    bool StreamNetTransport::listen( const NetAddress& bindAddress, const StreamTransportDesc& settings )
    {
        close();
        const bool bAcceptLimitsSet = settings._maxConnectionsPerRemote >= 1 && settings._handshakeTimeout > Duration::zero();
        if ( _pStream == nullptr || bAcceptLimitsSet == false )
            return false;
        {
            // 깃발은 한 바이트의 비트 칸이라 다른 스레드가 잠금 안에서 쓰는 `_bWakeRequested` 와 같은 바이트다 — 콜백 전이어도 잠금 안에서 쓴다
            ScopedLock<mutex> lock{ _mutex };
            _serverAddress = NetAddress{};
            _bOpen         = SW_TRUE;
        }
        if ( _pStream->initialize( &_handler, settings ) == false || _pStream->listen( bindAddress ) == false )
        {
            close();
            return false;
        }
        NetAddress localAddress = bindAddress;
        localAddress._port      = _pStream->getListenPort();
        ScopedLock<mutex> lock{ _mutex };
        _localAddress = localAddress; // 네트워크 스레드가 `getLocalAddress` 로 읽는다
        return true;
    }

    bool StreamNetTransport::connect( const NetAddress& server, const StreamTransportDesc& settings )
    {
        close();
        if ( _pStream == nullptr || server.isValid() == false )
            return false;
        {
            ScopedLock<mutex> lock{ _mutex }; // `listen` 과 같은 까닭(비트 칸 깃발)
            _serverAddress = server;
            _bOpen         = SW_TRUE;
        }
        if ( _pStream->initialize( &_handler, settings ) == false )
        {
            close();
            return false;
        }
        startConnect();
        return true;
    }

    void StreamNetTransport::close()
    {
        bool bWasOpen = false;
        {
            ScopedLock<mutex> lock{ _mutex };
            bWasOpen = _bOpen == SW_TRUE;
            _bOpen   = SW_FALSE; // 늦게 온 `send` 가 닫는 동안 다시 걸지 않는다
        }
        if ( bWasOpen )
            _pStream->shutdown(); // 돌아오면 콜백은 더 오지 않는다
        ScopedLock<mutex> lock{ _mutex };
        _bConnecting  = SW_FALSE;
        _localAddress = NetAddress{};
        _mapHandleByAddress.clear();
        _mapPeer.clear();
        _listInbox.clear();
        _mapInboxCountByAddress.clear();
    }

    int32 StreamNetTransport::pollIO( int32 timeoutMilli )
    {
        return _pStream != nullptr ? _pStream->pollIO( timeoutMilli ) : 0;
    }

    bool StreamNetTransport::send( const NetAddress& to, const uint8* pData, int32 size )
    {
        const bool bCannotSendPacket = size <= 0 || size > kNetMaxPacketSize || pData == nullptr;
        if ( bCannotSendPacket )
            return false;
        StreamConnectionHandle handle;
        bool                   bReconnect = false;
        {
            ScopedLock<mutex> lock{ _mutex };
            if ( _bOpen == SW_FALSE )
                return false;
            const auto found = _mapHandleByAddress.find( to );
            if ( found != _mapHandleByAddress.end() )
                handle = found->second;
            else
                bReconnect = _serverAddress.isValid() && to == _serverAddress;
        }
        if ( handle.isValid() == false )
        {
            if ( bReconnect )
                startConnect(); // 이미 거는 중이면 아무 일도 하지 않는다
            return false;
        }
        // 패킷마다 힙을 잡지 않는다 — 가장 큰 패킷과 프레임 머리가 스택의 인라인 버퍼에 든다(전송 계층은 받은 바이트를 제 큐로 베낀다).
        small_vector<uint8, kNetMaxPacketSize + StreamFrameView::kHeaderSize> frame;
        if ( StreamFrameEncoder::appendFrame( frame, StreamFrameKind::Message, 0, pData, size, kNetMaxPacketSize ) == false )
            return false;
        const StreamSendResult result = _pStream->send( handle, frame.data(), static_cast<int32>( frame.size() ) );
        return result == StreamSendResult::Queued || result == StreamSendResult::QueuedAboveHighWatermark;
    }

    bool StreamNetTransport::receive( NetAddress& outFrom, SecretBuffer& outBuffer )
    {
        ScopedLock<mutex> lock{ _mutex };
        if ( _listInbox.empty() )
            return false;
        outFrom   = _listInbox.front()._from;
        outBuffer = std::move( _listInbox.front()._buffer );
        _listInbox.pop_front();
        const auto foundCount = _mapInboxCountByAddress.find( outFrom );
        if ( foundCount != _mapInboxCountByAddress.end() && --foundCount->second <= 0 )
            _mapInboxCountByAddress.erase( foundCount );
        return true;
    }

    NetAddress StreamNetTransport::getLocalAddress() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _localAddress;
    }

    bool StreamNetTransport::waitForReceive( Duration timeout )
    {
        UniqueLock<mutex> lock{ _mutex };
        if ( timeout > Duration::zero() )
        {
            _receivedCondition.wait_for( lock, std::chrono::nanoseconds( timeout.toNanoseconds() ), [this]
            { return _listInbox.empty() == false || _bWakeRequested == SW_TRUE; } );
        }
        _bWakeRequested = SW_FALSE;
        return _listInbox.empty() == false;
    }

    void StreamNetTransport::wake()
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            _bWakeRequested = SW_TRUE;
        }
        _receivedCondition.notify_all();
    }

    void StreamNetTransport::markHandshakeComplete( const NetAddress& remote )
    {
        StreamConnectionHandle handle;
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        found = _mapHandleByAddress.find( remote );
            if ( _serverAddress.isValid() || found == _mapHandleByAddress.end() )
                return; // 클라이언트가 건 연결에는 기한이 없다. 그 사이 닫힌 연결이면 할 일이 없다
            handle = found->second;
        }
        _pStream->markHandshakeComplete( handle ); // 잠금 밖 — 전송이 자기 잠금을 쥔다
    }

    void StreamNetTransport::startConnect()
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            if ( _bOpen == SW_FALSE || _bConnecting == SW_TRUE )
                return;
            _bConnecting = SW_TRUE; // 부르기 전에 켠다 — 열림 · 닫힘이 다른 스레드에서 먼저 올 수 있다
        }
        if ( _pStream->connect( _serverAddress ).isValid() )
            return; // 결과는 onStreamOpened · onStreamClosed 다
        ScopedLock<mutex> lock{ _mutex };
        _bConnecting = SW_FALSE;
    }

    void StreamNetTransport::handleOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin )
    {
        // 주소당 상한 · 핸드셰이크 기한은 스트림 전송이 받을 때 이미 쟀다(`StreamTransportDesc`) — 여기까지 온 연결은 받는다.
        ScopedLock<mutex> lock{ _mutex };
        const NetAddress& address    = origin == StreamOpenOrigin::Accepted ? remote : _serverAddress;
        shared_ptr<Peer>  peer       = make_shared<Peer>();
        peer->_address               = address;
        _mapPeer[handle.packed()]    = std::move( peer );
        _mapHandleByAddress[address] = handle;
    }

    void StreamNetTransport::handleReceived( StreamConnectionHandle handle, const uint8* pData, int32 size )
    {
        shared_ptr<Peer> peer;
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        found = _mapPeer.find( handle.packed() );
            if ( found != _mapPeer.end() )
                peer = found->second;
        }
        if ( peer == nullptr || peer->_bRejected == SW_TRUE )
            return;
        peer->_decoder.append( pData, size );
        bool bReceived = false;
        while ( true )
        {
            StreamFrameView         frame;
            const FrameDecodeResult result = peer->_decoder.next( frame );
            if ( result == FrameDecodeResult::NeedMore )
                break;
            const bool bDatagram = result == FrameDecodeResult::Frame && frame._kind == StreamFrameKind::Message && frame._flags == 0 && frame._bodySize > 0;
            if ( bDatagram == false )
            {
                peer->_bRejected = SW_TRUE;
                _pStream->close( handle, StreamCloseMode::Abort ); // 이 길의 상대가 아니다(깨진 길이 · 다른 프레임)
                break;
            }
            NetReceivedDatagram datagram;
            datagram._buffer.assign( frame._pBody, static_cast<size_t>( frame._bodySize ) );
            datagram._from = peer->_address;
            ScopedLock<mutex> lock{ _mutex };
            // 연결 몫은 서버만 둔다 — 클라이언트는 연결이 하나라 몫이 편지함 전체다(탭이 멈췄다 깨어난 브라우저가 몫에 걸려 버리지 않게)
            const int32 connectionShare = _serverAddress.isValid() ? static_cast<int32>( StreamNetTransportInternal::kMaxInboxPackets ) : StreamNetTransportInternal::kMaxInboxPacketsPerConnection;
            int32&      queuedCount     = _mapInboxCountByAddress[datagram._from];
            const bool  bHasRoom        = _listInbox.size() < StreamNetTransportInternal::kMaxInboxPackets && queuedCount < connectionShare;
            if ( bHasRoom )
            {
                ++queuedCount;
                _listInbox.push_back( std::move( datagram ) );
            }
            else if ( queuedCount == 0 )
            {
                _mapInboxCountByAddress.erase( datagram._from ); // 전체 상한에 걸렸다 — 빈 칸을 남기지 않는다
            }
            bReceived = true;
        }
        if ( bReceived )
            _receivedCondition.notify_all();
    }

    void StreamNetTransport::handleClosed( StreamConnectionHandle handle, StreamCloseReason reason )
    {
        (void)reason; // 끊김의 까닭은 엔드포인트의 시간 초과 · 끊김 알림이 말한다
        ScopedLock<mutex> lock{ _mutex };
        _bConnecting     = SW_FALSE; // 클라이언트의 연결은 하나다 — 다음 `send` 가 다시 건다
        const auto found = _mapPeer.find( handle.packed() );
        if ( found == _mapPeer.end() )
            return; // 열리지 못했다
        const NetAddress address      = found->second->_address;
        const auto       foundAddress = _mapHandleByAddress.find( address );
        if ( foundAddress != _mapHandleByAddress.end() && foundAddress->second == handle )
            _mapHandleByAddress.erase( foundAddress ); // 같은 주소로 다시 열린 연결은 남긴다
        _mapPeer.erase( found );
    }
} // namespace sw
