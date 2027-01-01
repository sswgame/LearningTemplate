/**
 * @file NetSessionParams.h
 * @brief 게임 네트워크 세션을 여는 인자와, 그것을 만들고 검사하는 규칙입니다(`NetSessionSubsystem::initialize` 가 받는다).
 * @details 세션을 여는 길은 셋이고 길마다 만드는 함수가 하나다 — 기동 상태(`tryMakeLaunch`), 전용 서버 설정(`tryMakeServer`), 접속 티켓(`tryMakeTicketClient`).
 *          만들지 못하면 로그를 남기고 `nullopt` 다. 틀린 인자는 "세션 없음"(`NetSessionRole::None`)과 다른 답이다 — 고른 역할을 열지 못한 게임을 혼자 하는 게임으로 띄우지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Time/TimePoint.h"

#include "Engine/System/Config/Network/NetLimitSettings.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Connection/NetSecurityDesc.h"
#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/PlatformSocketUtil.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct NetSessionParams;
    struct ServerConfig;

    class NetConnectSecurity;

    /** @brief `-gv_netConnectAddress=<주소:포트>`: 클라이언트로 붙을 서버입니다. 에디터 멀티플레이 세션이 자식 클라이언트의 인자를 이 이름으로 짓는다. */
    SW_API SW_EXTERN_GLOBAL_VARIABLE( GlobalString, gv_netConnectAddress );

    /** @brief 게임 인스턴스의 네트워크 역할입니다. */
    ENUM()
    enum class NetSessionRole : uint8
    {
        None = 0, ///< 세션 없음(혼자 하는 게임)
        Server,   ///< 포트를 열고 클라이언트를 받는다(전용 서버 · 리슨 호스트)
        Client,   ///< 서버에 붙는다
    };

    /** @brief 기동 덮어쓰기 — 실행 인자 · 서버 설정보다 먼저 세션 인자를 정한다. 돌려준 인자의 역할이 `None` 이면 덮어쓰지 않고 원래 길로 간다. */
    using NetSessionLaunchOverrideDelegate = Delegate<build::PresentInDev<NetSessionParams()>>;

    /** @brief 세션을 여는 인자입니다. */
    struct SW_API NetSessionParams
    {
        /** @brief 주소에 포트가 없을 때의 기본 게임 포트입니다. 언리얼 기본 포트와 같으며 `ServerConfig::_gamePort` 기본값도 같습니다. */
        static constexpr uint16 kDefaultPort = 7777;

        NetEndpointDesc  _hostSettings{};
        NetLimitSettings _limit{};                            ///< 서버 — 이 세션의 방어용 상한(`ServerConfig::_netLimit`). 접속한 클라이언트에 알린다
        NetAddress       _serverAddress{};                    ///< 클라이언트 — 붙을 서버
        int32            _shardCount{ 1 };                    ///< 서버 — 포트 샤드 수(샤드마다 소켓 · 호스트 · 스레드). 클라이언트는 1
        vector<uint32>   _listStreamTrustedProxy{};           ///< 서버 — 스트림 포트의 신뢰 프록시(`ServerConfig::_listGameStreamTrustedProxy`). 비면 프록시 없이 받는다
        int32            _maxStreamConnectionsPerRemote{ 0 }; ///< 서버 — 스트림 포트에 한 주소(IPv6 는 /64)가 열 수 있는 연결 수. 스트림 포트를 열면 1 이상이어야 한다
        Duration         _streamHandshakeTimeout{};           ///< 서버 — 받은 스트림 연결이 엔드포인트 접속을 마쳐야 하는 기한. 스트림 포트를 열면 0 보다 커야 한다
        uint16           _listenPort{ 0 };                    ///< 서버 — 열 UDP 포트(샤드 여럿이면 첫 샤드의 포트, 나머지는 이어서)
        uint16           _streamListenPort{ 0 };              ///< 서버 — 열 스트림(TCP · WebSocket) 포트(0 = 열지 않는다). UDP 샤드와 같은 배치로 스트림 샤드가 선다
        NetSessionRole   _role{ NetSessionRole::None };
        NetAddressFamily _listenFamily{ NetAddressFamily::Ipv4 };              ///< 서버 — 리슨 소켓의 주소군(설정 `_listenAddress` 가 정한다). IPv6 는 이중 스택이라 IPv4 클라이언트도 받는다. 클라이언트는 서버 주소의 군을 쓴다
        bool             _bLoopbackOnly{ true };                               ///< 서버 — 이 기계의 상대만 받는다(설정 `_listenAddress` 또는 `gv_netLoopbackOnly`). 클라이언트는 서버 주소가 정해 읽지 않는다
        bool             _bShardsSharePort{ false };                           ///< 서버(리눅스) — 샤드가 연이은 포트 대신 한 포트를 `SO_REUSEPORT` 로 나눈다(`ServerConfig::_bGamePortReuse`)
        bool             _bDeferListen{ false };                               ///< 서버 — 소켓만 묶고 접속은 `NetSessionSubsystem::startListening` 부터 받는다(서버 설정 세션, 전용 서버의 기동 덮어쓰기)
        bool             _bLocalPlayer{ false };                               ///< 서버 — 이 프로세스에서 플레이하는 사람이 있다(리슨 호스트). 전용 서버가 아닌 프로세스의 기동 덮어쓰기만 켠다(`tryMakeLaunch`)
        bool             _bStreamLink{ PlatformSocketUtil::kHasUDP == false }; ///< 클라이언트 — UDP 대신 스트림(TCP · WebSocket)으로 붙는다. 기본은 UDP 가 없는 플랫폼(웹)만
        /**
         * @brief 클라이언트 — 연결 때 내미는 접속 티켓입니다. 비어 있지 않으면 `_hostSettings._security` 가 암호화여야 합니다(`tryMakeTicketClient` 가 둘을 함께 채우고 `validate` 가 본다).
         * @details 티켓을 내미는 클라이언트와 받는 서버는 프로토콜 id 의 기능 비트가 같아야 붙는다 — 자격 없이 붙는 클라이언트는 티켓 서버에 `SecurityMismatch` 로 거절된다.
         */
        NetConnectCredentials _credentials{};

        /**
         * @brief 이 프로세스의 기동 상태에서 만듭니다. 기동 덮어쓰기(@p launchOverride)와 실행 인자(`-gv_netConnectAddress`)가 먼저이고, 없으면 전용 서버의 서버 설정(`tryMakeServer`)입니다.
         *        어느 것도 없으면 역할이 `None` 인 인자입니다(세션을 열지 않는다).
         * @details 덮어쓰기와 실행 인자가 둘 다 있거나, 주소를 풀지 못하거나, 서버 설정이 틀리면 오류 로그와 `nullopt` 다 — 한쪽을 골라 대신 열지 않는다.
         */
        [[nodiscard]] static optional<NetSessionParams> tryMakeLaunch( const NetSessionLaunchOverrideDelegate& launchOverride, NetConnectSecurity& connectSecurity );
        /**
         * @brief 전용 서버 설정에서 서버 세션 인자를 만듭니다. `_listenAddress` 가 `127.0.0.1` 이면 루프백만, `0.0.0.0` 이면 모든 인터페이스입니다.
         * @details 다른 주소, 포트 범위 밖, 샤드 여럿에 포트 0, 샤드 여럿의 마지막 포트가 범위 밖, 리눅스가 아닌데 `_bGamePortReuse` 는 오류 로그와 `nullopt` 입니다 —
         *          다른 값으로 대신 열지 않는다. 이 인자로 연 세션은 소켓만 묶고, 접속은 호스트가 `NetSessionSubsystem::startListening` 을 부른 뒤에 받는다(`_bDeferListen`).
         *          `_bGameConnectTicket` 이 켜졌으면 @p connectSecurity 를 세션의 인증기로 끼운다(세션보다 오래 산다 — `NetSessionSubsystem::getConnectSecurity`).
         */
        [[nodiscard]] static optional<NetSessionParams> tryMakeServer( const ServerConfig& config, NetConnectSecurity& connectSecurity );
        /**
         * @brief 접속 티켓을 내밀어 @p serverAddress 에 붙는 클라이언트 세션 인자를 만듭니다(접속 티켓의 클라이언트 쪽).
         * @details 연결을 암호화하고 티켓의 세션 비밀에 묶는다. 주소는 서버 배정(`ServerDescriptor::pickPort`)이 정하고 티켓은 계정 키트의 `AccountClient::makeConnectCredentials` 가 만든다.
         *          그래서 실행 인자(`-gv_netConnectAddress`, 자격 없이 붙는 길)가 아니라 로그인 뒤 게임 코드가 이 인자로 `NetSessionSubsystem::initialize` 한다.
         *          티켓이 비었거나 @p connectSecurity 에 암호 제공자가 없으면(`NetConnectSecurity::setProvider` 로 넣지 않았다) 오류 로그와 `nullopt` 다 — 자격 없이 붙는 클라이언트로 대신 만들지 않는다.
         */
        [[nodiscard]] static optional<NetSessionParams> tryMakeTicketClient( const NetAddress& serverAddress, const NetConnectCredentials& credentials, const NetConnectSecurity& connectSecurity );

        /**
         * @brief 열 수 있는 인자인가입니다. 샤드 배치가 틀렸거나, 접속 티켓이 암호화된 클라이언트가 아닌 인자에 실렸으면 오류 로그와 false 입니다(다른 값으로 대신 열지 않는다).
         * @details 클라이언트는 샤드 하나에 포트 나누기 · 스트림 포트가 없다. 서버 배치 규칙은 서버 설정 읽기와 같은 `ServerConfig::validateShardLayout` 하나가 본다.
         */
        [[nodiscard]] bool validate() const;
        /** @brief 스트림 샤드 수입니다 — UDP 샤드마다 하나, 한 포트를 나누면 하나(연결은 커널이 나누지 않고 전송 하나가 받는다). */
        int32 getStreamShardCount() const;
    };
} // namespace sw
