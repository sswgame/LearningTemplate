/**
 * @file NetEndpoint.h
 * @brief 서버와 클라이언트의 엔드포인트를 구현합니다.
 * @details 연결 핸드셰이크(요청, 챌린지, 응답, 수락)를 처리하고, 체크섬과 프로토콜 ID로 다른 프로그램의 패킷을 걸러 낸다.
 *          연결 유지, 타임아웃, 연결 끊기, 연결별 신뢰성 계층도 여기서 맡는다.
 *
 *          연결 요청에는 게임 ID와 프로토콜 ID(게임 ID에 와이어 버전을 합친 값, `NetProtocol`)가 실린다.
 *          서버는 프로토콜 ID가 다르면 이유를 붙여 거절한다. 같은 게임의 다른 버전은 `VersionMismatch`, 다른 게임은 `Rejected` 이고, 양쪽 로그에 두 값을 남긴다.
 *          요청과 거절 패킷만 버전과 상관없는 고정 헤더(`NetProtocol::kHandshakeID`)로 싼다.
 *          나머지 패킷은 프로토콜 ID로 싸므로, 다른 버전의 패킷은 체크섬부터 맞지 않는다.
 *
 *          클라이언트-서버 복제, 락스텝, 턴 중계, MMO 같은 장르별 네트워크 방식은 이 계층 위에 키트로 구현한다.
 *          이 계층의 일은 "누가 연결됐고 어느 채널로 무엇이 왔는가"까지다.
 *
 *          챌린지 단계는 위조한 주소로 서버의 연결 슬롯을 차지하는 공격을 막는다. 챌린지 값은 실제로 그 주소로 보낸 패킷에만 들어 있다.
 *          서버는 요청에 상태를 남기지 않는다(netcode.io connect token, QUIC Retry, 언리얼 StatelessConnectHandlerComponent와 같은 방식).
 *          챌린지 값은 비밀 키, 주소, 클라이언트 솔트, 시간 윈도우를 섞어 만들어 돌려주기만 한다. 그 값을 되돌려 주는 응답이 와야 슬롯을 할당한다.
 *          응답은 값을 만든 윈도우와 그다음 윈도우 안(`NetChallenge::kTimeStep` 의 1~2배)에만 유효하다.
 *          값은 비밀 키의 SipHash 이고(`NetChallenge`), 위조한 주소로 슬롯을 채우는 공격을 막는 데까지만 쓴다.
 *
 *          주소가 바뀐 연결(암호화 방식): 이동망 전환 · NAT 재매핑으로 클라이언트의 주소가 바뀌면 서버는 연결 값으로 슬롯을 찾고, 새 주소에서 온 패킷이 AEAD 로
 *          열리면(위조가 아니다) 그 주소로 봉인한 경로 확인(`PathProbe`)을 보낸다. 같은 값의 답이 그 주소에서 와야 연결의 주소를 옮긴다 — 가로챈 패킷을 남의 주소로 다시 보내
 *          그리로 트래픽을 돌리는 공격을 막는다(QUIC 연결 이동, RFC 9000 8.2 · 9.3). 확인 전에는 옛 주소로 보낸다. 평문 방식(개발용)은 패킷이 진짜인지 알 수 없어 옮기지 않는다.
 *          샤드가 포트를 나누는 서버(`SO_REUSEPORT`)에서는 커널이 새 주소를 다른 샤드에 줄 수 있고, 그때는 타임아웃 뒤 다시 붙는다.
 *
 *          닫기: 끊김 알림은 확인이 없어 묶음으로 잃으면 상대가 타임아웃까지 멈춘다. 그래서 알림을 보내고 닫은 연결은 그 바이트를 타임아웃만큼 들고,
 *          닫힌 줄 모르는 상대의 패킷이 오면 다시 보낸다(QUIC 의 닫기 상태, RFC 9000 10.2.1 — 간격을 두어 답한다).
 *
 *          책임 나누기: 이 클래스는 패킷 형식(체크섬 헤더, 패킷 종류), 핸드셰이크 순서, 연결 수명, 대역폭, 송신 배치를 맡는다.
 *          챌린지 값과 솔트는 `NetChallenge`, 슬롯과 주소 맵은 `NetSlotTable`, AEAD 봉인과 키 유도는 `NetPacketSealer` 가 맡는다.
 *          본문 쓰기와 배치(`OutgoingPacketWriter`), 클라이언트의 자격 · 번호 · 비동기 결과(`ClientConnection`), 다음 갱신 시각과 깨움(`UpdateSchedule`), 잠금 밖 복호(`SealedPacketOpener`),
 *          닫은 연결(`ClosingConnectionTable`), 쓴 챌린지(`ConsumedChallengeTable`), 인증 실패 몫(`AuthFailureLimiter`)은 내부 클래스다. `SealedPacketOpener` 는 `update` 스레드 소유다.
 *          나머지는 모두 가상 함수 없는 값 멤버이고 잠금이 없으며, 이 엔드포인트의 잠금(`_mutex`) 안에서만 쓴다. 받는 방향 복호(`NetPacketSealer::open`)만 `update` 스레드가 잠금 밖에서 한다.
 *
 *          대역폭 상한: 연결마다 토큰 버킷(`NetEndpointDesc::_maxBytesPerSecond`, 언리얼의 `NetSpeed`)을 둔다.
 *          토큰이 남아 있으면 한 번의 전송에 패킷을 여럿(`kMaxPacketsPerSend` 까지) 보낸다.
 *          토큰을 다 쓰면 메시지 없이 헤더(확인과 연결 유지)만 보내므로, 대역폭이 포화돼도 연결은 끊기지 않는다. 헤더만 담은 패킷은 토큰에서 빼지 않는다(제어 몫은 따로다 —
 *          보내기 간격이 그 양을 묶는다). 토큰이 차는 속도는 `NetEndpointDesc::_sendThrottle` 이 있으면 연결마다 RTT · 손실로 조절한다(`NetSendThrottle`, 감사 N-11).
 *          조절 속도는 하한이 있고, 패킷 안에서는 신뢰와 비신뢰를 번갈아 앞세우므로(`NetConnection::writePacket`) 신뢰 메시지가 스로틀에 굶지 않는다.
 *          키트의 틱 예산은 `NetSendBudget::computeTickBudget` 이 연결의 지금 송신 속도(`NetConnectionStats::_sendBytesPerSecond`)에서 할당받는다.
 *
 *          스레드: 공개 함수는 모두 잠금 하나로 보호하므로 어느 스레드에서나 부를 수 있다.
 *          게임 스레드가 보내고, 작업 스레드가 꺼내고, 네트워크 스레드가 `update` 한다.
 *          `update` 는 소켓 받기와 보내기를 잠금 밖에서 묶어 처리하고 잠금 안에서는 패킷 처리만 하므로, 시스템 호출이 보내는 쪽 스레드를 막지 않는다.
 *          받은 패킷은 일괄 받기 크기(`kReceiveBatchSize`)씩 잠금을 따로 잡아 처리하고, 슬롯 갱신은 기한이 된 연결만 본다(`NetSlotTable` 의 살아 있는 목록, 감사 N-8).
 *          `update` 를 부르는 스레드는 한 번에 하나여야 한다. 보통 `NetEndpointThread` 가 맡아 게임 프레임과 상관없이 받기, 확인, 재전송, 연결 유지를 돌린다.
 *          그래서 로딩이나 프레임 멈춤 중에도 연결이 끊기지 않는다.
 *          멤버의 소유: `_listReceived` · `_flushBatch` · `_listDeliver` · 받는 방향 키와 복호 버퍼(`_opener`)는 `update` 스레드 전용(잠금 밖, `_updateThread` 역할),
 *          나머지는 모두 `_mutex` 아래다(선언의 `SW_GUARDED_BY` · `SW_REQUIRES_LOCK` · `SW_EXCLUDES_LOCK` 을 clang `-Wthread-safety` 가 본다).
 *          암호화 방식의 복호(AEAD 열기)는 잠금 밖에서 한다(감사 N-8): 잠금 안에서 슬롯 · 연결 값을 확인해 둔 데이터그램을 잠금을 놓고 받는 키로 연 뒤,
 *          다시 잠금을 잡아 그 슬롯이 아직 같은 연결인지 보고 평문을 연결에 넘긴다. 받는 키는 키 유도 직후 슬롯에서 `update` 스레드 소유로 옮기고,
 *          다른 스레드가 연결을 닫으면 그 연결 값을 `_listClosedReceiveCrypt` 에 남겨 다음 `update` 가 키를 지운다 — 다른 스레드는 받는 키를 만지지 않는다.
 *          잠금은 `_mutex` 하나뿐이고, 잠금을 쥔 채 부르는 바깥 코드는 `INetConnectAuthenticator` 와 `INetSecurityProvider` 뿐이다(둘 다 `NetEndpoint` 를 부르지 않는다).
 *          전송의 `receive` · `send` 와 비동기 연결 결과(`TaskPromise::setValue`)는 잠금 밖에서 부른다.
 *
 *          암호화(`NetEndpointDesc::_security`, 기본값은 꺼짐, `NetSecurityDesc.h`): 응답과 수락에 일회용 X25519 공개 키를 싣는다.
 *          서버는 상태 없는 챌린지를 통과한 응답에만 키를 계산한다. 키는 HKDF(공유 비밀, 솔트는 세션 비밀)로 만든다.
 *          데이터 패킷과 끊기 패킷은 `[종류][연결 값][64비트 번호][AEAD + 태그]` 형식이고, AAD는 프로토콜 ID와 이 헤더를 이은 값이다.
 *          받는 쪽은 1024개 크기의 재전송 방지 윈도우로 걸러 내고, 복호가 성공한 뒤에 번호를 표시한다. 먼저 표시하면 위조 패킷이 진짜 번호를 소모시킨다.
 *          토큰 결속(서버는 `INetConnectAuthenticator`, 클라이언트는 `NetConnectCredentials`)을 쓰면 응답의 세션 비밀 증명 태그가 맞아야 슬롯을 할당한다.
 *          클라이언트는 수락에 든 키 확인 태그로 서버가 같은 키를 가졌는지 확인한다.
 *          암호화 방식과 토큰 결속 여부는 프로토콜 ID에 섞이지 않고 협상하지도 않는다. 한쪽만 켜면 `SecurityMismatch` 가 된다.
 *          인증기 없는 암호화(일회용 키라 중간자 공격은 막지 못한다)는 개발 빌드에서만 허용한다. Shipping 서버는 인증기 없이 암호화로 `listen` 할 수 없다.
 *
 *          디버거 대기(`NetEndpointDesc::_debugHold`, 개발 빌드만): 디버거가 붙은 엔드포인트는 데이터 패킷마다 1비트로 이 사실을 알린다.
 *          상대는 그 연결의 타임아웃을 `_debugHoldTimeout` 로 늘리므로, 한쪽이 중단점에 멈춰도 다른 쪽이 연결을 끊지 않는다.
 *          멈췄던 쪽은 `update` 사이의 빈 시간만큼 연결 시계를 앞으로 민다.
 *          Shipping 은 이 비트를 보내지도 믿지도 않는다. 비트를 켠 클라이언트가 슬롯을 계속 붙잡는 일을 막기 위해서다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Hash/SecureUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Task/TaskFuture.h"

#include "Foundation/Network/Connection/NetChallenge.h"
#include "Foundation/Network/Connection/NetSecurityDesc.h"
#include "Foundation/Network/Connection/NetSendThrottle.h"
#include "Foundation/Network/Connection/NetSlotTable.h"
#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/NetConnectionState.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Network/Security/NetPacketSealer.h"
#include "Foundation/Network/TokenBucket.h"
#include "Foundation/Network/Transport/Datagram/INetTransport.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct NetConnectionStats;

    class INetTransport;
    class NetConnection;

    /**
     * @brief 이 엔드포인트가 중단점에 멈출 수 있다고 상대에게 알릴 시점을 정합니다.
     * @details 개발 빌드에서만 동작한다. Shipping 은 알리지 않고 상대의 알림도 무시한다(엔드포인트 보안 정책 `NetEndpointSecurityPolicy` — 개발 구성만 느슨한 값을 등록한다).
     *          알리는 쪽은 데이터 패킷마다 1비트를 켠다. 받는 쪽은 그 연결의 타임아웃을 `NetEndpointDesc::_debugHoldTimeout` 로 늘린다.
     *          알리는 쪽 자신은 `update` 사이가 크게 벌어지면(프로세스가 멈췄다고 보고) 그만큼 시계가 멈춘 것으로 간주한다(가상 시계).
     */
    ENUM()
    enum class NetDebugHold : uint8
    {
        Off = 0,              ///< 알리지 않는다. 타임아웃 테스트나 디버거 아래에서 원래 타임아웃을 보려는 경우에 쓴다.
        WhenDebuggerAttached, ///< 이 프로세스에 디버거가 붙어 있을 때만 알린다(`Process::isDebuggerPresent`, 1초마다 다시 확인한다).
        Always,               ///< 항상 알린다. 테스트나 디버거 없이 멈추는 도구에 쓴다.
    };

    /** @brief 엔드포인트 설정입니다. */
    struct NetEndpointDesc
    {
        uint32   _gameID{ NetProtocol::kDefaultGameID }; ///< 게임마다 다르게 정한다. 다르면 연결을 Rejected 로 거절한다.
        uint32   _wireVersion{ 0 };                      ///< 게임과 키트 계층의 버전(`NetWireVersion::combine`). 다르면 VersionMismatch 가 된다. Core 버전은 자동으로 섞인다.
        uint64   _saltSeed{ 0 };                         ///< 챌린지 값의 시드. 0이면 운영체제 난수를 쓴다(위조 연결을 막는다). 고정 시드는 개발 구성(테스트 · 결정적 시뮬레이션)만 받고 배포 구성의 `initialize` 는 false 다.
        Duration _timeout{ Duration::fromSeconds( 5 ) };
        Duration _connectTimeout{ Duration::fromSeconds( 5 ) };
        Duration _connectRetryInterval{ Duration::fromMilliseconds( 200 ) };
        Duration _sendInterval{ Duration::fromSeconds( 1 ) / 30 };             ///< 연결마다 패킷을 보내는 최소 간격.
        Duration _keepAliveInterval{ Duration::fromMilliseconds( 250 ) };      ///< 보낼 것(메시지, 재전송, 확인)이 없으면 이 간격으로만 보낸다(연결 유지와 RTT 측정).
        Duration _debugHoldTimeout{ Duration::fromSeconds( 600 ) };            ///< 상대가 디버거 대기를 알린 연결의 타임아웃(개발 빌드만). 중단점에 오래 멈춰도 끊지 않는다.
        Duration _reliableTimeout{ Duration::fromSeconds( 30 ) };              ///< 신뢰 메시지를 처음 보낸 뒤 확인을 기다리는 시한. 넘으면 `ReliableTimeout` 으로 끊는다. 재전송 백오프(최대 16 배)를 여러 번 담아야 한다. 0 이하는 `initialize` 가 거절한다.
        Duration _maxUnreliableAge{ NetConnection::kDefaultMaxUnreliableAge }; ///< 비신뢰 메시지가 보낼 줄에서 기다릴 수 있는 시간. 넘으면 버린다. 0 이하는 `initialize` 가 거절한다(포화된 줄이 끝없이 자란다).
        int32    _maxConnections{ 16 };
        /**
         * @brief 한 주소(IPv4 는 호스트, IPv6 는 /64 — `NetAddress::makeLimitKey`)가 열 수 있는 연결 수입니다. 0 이면 상한이 없습니다.
         * @details 포트만 바꿔 챌린지를 통과한 한 호스트가 슬롯을 다 잡지 못하게 한다(스트림 `StreamTransportDesc::_maxConnectionsPerRemote` 와 같은 자리).
         *          루프백 주소는 세지 않는다. 같은 기계의 부하 봇 · 테스트 클러스터는 한 주소에서 수백 개를 열고, 바깥에서 루프백 출발 주소는 운영체제가 버린다.
         */
        int32 _maxConnectionsPerRemote{ 8 };
        /**
         * @brief 송신 속도 조절(AIMD, `NetSendThrottle`)의 계수입니다. 비어 있으면 상한 고정 버킷입니다.
         * @details 게임 세션(`NetSessionSubsystem::initialize`)은 엔진 설정 `_netSendThrottle` 로 늘 채운다(틀리면 엔진 설정 읽기가 기동을 멈춘다).
         *          비워 두는 것은 Core 단위 테스트뿐이다 — Core 는 Engine 설정 파일을 읽을 수 없어(층 아래) 테스트가 고정 버킷을 명시적으로 고른다.
         *          채우면 `initialize` 가 `NetSendThrottle::validate` 로 검사하고, 틀리면 false 다.
         */
        optional<NetSendThrottleDesc> _sendThrottle{};
        NetSecurityDesc               _security{};                  ///< 암호화와 토큰 결속 설정(기본값은 꺼짐). 양쪽이 같아야 연결된다.
        int32                         _maxBytesPerSecond{ 100000 }; ///< 연결마다 보내는 바이트 상한(토큰 버킷, 언리얼 `NetSpeed` 기본값과 같다). 다 쓰면 메시지는 기다리고 확인과 연결 유지 패킷만 나간다. 패킷 하나(1200바이트)보다 작은 값은 패킷 하나 크기로 올려 쓴다.
        NetDebugHold                  _debugHold{ NetDebugHold::WhenDebuggerAttached };
    };

    /** @brief 엔드포인트에서 일어난 사건입니다. */
    struct NetEndpointEvent
    {
        ENUM()
        enum class Type : uint8
        {
            Connected = 0,
            Disconnected,
        };
        int32               _connectionID{ constant::InvalidIndex::kInt32 };
        NetDisconnectReason _reason{ NetDisconnectReason::None };
        Type                _type{ Type::Connected };
    };

    /** @brief 엔드포인트의 운영 셈 한 벌입니다(`NetEndpoint::getCounters` 가 잠금 한 번에 읽는다). 누적 셈은 `initialize` 때 0 으로 돌아간다. */
    struct NetEndpointCounters
    {
        uint64 _rejectedPacketCount{ 0 };        ///< 헤더 · 체크섬 · 종류 · 챌린지가 틀려 버린 패킷(다른 버전 · 다른 게임 · 위조)
        uint64 _authenticationFailureCount{ 0 }; ///< 복호 · 증명 · 키 확인에 실패해 버린 패킷
        uint64 _replayRejectedCount{ 0 };        ///< 재전송 방지 윈도우가 버린 패킷
        int32  _connectedCount{ 0 };             ///< 지금 붙은 연결 수
        int32  _occupiedCount{ 0 };              ///< 붙었거나 닫는 중이거나, 닫혔지만 게임 스레드가 끊김 사건을 아직 꺼내지 않은 연결 수
    };

    /** @brief `connectAsync` 의 결과입니다. */
    struct NetConnectResult
    {
        NetDisconnectReason _reason{ NetDisconnectReason::None }; ///< None 이면 연결됐다
        optional<int32>     _clientIndex{};                       ///< 서버가 준 자기 번호. 연결됐을 때만 있다

        bool isConnected() const { return _reason == NetDisconnectReason::None; }
    };

    /**
     * @brief `NetEndpoint::connect` · `connectAsync` 의 인자입니다. 자격이 없으면 토큰 결속 없이 연결합니다.
     * @details 자격은 연결 호출 안에서 복사하므로 포인터는 그 호출 동안만 살아 있으면 된다. 토큰과 비밀은 로그인 키트가 TLS 로 받은 값이다.
     */
    struct NetConnectDesc
    {
        NetAddress                   _serverAddress{};
        const NetConnectCredentials* _pCredentials{ nullptr };
    };

    /** @brief `NetInbound` 에 든 메시지 하나입니다. 바이트는 `NetInbound::_bytes` 의 [_offset, _offset + _size) 범위이고, 첫 바이트가 메시지 종류입니다. */
    struct NetInboundMessage
    {
        size_t         _offset{ 0 }; ///< 모든 연결이 나눠 쓰는 아레나의 자리라 아레나 크기와 같은 형식이다(연결 · 채널마다 최대 1 MiB 라 int32 는 512 연결에서 넘친다)
        int32          _connectionID{ constant::InvalidIndex::kInt32 };
        int32          _size{ 0 };
        NetChannelType _channel{ NetChannelType::ReliableOrdered };
    };

    /** @brief `NetEndpoint::pollInbound` 가 잠금 한 번에 꺼낸 연결 사건과 받은 메시지입니다. 다시 쓰면 할당하지 않으며, 바이트는 아레나 하나에 모읍니다. */
    struct NetInbound
    {
        vector<NetEndpointEvent>        _listEvent{};
        vector<NetInboundMessage>       _listMessage{};
        vector<NetDeliveryNotification> _listDeliveryNotification{}; ///< 판정이 난 전달 통지(`NetSendMode::Mode::Notified`). 연결 ID 가 채워져 있다
        SecretBuffer                    _bytes{};                    ///< 복호한 메시지(로그인 토큰이 실린 것도)가 지나간다 — 다시 쓸 때 · 늘 때 · 사라질 때 지운다

        void clear()
        {
            _listEvent.clear();
            _listMessage.clear();
            _listDeliveryNotification.clear();
            _bytes.secureZero();
        }
    };

    /** @brief 메시지 종류 하나 몫 누적 셈입니다(받은 쪽은 라우터, 보낸 쪽은 엔드포인트가 센다). 개발 명령 `net.stats` 의 메시지 종류별 비중이 이 값입니다. */
    struct NetMessageTypeStats
    {
        uint64 _messageCount{ 0 };
        uint64 _byteCount{ 0 }; ///< 종류 바이트를 포함한 메시지 크기의 합(패킷 헤더 · 확인 응답은 빠진다)
    };

    /**
     * @class NetMessageTypeStatsTable
     * @brief 메시지 종류(첫 바이트) 256 개의 누적 셈 표입니다. 받은 쪽(`NetMessageRouter::poll`)과 보낸 쪽(`NetEndpoint::send`)이 같은 표를 써서
     *        `NetStatsReport` 가 두 방향을 같은 규칙으로 싣습니다. 스레드 보호는 들고 있는 쪽이 합니다.
     */
    class NetMessageTypeStatsTable
    {
    public:
        static constexpr int32 kTypeCount = 256;

        /** @brief 메시지 하나를 셉니다. 빈 메시지(종류가 없다)는 세지 않습니다. */
        void add( const uint8* pData, int32 size )
        {
            if ( size <= 0 )
                return;
            NetMessageTypeStats& stats = _arrStats[pData[0]];
            ++stats._messageCount;
            stats._byteCount += static_cast<uint64>( size );
        }
        /** @brief 다른 표의 셈을 종류마다 더합니다(포트 샤드마다의 보낸 쪽 셈을 하나로 모을 때). */
        void addTable( const NetMessageTypeStatsTable& other )
        {
            for ( int32 type = 0; type < kTypeCount; ++type )
            {
                _arrStats[type]._messageCount += other._arrStats[type]._messageCount;
                _arrStats[type]._byteCount += other._arrStats[type]._byteCount;
            }
        }
        const NetMessageTypeStats& get( uint8 type ) const { return _arrStats[type]; }

    private:
        NetMessageTypeStats _arrStats[kTypeCount]{};
    };

    /**
     * @brief 메시지를 보낼 곳입니다(`INetPeers::send` · `NetMessageWriter::send`). 한 연결, 연결된 모두(하나 제외 가능), 상대 모두 중 하나다.
     * @details 대상마다 함수를 따로 두면 보내기 방식(`NetSendMode`)이 늘 때마다 함수가 곱으로 는다. 언리얼 Iris 가 수신자 목록을 인자로 받는 것과 같은 자리다.
     */
    struct SW_API NetSendTarget
    {
        ENUM()
        enum class Type : uint8
        {
            Connection = 0, ///< `_connectionID` 하나
            All,            ///< 연결된 모두. `_connectionID` 는 뺄 연결(없으면 `kInt32` 무효 값)
            Peers,          ///< 상대 모두 — 서버는 연결된 모두, 클라이언트는 서버(연결 0). `INetPeers::resolveTarget` 이 위 둘 중 하나로 바꾼다
        };

        static constexpr NetSendTarget connection( int32 connectionID ) { return NetSendTarget{ connectionID, Type::Connection }; }
        static constexpr NetSendTarget all( int32 exceptID = constant::InvalidIndex::kInt32 ) { return NetSendTarget{ exceptID, Type::All }; }
        static constexpr NetSendTarget peers() { return NetSendTarget{ constant::InvalidIndex::kInt32, Type::Peers }; }

        int32 _connectionID{ constant::InvalidIndex::kInt32 };
        Type  _type{ Type::Connection };
    };

    /**
     * @brief 신뢰 창이 찼을 때 할 일과 전달 통지를 고르는 보내기 방식입니다. 기본값은 `CloseOnFull` 이다.
     * @details 신뢰 메시지를 조용히 버리면 받는 쪽의 순서가 영영 끊긴다(락스텝 입력 · 체크섬이 멈춘다, 감사 N-3). 그래서 기본은 결과를 버려도 연결을 닫는 쪽이다.
     *          창이 찬 것을 역압으로 직접 다루는 쪽(대기열을 든 중계 · 관심 영역 복제)은 `FailOnFull` 을 쓴다.
     */
    struct SW_API NetSendMode
    {
        ENUM()
        enum class Mode : uint8
        {
            CloseOnFull = 0, ///< 신뢰 창이 차 넣지 못하면 그 연결을 `NetDisconnectReason::ReliableOverflow` 로 닫는다
            FailOnFull,      ///< 신뢰 창의 몫(`NetConnection::kReliableBulkWindow`)이 차면 닫지 않고 넣지 않는다. 부른 쪽이 들고 다음 틱에 다시 보낸다
            Notified,        ///< 비신뢰 메시지에 전달 통지 `_notifyTag` 를 단다(언리얼 `PacketNotify`). 판정은 `NetInbound::_listDeliveryNotification` 로 온다
        };

        uint32           _notifyTag{ 0 }; ///< `Notified` 에서만 쓴다
        Mode             _mode{ Mode::CloseOnFull };
        NetReliableOrder _order{ NetReliableOrder::Independent };

        static constexpr NetSendMode failOnFull() { return NetSendMode{ 0, Mode::FailOnFull }; }
        static constexpr NetSendMode notified( uint32 tag ) { return NetSendMode{ tag, Mode::Notified }; }
        /** @brief 같은 방식에 채널 간 순서를 더합니다 — 앞서 넣은 마지막 장벽(`barrier`) 뒤에 넘긴다. `NetChannelType::Unreliable` 로만 보낸다. */
        constexpr NetSendMode afterReliable() const { return NetSendMode{ _notifyTag, _mode, NetReliableOrder::AfterReliable }; }
        /** @brief 같은 방식의 신뢰 메시지를 장벽으로 표시합니다 — 뒤의 `afterReliable` 메시지가 앞지르지 못한다. 신뢰 채널로만 보낸다. */
        constexpr NetSendMode barrier() const { return NetSendMode{ _notifyTag, _mode, NetReliableOrder::Barrier }; }
    };

    /**
     * @class INetPeers
     * @brief 키트 · 라우터가 연결에 보내고 연결을 묻는 창구입니다. 엔드포인트 하나(`NetEndpoint`)도, 포트 샤드 여럿을 묶은 것(`ShardedNetPeers`)도 이 모양입니다.
     * @details 키트는 엔드포인트가 몇 개인지 모른다 — 연결 ID 만 다룬다. 샤드 묶음은 연결 ID 에 샤드 번호를 접어 넣으므로(`ShardedNetPeers`) 같은 ID 가 두 샤드에서 겹치지 않는다.
     *          스레드: 구현은 모든 함수를 어느 스레드에서나 부를 수 있게 한다(`NetEndpoint` 의 잠금 약속과 같다). `pollInbound` 만 한 스레드(라우터를 poll 하는 게임 스레드)가 부른다.
     *          보내기 입구는 `send` 하나다. 대상(`NetSendTarget`)과 방식(`NetSendMode`)을 인자로 받는다(언리얼 `UNetConnection::SendRawBunch` 한 입구에 신뢰 여부가 깃발인 것과 같다).
     */
    class SW_API INetPeers
    {
    public:
        INetPeers()          = default;
        virtual ~INetPeers() = default;

        INetPeers( const INetPeers& )            = delete;
        INetPeers& operator=( const INetPeers& ) = delete;

        /**
         * @brief @p target 에 메시지를 넣습니다. 반환값은 넣은 연결 수입니다(한 연결이면 0 또는 1).
         * @details `Peers` 는 여기서 역할에 맞게 바꾼다. `Notified` 와 `afterReliable` 은 `NetChannelType::Unreliable` 로만, `barrier` 는 신뢰 채널로만 보낸다 — 다른 채널이면 오류 로그와 0 이다.
         *          연결이 없거나 메시지가 틀리면 0 이고 통지도 나지 않는다.
         */
        [[nodiscard]] int32 send( NetSendTarget target, NetChannelType channel, const uint8* pData, int32 size, NetSendMode mode = NetSendMode{} );
        /** @brief 바이트 뷰 판입니다. 쓴 메시지(`vector`)와 줄에 세운 메시지(`SecretBuffer`)를 사본 없이 넘긴다. */
        [[nodiscard]] int32 send( NetSendTarget target, NetChannelType channel, vector_reference<const uint8> bytes, NetSendMode mode = NetSendMode{} )
        {
            return send( target, channel, bytes.data(), static_cast<int32>( bytes.size() ), mode );
        }
        /** @brief `Peers` 를 역할에 맞게 바꿉니다(서버는 연결된 모두, 클라이언트는 연결 0). 다른 대상은 그대로입니다. */
        NetSendTarget resolveTarget( NetSendTarget target ) const;
        /** @brief 연결을 닫습니다. @p linger 만큼 확인되지 않은 신뢰 메시지를 비운 뒤 닫힘 사건이 나고, 그동안의 상태는 Disconnecting 입니다. 이미 닫는 중이면 짧은 쪽이 남습니다. */
        virtual void disconnect( int32 connectionID, NetLinger linger ) = 0;
        /** @brief 쌓인 연결 사건과 받은 메시지를 모두 꺼냅니다(`NetEndpoint::pollInbound` 와 같은 약속 — 사건이 메시지보다 앞에 온다). */
        virtual void               pollInbound( NetInbound& outInbound )                                           = 0;
        virtual bool               isServer() const                                                                = 0;
        virtual NetConnectionState getConnectionState( int32 connectionID ) const                                  = 0;
        [[nodiscard]] virtual bool tryGetConnectionStats( int32 connectionID, NetConnectionStats& outStats ) const = 0;
        virtual NetAddress         getConnectionAddress( int32 connectionID ) const                                = 0;
        /**
         * @brief 서버에서 접속 인증기가 이 연결에 지정한 주체(로그인 계정, `INetConnectAuthenticator::authenticate`)입니다. 자격 없이 붙은 연결 · 클라이언트는 0 입니다.
         *        끊긴 연결도 끊김 사건을 꺼낼 때까지 그대로 답합니다(남은 메시지와 미뤄 둔 요청은 보낸 사람의 것이다). 살아 있는지는 `getConnectionState` 로 봅니다.
         * @details 게임 서버가 연결을 계정에 잇는 유일한 길이다 — 클라이언트가 보낸 이름 · 번호로 계정을 고르지 않는다(남의 계정을 주장할 수 있다).
         */
        virtual uint64 getConnectionPrincipal( int32 connectionID ) const = 0;
        /** @brief 클라이언트에서 서버가 준 자기 번호(서버 쪽 연결 ID)입니다. 연결 전이거나 서버면 비어 있습니다. */
        [[nodiscard]] virtual optional<int32> getClientIndex() const                                     = 0;
        virtual int32                         getConnectedCount() const                                  = 0;
        virtual void                          collectConnected( vector<int32>& outListConnection ) const = 0;
        virtual bool                          isConnectionSaturated( int32 connectionID ) const          = 0;
        /** @brief 이쪽 월드의 세대입니다(0 이면 없다). 월드 범위 메시지(`NetWorldMessageTable`)를 보낼 때 실린다. 라우터만 바꾼다(`NetMessageRouter::openWorld` · `setLocalScene`). */
        uint8 getWorldGeneration() const { return _worldGeneration.load( std::memory_order_relaxed ); }
        void  setWorldGeneration( uint8 generation ) { _worldGeneration.store( generation, std::memory_order_relaxed ); }
        /**
         * @brief 그 연결이 이쪽과 같은 월드에 있으면 true 입니다. 월드 범위 메시지는 이 연결에만 나갑니다. 클라이언트는 서버(연결 0)와 같은 월드에 있을 때입니다.
         * @details 씬을 읽는 중이거나 다른 씬에 있는 연결에 보내면 받을 대상이 없다 — 언리얼이 `NotifyLoadedWorld` 앞의 연결에 액터를 복제하지 않고, 유니티 NGO 가 씬 동기화를 마친
         *          클라이언트에게만 스폰을 보내는 자리다. 게임 스레드에서만 바뀌고(라우터), 나눠 도는 송신은 그동안 읽기만 한다.
         */
        bool isInWorld( int32 connectionID ) const;
        /** @brief 같은 월드에 있는 연결을 모읍니다(서버). */
        void collectInWorld( vector<int32>& outListConnection ) const;
        /** @brief 같은 월드에 있는 연결 수입니다(서버). */
        int32 getInWorldCount() const { return static_cast<int32>( _uniqueInWorld.size() ); }
        /** @brief 연결 @p connectionID 가 월드에 들어왔습니다 · 나갔습니다. 라우터만 부릅니다. */
        void setInWorld( int32 connectionID, bool bInWorld );

        /** @brief 큐에 넣은 메시지의 종류별 셈입니다. @p outTable 에 더합니다(샤드 묶음은 샤드마다 더한다) — 새로 셀 때는 빈 표를 넘긴다. */
        virtual void addSentTypeStats( NetMessageTypeStatsTable& outTable ) const = 0;

    protected:
        /**
         * @brief 구현이 메시지를 넣습니다. @p target 은 `Connection` 이나 `All` 이고(`send` 가 `Peers` 를 바꿨다), `Notified` 의 채널은 `Unreliable` 이다.
         * @details 공개 입구(`send`)는 가상이 아니라 구현이 같은 이름을 다시 적지 않는다 — 오버로드 가림이 없어 버퍼 판을 구현마다 다시 적지 않는다.
         */
        virtual int32 sendTo( NetSendTarget target, NetChannelType channel, const uint8* pData, int32 size, NetSendMode mode ) = 0;

    private:
        unordered_set<int32> _uniqueInWorld{}; ///< 같은 월드에 있는 연결(서버)
        atomic<uint8>        _worldGeneration{ 0 };
    };

    /**
     * @class NetEndpoint
     * @brief 서버는 `listen`, 클라이언트는 `connect` 로 시작한 뒤 `update( 시각 )` 를 부르는 네트워크 엔드포인트입니다.
     * @details `update` 는 매 프레임 직접 부르거나 `NetEndpointThread` 에 맡긴다. 클라이언트에서 서버 연결의 ID는 0이다.
     * @code
     *     if ( host.initialize( &transport, settings ) == false ) return false;
     *     (void)host.listen();
     *     host.update( MonotonicClock::now() );                         // 또는 netThread.start( &host ) — 그러면 update 를 부르지 않는다
     *     host.pollInbound( inbound );                                  // 사건(_listEvent) 다음에 메시지(_listMessage). 보통은 `NetMessageRouter::poll` 이 부른다
     *
     *     TaskFuture<NetConnectResult> future = client.connectAsync( NetConnectDesc{ serverAddress } );
     *     future.then( []( const NetConnectResult& result ) { ... } ); // 결과는 update 를 돈 스레드에서 — 잠금 밖
     * @endcode
     */
    REFLECT( DevReflect )
    class SW_API NetEndpoint final : public INetPeers
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr int32 kMaxDatagramPerUpdate = 512; ///< `update` 한 번에 받는 데이터그램 한도. 나머지는 소켓 버퍼에 남겨 다음 호출에서 받는다.
        static constexpr int32 kReceiveBatchSize     = 64;  ///< 일괄 받기 한 번에 받는 데이터그램 수. 시스템 호출 한 번이 이만큼을 받는다(`INetTransport::receiveBatch`).
        static constexpr int32 kMaxPacketsPerSend    = 8;   ///< 한 번의 전송에서 연결마다 보내는 패킷 상한. 대역폭 토큰이 남고 보낼 것이 있으면 여러 개를 보낸다.

        /** @brief 패킷 본문의 첫 3비트로, 핸드셰이크 단계와 데이터와 끊김을 구분합니다. */
        ENUM()
        enum class PacketType : uint8
        {
            ConnectRequest = 0,
            Challenge,
            ChallengeResponse,
            Accepted,
            Denied,
            Payload,
            Disconnect,
            PathProbe, ///< 봉인한 64 비트 값 — 서버가 새 주소로 묻고 클라이언트가 그대로 되돌린다
            Count,
        };

        /** @brief 연결 값이 실린 패킷(평문 데이터 · 봉인 패킷)을 받을지 정한 판정입니다(`classifyPayloadToken`). */
        ENUM()
        enum class [[nodiscard]] PayloadTokenResult : uint8
        {
            Accept,         ///< 슬롯의 연결에 넘긴다.
            ResendResponse, ///< 클라이언트가 Accepted 를 받지 못했다. 챌린지 응답을 다시 보내 서버가 수락을 다시 보내게 한다.
            RespondClosing, ///< 버리고, 같은 연결 값 · 주소의 닫은 연결이 있으면 끊김 알림을 다시 보낸다.
            Drop,           ///< 버린다(데이터가 아닌 봉인 패킷).
        };

        NetEndpoint();
        ~NetEndpoint() override;

        NetEndpoint( const NetEndpoint& )            = delete;
        NetEndpoint& operator=( const NetEndpoint& ) = delete;

        /**
         * @brief 전송과 설정을 정합니다. `update` 를 도는 스레드가 없을 때 부른다.
         * @return 송신 속도 계수(`NetEndpointDesc::_sendThrottle`)가 틀리면 오류 로그와 false 이고 아무것도 바꾸지 않는다(고정 속도로 대신 열지 않는다).
         */
        [[nodiscard]] bool initialize( INetTransport* pTransport, const NetEndpointDesc& settings ) SW_EXCLUDES_LOCK( _mutex );
        [[nodiscard]] bool listen() SW_EXCLUDES_LOCK( _mutex );
        [[nodiscard]] bool connect( const NetConnectDesc& desc ) SW_EXCLUDES_LOCK( _mutex );
        /**
         * @brief 비동기로 연결하고, 연결되거나 실패(거절, 정원 초과, 타임아웃, 끊김)하면 채워지는 future 를 돌려줍니다.
         * @details 시작부터 실패하면 이미 채워진 future(Rejected)를 돌려준다.
         *          결과와 `then` 후속 작업은 그 일을 처리한 스레드(`update` 나 `disconnect` 를 부른 쪽)에서 잠금을 푼 뒤에 채운다.
         *          다시 `connect` 하면 앞의 future 는 Requested 로 끝난다.
         */
        TaskFuture<NetConnectResult> connectAsync( const NetConnectDesc& desc ) SW_EXCLUDES_LOCK( _mutex );
        /** @brief 소켓에서 받고(잠금 밖), 패킷 처리와 타임아웃 확인과 보낼 패킷 생성을 하고(잠금 안), 보냅니다(잠금 밖). 한 번에 한 스레드만 부른다. */
        void update( MonotonicNanoseconds now ) SW_EXCLUDES_LOCK( _mutex );
        /**
         * @brief 받을 데이터그램이 생기거나, 다음 갱신 시각(`UpdateSchedule` — 재전송 · 타임아웃 · 유지)이 되거나, 다른 스레드가 보낼 것을 넣거나(`wake`),
         *        @p maxWait 가 지날 때까지 잠듭니다. `update` 를 도는 스레드가 부릅니다(@p now 는 `update` 와 같은 시계).
         * @details 기다리는 동안만 보내기 · 연결이 전송을 깨운다 — 게임 스레드가 직접 `update` 하는 엔드포인트는 깨우기 시스템 호출을 내지 않는다.
         *          자는 시간을 정하는 것과 "기다리는 중" 표시를 한 잠금 안에서 해서, 그 사이에 넣은 메시지의 깨움을 잃지 않는다.
         */
        bool waitForReceive( MonotonicNanoseconds now, Duration maxWait ) SW_EXCLUDES_LOCK( _mutex );
        /** @brief `waitForReceive` 에서 자는 스레드를 깨웁니다(`NetEndpointThread::stop`). */
        void wake() SW_EXCLUDES_LOCK( _mutex );
        /** @brief 이 스레드를 `update` 스레드 역할의 소유자로 정합니다(`NetEndpointThread` 가 스레드를 시작할 때). Debug 가 `update` 진입에서 스레드를 확인한다. */
        void attachUpdateThread() { _updateThread.attachToCurrentThread(); }
        /** @brief `update` 스레드 역할을 놓습니다(그 스레드가 끝날 때) — 다음에 `update` 를 부르는 스레드가 받는다. */
        void detachUpdateThread() { _updateThread.detach(); }

        /**
         * @brief 지금까지 보내기 큐에 넣은 메시지의 종류별 셈을 @p outTable 에 더합니다(`send` 가 연결마다 센다 — 받은 쪽 셈은 `NetMessageRouter::getTypeStats`).
         * @details 큐에 넣은 것을 센다. 대역폭에 막혀 늦게 나가거나 다시 보낸 바이트는 연결 통계(`NetConnectionStats`)의 몫이다. 잠금을 잡고 표 하나(4 KiB)를 더한다 — `net.stats` 처럼 느리게 묻는 쪽이 쓴다.
         */
        void addSentTypeStats( NetMessageTypeStatsTable& outTable ) const SW_EXCLUDES_LOCK( _mutex ) override;
        void disconnect( int32 connectionID, NetLinger linger ) SW_EXCLUDES_LOCK( _mutex ) override;
        /** @brief 모든 연결을 비우지 않고 바로 닫습니다 — 엔드포인트를 없애기 직전이라 비울 `update` 가 더 돌지 않는다. */
        void disconnectAll() SW_EXCLUDES_LOCK( _mutex );
        /**
         * @brief 쌓인 연결 사건과 받은 메시지를 잠금 한 번에 모두 꺼냅니다. @p outInbound 를 비운 뒤 채우며, 사건이 메시지보다 앞에 옵니다.
         * @details 메시지는 연결 번호 순이고, 한 연결 안에서는 채널 값 순(신뢰 순서, 신뢰 순서 없음, 순서만, 비신뢰)이다.
         *          꺼낸 메시지는 모두 게임 스레드가 아직 끊김을 모르는 연결의 것이다. 게임이 스스로 끊은 연결의 받은 메시지는 닫을 때 지우고,
         *          상대 · 회선이 끝낸 연결이 남긴 메시지는 먼저 넘긴 뒤 그 끊김 사건을 다음 꺼내기로 미룬다(슬롯 번호는 그때까지 붙잡혀 있다).
         *          그래서 사건을 먼저 처리해도 끊긴 연결의 메시지나, 같은 슬롯에 새로 연결된 클라이언트의 메시지를 옛 연결의 상태로 읽지 않는다.
         */
        void pollInbound( NetInbound& outInbound ) SW_EXCLUDES_LOCK( _mutex ) override;

        bool               isServer() const SW_EXCLUDES_LOCK( _mutex ) override;
        NetConnectionState getConnectionState( int32 connectionID ) const SW_EXCLUDES_LOCK( _mutex ) override;
        /** @brief 연결 통계의 사본입니다. 연결돼 있지 않으면 false 를 반환합니다. 다른 스레드가 `update` 하는 중에도 안전합니다. */
        [[nodiscard]] bool tryGetConnectionStats( int32 connectionID, NetConnectionStats& outStats ) const SW_EXCLUDES_LOCK( _mutex ) override;
        NetAddress         getConnectionAddress( int32 connectionID ) const SW_EXCLUDES_LOCK( _mutex ) override;
        int32              getConnectedCount() const SW_EXCLUDES_LOCK( _mutex ) override;
        /** @brief 클라이언트에서 서버가 준 자기 번호(서버 쪽 연결 ID)를 반환합니다. 연결 전이면 비어 있습니다. */
        [[nodiscard]] optional<int32> getClientIndex() const SW_EXCLUDES_LOCK( _mutex ) override;
        void                          collectConnected( vector<int32>& outListConnection ) const SW_EXCLUDES_LOCK( _mutex ) override;
        /** @brief 서버에서 인증기가 이 연결에 지정한 주체(로그인 계정)를 반환합니다. 없으면 0 입니다. */
        uint64 getConnectionPrincipal( int32 connectionID ) const SW_EXCLUDES_LOCK( _mutex ) override;
        /** @brief 운영 셈 한 벌(버린 패킷 · 인증 실패 · 재전송 거절 · 연결 수)을 잠금 한 번에 읽습니다(서버 지표가 틱마다 샤드마다 읽는다 — `NetSessionSubsystem`). */
        NetEndpointCounters getCounters() const SW_EXCLUDES_LOCK( _mutex );
        /**
         * @brief 이 연결이 포화됐는가입니다. 대역폭 토큰을 다 썼거나 앞 패킷이 비신뢰 메시지를 다 싣지 못했으면 true 입니다. 연결돼 있지 않으면 false 입니다.
         * @details 키트는 포화된 연결에 이번 틱의 비신뢰 복제(위치 · 효과)를 건너뛴다. 쌓아 두면 늦은 것이 몰려 나간다. 언리얼 `UNetConnection::IsNetReady` 가 거짓인 자리이다.
         */
        bool isConnectionSaturated( int32 connectionID ) const SW_EXCLUDES_LOCK( _mutex ) override;

        /**
         * @brief 받은 패킷의 연결 값 @p token 을 슬롯 @p pSlot 과 견줘 받을지 정합니다. 평문 길(`handlePayloadPacket`)과 봉인 길(`queueSealedPacket`)이 함께 쓰는 판정이다.
         * @details 운영은 봉인 길, 시나리오 테스트는 평문 길을 타므로 판정을 길마다 따로 두면 한쪽만 고쳐져도 테스트가 잡지 못한다.
         *          봉인 패킷(@p bSealed)은 키가 준비된 암호 상태가 있는 슬롯만, 평문 패킷은 암호 상태가 없는 슬롯만 받는다. 시계 · 잠금이 없는 순수 함수다.
         * @param pSlot 주소로 찾은 슬롯(봉인 길의 서버는 연결 값으로 다시 찾은 슬롯). 없으면 nullptr.
         */
        [[nodiscard]] static PayloadTokenResult classifyPayloadToken( NetPeerRole role, PacketType type, const NetEndpointSlot* pSlot, uint32 token, bool bSealed );
        /** @brief 패킷 체크섬입니다(헤더 값을 먼저 섞은 `Hasher` 값의 아래 32 비트). 테스트와 진단 도구가 고친 패킷의 체크섬을 다시 맞출 때 씁니다. */
        static uint32 computePacketChecksum( uint32 headerID, const uint8* pBody, int32 size );

    protected:
        /**
         * @brief 한 엔드포인트 잠금 안에서 대상의 연결마다 넣고, 깨우기는 잠금을 놓은 뒤 한 번 합니다. 키트는 `send` 를 부른다.
         * @details 보호 구역이다. 입구는 공개 `send` 하나이고, 샤드 묶음(`ShardedNetPeers`)도 샤드마다 `send` 를 불러 인자 검사를 한 번 더 치른다(샤드 수만큼이라 작다).
         */
        int32 sendTo( NetSendTarget target, NetChannelType channel, const uint8* pData, int32 size, NetSendMode mode ) SW_EXCLUDES_LOCK( _mutex ) override;

    private:
        /**
         * @brief 막 다녀간 살아 있는 슬롯을 다시 볼 시각입니다 — 타임아웃 · 연결 재요청 · 보낼 간격 중 이른 것. 시계 · 잠금이 없는 순수 함수다.
         * @details 한가하면 유지 간격, 보낼 것 · 확인을 기다리는 신뢰 메시지(재전송)가 있으면 보내기 간격이다. 받은 패킷 · 넣은 메시지는 `NetSlotTable::markDue` 로
         *          앞당기므로, 그 밖의 길로 보낼 것이 생겨도 늦는 것은 유지 간격까지다.
         * @param timeout 이 연결의 타임아웃(상대의 디버거 대기를 반영한 값).
         */
        FUNCTION( TestCallable )
        static MonotonicNanoseconds computeNextDueTime( MonotonicNanoseconds now, const NetEndpointSlot& slot, const NetEndpointDesc& settings, Duration timeout );
        /** @brief 지금 @p now 에서 @p nextUpdateTime 까지 잘 시간입니다. 0 과 @p maxWait 사이로 자른다(지난 기한은 0, 기한 없음은 상한). 순수 함수다. */
        FUNCTION( TestCallable )
        static Duration computeWait( MonotonicNanoseconds now, MonotonicNanoseconds nextUpdateTime, Duration maxWait );

    private:
        /** @brief 보낼 데이터그램 하나입니다. 바이트는 `OutgoingBatch::_bytes` 의 [_offset, _offset + _size) 범위입니다. */
        struct OutgoingDatagram
        {
            NetAddress _to{};
            int32      _offset{ 0 };
            int32      _size{ 0 };
        };

        /**
         * @brief 받은 데이터그램 하나에 되보낼 수 있는 몫입니다 — 그 데이터그램의 주소로만, 받은 바이트 수까지만 보낸다.
         * @details UDP 의 보낸 주소는 누구나 위조할 수 있어, 확인하지 않은 주소에 받은 것보다 많이 보내면 남을 때리는 증폭기가 된다(RFC 9000 8.1).
         *          QUIC 은 인증서 때문에 3 배까지 주고 요청을 1200 바이트로 채우는데, 이 핸드셰이크의 답은 요청보다 크지 않아 1 배로 좁혔다.
         *          받은 데이터그램으로만 만들고 복사하지 못하므로(옮기면 앞의 것은 빈다) 몫이 늘지 않는다.
         */
        class ReplyAllowance
        {
        public:
            explicit ReplyAllowance( const NetReceivedDatagram& received )
                : _to{ received._from }
                , _remainingBytes{ static_cast<int32>( received._buffer.size() ) }
            {
            }
            ReplyAllowance( ReplyAllowance&& other ) noexcept
                : _to{ other._to }
                , _remainingBytes{ other._remainingBytes }
            {
                other._remainingBytes = 0;
            }
            ~ReplyAllowance() = default;

            ReplyAllowance( const ReplyAllowance& )            = delete;
            ReplyAllowance& operator=( const ReplyAllowance& ) = delete;
            ReplyAllowance& operator=( ReplyAllowance&& )      = delete;

            const NetAddress& getAddress() const { return _to; }
            /** @brief @p byteCount 만큼 씁니다. 남은 몫보다 크면 false 이고 쓰지 않는다 — 보내지 않는 것이 답이다(상대가 다시 묻는다). */
            [[nodiscard]] bool tryConsume( int32 byteCount )
            {
                if ( byteCount > _remainingBytes )
                    return false;
                _remainingBytes -= byteCount;
                return true;
            }

        private:
            NetAddress _to;
            int32      _remainingBytes;
        };

        /**
         * @brief 잠금 안에서 쌓고 잠금 밖에서 보내는 배치입니다. 둘을 swap 해서 할당 없이 넘깁니다.
         * @details 주소를 바로 받지 않는다 — 확인된 상대(연결 슬롯)나 받은 데이터그램의 몫(`ReplyAllowance`)으로만 넣는다. 확인하지 않은 주소로 더 보내는 코드를 쓸 수 없다.
         */
        class OutgoingBatch
        {
        public:
            /** @brief @p slot 의 상대에게 보낼 @p size 바이트의 자리입니다. 다음 호출 전에 채운다. */
            uint8* addDatagram( const NetEndpointSlot& slot, int32 size ) { return append( slot._address, size ); }
            /** @brief 받은 데이터그램에 답할 @p size 바이트의 자리입니다. 몫을 넘으면 nullptr 이고 넣지 않는다. */
            [[nodiscard]] uint8* addReply( ReplyAllowance& inoutReply, int32 size ) { return inoutReply.tryConsume( size ) ? append( inoutReply.getAddress(), size ) : nullptr; }

            const vector<OutgoingDatagram>& getDatagramList() const { return _listDatagram; }
            const uint8*                    getData( const OutgoingDatagram& datagram ) const { return _bytes.data() + datagram._offset; }
            void                            reserveBytes( size_t byteCount ) { _bytes.reserve( byteCount ); }
            void                            clear()
            {
                _listDatagram.clear();
                _bytes.clear();
            }
            void swap( OutgoingBatch& other ) noexcept
            {
                _listDatagram.swap( other._listDatagram );
                _bytes.swap( other._bytes );
            }

        private:
            uint8* append( const NetAddress& to, int32 size )
            {
                const size_t offset = _bytes.size();
                _bytes.resize( offset + static_cast<size_t>( size ) );
                _listDatagram.push_back( OutgoingDatagram{ to, static_cast<int32>( offset ), size } );
                return _bytes.data() + offset;
            }

        private:
            vector<OutgoingDatagram> _listDatagram{};
            vector<uint8>            _bytes{};
        };

        /** @brief 끝난 비동기 연결입니다. 잠금 밖에서 채웁니다. */
        struct FinishedConnect
        {
            TaskPromise<NetConnectResult> _promise{};
            NetConnectResult              _result{};
        };

        /**
         * @class OutgoingPacketWriter
         * @brief 보낼 패킷의 본문을 쓰고 헤더(헤더 값 · 체크섬)를 붙여 보낼 배치에 쌓습니다. 부르는 쪽이 잠금을 놓은 뒤 `takeBatch` 로 꺼낸 배치를 보냅니다.
         * @details 본문을 `begin` 이나 `getBody` 로 쓰고 `send`(연결된 상대) · `reply`(받은 데이터그램의 몫 안에서)로 넣는다. 헤더 값은 여기서만 고른다 — 요청 · 거절은 고정 값, 나머지는 프로토콜 ID 다.
         */
        class OutgoingPacketWriter
        {
        public:
            OutgoingPacketWriter();
            /** @brief 쌓인 배치를 비우고 버퍼를 미리 잡습니다. */
            void       reset();
            void       setPacketProtocolID( uint32 protocolID ) { _protocolID = protocolID; }
            uint32     getPacketProtocolID() const { return _protocolID; }
            BitWriter& getBody() { return _body; }
            /** @brief 본문을 비우고 종류를 쓴 뒤 이어 쓸 쓰개를 돌려줍니다. */
            BitWriter& begin( PacketType type );
            /** @brief 지금 본문에 헤더를 붙인 데이터그램의 바이트 수입니다. */
            int32 getFramedSize() const;
            /** @brief 지금 본문을 연결 슬롯의 상대에게 보냅니다. */
            void send( const NetEndpointSlot& slot );
            /** @brief 지금 본문으로 답합니다. 받은 바이트보다 크면 보내지 않습니다. */
            void reply( ReplyAllowance& inoutReply );
            /** @brief 연결 슬롯의 상대에게 제어 패킷을 보냅니다. */
            void sendControl( const NetEndpointSlot& slot, PacketType type, uint64 valueA, uint64 valueB );
            /** @brief 받은 패킷에 제어 패킷으로 답합니다(주소를 확인하기 전의 답은 모두 이 길이다). */
            void replyControl( ReplyAllowance& inoutReply, PacketType type, uint64 valueA, uint64 valueB );
            /** @brief 연결 요청을 거절합니다. 이유, 이 엔드포인트의 프로토콜 ID, 요청에 든 클라이언트 솔트(위조 거절을 걸러 내는 값)를 싣습니다. */
            void replyDenied( ReplyAllowance& inoutReply, NetDisconnectReason reason, uint64 clientSalt );
            /** @brief 앞서 만든 데이터그램 @p datagram 을 그대로 답합니다. 받은 바이트보다 크면 false 이고 보내지 않습니다. */
            [[nodiscard]] bool replyDatagram( ReplyAllowance& inoutReply, const vector<uint8>& datagram );
            /** @brief 방금 넣은 데이터그램이 @p to 로 가는 것이면 그 바이트이고, 아니면 비어 있습니다. 다음 것을 넣기 전까지만 유효하다. */
            vector_reference<const uint8> findLastDatagram( const NetAddress& to ) const;
            /** @brief 쌓인 배치를 @p outBatch 로 옮깁니다(버퍼를 맞바꿔 할당이 없다). */
            void takeBatch( OutgoingBatch& outBatch );

        private:
            /** @brief 제어 패킷의 본문을 씁니다. 끊김은 연결 값 하나만 싣는다 — 닫힌 연결에 되보내는 알림이 가장 작은 데이터 패킷보다 크지 않게. */
            void   writeControl( PacketType type, uint64 valueA, uint64 valueB );
            uint32 getHeaderID( PacketType type ) const { return isHandshakeFramed( type ) ? NetProtocol::kHandshakeID : _protocolID; }
            void   replyFramed( ReplyAllowance& inoutReply, uint32 headerID );
            /** @brief 본문에 헤더(헤더 값과 체크섬)를 붙여 @p pPacket(`getFramedSize` 바이트)에 씁니다. */
            void writeFrame( uint8* pPacket, uint32 headerID ) const;

        private:
            OutgoingBatch _batch;      ///< 쌓인 보낼 데이터그램
            BitWriter     _body;       ///< 보낼 패킷의 몸. 평문 방식에서는 메시지 평문이 실려 비밀 쓰개(`BitWriter::makeSecret`)로 둔다.
            uint32        _protocolID; ///< 요청 · 거절이 아닌 패킷의 헤더 값
        };

        /**
         * @class ClientConnection
         * @brief 클라이언트가 건 연결 하나의 자격 · 서버가 준 번호 · 기다리는 비동기 결과입니다. 셋은 함께 생기고(`begin`) 함께 끝난다(`close`).
         * @details 자격은 키를 유도할 때까지만 쓴다. 수락되거나 닫히면 지워 프로세스 메모리에 남기지 않는다.
         */
        class ClientConnection
        {
        public:
            /** @brief 새 연결을 겁니다. 자격은 복사하므로 부른 쪽의 것은 이 호출 뒤에 없어져도 됩니다. 앞 연결의 번호는 잊습니다. */
            void begin( const NetConnectCredentials* pCredentials );
            /** @brief 이 연결의 결과를 받을 future 를 만듭니다. 앞의 것은 부르는 쪽이 `finish` 로 끝낸 뒤다. */
            TaskFuture<NetConnectResult> createFuture();
            /** @brief 서버가 번호 @p clientIndex 로 받아들였습니다. */
            void accept( int32 clientIndex );
            /** @brief 기다리는 비동기 결과가 있으면 @p reason 으로 끝냅니다. 값은 잠금을 놓은 뒤 채운다(`takeFinished`). */
            void finish( NetDisconnectReason reason );
            /** @brief 연결이 끝났습니다. 번호와 자격을 지우고 기다리는 결과를 @p reason 으로 끝냅니다. */
            void close( NetDisconnectReason reason );
            /** @brief 끝난 비동기 결과를 @p outListFinished 로 옮깁니다. */
            void takeFinished( vector<FinishedConnect>& outListFinished );
            /** @brief 자격을 제시하는 연결인가입니다(토큰 결속). */
            bool                         hasCredentials() const { return _credentials._tokenSize > 0; }
            const NetConnectCredentials& getCredentials() const { return _credentials; }
            optional<int32>              getClientIndex() const { return _clientIndex; }

        private:
            TaskPromise<NetConnectResult> _promise{};      ///< 기다리는 비동기 연결(`_bPending`)
            vector<FinishedConnect>       _listFinished{}; ///< 끝난 비동기 연결. 잠금을 푼 뒤 채운다
            NetConnectCredentials         _credentials{};
            optional<int32>               _clientIndex{}; ///< 서버가 준 자기 번호. 연결됐을 때만 있다
            uint8                         _bPending{ SW_FALSE };
        };

        /**
         * @class UpdateSchedule
         * @brief 다음 갱신 시각과, 그 시각까지 자는 네트워크 스레드를 깨울지입니다.
         * @details 자는 동안만 깨움을 남긴다 — 게임 스레드가 직접 `update` 하는 엔드포인트는 깨우기 시스템 호출을 내지 않는다.
         */
        class UpdateSchedule
        {
        public:
            void setNextUpdateTime( MonotonicNanoseconds nextUpdateTime ) { _nextUpdateTime = nextUpdateTime; }
            /** @brief 다음 갱신 시각을 @p dueTime 으로 앞당깁니다(다른 스레드가 보낼 것을 넣었거나 연결을 시작했다). 네트워크 스레드가 자는 중이면 깨움을 남긴다. */
            void requestWake( MonotonicNanoseconds dueTime );
            /** @brief 남은 깨움이 있으면 지우고 true 입니다. 깨우기(시스템 호출)는 잠금을 놓은 뒤 한다. */
            [[nodiscard]] bool consumeWakeRequest();
            /** @brief 자기 시작합니다. 잘 시간을 돌려줍니다. 이 뒤에 앞당기는 쪽은 깨운다. */
            Duration beginWait( MonotonicNanoseconds now, Duration maxWait );
            void     endWait();

        private:
            MonotonicNanoseconds _nextUpdateTime{ MonotonicNanoseconds::min() }; ///< 살아 있는 연결의 가장 이른 기한. 연결이 없으면 `max()`, `update` 전이면 `min()`
            uint8                _bWaiting{ SW_FALSE };                          ///< 네트워크 스레드가 `waitForReceive` 에서 자는 중이다
            uint8                _bWakeRequested{ SW_FALSE };                    ///< 잠금을 놓은 뒤 전송을 깨워야 한다
        };

        struct ControlPacket;
        /** @brief 버전과 상관없는 고정 헤더(`NetProtocol::kHandshakeID`)로 싸는 패킷입니다. 요청과 거절뿐이며, 두 패킷의 배치는 버전이 바뀌어도 그대로 둡니다. */
        static bool isHandshakeFramed( PacketType type ) { return type == PacketType::ConnectRequest || type == PacketType::Denied; }

        /**
         * @brief 잠금 안에서 슬롯 · 연결 값을 확인하고 잠금 밖에서 열 암호화 데이터그램 하나입니다(감사 N-8).
         * @details 본문 포인터는 `_listReceived` 의 버퍼라 그 묶음을 처리하는 동안 그대로다. 평문은 `SealedPacketOpener` 의 아레나 [_plainOffset, _plainOffset + _plainSize) 이다.
         */
        struct SealedDatagram
        {
            ReplyAllowance                        _reply;                ///< 보낸 주소와 되보낼 몫(연 뒤에 경로 확인을 이 몫으로 보낸다)
            const uint8*                          _pBody{ nullptr };     ///< 체크섬 헤더 뒤의 본문
            uint64                                _connectionToken{ 0 }; ///< 확인한 때의 연결 값. 연 뒤에 슬롯이 아직 이 연결인지 본다
            optional<NetPacketSealer::OpenResult> _result{};             ///< 비어 있으면 받는 키가 없었다(그사이 닫혔다)
            int32                                 _bodySize{ 0 };
            int32                                 _slotIndex{ 0 };
            int32                                 _plainOffset{ 0 };
            int32                                 _plainSize{ 0 };
            PacketType                            _type{ PacketType::Payload };
        };

        /** @brief `update` 스레드가 쥔 슬롯 하나의 받는 방향 암호 상태와 그 연결 값입니다. */
        struct ReceiveCryptSlot
        {
            NetReceiveCryptContext _context{};
            uint64                 _connectionToken{ 0 };
        };

        /** @brief 닫혔거나 버린 암호화 연결입니다. 다음 `update` 가 같은 연결 값을 가진 받는 키를 지운다. */
        struct ClosedReceiveCryptEntry
        {
            uint64 _connectionToken{ 0 };
            int32  _slotIndex{ 0 };
        };

        /**
         * @class SealedPacketOpener
         * @brief `update` 스레드가 잠금 밖에서 암호화 데이터그램을 여는 곳입니다. 받는 방향 키, 이번 묶음의 데이터그램, 연 평문을 들고 있습니다.
         * @details 받는 키를 이 스레드만 만지므로 복호에 잠금이 없다. 다른 스레드가 연결을 닫으면 `ClosedReceiveCryptEntry` 만 남기고, 이 스레드가 `releaseKey` 로 지운다.
         */
        class SealedPacketOpener
        {
        public:
            /** @brief 키를 막 만든 슬롯의 받는 방향 상태를 가져옵니다. 슬롯에는 보내는 쪽만 남습니다. */
            void installKey( int32 slotIndex, NetEndpointSlot& slot );
            /** @brief 닫힌 연결의 받는 키를 지웁니다. 그 슬롯을 다음 연결이 받았으면 둡니다. */
            void releaseKey( const ClosedReceiveCryptEntry& closed );
            void add( SealedDatagram&& sealed ) { _listSealed.push_back( std::move( sealed ) ); }
            /** @brief 넣은 데이터그램을 모두 엽니다. 결과와 평문 자리는 데이터그램마다 적습니다. */
            void open( uint32 protocolID );
            /** @brief 처리한 묶음을 비우고 평문을 지웁니다. */
            void                    clear();
            vector<SealedDatagram>& getSealed() { return _listSealed; }
            const uint8*            getPlain( const SealedDatagram& sealed ) const { return _openedBytes.data() + sealed._plainOffset; }

        private:
            vector<SealedDatagram>   _listSealed{};       ///< 이번 묶음에서 열 데이터그램
            SecretBuffer             _openedBytes{};      ///< 이번 묶음에서 연 평문(아레나). 묶음마다 지운다
            vector<ReceiveCryptSlot> _listReceiveCrypt{}; ///< 슬롯 번호마다 받는 방향 암호 상태
        };

        /** @brief 끊김 알림을 보내고 닫은 연결입니다. 상대가 아직 보내면 알림을 다시 보낸다. */
        struct ClosingRecord
        {
            vector<uint8>        _datagram{}; ///< 보낸 끊김 알림 그대로(봉인된 채 — 키는 닫을 때 지웠다)
            NetAddress           _address{};
            uint32               _connectionToken{ 0 }; ///< 데이터 패킷에 실리는 연결 값(아래 32 비트)
            MonotonicNanoseconds _expireTime{};
            MonotonicNanoseconds _nextSendTime{};
        };

        /** @brief 끊김 알림을 보내고 닫은 연결의 표입니다. 닫힌 줄 모르는 상대에게 알림을 언제 다시 보낼지 정합니다(간격을 두고, 정한 시간까지만). */
        class ClosingConnectionTable
        {
        public:
            static constexpr size_t kMaxClosingCount = 64; ///< 넘으면 가장 오래된 것을 버린다(그 상대는 타임아웃으로 안다)

            /** @brief 표를 비우고 기록을 들고 있을 시간과 다시 보내는 간격을 정합니다. */
            void initialize( Duration holdTime, Duration resendInterval );
            void add( const NetAddress& address, uint32 connectionToken, vector_reference<const uint8> datagram, MonotonicNanoseconds now );
            /** @brief 그 연결의 알림을 지금 다시 보낼 때면 기록이고, 모르는 연결이거나 아직이거나 지났으면 nullptr 입니다. 보냈으면 `markResent` 를 부른다. */
            [[nodiscard]] ClosingRecord* findDue( const NetAddress& address, uint32 connectionToken, MonotonicNanoseconds now );
            void                         markResent( ClosingRecord& inoutRecord, MonotonicNanoseconds now ) const { inoutRecord._nextSendTime = now + _resendInterval; }

        private:
            vector<ClosingRecord> _listRecord{}; ///< 오래된 것이 앞
            Duration              _holdTime{};
            Duration              _resendInterval{};
        };

        /** @brief 키 교환 · 증명 확인까지 간 챌린지 값 하나입니다. */
        struct ConsumedChallenge
        {
            uint64                         _token{ 0 };
            MonotonicNanoseconds           _expireTime{};
            NetDisconnectReason            _deniedReason{ NetDisconnectReason::None }; ///< 거절로 끝났으면 그 이유. 되풀이한 응답에 계산 없이 같은 거절을 다시 보낸다
            bool                           _bOpenedSlot{ false };                      ///< 슬롯을 열었다. 목록이 차면 이것은 마지막에 버린다
            optional<MonotonicNanoseconds> _recheckTime{};                             ///< 인증기가 보류했다(`NetAuthenticationResult::Pending`). 이 시각 뒤에 되풀이한 응답은 다시 묻고, 그 전 것은 계산 없이 버린다
        };

        /**
         * @class ConsumedChallengeTable
         * @brief 이미 쓴 챌린지 값의 표입니다(서버). 값이 유효한 동안(`NetChallenge::kTimeStep` 둘) 같은 응답은 다시 계산하지 않는다(일회용).
         * @details 응답은 인증 없는 평문이라 엿본 응답을 옛 주소로 되풀이할 수 있다. 기억하지 않으면 타임아웃으로 닫힌 슬롯이 그 응답으로 다시 열리고,
         *          거절된 응답 하나로 X25519 · HKDF 를 몇 번이고 시킬 수 있다(QUIC 도 토큰 재사용을 막거나 제한해야 한다, RFC 9000 8.1.4).
         */
        class ConsumedChallengeTable
        {
        public:
            /// 넘으면 슬롯을 열지 못한 것 가운데 가장 오래된 것을 버린다. 실패한 응답을 쏟아 슬롯을 연 값을 밀어내지 못하게 한다(밀려난 값은 엿본 응답으로 슬롯을 다시 연다)
            static constexpr size_t kMaxConsumedCount = 1024;

            void clear() { _listConsumed.clear(); }
            /** @brief @p token 이 @p now 에 아직 유효한, 이미 쓴 값이면 그 기록이고 아니면 nullptr 입니다. */
            [[nodiscard]] ConsumedChallenge* find( MonotonicNanoseconds now, uint64 token );
            /** @brief @p token 을 쓴 값으로 기록하고 그 기록을 돌려줍니다. 다음 기록을 넣기 전까지만 참조가 유효하다. */
            ConsumedChallenge& consume( MonotonicNanoseconds now, uint64 token );

        private:
            vector<ConsumedChallenge> _listConsumed{}; ///< 오래된 것이 앞
        };

        /** @brief 주소(`NetAddress::makeLimitKey`)마다 인증 실패를 세어, 몫을 다 쓴 주소는 인증기를 부르지 않고 거절하게 합니다(서버). */
        class AuthFailureLimiter
        {
        public:
            void clear() { _mapBucket.clear(); }
            /** @brief 주소 @p remote 가 실패 몫을 다 썼으면 true 입니다. */
            [[nodiscard]] bool isLimited( const NetAddress& remote, MonotonicNanoseconds now ) const;
            void               recordFailure( const NetAddress& remote, MonotonicNanoseconds now );

        private:
            unordered_map<uint64, TokenBucket> _mapBucket{};
        };

        /** @brief 쓴 챌린지의 응답을 @p reason 으로 거절하고 그 이유를 기록에 남깁니다(되풀이한 응답에 같은 거절을 보낸다). */
        void denyConsumedResponse( const ControlPacket& packet, ConsumedChallenge& inoutConsumed, NetDisconnectReason reason ) SW_REQUIRES_LOCK( _mutex );

        // 아래 함수는 모두 잠금을 잡은 채로 부른다.
        /** @brief `classifyPayloadToken` 의 판정대로 응답을 다시 보내거나 끊김을 알리거나 버리고, 받을 패킷이면 true 입니다(평문 길 · 봉인 길이 함께 쓴다). */
        [[nodiscard]] bool acceptPayloadToken( MonotonicNanoseconds now, ReplyAllowance& inoutReply, PacketType type, NetEndpointSlot* pSlot, uint32 token, bool bSealed ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 받은 데이터그램 하나의 헤더와 종류를 검사하고 종류별 처리로 넘깁니다. 틀린 패킷은 `_counters` 로만 셉니다. 암호화 데이터는 `_opener` 에 모읍니다. */
        void handlePacket( MonotonicNanoseconds now, const NetReceivedDatagram& datagram ) SW_REQUIRES_LOCK( _mutex, _updateThread );
        /** @brief 암호화하지 않은 데이터 패킷의 연결 값을 확인하고 본문을 연결에 넘깁니다. */
        void handlePayloadPacket( MonotonicNanoseconds now, ReplyAllowance& inoutReply, const optional<int32> slotIndex, BitReader& reader ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 받아들인 패킷의 평문(디버거 대기 비트 + 연결 본문)을 연결에 넘기고, 읽었으면 수신 시각과 상대의 디버거 대기를 적습니다. 평문 길 · 봉인 길이 함께 쓴다. */
        void readConnectionPacket( MonotonicNanoseconds now, NetEndpointSlot& slot, BitReader& reader ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 제어 패킷을 종류별로 처리합니다(핸드셰이크 · 거절 · 끊기). */
        void handleControlPacket( PacketType type, const ControlPacket& packet, BitReader& reader ) SW_REQUIRES_LOCK( _mutex, _updateThread );
        /** @brief 서버가 연결 요청에 답합니다. 프로토콜이 다르면 거절, 빈 슬롯이 없으면 가득 참, 아니면 챌린지를 보냅니다. */
        void handleConnectRequest( const ControlPacket& packet ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 서버가 챌린지 응답을 확인하고 슬롯을 할당해 수락합니다. 이미 연결된 주소의 같은 응답이면 수락만 다시 보냅니다. */
        void handleChallengeResponse( const ControlPacket& packet, BitReader& reader ) SW_REQUIRES_LOCK( _mutex, _updateThread );
        /** @brief 기한이 된 살아 있는 슬롯만 돌며 타임아웃 · 재요청 · 보내기를 하고 다음 기한을 정합니다(`NetSlotTable::collectDueSlots`). 끝에 다음 갱신 시각을 정합니다. */
        void updateSlots( MonotonicNanoseconds now ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 클라이언트가 챌린지 응답을 보냅니다. 암호화 방식이면 공개 키를, 토큰 결속이면 토큰과 증명 태그를 함께 싣습니다. */
        void sendChallengeResponse( NetEndpointSlot& slot ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 서버가 챌린지 응답에 수락으로 답합니다. 암호화 방식이면 공개 키와 키 확인 태그를 함께 싣습니다. */
        void replyAccepted( ReplyAllowance& inoutReply, int32 slotIndex ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 서버가 응답의 공개 키, 토큰, 증명을 읽고 검증해 키를 만들고 인증기가 지정한 주체를 @p outPrincipalID 에 담습니다. 틀리면 거절을 보내고(이유는 @p inoutConsumed 에 남긴다) false 를 반환합니다. */
        [[nodiscard]] bool acceptSecureResponse( BitReader& reader, const ControlPacket& packet, ConsumedChallenge& inoutConsumed, unique_ptr<NetSlotSecurity>& outSecurity,
                                                 uint64& outPrincipalID ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 클라이언트가 수락의 공개 키와 키 확인 태그를 읽고 키를 만듭니다. 틀리면 연결을 닫고 false 를 반환합니다. */
        [[nodiscard]] bool acceptSecureAccepted( BitReader& reader, NetEndpointSlot& slot, int32 slotIndex, uint32 serverIndex ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 봉인하는 종류인가입니다(데이터 · 끊기 · 경로 확인). */
        static bool isSealed( PacketType type ) { return type == PacketType::Payload || type == PacketType::Disconnect || type == PacketType::PathProbe; }
        /** @brief 새 주소에서 온 진짜 패킷입니다 — 그 주소로 경로 확인을 보냅니다(재요청 간격마다 한 번). */
        void probePath( MonotonicNanoseconds now, NetEndpointSlot& slot, ReplyAllowance& inoutReply ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 연 경로 확인을 처리합니다 — 클라이언트는 그대로 되돌리고, 서버는 묻고 있던 주소에서 온 같은 값이면 연결을 그 주소로 옮깁니다. */
        void handlePathProbe( int32 slotIndex, const NetAddress& from, const uint8* pPlain, int32 plainSize ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 봉인하는 종류의 패킷 본문을 `_outgoing` 에 만듭니다(@p pPlain 을 봉인). 봉인 번호가 다 떨어졌으면 false 입니다. */
        [[nodiscard]] bool writeSealed( NetEndpointSlot& slot, PacketType type, const uint8* pPlain, int32 plainSize ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 암호화 방식의 데이터 패킷과 끊기 패킷(헤더 8바이트 뒤의 본문)의 슬롯 · 연결 값을 확인해 `_opener` 에 넣습니다. 여는 것은 잠금 밖(`SealedPacketOpener::open`)이다. */
        void queueSealedPacket( MonotonicNanoseconds now, PacketType type, ReplyAllowance&& reply, optional<int32> slotIndex, const uint8* pBody, int32 bodySize ) SW_REQUIRES_LOCK( _mutex, _updateThread );
        /** @brief 잠금 밖에서 연 데이터그램 하나를 처리합니다. 슬롯이 그사이 닫혔거나 다른 연결이면 버립니다. */
        void handleOpenedPacket( MonotonicNanoseconds now, SealedDatagram& sealed ) SW_REQUIRES_LOCK( _mutex, _updateThread );
        /** @brief 암호화 연결이면 그 받는 키를 다음 `update` 가 지우도록 남깁니다(어느 스레드든 — 받는 키는 `update` 스레드만 만진다). */
        void addClosedReceiveCrypt( int32 slotIndex, const NetEndpointSlot& slot ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 슬롯 표를 @p slotCount 개 빈 슬롯으로 다시 채웁니다. 살아 있던 암호화 연결은 받는 키를 지우도록 남깁니다. */
        void resetSlots( int32 slotCount ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 이 엔드포인트의 기능 마스크(`NetProtocolFeature`)입니다. 역할과 자격이 정해진 뒤(listen, connect) 프로토콜 ID에 섞습니다. */
        NetProtocolFeature computeFeatureMask() const SW_REQUIRES_LOCK( _mutex );
        bool               isEncrypted() const SW_REQUIRES_LOCK( _mutex ) { return _settings._security._mode == NetSecurityMode::Encrypted; }
        /** @brief 패킷 하나를 씁니다. 대역폭 토큰이 남아 있으면 메시지까지 싣고, 다 썼으면 헤더(확인)만 싣습니다. 보낸 바이트만큼 토큰에서 뺍니다. */
        void sendPayload( MonotonicNanoseconds now, NetEndpointSlot& slot ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 지난 충전 이후 흐른 시간만큼 대역폭 토큰을 채웁니다. 상한은 보내기 간격 두 번어치이고, 최소 패킷 하나 크기입니다. */
        void refillSendCredit( MonotonicNanoseconds now, NetEndpointSlot& slot ) const SW_REQUIRES_LOCK( _mutex );
        /** @brief 디버거 대기를 알릴지 다시 정합니다(디버거는 1초마다 확인). 알리는 중에 `update` 사이가 벌어졌으면 그 시간만큼 연결 시계를 앞으로 밀습니다(가상 시계). */
        void updateDebugHold( MonotonicNanoseconds now ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 이 연결에 쓸 시한(수신 · 신뢰 전송)을 반환합니다. 상대가 디버거 대기를 알렸다면(개발 빌드) `_debugHoldTimeout` 와 @p timeout 중 큰 쪽입니다. */
        Duration computeTimeout( const NetEndpointSlot& slot, Duration timeout ) const SW_REQUIRES_LOCK( _mutex );
        void     closeSlot( int32 slotIndex, NetDisconnectReason reason, bool bNotifyRemote ) SW_REQUIRES_LOCK( _mutex );
        bool     startConnect( const NetConnectDesc& desc ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 게임 스레드가 꺼낸 Disconnected 사건의 슬롯을 다시 줄 수 있게 합니다(`NetEndpointSlot::_bReleasePending`). */
        void releaseDisconnectedSlots( const vector<NetEndpointEvent>& listEvent ) SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief @p event 가 끊김 사건이고 그 연결이 받아 둔 메시지를 남겼으면(`NetSlotTable::closeKeepingReceived`) @p outInbound 에 덧붙입니다.
         * @return 덧붙인 메시지가 있으면 true 입니다 — 부르는 쪽(`pollInbound`)이 그 사건을 다음 꺼내기로 미룬다.
         */
        bool appendClosedInbound( const NetEndpointEvent& event, NetInbound& outInbound ) SW_REQUIRES_LOCK( _mutex );
        /** @brief @p connection 의 받은 메시지를 채널 값 순으로 모두 꺼내 @p outInbound 의 아레나 뒤에 덧붙입니다. */
        static void appendReceivedMessages( int32 connectionID, NetConnection& connection, NetInbound& outInbound );
        /** @brief 연결 하나에 넣습니다. 창이 찼을 때 할 일은 @p mode 가 정한다. */
        bool sendLocked( int32 connectionID, NetChannelType channel, const uint8* pData, int32 size, NetSendMode mode ) SW_REQUIRES_LOCK( _mutex );
        void takePending( OutgoingBatch& outBatch, vector<FinishedConnect>& outListFinished ) SW_REQUIRES_LOCK( _mutex );

        // 잠금 밖에서 부른다.
        /** @brief `takePending` 으로 꺼낸 배치를 보내고 비동기 연결 결과를 전달합니다. */
        static void sendTakenBatch( INetTransport* pTransport, const OutgoingBatch& batch, vector<FinishedConnect>& listFinished );
        static void wakeTransport( INetTransport* pTransport );
        static void deliverFinished( vector<FinishedConnect>& listFinished );

    private:
        PROPERTY( NoSave )
        mutable mutex                                           _mutex;                  ///< 아래 상태 전부. 잠금 밖 전용이라고 적은 것은 제외한다. 테스트가 개발 구성 칸으로 읽어 잠그고 `_bDebugHold` 를 본다.
        NetSlotTable _slotTable                                 SW_GUARDED_BY( _mutex ); ///< 연결 슬롯과 주소 맵.
        NetChallenge _challenge                                 SW_GUARDED_BY( _mutex ); ///< 챌린지 값의 비밀 키와 솔트 수열.
        NetPacketSealer _sealer                                 SW_GUARDED_BY( _mutex ); ///< 암호화 방식의 봉인(스크래치 버퍼를 다시 쓴다). 열기는 잠금 밖 static 이다.
        vector<NetEndpointEvent> _listEvent                     SW_GUARDED_BY( _mutex );
        OutgoingPacketWriter _outgoing                          SW_GUARDED_BY( _mutex ); ///< 보낼 패킷과 프로토콜 ID.
        ClientConnection _client                                SW_GUARDED_BY( _mutex ); ///< 클라이언트 전용.
        UpdateSchedule _schedule                                SW_GUARDED_BY( _mutex );
        atomic<uint32>                                          _updateDepth;                   ///< `update` 를 두 스레드가 동시에 부르는 실수를 잡는다.
        ThreadRole                                              _updateThread;                  ///< `update` 를 도는 스레드 역할 — 아래 넷은 그 스레드만 잠금 밖에서 만진다(잠금이 아니라 분석용 능력)
        vector<NetReceivedDatagram> _listReceived               SW_GUARDED_BY( _updateThread ); ///< 잠금 밖에서 받은 배치(버퍼를 다시 쓴다).
        OutgoingBatch _flushBatch                               SW_GUARDED_BY( _updateThread ); ///< 잠금 밖에서 보내는 배치.
        vector<FinishedConnect> _listDeliver                    SW_GUARDED_BY( _updateThread );
        SealedPacketOpener _opener                              SW_GUARDED_BY( _updateThread );
        vector<ClosedReceiveCryptEntry> _listClosedReceiveCrypt SW_GUARDED_BY( _mutex ); ///< 닫힌 암호화 연결. 다음 `update` 가 그 받는 키를 지운다.
        BitWriter _plainWriter                                  SW_GUARDED_BY( _mutex ); ///< 암호화에서 NetConnection 이 쓴 평문 패킷. 비밀 쓰개(`BitWriter::makeSecret`)라 패킷마다 지운다.
        AuthFailureLimiter _authFailureLimiter                  SW_GUARDED_BY( _mutex ); ///< 서버 전용.
        vector<NetAddress> _listHandshakeComplete               SW_GUARDED_BY( _mutex ); ///< 잠금 안에서 접속을 받은(수락 · 경로 옮김) 주소. `update` 가 잠금을 놓은 뒤 전송에 알린다(`INetTransport::markHandshakeComplete`).
        ClosingConnectionTable _closingTable                    SW_GUARDED_BY( _mutex );
        ConsumedChallengeTable _consumedTable                   SW_GUARDED_BY( _mutex ); ///< 서버 전용.
        NetEndpointDesc _settings                               SW_GUARDED_BY( _mutex );
        NetMessageTypeStatsTable _sentTypeStats                 SW_GUARDED_BY( _mutex ); ///< `sendLocked` 가 큐에 넣은 메시지마다 더한다.
        vector<int32> _listDueSlot                              SW_GUARDED_BY( _mutex ); ///< `updateSlots` 가 이번에 볼 슬롯 번호(버퍼를 다시 쓴다).
        INetTransport* _pTransport                              SW_GUARDED_BY( _mutex );
        NetEndpointCounters _counters                           SW_GUARDED_BY( _mutex ); ///< 누적 셈만 여기 든다. 연결 수는 `getCounters` 가 슬롯 표에서 채운다.
        uint64 _mismatchLogCount                                SW_GUARDED_BY( _mutex );
        PROPERTY( NoSave )
        DevCounter                                 _slotVisitCount;         ///< `updateSlots` 가 들여다본 슬롯 수의 합(테스트가 개발 구성 칸으로 읽는다 — 기한이 된 연결만 보는지 확인하는 진단, 감사 N-8). 테스트만 읽어 `DevCounter` 로 두고 Shipping 은 세지 않는다.
        MonotonicNanoseconds _lastUpdateTime       SW_GUARDED_BY( _mutex ); ///< 지난 `update` 의 시각. min() 이면 아직 호출한 적이 없다(가상 시계가 멈춘 시간을 측정할 때 쓴다).
        MonotonicNanoseconds _nextDebuggerPollTime SW_GUARDED_BY( _mutex ); ///< 디버거가 붙었는지 다시 확인할 시각.
        atomic<uint32>                             _idleWake;               ///< 전송이 없을 때 `waitForReceive` 가 잠드는 워드 — `wake` 가 1 로 올리고 깨운다.
        NetPeerRole _role                          SW_GUARDED_BY( _mutex );
        PROPERTY( NoSave )
        uint8 _bDebugHold SW_GUARDED_BY( _mutex ); ///< 지금 디버거 대기를 알린다(데이터 패킷의 비트).
    };
} // namespace sw
