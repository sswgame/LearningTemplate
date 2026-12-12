#include "pch.h"

#include "Foundation/Network/Transport/UDPNetTransport.h"

#include "Core/Base/Duration.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Network/Transport/PlatformSocketUtil.h"

namespace sw
{
    namespace
    {
        struct UDPNetTransportInternal
        {
            static constexpr int32 kWakePollLimit            = 64;  ///< 한 번 깰 때 비우는 깨우기 데이터그램 상한 — 다른 로컬 프로세스가 쏟아부어도 여기서 묶이지 않는다
            static constexpr uint8 kWakeByte                 = 1;   ///< 깨우기 데이터그램의 한 바이트(값은 보지 않는다)
            static constexpr int64 kPollRoundingMicroseconds = 500; ///< poll 은 밀리초를 받는다 — 반 밀리초를 더해 가장 가까운 밀리초로 반올림한다
        };
    } // namespace

    UDPNetTransport::UDPNetTransport()
        : _localAddress{}
        , _wakeAddress{}
        , _socketHandle{ PlatformSocketUtil::kInvalidSocket }
        , _wakeSocketHandle{ PlatformSocketUtil::kInvalidSocket }
    {
    }

    UDPNetTransport::~UDPNetTransport()
    {
        close();
    }

    bool UDPNetTransport::open( uint16 port, bool bLoopbackOnly, UDPPortSharing sharing, NetAddressFamily family )
    {
        close();
        _socketHandle = PlatformSocketUtil::openUDPSocket( port, bLoopbackOnly, sharing, family );
        if ( _socketHandle == PlatformSocketUtil::kInvalidSocket )
            return false;
        _wakeSocketHandle = PlatformSocketUtil::openUDPSocket( 0, true, UDPPortSharing::Exclusive, NetAddressFamily::Ipv4 ); // 깨우기는 이 기계 안이라 주소군과 상관없다
        if ( _wakeSocketHandle == PlatformSocketUtil::kInvalidSocket )
        {
            SW_LOG_ERROR_ID( "Net.WakeSocketFailed", "UDPNetTransport: cannot open the loopback wake socket - the network thread could not be woken for queued sends" );
            close();
            return false;
        }
        _wakeAddress           = NetAddress::makeLoopback( PlatformSocketUtil::getBoundPort( _wakeSocketHandle ) );
        const uint16 boundPort = PlatformSocketUtil::getBoundPort( _socketHandle );
        _localAddress          = family == NetAddressFamily::Ipv6 ? NetAddress::makeIpv6Loopback( boundPort ) : NetAddress::makeLoopback( boundPort );
        return true;
    }

    void UDPNetTransport::close()
    {
        PlatformSocketUtil::closeSocket( _socketHandle );
        PlatformSocketUtil::closeSocket( _wakeSocketHandle );
        _socketHandle     = PlatformSocketUtil::kInvalidSocket;
        _wakeSocketHandle = PlatformSocketUtil::kInvalidSocket;
    }

    bool UDPNetTransport::isOpen() const
    {
        return _socketHandle != PlatformSocketUtil::kInvalidSocket;
    }

    bool UDPNetTransport::send( const NetAddress& to, const uint8* pData, int32 size )
    {
        const bool bCannotSendPacket = isOpen() == false || size <= 0 || size > kNetMaxPacketSize;
        if ( bCannotSendPacket )
            return false;
        return PlatformSocketUtil::sendTo( _socketHandle, toSocketAddress( to ), pData, size );
    }

    int32 UDPNetTransport::sendBatch( const NetDatagramView* pViews, int32 count )
    {
        if ( isOpen() == false )
            return 0;
        // 보낼 수 없는 크기는 단건 `send` 처럼 손실로 세고 건너뛴다. 나머지를 모아 시스템 호출 한 번으로 보낸다.
        int32 sentCount = 0;
        for ( int32 first = 0; first < count; first += PlatformSocketUtil::kMaxBatch )
        {
            NetDatagramView arrValid[PlatformSocketUtil::kMaxBatch];
            int32           validCount = 0;
            const int32     last       = MathUtil::min<int32>( first + PlatformSocketUtil::kMaxBatch, count );
            for ( int32 index = first; index < last; ++index )
            {
                if ( pViews[index]._size <= 0 || pViews[index]._size > kNetMaxPacketSize )
                    continue;
                arrValid[validCount]     = pViews[index];
                arrValid[validCount]._to = toSocketAddress( pViews[index]._to );
                ++validCount;
            }
            sentCount += PlatformSocketUtil::sendBatch( _socketHandle, arrValid, validCount );
        }
        return sentCount;
    }

