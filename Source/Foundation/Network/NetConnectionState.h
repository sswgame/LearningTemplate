/**
 * @file NetConnectionState.h
 * @brief 연결의 이쪽 역할 · 연결 상태 · 닫기 전 비우는 시간 · 끊긴 까닭을 정의합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/Duration.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @brief 연결의 이쪽 역할입니다. 메시지 라우터(서버는 `ToServer` · `Both` 종류만, 클라이언트는 `ToClient` · `Both` 종류만 받는다) · TLS 설정
     *        (서버는 인증서와 키를, 클라이언트는 신뢰 목록을 가진다) · 월드의 넷 링크 · 넷 키트 세션이 같은 값을 쓴다. 역할이 없을 수 있는 자리는 `NetSessionRole` 이다.
     */
    ENUM()
    enum class NetPeerRole : uint8
    {
        Server = 0,
        Client,
    };

    /** @brief 연결 상태입니다. */
    ENUM()
    enum class NetConnectionState : uint8
    {
        Disconnected = 0,
        Connecting, ///< 클라이언트가 요청과 챌린지 응답을 보내는 중이다.
        Connected,
        Disconnecting, ///< 닫는 중이다 — 확인되지 않은 신뢰 메시지만 비운다(`NetLinger`). 새로 보내지도 받지도 않는다
    };

    /**
     * @class NetLinger
     * @brief 연결을 닫기 전에 확인되지 않은 신뢰 메시지를 비울 시간입니다. 닫는 쪽이 늘 고릅니다(기본값이 없다).
     * @details 바로 닫으면 방금 보낸 신뢰 메시지(거절 까닭 · 저장 결과)가 손실 하나로 사라진다. Valve GameNetworkingSockets `CloseConnection` 의 `bEnableLinger` · 소켓 `SO_LINGER` 자리.
     */
    class NetLinger
    {
    public:
        /** @brief 비우지 않고 바로 닫습니다(상대가 프로토콜을 어겼다 · 보낼 것이 없다). */
        static constexpr NetLinger none() { return NetLinger{ Duration::zero() }; }
        /** @brief 확인되지 않은 신뢰 메시지가 모두 확인되거나 @p timeout 이 지나면 닫습니다. 그동안 새로 보내지도 받지도 않는다. */
        static constexpr NetLinger waitUpTo( Duration timeout ) { return NetLinger{ timeout }; }

        constexpr Duration getTimeout() const { return _timeout; }

    private:
        constexpr explicit NetLinger( Duration timeout )
            : _timeout{ timeout }
        {
        }

    private:
        Duration _timeout;
    };

    // NOLINTBEGIN(readability-enum-initial-value): 와이어 값은 적어 두고 `Count` 는 마지막 다음 값으로 따라온다 — 새 값을 더할 때 고칠 줄이 하나다
    /** @brief 연결이 끊긴 까닭입니다. 값은 와이어 형식입니다(거절 패킷이 싣는다, `NetEndpoint::replyDenied`). 바꾸지 말고 새 값은 `Count` 앞에 더한다. */
    ENUM()
    enum class NetDisconnectReason : uint8
    {
        None                 = 0,
        Requested            = 1, ///< 이쪽이 끊었다.
        Remote               = 2, ///< 상대가 끊었다.
        Timeout              = 3,
        ServerFull           = 4,
        Rejected             = 5,  ///< 다른 게임(게임 ID가 다르다)이거나 시작할 수 없는 연결이다.
        VersionMismatch      = 6,  ///< 같은 게임의 다른 와이어 버전(`NetWireVersion`).
        SecurityMismatch     = 7,  ///< 한쪽만 암호화나 토큰 결속을 켰다(협상하지 않으므로 다운그레이드는 없다).
        AuthenticationFailed = 8,  ///< 토큰을 모르거나 세션 비밀 증명이나 키 확인이 틀렸다.
        ReceiveOverflow      = 9,  ///< 신뢰 채널의 받은 큐가 `NetConnection::kMaxPendingReceiveBytes` 를 넘었다(게임이 꺼내는 속도보다 상대가 빨리 넣는다).
        ReliableOverflow     = 10, ///< 신뢰 창이 차 신뢰 메시지를 넣지 못했다(상대가 확인하지 않는다). 버리면 받는 쪽의 순서가 영영 끊기므로 닫는다(언리얼은 신뢰 버퍼가 넘치면 연결을 닫는다).
        ReliableTimeout      = 11, ///< 신뢰 메시지를 보냈는데 `NetEndpointDesc::_reliableTimeout` 안에 확인이 없다(상대가 확인하지 않는 연결을 시한으로 닫는다).
        Count,                     ///< 사유가 아니라 개수다. 서버 지표가 사유마다 시리즈를 이 값까지 만든다(`NetSessionSubsystem`).
    };
    // NOLINTEND(readability-enum-initial-value)
} // namespace sw
