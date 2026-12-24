/**
 * @file NetProtocol.h
 * @brief 와이어 형식의 판 · 프로토콜 ID · 패킷 크기 한도와, 값이 와이어 형식인 채널 종류 · 감기는 시퀀스 비교 · 메시지 종류 영역을 정의합니다.
 * @details 이 파일의 값을 바꾸는 커밋은 `NetWireVersion::kCore` 를 올린다. 와이어 값을 한 파일에 둬서 그 규칙을 한 곳에서 본다. Base · Hash 만 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Hash/Hash.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

#include <initializer_list>

namespace sw
{
    /** @brief 한 UDP 패킷의 최대 바이트입니다. IPv4와 IPv6의 MTU 안에 들어가 IP 조각화가 일어나지 않게 합니다. */
    constexpr int32 kNetMaxPacketSize = 1200;

    /**
     * @struct NetWireVersion
     * @brief 와이어 형식의 버전입니다. 계층마다 하나씩 있으며, Core(핸드셰이크, 패킷, 채널, 메시지 헤더)는 `kCore`, 키트는 메시지 표의 해시(`NetMessageTable::computeWireVersion`), 게임은 자기 값을 씁니다.
     * @details 형식(필드, 의미, 종류 바이트)을 바꾸는 커밋은 그 계층의 버전을 올린다. 버전이 다른 빌드끼리는 핸드셰이크에서 `VersionMismatch` 로 갈리며,
     *          옛 형식을 읽는 경로는 두지 않는다. 게임과 키트 버전은 `combine` 으로 묶어 `NetEndpointDesc::_wireVersion` 에 둔다(Core 버전은 자동으로 섞인다).
     */
    struct NetWireVersion
    {
        static constexpr uint32 kCore = 2;

        /** @brief 계층별 버전을 `Hasher` 로 접은 값의 아래 32 비트입니다. 순서도 결과에 반영됩니다. */
        static constexpr uint32 combine( std::initializer_list<uint32> listVersion )
        {
            Hasher hasher;
            for ( const uint32 version : listVersion )
            {
                hasher.add( version );
            }
            return static_cast<uint32>( hasher.finish() );
        }
    };

    /** @brief 프로토콜 ID에 섞는 기능입니다. 한쪽만 켜면 프로토콜 ID가 달라 `SecurityMismatch` 로 거절되므로, 평문으로 내려가는 경로가 없습니다. */
    struct NetProtocolFeature
    {
        static constexpr uint32 kEncrypted  = 1u << 0;                  ///< X25519와 패킷 AEAD(`NetSecurityMode::Encrypted`).
        static constexpr uint32 kTokenBound = 1u << 1;                  ///< 세션 토큰 결속(서버 인증기, 클라이언트 자격).
        static constexpr uint32 kAllMask    = kEncrypted | kTokenBound; ///< 거절 이유를 가릴 때 확인하는 범위.
    };

    /**
     * @struct NetProtocol
     * @brief 프로토콜 ID입니다. 게임 ID와 와이어 버전(Core 버전, 게임과 키트 버전)을 섞은 값이며, 패킷 헤더와 체크섬에 들어가 다른 버전이나 다른 게임의 패킷을 걸러 냅니다.
     */
    struct NetProtocol
    {
        static constexpr uint32 kDefaultGameID = 0x53574E31u;
        /** @brief 연결 요청과 거절 패킷의 헤더 값입니다. 버전이 달라도 읽혀야 하므로 프로토콜 ID 대신 이 고정 값으로 싸며, 두 패킷의 배치는 버전과 함께 바꾸지 않습니다. */
        static constexpr uint32 kHandshakeID = 0x5357484Bu;

        /** @brief 프로토콜 ID를 만듭니다. @p featureMask 는 `NetProtocolFeature` 이며, 양쪽이 같아야 연결됩니다(협상하지 않습니다). */
        static constexpr uint32 makeProtocolID( uint32 gameID, uint32 wireVersion, uint32 featureMask = 0 )
        {
            const uint32 protocolID = NetWireVersion::combine( { gameID, NetWireVersion::kCore, wireVersion, featureMask } );
            return protocolID != kHandshakeID ? protocolID : protocolID ^ 1u;
        }
    };
} // namespace sw

