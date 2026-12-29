/**
 * @file NetConnection.h
 * @brief 한 상대와의 신뢰성 계층을 구현합니다.
 * @details 패킷 시퀀스와 확인(ack와 32비트 ack 비트), 채널별 메시지(신뢰 순서, 신뢰 순서 없음, 순서만, 비신뢰), 재전송, RTT와 손실률과 대역폭 통계를 다룬다.
 *          주소, 핸드셰이크, 타임아웃은 `NetEndpoint` 가 맡고, 이 클래스는 "연결된 뒤 패킷 한 개의 본문"만 쓴다(Gaffer 의 "Reliability and Congestion Avoidance over UDP").
 *
 *          패킷마다 그 패킷에 실은 신뢰 메시지 ID를 기억해 두었다가, 패킷이 확인되면 메시지도 확인된 것으로 본다.
 *          확인되지 않은 신뢰 메시지는 재전송 시한(RFC 6298 — SRTT + max(50ms, 4·RTTVAR), 최소 0.1초)이 지나면 다음 패킷에 다시 싣는다.
 *          시한으로 다시 실을 때마다 그 메시지의 시한을 두 배로 늘린다(`kMaxResendBackoffShift` 까지, ENet 의 명령마다 왕복 시한 두 배와 같다) —
 *          회선이 막혔을 때 같은 메시지를 RTT 마다 쏟아 막힘을 키우지 않는다(감사 N-11).
 *          그보다 먼저, 뒤에 보낸 패킷이 `kFastResendGap` 개를 넘게 확인됐는데 확인이 없는 패킷은 잃은 것으로 보고 그 신뢰 메시지를 바로 다시 싣는다.
 *          이것이 빠른 재전송이다. TCP 의 중복 ACK 3개나 NACK 에 해당하며, 순서가 바뀐 패킷은 그 간격 안에서 견딘다.
 *
 *          신뢰 순서 메시지는 `kMaxReliableMessageSize`(64KB)까지 보낼 수 있다.
 *          `kMaxSingleMessageSize`(1KB) 조각으로 나눠 조각마다 신뢰 ID 하나를 쓰므로 재전송, 확인, 창이 모두 조각 단위다.
 *          조각 헤더의 1비트는 "다음 ID가 같은 메시지"라는 표시다. 받는 쪽은 순서대로 모아 마지막 조각에서 한 메시지로 넘긴다(언리얼의 partial bunch).
 *          다른 채널은 조각나지 않으므로 `kMaxSingleMessageSize` 까지만 보낼 수 있다.
 *          상한을 넘으면 오류 로그를 남기고 false 를 반환한다. 창이 가득 찬 것은 오류가 아니므로 로그 없이 false 를 반환한다.
 *          조각은 패킷을 거의 채우므로, 앞 패킷이 순서만과 비신뢰 메시지를 남겼으면 다음 패킷은 그쪽부터 싣는다. 큰 전송이 스냅샷을 굶기지 않게 번갈아 싣는 것이다.
 *
 *          신뢰 순서 없음은 신뢰 순서와 ID, 창, 재전송을 같이 쓴다.
 *          받는 쪽은 받는 대로 넘기고 그 슬롯에 "넘겼다"는 표시만 남긴다. 순서 커서는 그 표시를 지나가고, 늦게 온 중복은 표시가 걸러 낸다.
 *
 *          패킷 끝의 1비트는 "확인을 바로 돌려 달라"는 요청이다.
 *          메시지를 실었거나 확인할 것이 없던(연결 유지) 패킷만 이 비트를 켜고, 확인만 담은 답은 끈다.
 *          그래야 한가할 때 양쪽이 확인에 확인으로 끝없이 주고받지 않고 `NetEndpointDesc::_keepAliveInterval` 마다만 오간다.
 *          RTT와 손실률도 이 비트를 켠 패킷으로만 측정한다.
 *
 *          채널 간 순서(`NetReliableOrder::AfterReliable`). 비신뢰 메시지에 마지막 장벽(`NetReliableOrder::Barrier` 신뢰 메시지)의 끝 ID 를 달아, 받는 쪽이 거기까지의 신뢰 메시지를 모두 넘긴 뒤에 넘긴다.
 *          생성(신뢰)보다 갱신(비신뢰)이 먼저 닿아 버려지는데 패킷은 확인되는 어긋남을 막는다. 장벽이 아닌 뒤 신뢰 메시지를 잃어도 갱신은 늦지 않고, 장벽이 확인됐으면 ID 를 싣지 않는다.
 *
 *          전달 통지(`sendNotifiedMessage`)는 비신뢰 메시지에 값 하나를 달아 보내고, 실린 패킷의 판정을 메시지 단위로 돌려준다(`pollDeliveryNotifications`).
 *          판정은 메시지마다 한 번이다 — 패킷이 확인되면 Delivered, 빠른 재전송이 잃은 것으로 보거나 확인 없이 패킷 창(`kPacketWindow`) 밖으로 밀려나거나
 *          싣지 못하고 줄에서 나이 상한을 넘기면 Lost 다. 잃은 것으로 본 뒤 늦게 온 확인은 판정을 바꾸지 않는다(받는 쪽은 틱 번호로 늦은 메시지를 스스로 거른다).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/KeyedRingBuffer.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/deque.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/NetConnectionState.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class BitReader;
    class BitWriter;

    /** @brief 연결 통계입니다. */
    struct NetConnectionStats
    {
        float32 _rtt{ 0.0f };           ///< 초 단위(평활화한 값, RFC 6298 SRTT).
        float32 _rttVariance{ 0.0f };   ///< 초 단위 RTT 흔들림(평균 절대 편차, RFC 6298 RTTVAR). 재전송 시한이 흔들림만큼 기다린다
        float32 _packetLoss{ 0.0f };    ///< 0~1.
        float32 _sentBandwidth{ 0.0f }; ///< 초당 킬로비트.
        float32 _receivedBandwidth{ 0.0f };
        uint64  _sentPacketCount{ 0 };
        uint64  _receivedPacketCount{ 0 };
        uint64  _ackedPacketCount{ 0 };
        uint64  _resentMessageCount{ 0 };
        uint64  _expiredUnreliableCount{ 0 }; ///< 줄에서 나이 상한을 넘겨 버린 비신뢰 메시지(대역폭이 포화돼 오래 기다린 것).
        int32   _pendingReliableCount{ 0 };   ///< 확인을 기다리는 신뢰 메시지 수(`NetConnection::getPendingReliableCount`). 사본을 만들 때 채운다(`NetEndpoint::tryGetConnectionStats`).
        float32 _sendBytesPerSecond{ 0.0f };  ///< 지금 송신 속도 상한(초당 바이트, `NetSendThrottle`). 사본을 만들 때 채운다(`NetEndpoint::tryGetConnectionStats`).
    };

    /** @brief 비신뢰 메시지와 앞서 넣은 신뢰 메시지 사이의 순서입니다. 보내는 쪽만 알고 와이어에는 ID 만 실립니다. */
    ENUM()
    enum class NetReliableOrder : uint8
    {
        Independent = 0, ///< 닿는 대로 넘긴다
        AfterReliable,   ///< 마지막 장벽까지의 신뢰 메시지를 모두 넘긴 뒤에 넘긴다(`NetChannelType::Unreliable` 만)
        Barrier,         ///< 뒤에 넣는 `AfterReliable` 메시지가 앞지르지 못하는 신뢰 메시지(신뢰 채널만)
    };

    /**
     * @class NetConnection
     * @brief 보낼 메시지를 채널에 쌓고(`sendMessage`), 매 송신마다 `writePacket` 이 시퀀스, 확인, 메시지를 한 패킷에 담습니다.
     *        받은 패킷은 `readPacket` 이 읽어 채널별 수신 큐에 넣고, 게임은 `receiveMessage` 로 꺼냅니다.
     */
    class SW_API NetConnection
    {
    public:
        static constexpr int32    kMaxSingleMessageSize      = 1024;      ///< 조각나지 않는 메시지(순서만, 비신뢰)와 신뢰 순서 조각 하나의 상한. 패킷 하나에 통째로 들어간다.
        static constexpr int32    kMaxReliableMessageSize    = 64 * 1024; ///< 신뢰 순서 메시지 하나의 상한. `kMaxSingleMessageSize` 크기 조각으로 나눠 보내고, 받는 쪽이 모아서 넘긴다.
        static constexpr int32    kMessageSizeBits           = 11;        ///< 0~1024. 메시지 또는 조각 하나의 길이 필드 비트 수.
        static constexpr Duration kDefaultAckRequestInterval = Duration::fromMilliseconds( 250 );
        static constexpr int32    kMaxReliablePerPacket      = 64;  ///< 패킷 하나에 싣는 신뢰 메시지 상한(보낸 패킷 기록이 힙을 쓰지 않게 한다).
        static constexpr int32    kMaxNotifiedPerPacket      = 8;   ///< 패킷 하나에 싣는 전달 통지 메시지 상한(넘는 것은 다음 패킷에 싣는다).
        static constexpr int32    kReliableWindow            = 256; ///< 확인되지 않은 신뢰 메시지의 상한. 넘으면 `sendMessage` 가 거절한다(막힘). 2 의 거듭제곱(`KeyedRingBuffer`).
        static constexpr int32    kReliableBulkWindow        = 128; ///< `NetSendMode::Type::FailOnFull` 보내기가 쓰는 신뢰 창의 몫. 나머지는 닫는 보내기(`CloseOnFull`)의 것이다 — 큰 상태를 나눠 보내는 쪽이 창을 다 채우면 그 뒤의 작은 메시지 하나가 연결을 닫는다
        static constexpr uint32   kPacketWindow              = 256; ///< 보낸 · 받은 패킷을 기억하는 슬롯 수. 2 의 거듭제곱(`KeyedRingBuffer`).
        static constexpr int32    kPacketHeaderBits          = 16 + 16 + 32;
        static constexpr int32    kFastResendGap             = 3;                                 ///< 이만큼 뒤의 패킷이 확인됐는데 확인이 없으면 잃은 것으로 본다.
        static constexpr Duration kResendMargin              = Duration::fromMilliseconds( 50 );  ///< 재전송 시한이 RTT 에 더하는 최소 여유(RFC 6298 의 G — 상대의 보내기 간격을 흡수한다). 흔들림이 크면 4·RTTVAR 가 대신한다.
        static constexpr Duration kMinResendDelay            = Duration::fromMilliseconds( 100 ); ///< 재전송 시한의 하한.
        static constexpr float64  kRttVarianceMultiplier     = 4.0;                               ///< RFC 6298 의 K.
        static constexpr int32    kMaxResendBackoffShift     = 4;                                 ///< 시한 재전송마다 시한을 두 배로 — 이 횟수(16 배)에서 멈춘다. 끝내 확인이 없으면 전송 시한(`hasReliableSendTimedOut`)이 끊는다.
        static constexpr int32    kMaxSpareBuffers           = 64;                                ///< 다시 쓸 메시지 버퍼를 이만큼까지 둔다(조각 하나 크기라 연결 하나에 64KB 안쪽).
        /**
         * @brief 채널 하나의 받은 큐가 게임이 꺼내기를 기다리며 쌓아 둘 수 있는 바이트(메시지마다 `kIncomingMessageOverheadBytes` 를 더해 센다).
         * @details 비신뢰 채널은 넘기면 가장 오래된 메시지부터 버린다. 신뢰 채널은 버리면 흐름이 끊기므로 `hasReceiveOverflowed` 가 참이 되고 엔드포인트가 연결을 끊는다(`NetDisconnectReason::ReceiveOverflow`).
         *          앱이 멈춘(백그라운드) 동안에도 네트워크 스레드는 연결을 지킨다 — 그동안 쌓이는 것이 이 상한이고, 신뢰 메시지까지 넘치면 돌아온 뒤 다시 접속한다(Photon 의 백그라운드 연결 유지와 같다).
         *          스트림의 `StreamLimit::kDefaultMaxPendingReceiveBytes`(4 MiB, 읽기를 멈춘다)와 같은 역할이다. UDP 는 상대를 멈출 수 없어 끊는다.
         *          신뢰 순서 메시지 하나의 상한(64 KB)의 16 배다. 연결 1024 개 × 채널 넷이어도 4 GiB 안쪽이다.
         */
        static constexpr int32 kMaxPendingReceiveBytes       = static_cast<int32>( constant::memory::kBytesPerMegabyte );
        static constexpr int32 kIncomingMessageOverheadBytes = 32; ///< 빈 메시지도 큐 칸과 버퍼 머리를 쓴다. 0 바이트 메시지 홍수도 상한에 걸리게 한다.
        /**
         * @brief 비신뢰 메시지가 보낼 줄에서 기다릴 수 있는 시간의 기본값입니다. 넘으면 싣지 않고 버립니다.
         * @details 대역폭이 오래 포화되면 옛 비신뢰가 쌓였다가 몰려 나간다. 비신뢰는 늦으면 쓸모가 없으므로(위치 · 효과) 버리는 쪽이 맞다.
         *          언리얼은 포화된 연결(`IsNetReady` 거짓)에 비신뢰 번치를 아예 싣지 않는다. 30 Hz 기준 8 틱쯤이다.
         */
        static constexpr Duration kDefaultMaxUnreliableAge = Duration::fromMilliseconds( 250 );

        static_assert( ( 1 << kMessageSizeBits ) > kMaxSingleMessageSize, "the length field must hold one whole fragment" );
        static_assert( kMaxReliableMessageSize % kMaxSingleMessageSize == 0 && kMaxReliableMessageSize / kMaxSingleMessageSize < kReliableWindow,
                       "a whole reliable message must fit in the reliable window" );
        static_assert( kMaxReliableMessageSize / kMaxSingleMessageSize <= kReliableBulkWindow, "a whole reliable message must fit in the bulk share of the reliable window" );

        NetConnection();

        void reset();
        /**
         * @brief 메시지를 채널에 넣습니다. 채널 상한(`getMaxMessageSize`)을 넘으면 오류 로그와 함께 false 를 반환하고,
         *        신뢰 창이 메시지 전체(조각 모두)를 받을 수 없으면 로그 없이 false 를 반환합니다. 둘 다 아무것도 넣지 않으므로 반쪽 메시지가 생기지 않습니다.
         */
        [[nodiscard]] bool sendMessage( NetChannelType channel, const uint8* pData, int32 size, NetReliableOrder order = NetReliableOrder::Independent );
        /** @brief @p size 바이트 신뢰 메시지(조각 모두)를 지금 신뢰 창이 받을 수 없으면 true 입니다. */
        bool isReliableWindowFull( int32 size ) const;
        /** @brief 같되 나눠 보내는 쪽의 몫(`kReliableBulkWindow`)을 봅니다. */
        bool isReliableBulkWindowFull( int32 size ) const;
        /**
         * @brief 비신뢰 메시지를 전달 통지 @p tag 를 달아 넣습니다. 판정은 `pollDeliveryNotifications` 가 메시지마다 한 번 돌려줍니다.
         * @details 메시지는 1 바이트 이상(첫 바이트가 종류)이고 `kMaxSingleMessageSize` 이하여야 합니다. 어기면 오류 로그와 함께 false 이고 통지도 나지 않습니다.
         */
        [[nodiscard]] bool sendNotifiedMessage( const uint8* pData, int32 size, uint32 tag, NetReliableOrder order = NetReliableOrder::Independent );
        /** @brief 판정이 난 전달 통지를 @p inoutListNotification 뒤에 옮깁니다. 연결 ID 는 -1 로 둡니다(엔드포인트가 채운다). */
        void pollDeliveryNotifications( vector<NetDeliveryNotification>& inoutListNotification );
        /** @brief 채널 하나의 메시지 상한입니다. 신뢰 순서는 `kMaxReliableMessageSize`, 나머지는 `kMaxSingleMessageSize` 입니다. */
        static int32 getMaxMessageSize( NetChannelType channel );
        /**
         * @brief @p size 가 채널 상한을 넘으면 오류를 남기고 true 입니다. 부른 쪽의 실수(키트 예산 · 상한 상수)라 조용히 버리면 받는 쪽은 영영 모른다.
         * @details 엔드포인트는 잠금을 잡기 전에 이것을 부른다(잠금 안에서 남기면 잎 잠금 규칙에 어긋난다). @p channel 은 `Count` 가 아니어야 한다.
         */
        [[nodiscard]] static bool reportOversizeMessage( NetChannelType channel, int32 size );
        /**
         * @brief @p outBuffer 를 비운 뒤 받은 메시지 하나를 꺼내 담습니다(`receiveMessageAppend`). 없으면 false 이고 @p outBuffer 는 비어 있습니다.
         * @details 연결 안의 사본은 지운다. 테스트 · 진단이 쓰고, 키트는 `NetInbound`(`receiveMessageAppend`)로 받는다.
         */
        [[nodiscard]] bool receiveMessage( NetChannelType channel, SecretBuffer& outBuffer );
        /** @brief 받은 메시지 하나를 꺼내 @p inoutBytes 뒤에 덧붙입니다. 여러 메시지를 아레나 하나에 모을 때 중간 버퍼 복사가 없습니다. 없으면 false 이고 그대로 둡니다. */
        [[nodiscard]] bool receiveMessageAppend( NetChannelType channel, SecretBuffer& inoutBytes );

        /**
         * @brief 패킷 본문을 씁니다. 헤더(시퀀스, ack, ack 비트), 들어가는 만큼의 메시지, 확인 요청 비트 순서입니다.
         * @param ackRequestInterval 확인만 담은 답이라도 마지막 확인 요청에서 이 간격이 지났으면 확인을 요청합니다.
         *                           양쪽의 연결 유지 시각이 맞물려 한쪽이 늘 답만 보내게 되어도 그쪽 RTT 를 측정하기 위해서입니다(`NetEndpointDesc::_keepAliveInterval`).
         */
        void writePacket( MonotonicNanoseconds time, BitWriter& writer, int32 maxBytes, Duration ackRequestInterval = kDefaultAckRequestInterval,
                          Duration maxUnreliableAge = kDefaultMaxUnreliableAge );
        /** @brief 패킷 본문을 읽습니다. 깨졌거나 오래된 중복이면 false 를 반환합니다. */
        [[nodiscard]] bool readPacket( MonotonicNanoseconds time, BitReader& reader );
        /** @brief 보낼 것이 있는지 반환합니다. 새 메시지, 재전송 시각이 된 신뢰 메시지, 확인해 줄 패킷이 해당합니다. */
        bool hasDataToSend( MonotonicNanoseconds time ) const;
        /** @brief 받은 패킷을 확인해 줘야 하는지 반환합니다. 대역폭 토큰을 다 쓴 엔드포인트가 메시지 없이 확인만 보낼지 정할 때 씁니다. */
        bool isAckPending() const { return _bAckPending != SW_FALSE; }
        /** @brief 어느 신뢰 채널의 받은 큐가 `kMaxPendingReceiveBytes` 를 넘었다(넘친 메시지는 버렸다). 참이면 엔드포인트가 끊는다. `reset` 이 지운다. */
        bool hasReceiveOverflowed() const { return _bReceiveOverflowed != SW_FALSE; }
        /**
         * @brief 가장 오래된 미확인 신뢰 메시지를 처음 보낸 지 @p timeout 이 지났으면 true 입니다. 참이면 엔드포인트가 끊는다.
         * @details 수신 타임아웃은 상대가 아무것이나 보내면 걸리지 않는다 — 신뢰 메시지만 확인하지 않는 상대 · 그 메시지만 버리는 회선은 이 시한이 닫는다.
         *          보낼 줄에서 기다린 시간(대역폭)은 세지 않는다.
         */
        [[nodiscard]] bool hasReliableSendTimedOut( MonotonicNanoseconds time, Duration timeout ) const;
        /** @brief 이쪽이 @p stalled 동안 멈춰 있었다(디버거) — 보낸 신뢰 메시지의 시한 시계를 그만큼 민다. */
        void shiftReliableSendClock( Duration stalled );

        const NetConnectionStats& getStats() const { return _stats; }
        int32                     getPendingReliableCount() const;
        /** @brief 보낼 줄에서 기다리는 비신뢰 메시지 수입니다. 0 보다 크면 앞 패킷이 다 싣지 못했다(대역폭 포화). */
        int32 getQueuedUnreliableCount() const { return static_cast<int32>( _listOutgoingUnreliable.size() ); }
        /**
         * @brief 트레이스 흐름 id 를 만들 연결 신원(양쪽 솔트의 XOR 토큰, 이쪽 역할)을 줍니다. `NetEndpoint` 가 연결이 맺어질 때 부릅니다. `reset` 이 지웁니다.
         * @details 신원이 있는 동안 모든 채널의 메시지가 흐름을 남긴다(`NetFlowLog` — 타임라인이 기록할 때만). 채널마다 양쪽이 같게 아는 번호가 다르다(`recordFlow`).
         *          비신뢰 · 순서만 · 신뢰 순서 없음은 보낸 곳 · 받은 곳을 선(패킷을 쓸 때 · 읽을 때)에서 찍고, 신뢰 순서는 넣을 때 · 꺼낼 때 찍는다.
         */
        void setFlowIdentity( uint64 connectionToken, NetPeerRole localRole );

    private:
        struct SentPacket
        {
            static constexpr RingSlotReset kSlotReset = RingSlotReset::Assign;

            uint16               _arrReliableID[kMaxReliablePerPacket]{};
            uint32               _arrNotifiedTag[kMaxNotifiedPerPacket]{};  ///< 이 패킷에 실은 전달 통지 메시지의 값.
            uint8                _arrNotifiedType[kMaxNotifiedPerPacket]{}; ///< 그 메시지의 종류(첫 바이트).
            MonotonicNanoseconds _time{};
            int32                _byteCount{ 0 };
            int32                _reliableCount{ 0 };
            int32                _notifiedCount{ 0 };
            uint8                _bAcked{ SW_FALSE };
            uint8                _bAckRequested{ SW_FALSE };          ///< 상대가 바로 확인한다. RTT와 손실률의 표본이 된다.
            uint8                _bLossDetected{ SW_FALSE };          ///< 빠른 재전송이 이미 잃은 것으로 판단했다.
            uint8                _bNotificationCompleted{ SW_FALSE }; ///< 실은 전달 통지의 판정을 냈다(한 번만 낸다).
        };

        struct ReceivedPacket
        {
            static constexpr RingSlotReset kSlotReset = RingSlotReset::Assign;

            MonotonicNanoseconds _time{};
            int32                _byteCount{ 0 };
        };

        /** @brief 보낸 신뢰 메시지 하나입니다. 큰 메시지면 그 조각 하나입니다. */
        struct OutgoingReliable
        {
            static constexpr RingSlotReset kSlotReset = RingSlotReset::ReuseBuffer;

            SecretBuffer         _buffer{};
            MonotonicNanoseconds _lastSentTime{ MonotonicNanoseconds::min() }; ///< min() 이면 아직 보내지 않았다
            MonotonicNanoseconds _firstSentTime{};                             ///< 처음 보낸 시각(전송 시한). `_lastSentTime` 이 min() 이 아닐 때만 뜻이 있다
            uint8                _bResendNow{ SW_FALSE };                      ///< 실린 패킷을 잃었다. 재전송 간격을 기다리지 않는다.
            uint8                _backoffShift{ 0 };                           ///< 시한으로 다시 실은 횟수(`kMaxResendBackoffShift` 까지) — 시한은 기본 시한 × 2^이 값이다. 빠른 재전송은 늘리지 않는다
            uint8                _bMore{ SW_FALSE };                           ///< 다음 ID가 같은 메시지의 이어지는 조각이다(신뢰 순서만).
            NetChannelType       _channel{ NetChannelType::ReliableOrdered };  ///< 신뢰 순서와 신뢰 순서 없음이 ID와 창을 하나로 공유한다.

            /** @brief 모든 필드를 기본값으로 되돌리되 버퍼 용량은 남깁니다(`KeyedRingBuffer` 가 슬롯을 다시 쓸 때 부른다). */
            void resetForReuse()
            {
                SecretBuffer keptBuffer = std::move( _buffer );
                keptBuffer.secureZero();
                *this   = OutgoingReliable{};
                _buffer = std::move( keptBuffer );
            }
        };

        /** @brief 받은 신뢰 메시지 하나(조각 하나)입니다. 순서가 오면 `deliverReliable` 이 넘기거나 모읍니다. */
        struct IncomingReliable
        {
            static constexpr RingSlotReset kSlotReset = RingSlotReset::ReuseBuffer;

            SecretBuffer _buffer{};
            uint8        _bMore{ SW_FALSE };
            uint8        _bDelivered{ SW_FALSE }; ///< 신뢰 순서 없음에서 받을 때 이미 넘겼다는 표시(순서 커서는 지나가기만 한다).

            /** @brief 모든 필드를 기본값으로 되돌리되 버퍼 용량은 남깁니다(`KeyedRingBuffer` 가 슬롯을 다시 쓸 때 부른다). */
            void resetForReuse()
            {
                SecretBuffer keptBuffer = std::move( _buffer );
                keptBuffer.secureZero();
                *this   = IncomingReliable{};
                _buffer = std::move( keptBuffer );
            }
        };

        /** @brief 채널 하나의 받은 메시지 큐입니다. 넣고 꺼낼 때 `pushIncoming` · `popIncoming` 이 바이트를 함께 센다. */
        struct IncomingQueue
        {
            deque<SecretBuffer> _listMessage{};
            int32               _byteCount{ 0 }; ///< 쌓인 메시지 바이트 + 메시지마다 `kIncomingMessageOverheadBytes`
        };

        /** @brief 순서만 채널의 흐름 하나(메시지 첫 바이트가 종류)에서 마지막으로 보낸 · 넘긴 메시지 번호입니다. 번호는 흐름마다 따로 센다. */
        struct SequencedStream
        {
            uint16 _lastID{ 0 };
            uint8  _type{ 0 };
        };

        struct ParsedMessage
        {
            SecretBuffer     _buffer{};
            optional<uint16> _afterReliableID{}; ///< 이 신뢰 ID 앞까지 넘긴 뒤에 넘긴다(비신뢰만)
            uint16           _id{ 0 };
            NetChannelType   _channel{ NetChannelType::Unreliable };
            uint8            _bMore{ SW_FALSE }; ///< 신뢰 순서에서 다음 ID가 같은 메시지다.
        };

        /** @brief 앞선 신뢰 메시지를 기다리는 받은 비신뢰 메시지입니다. */
        struct HeldUnreliable
        {
            SecretBuffer _buffer{};
            uint16       _afterReliableID{ 0 };
        };

        /** @brief 보낼 줄의 비신뢰 메시지 하나입니다. */
        struct QueuedUnreliable
        {
            SecretBuffer         _buffer{};
            MonotonicNanoseconds _queuedTime{ MonotonicNanoseconds::min() }; ///< 처음 `writePacket` 을 만난 시각. min() 이면 아직 만나지 않았다(나이를 세지 않는다)
            optional<uint16>     _afterReliableID{};                         ///< `NetReliableOrder::AfterReliable` — 넣을 때의 다음 신뢰 ID
            uint32               _notificationTag{ 0 };                      ///< `_bNotified` 일 때 판정과 함께 돌려줄 값.
            uint8                _bNotified{ SW_FALSE };
        };

        /** @brief `writePacket` 이 쓰는 중인 패킷 본문입니다. 채널마다 싣는 함수가 같은 예산과 메시지 수를 나눠 씁니다. */
        struct PacketBody
        {
            BitWriter*           _pWriter{ nullptr };
            SentPacket*          _pSent{ nullptr };
            MonotonicNanoseconds _time{};
            Duration             _resendDelay{};
            int32                _budgetBits{ 0 };
            int32                _usedBits{ 0 };
            int32                _written{ 0 };
            uint16               _sequence{ 0 }; ///< 이 패킷의 번호 — 비신뢰 · 순서만 메시지의 흐름 id 가 (번호, 패킷 안 자리)다

            /** @brief 메시지 하나를 "더 있다" 1비트와 함께 씁니다. 예산이나 메시지 수 상한을 넘으면 쓰지 않고 false 를 반환합니다. */
            [[nodiscard]] bool tryWriteMessage( NetChannelType channel, uint16 messageID, const SecretBuffer& buffer, bool bMore, optional<uint16> afterReliableID = {} );
        };

        /** @brief 비신뢰 줄의 나이를 셉니다. 처음 만난 메시지는 지금으로 적고, @p maxAge 를 넘게 기다린 것은 버립니다. 상한 없는 값은 없다(엔드포인트가 0 이하를 거절한다). */
        void expireQueuedUnreliable( MonotonicNanoseconds time, Duration maxAge );
        /** @brief 처음 보내거나 재전송 시각이 된 신뢰 메시지(조각)를 오래된 것부터 싣습니다. */
        void writeReliableMessages( PacketBody& body );
        /** @brief 순서만 메시지를 종류마다 가장 새 것 하나씩 싣습니다. 못 실은 것은 다음 패킷으로 남깁니다. */
        void writeSequencedMessages( PacketBody& body );
        /** @brief 순서만 채널 흐름 목록에서 @p type 의 흐름을 찾고, 없으면 번호 0 으로 더합니다. */
        static SequencedStream& getOrCreateSequencedStream( vector<SequencedStream>& listStream, uint8 type );
        /** @brief 비신뢰 메시지를 들어가는 만큼 싣습니다. 못 실은 것은 다음 패킷으로 남깁니다. */
        void writeUnreliableMessages( PacketBody& body );

        /** @brief 패킷의 메시지를 모두 읽어 `_listParsedScratch` 에 둡니다. 깨졌으면 false 이고, 그때는 아무것도 적용하지 않습니다. */
        [[nodiscard]] bool parseMessages( BitReader& reader );
        /**
         * @brief 읽은 메시지 하나를 채널 규칙대로 받은 큐나 신뢰 슬롯에 넣습니다(중복 · 창 밖 · 늦은 순서만은 버린다).
         * @param sequence 그 메시지를 실은 패킷 번호, @p position 패킷 안의 자리(0 부터) — 비신뢰 · 순서만 메시지의 흐름 id 다
         */
        void dispatchParsedMessage( ParsedMessage& message, uint16 sequence, uint32 position );
        /**
         * @brief 메시지 하나의 흐름 사건을 남깁니다(`NetFlowLog`). 흐름 신원(`setFlowIdentity`)이 없으면 아무것도 하지 않습니다.
         * @param wireIndex 양쪽이 같게 아는 메시지 번호 — 신뢰 순서는 넣은 · 꺼낸 순번, 신뢰 순서 없음은 신뢰 ID, 비신뢰 · 순서만은 (패킷 번호 << 8 | 자리)
         */
        void recordFlow( NetChannelType channel, uint64 wireIndex, const uint8* pData, size_t size, NetFlowDirection direction ) const;

        /** @brief 기다리던 신뢰 메시지를 모두 넘긴 비신뢰 메시지를 온 순서대로 받은 큐에 넣습니다. */
        void releaseHeldUnreliable();
        /** @brief 다시 쓸 메시지 버퍼 하나를 꺼냅니다. 없으면 빈 버퍼입니다(처음 쓸 때 할당한다). */
        SecretBuffer allocateBuffer();
        /** @brief 다 쓴 메시지 버퍼를 지워 다시 쓸 줄에 넣습니다. 용량이 없거나 조각 하나보다 크거나(모은 큰 메시지) 줄이 차면 지우고 놓습니다. @p buffer 는 빈다. */
        void freeBuffer( SecretBuffer& buffer );

        /** @brief 패킷 @p sent 에 실은 전달 통지를 @p result 로 판정합니다. 이미 판정했으면 아무것도 하지 않습니다. */
        void     completeNotifications( SentPacket& sent, NetDeliveryResult result );
        void     processAcks( MonotonicNanoseconds time, uint16 ack, uint32 ackBits );
        void     detectLostPackets( uint16 ack );
        bool     isReliableDue( const OutgoingReliable& message, MonotonicNanoseconds time, Duration resendDelay ) const;
        void     updateStats( MonotonicNanoseconds time );
        uint32   computeAckBits( uint16 ack ) const;
        Duration computeResendDelay() const;
        /** @brief 신뢰 메시지를 보낼 큐에 넣습니다(신뢰 순서는 조각으로 나눠 넣습니다). 창이 조각 모두를 받을 수 없으면 아무것도 넣지 않고 false 를 반환합니다. */
        bool queueReliable( NetChannelType channel, const uint8* pData, int32 size );
        /** @brief 순서가 온 신뢰 조각 하나를 넘기거나(조각이 하나뿐인 경우) 모읍니다(마지막 조각에서 한 메시지로 넘깁니다). */
        void deliverReliable( IncomingReliable& incoming );
        /** @brief 받은 메시지를 채널 큐에 넣습니다. 큐가 `kMaxPendingReceiveBytes` 를 넘게 되면 비신뢰는 오래된 것을 버리고, 신뢰는 넣지 않고 `_bReceiveOverflowed` 를 세운다. @p buffer 는 빈다. */
        void pushIncoming( NetChannelType channel, SecretBuffer& buffer );
        /** @brief 채널 큐의 맨 앞 메시지를 빼고 바이트 수를 줄입니다. 큐가 비어 있지 않아야 한다. */
        void popIncoming( IncomingQueue& queue );

    private:
        KeyedRingBuffer<SentPacket, NetSequence, kPacketWindow>                                _sentPackets;
        KeyedRingBuffer<ReceivedPacket, NetSequence, kPacketWindow>                            _receivedPackets;
        KeyedRingBuffer<OutgoingReliable, NetSequence, static_cast<uint32>( kReliableWindow )> _outgoingReliable;
        KeyedRingBuffer<IncomingReliable, NetSequence, static_cast<uint32>( kReliableWindow )> _incomingReliable;
        EnumArray<NetChannelType, IncomingQueue>                                               _arrIncoming;
        vector<SecretBuffer>                                                                   _listOutgoingSequenced; ///< 종류(첫 바이트)마다 가장 새 메시지 하나. 쌓인 순서대로 보관한다.
        deque<QueuedUnreliable>                                                                _listOutgoingUnreliable;
        vector<HeldUnreliable>                                                                 _listHeldUnreliable;       ///< 앞선 신뢰 메시지를 기다리는 받은 비신뢰(온 순서)
        vector<ParsedMessage>                                                                  _listParsedScratch;        ///< 받은 패킷을 먼저 다 읽어 두는 스크래치 버퍼(용량을 다시 쓴다).
        vector<SequencedStream>                                                                _listSequencedReceive;     ///< 순서만 채널에서 종류마다 마지막으로 넘긴 번호.
        vector<SequencedStream>                                                                _listSequencedSend;        ///< 순서만 채널에서 종류마다 마지막으로 보낸 번호 — 연결 공용 번호면 한 종류가 쉬는 동안 다른 종류가 반 바퀴(32768) 넘게 나가 다시 나온 그 종류가 "옛 메시지" 로 버려진다(감사 N-2, 언리얼 · ENet 의 채널별 번호)
        SecretBuffer                                                                           _listReliableAssembly;     ///< 모으는 중인 신뢰 순서 메시지(앞 조각들). 마지막 조각이 오면 넘긴다.
        vector<SecretBuffer>                                                                   _listSpareBuffer;          ///< 다 쓴 메시지 버퍼(지운 용량만). 받기 · 비신뢰 보내기가 메시지마다 할당하지 않게 한다.
        vector<NetDeliveryNotification>                                                        _listDeliveryNotification; ///< 판정이 나서 `pollDeliveryNotifications` 를 기다리는 전달 통지.
        NetConnectionStats                                                                     _stats;
        MonotonicNanoseconds                                                                   _lastStatsTime;
        MonotonicNanoseconds                                                                   _lastAckRequestTime;   ///< 확인을 요청한 패킷을 마지막으로 보낸 시각. min() 이면 아직 없다.
        uint64                                                                                 _orderedSentCount;     ///< 신뢰 순서 채널에 넣은 메시지 수
        uint64                                                                                 _orderedReceivedCount; ///< 신뢰 순서 채널에서 꺼낸 메시지 수
        uint64                                                                                 _flowToken;            ///< 흐름 id 의 연결 토큰(`setFlowIdentity`)
        int32                                                                                  _heldByteCount;        ///< `_listHeldUnreliable` 의 바이트(메시지마다 `kIncomingMessageOverheadBytes` 를 더한다)
        uint8                                                                                  _bFlowIdentity;        ///< 흐름 신원이 있다 — 없으면 흐름을 남기지 않는다
        NetPeerRole                                                                            _flowLocalRole;        ///< 이쪽 역할(흐름 id 의 보낸 쪽을 가른다)
        uint16                                                                                 _nextPacketSequence;
        uint16                                                                                 _nextReliableSendID;
        uint16                                                                                 _oldestUnackedReliableID;
        uint16                                                                                 _nextReliableReceiveID;
        uint16                                                                                 _heldReleaseReliableID; ///< 붙든 비신뢰를 마지막으로 본 때의 받기 커서. 커서가 그대로면 넘길 것이 없다(`releaseHeldUnreliable`)
        optional<uint16>                                                                       _barrierEndID;          ///< 확인을 기다리는 마지막 장벽 바로 다음 신뢰 ID. 확인되면 비운다(오래 남으면 16비트 번호가 한 바퀴 돈다)
        uint8                                                                                  _bAckPending;           ///< 받은 패킷이 있어 확인을 돌려줘야 한다.
        uint8                                                                                  _bDiscardingAssembly;   ///< 모으던 메시지가 상한을 넘었다(상대의 규약 위반). 마지막 조각까지 버린다.
        uint8                                                                                  _bUnreliableFirst;      ///< 다음 패킷은 순서만과 비신뢰 메시지부터 싣는다(앞 패킷의 조각이 그쪽을 남겼다).
        uint8                                                                                  _bReceiveOverflowed;    ///< 받은 큐가 상한을 넘었다(`hasReceiveOverflowed`).
    };
} // namespace sw