    int32 UDPNetTransport::receiveBatch( NetReceivedDatagram* pOut, int32 maxCount )
    {
        if ( isOpen() == false || maxCount <= 0 )
            return 0;
        const int32 batchCount = MathUtil::min<int32>( maxCount, PlatformSocketUtil::kMaxBatch );
        // 한도보다 한 바이트 크게 잡아 너무 큰 데이터그램을 알아본다(단건 `receive` 와 같다). 걸러 내고 남으면 앞으로 모은다.
        // 다시 채우는 `beginWrite` 가 앞 데이터그램을 지운다. 운영체제가 쓰지 않은 칸은 `commitWrite( 0 )`, 버리는 칸은 `secureZero` 다.
        for ( int32 attempt = 0; attempt < 4; ++attempt )
        {
            SocketReceiveEntry arrEntry[PlatformSocketUtil::kMaxBatch];
            for ( int32 index = 0; index < batchCount; ++index )
            {
                arrEntry[index]._pBuffer    = pOut[index]._buffer.beginWrite( static_cast<size_t>( kNetMaxPacketSize ) + 1 );
                arrEntry[index]._bufferSize = kNetMaxPacketSize + 1;
            }
            const int32 receivedCount = PlatformSocketUtil::receiveBatch( _socketHandle, arrEntry, batchCount );
            const int32 writtenCount  = MathUtil::max( receivedCount, 0 );
            for ( int32 index = writtenCount; index < batchCount; ++index )
            {
                pOut[index]._buffer.commitWrite( 0 );
            }
            if ( receivedCount <= 0 )
                break;
            int32 keptCount = 0;
            for ( int32 index = 0; index < receivedCount; ++index )
            {
                const int32 size = arrEntry[index]._size;
                if ( size <= 0 || size > kNetMaxPacketSize )
                {
                    pOut[index]._buffer.secureZero(); // 잘린 데이터그램이 버퍼를 채웠을 수 있다
                    continue;
                }
                if ( keptCount != index )
                    pOut[keptCount]._buffer.swap( pOut[index]._buffer );
                pOut[keptCount]._from = arrEntry[index]._from;
                pOut[keptCount]._buffer.commitWrite( static_cast<size_t>( size ) );
                ++keptCount;
            }
            if ( keptCount > 0 )
                return keptCount;
        }
        return 0;
    }

    bool UDPNetTransport::waitForReceive( Duration timeout )
    {
        if ( isOpen() == false )
            return INetTransport::waitForReceive( timeout );
        const int32  timeoutMilli = static_cast<int32>( ( timeout + Duration::fromMicroseconds( UDPNetTransportInternal::kPollRoundingMicroseconds ) ).toMilliseconds() );
        const uint64 arrSocket[]  = { _socketHandle, _wakeSocketHandle };
        const bool   bReadable    = PlatformSocketUtil::waitReadable( arrSocket, static_cast<int32>( sizeof( arrSocket ) / sizeof( arrSocket[0] ) ), timeoutMilli > 0 ? timeoutMilli : 0 );
        // 깨우기 바이트를 비운다 — 남기면 다음 poll 이 바로 돌아온다.
        uint8      arrByte[sizeof( uint64 )]{};
        NetAddress from{};
        int32      size = 0;
        for ( int32 attempt = 0; attempt < UDPNetTransportInternal::kWakePollLimit; ++attempt )
        {
            if ( PlatformSocketUtil::receiveFrom( _wakeSocketHandle, from, arrByte, static_cast<int32>( sizeof( arrByte ) ), size ) != SocketReceiveResult::Received )
                break;
        }
        return bReadable;
    }

    void UDPNetTransport::wake()
    {
        if ( isOpen() == false )
        {
            INetTransport::wake(); // 닫힌 소켓은 기본 대기에서 잔다(`waitForReceive`)
            return;
        }
        const uint8 byte = UDPNetTransportInternal::kWakeByte;
        (void)PlatformSocketUtil::sendTo( _wakeSocketHandle, _wakeAddress, &byte, static_cast<int32>( sizeof( byte ) ) ); // 실패(버퍼 가득)면 이미 깨울 바이트가 쌓여 있다
    }

    bool UDPNetTransport::receive( NetAddress& outFrom, SecretBuffer& outBuffer )
    {
        if ( isOpen() == false )
            return false;
        // 받는 쪽 버퍼에 바로 받는다(사본 없음). 한도보다 한 바이트 크게 잡아 너무 큰 데이터그램을 알아본다.
        // 오류 · 너무 큰 데이터그램은 건너뛰고 다음 것을 본다. 시도마다 `beginWrite` 가 앞 데이터그램 · 앞 시도가 쓴 바이트를 지운다.
        for ( int32 attempt = 0; attempt < 64; ++attempt )
        {
            uint8* const              pBuffer = outBuffer.beginWrite( static_cast<size_t>( kNetMaxPacketSize ) + 1 );
            int32                     size    = 0;
            const SocketReceiveResult result  = PlatformSocketUtil::receiveFrom( _socketHandle, outFrom, pBuffer, kNetMaxPacketSize + 1, size );
            if ( result == SocketReceiveResult::WouldBlock )
            {
                outBuffer.commitWrite( 0 ); // 운영체제가 쓰지 않았다
                return false;
            }
            const bool bValidPacketReceived = result == SocketReceiveResult::Received && 0 < size && size <= kNetMaxPacketSize;
            if ( bValidPacketReceived )
            {
                outBuffer.commitWrite( static_cast<size_t>( size ) );
                return true;
            }
        }
        outBuffer.secureZero(); // 마지막 시도의 잘린 · 깨진 데이터그램
        return false;
    }
} // namespace sw