namespace sw
{
    /** @brief 채널 종류입니다. 메시지마다 고르며, 값은 와이어 형식이므로 바꾸면 `NetWireVersion::kCore` 를 올려야 합니다. */
    ENUM()
    enum class NetChannelKind : uint8
    {
        ReliableOrdered = 0, ///< 반드시 도착하고, 보낸 순서대로 처리한다(채팅, 거래, 턴 행동, 생성과 파괴 스냅샷). 64KB까지 보낼 수 있다(조각으로 나눈다).
        ReliableUnordered,   ///< 반드시 도착하고, 받는 대로 처리한다. 앞 신뢰 메시지를 잃어도 기다리지 않는다(번호로 스스로 순서를 맞추는 파괴 사건 등). 1KB까지이며 조각나지 않는다.
        UnreliableSequenced, ///< 잃어도 되지만 옛 메시지는 버린다(위치 스냅샷, 입력). 메시지 첫 바이트(종류)마다 따로 처리하므로 다른 종류끼리는 서로 지우지 않는다.
        Unreliable,          ///< 잃어도 되고 순서도 상관없다(소리, 이펙트).
        Count
    };

    /** @brief 반드시 도착하는 채널(순서 · 무순서 신뢰)이면 true 입니다. */
    constexpr bool isReliable( NetChannelKind channel )
    {
        return channel == NetChannelKind::ReliableOrdered || channel == NetChannelKind::ReliableUnordered;
    }

    /** @brief 메시지가 이쪽에서 나갔는지 들어왔는지입니다(`NetFlowLog` 의 흐름 사건). */
    ENUM()
    enum class NetFlowDirection : uint8
    {
        Send = 0, ///< 보낸 곳(트레이스 흐름 `s`)
        Receive   ///< 받은 곳(트레이스 흐름 `f`)
    };
} // namespace sw

namespace sw
{
    /**
     * @struct NetSequence
     * @brief 16비트 시퀀스를 비교합니다. 65535 다음에 0으로 감겨도 "더 새 것"을 맞게 고릅니다(반 바퀴 안의 차이를 앞으로 봅니다).
     * @details `KeyedRingBuffer` 의 감기는 키 정책이기도 하다(`Key` · `kWraps`).
     */
    struct NetSequence
    {
        using Key                         = uint16;
        static constexpr bool  kWraps     = true;
        static constexpr int32 kRange     = 65536;      ///< 한 바퀴(16 비트 값의 수)
        static constexpr int32 kHalfRange = kRange / 2; ///< 이보다 작은 차이를 앞으로 본다

        static constexpr bool isGreater( uint16 lhs, uint16 rhs )
        {
            return ( lhs > rhs && lhs - rhs <= kHalfRange ) || ( lhs < rhs && rhs - lhs > kHalfRange );
        }
        static constexpr bool isLess( uint16 lhs, uint16 rhs ) { return isGreater( rhs, lhs ); }
        /** @brief @p lhs - @p rhs 를 감김을 고려한 부호 있는 차이로 반환합니다. */
        static constexpr int32 computeDifference( uint16 lhs, uint16 rhs )
        {
            const int32 difference = static_cast<int32>( lhs ) - static_cast<int32>( rhs );
            if ( difference > kHalfRange )
                return difference - kRange;
            if ( difference < -kHalfRange )
                return difference + kRange;
            return difference;
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 메시지 첫 바이트(종류)의 영역입니다. 네트워크 키트끼리, 그리고 게임 메시지와 섞이지 않게 나눕니다. 한 게임이 키트 둘을 함께 써도 됩니다.
     *        키트의 `handleMessage` 는 자기 영역의 메시지만 처리하고 나머지는 false 를 반환합니다.
     */
    struct SW_API NetMessageRange
    {
        static constexpr uint8  kSize           = 0x10;                      ///< 영역 하나의 메시지 수.
        static constexpr uint8  kEngine         = 0x00;                      ///< 엔진의 게임 세션(`NetSessionSubsystem`)이 쓰는 0x00..0x0F. 종류는 Engine 의 `NetSessionMessage` 에 있다.
        static constexpr uint8  kFramework      = 0x10;                      ///< 프레임워크(네트워크 키트)가 쓰는 0x10..0x9F(9 영역). 키트별 영역은 GameFramework 의 `NetKitMessageRange` 에 있다.
        static constexpr uint8  kParty          = 0xA0;                      ///< 게임 프레임워크 바탕의 협동 파티(`PartyNetMessage`)
        static constexpr uint8  kRuntime        = 0xB0;                      ///< 키트가 아닌 게임 프레임워크 바탕(`Game/Framework/Runtime`)이 쓰는 0xB0..0xBF — 하위 레벨 미니게임의 복제
        static constexpr uint8  kSeatSession    = 0xC0;                      ///< 게임 프레임워크 바탕의 자리 기반 여러 사람 플레이(`SeatSessionMessage.h`)
        static constexpr uint8  kGame           = 0xD0;                      ///< 게임이 쓰는 메시지 0xD0..0xFF(3 영역)
        static constexpr uint32 kGameRangeCount = ( 0x100 - kGame ) / kSize; ///< 게임 영역의 칸 수
        /** @brief 게임 영역의 @p Slot 번째 영역입니다. 없는 칸은 컴파일이 멈춥니다(`uint8` 로 자르면 엔진 영역 0x00 이 된다). */
        template <uint32 Slot>
        static constexpr uint8 getGameRange()
        {
            static_assert( Slot < kGameRangeCount, "game message ranges end at 0xFF" );
            return static_cast<uint8>( kGame + Slot * kSize );
        }
        /**
         * @brief 라우터(`NetMessageRouter`)가 쓰는 종류 하나(엔진 영역의 마지막 0x0F) — 처리기는 맡지 못한다.
         * @details 영역마다 쓰는 메시지 표의 와이어 판(`INetMessageHandler::getWireVersion`)을 상대와 맞춰 보는 알림이다. 몸: 수(varuint) · (영역 8 비트, 판 32 비트) 들.
         */
        static constexpr uint8 kRouterWireVersionKind = kEngine + kSize - 1;
        /** @brief 라우터가 쓰는 또 한 종류(엔진 영역 0x0D, 서버 → 클라이언트) — 서버의 월드 세대 알림이다(`NetMessageRouter::openWorld`). 몸: 세대 8 비트 · 씬 번호(varuint). 처리기는 맡지 못한다. */
        static constexpr uint8 kRouterWorldKind = kEngine + kSize - 3;

        /** @brief 라우터가 쓰는 또 한 종류(엔진 영역 0x0C, 양방향) — 보류한 메시지를 끝내 전하지 못했다고 보낸 쪽에 알린다. 몸: 종류 8 비트 · 까닭 2 비트 · 보류 열쇠(varuint). */
        static constexpr uint8 kRouterDeliveryFailedKind = kEngine + kSize - 4;

        /** @brief 라우터가 쓰는 또 한 종류(엔진 영역 0x0B, 서버 → 클라이언트, 비신뢰) — 월드의 서버 시계 알림이다(`NetMessageRouter::advanceWorldClock`). 몸: 세대 8 비트 · 서버 틱(varuint). */
        static constexpr uint8 kRouterClockKind = kEngine + kSize - 5;

        /** @brief 라우터가 쓰는 또 한 종류(엔진 영역 0x0A, 클라이언트 → 서버) — 클라이언트가 서버의 월드에 들어왔다(세대) · 나갔다(0)(`NetMessageRouter::setLocalScene`). 몸: 세대 8 비트. */
        static constexpr uint8 kRouterPresenceKind = kEngine + kSize - 6;

        /** @brief 라우터가 스스로 읽는 종류면 true 입니다. 처리기 · 메시지 표가 쓰지 못한다. */
        static constexpr bool isRouterKind( int32 kind ) { return kind == kRouterWireVersionKind || kind == kRouterWorldKind || kind == kRouterDeliveryFailedKind || kind == kRouterClockKind || kind == kRouterPresenceKind; }

        static constexpr bool isInRange( uint8 kind, uint8 rangeBase ) { return rangeBase <= kind && kind < rangeBase + kSize; }
    };
} // namespace sw
