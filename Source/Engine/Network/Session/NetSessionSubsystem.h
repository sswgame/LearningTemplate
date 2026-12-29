/**
 * @file NetSessionSubsystem.h
 * @brief 게임 인스턴스의 네트워크 역할을 정의합니다.
 * @details 서버면 UDP 포트를 열고(`NetEndpoint::listen`), 클라이언트면 서버에 붙는다(`NetEndpoint::connectAsync`).
 *          언리얼의 넷 드라이버(`?listen`, `open <주소>`)와 Godot 의 `SceneMultiplayer` 에 해당한다.
 *          역할은 게임 코드가 아니라 실행 인자가 정하므로, 어느 게임이든(키트가 없는 Empty 도) 서버나 클라이언트로 뜬다.
 *          장르별 복제(클라이언트-서버, 락스텝, MMO)는 키트가 `getRouter()` 에 처리기를 달고 `getPeers()` 로 보낸다.
 *
 *          - 전용 서버(`Server`): 서버 설정(`ServerConfig::_gamePort` · `_listenAddress`)의 게임 포트를 늘 연다(언리얼 전용 서버와 같다).
 *            설정은 전용 서버가 호스트 범위에 빌려 건 `const ServerConfig` 를 `engine::EngineScopeUtil::findSubsystem` 으로 찾아 받는다(서버 서비스 문맥은 서버 전용이라 보지 않는다). 포트 0 은 운영체제가 고른 포트다(한 기계에서 서버를 여럿 띄우는 테스트).
 *            게임 인스턴스가 설 때는 소켓만 묶고, 전용 서버가 온라인 키트(인증기 · 점검 표)를 세운 뒤 `startListening` 으로 접속을 받는다.
 *          - 포트 샤딩(`ServerConfig::_gamePortShardCount` N): 샤드마다 소켓 · `NetEndpoint` · 네트워크 스레드가 하나씩 선다 — `_gamePort` 부터 N 개의 연이은 포트,
 *            리눅스에서 `_bGamePortReuse` 면 한 포트에 `SO_REUSEPORT` 소켓 N 개(커널이 4-튜플로 나눈다). 키트는 샤드를 모른다 — `getPeers()` 가 연결 ID 에
 *            샤드 번호를 접어 넣은 묶음(`ShardedNetPeers`)이다. 어느 샤드 포트로 붙을지는 서버 배정(`ServerDescriptor::pickPort`)이 계정마다 정한다.
 *            샤드 여럿에 포트 0 은 받지 않는다(연이은 포트가 배정의 계약이다).
 *          - 서버(개발 덮어쓰기): 개발 도구가 건 기동 덮어쓰기(`setLaunchOverride` — `Dev/Tools/Network/NetListenLaunchSubsystem` 의 `-gv_netListenPort`)로 연다. 리슨 호스트(`App`)는
 *            이 길뿐이고, 전용 서버에서는 설정보다 우선한다. 배포에는 개발 도구가 없어 이 길도 없다 — 평문 리슨은 루프백 · 개발 빌드로만 남긴다(U4).
 *          - 브라우저 클라이언트: UDP 소켓이 없어 스트림(WebSocket)으로 붙는다(`NetSessionParams::_bStreamLink` — UDP 없는 플랫폼의 기본값). 서버는 `ServerConfig::_gameStreamPort` 를
 *            켜면 UDP 샤드 뒤에 스트림 샤드(`StreamNetTransport`)를 더 세운다 — 엔드포인트 · 키트 · 접속 티켓은 UDP 와 같은 길이다. WebTransport 는 서버에 HTTP/3 가 없어 두지 않는다.
 *          - 클라이언트: `-gv_netConnectAddress=<호스트:포트>` 로 붙는다(Shipping 에도 있다). 호스트는 이름이어도 된다(`PlatformSocketUtil::tryResolveAddress` — HTTP 클라이언트와 같은 해석기,
 *            기동 때 한 번 막고 푼다). 포트를 빼면 `kDefaultPort` 를 쓴다. 풀리지 않으면 기동 오류다. 이 길은 자격 없이 붙는다 — 접속 티켓을 요구하는 서버
 *            (`ServerConfig::_bGameConnectTicket`)는 거절한다. 그 서버에는 로그인 뒤 `tryMakeTicketClientParams` 의 인자로 `initialize` 해 붙는다.
 *          - 전용 서버가 아니고 인자도 없으면 세션을 열지 않는다. 혼자 하는 게임은 이전과 같이 동작한다.
 *          - 인자 · 설정이 틀렸거나 고른 역할을 열지 못하면 게임 인스턴스가 기동을 멈춘다(`NetSessionLaunch::Invalid`) — 혼자 하는 게임으로 대신 뜨지 않는다.
 *
 *          클라이언트는 연결이 시간 초과로 끝나면 다시 시도한다. 서버를 같이 띄우면 클라이언트가 먼저 설 수 있기 때문이다.
 *          거절이나 버전 불일치는 한 번 알리고 멈춘다.
 *
 *          네트워크 스레드(`NetEndpointThread`)가 받기, 확인, 재전송, 유지를 맡는다.
 *          게임 스레드는 프레임마다 `update` 로 연결 이벤트와 받은 메시지를 처리기에 나눠 준다.
 *          연결과 끊김은 로그를 한 줄씩 남기며(`Net session client N connected`, `Net session connected to …`),
 *          멀티 프로세스 재생과 테스트가 이 줄로 접속을 확인한다.
 *
 *          샤드 전송은 건 데코레이터(`setTransportDecorator`)로 감쌀 수 있다 — 개발 도구가 회선 흉내(`NetEmulationTransport`, 시작 값 `-gv_netEmulation*`,
 *          실행 중 `net.emulation`)를 건다. 개발 명령 `net.disconnect` · `net.reconnect` · `net.traffic` 은 기능 옆 `NetSessionSubsystem.cpp` 다(에디터 Multiplayer 창 Conditions 탭이 표준 입력으로 보낸다).
 *          `net.stats` 는 연결 · 트래픽 수치 한 줄(`NetStatsReport`)을 답한다(Profiler 탭이 0.5 초마다 묻는다).
 *          운영 지표(감사 N-7): 전용 서버가 건 레지스트리(`linkMetricRegistry`)에 샤드 라벨(`shard`)로 연결 수 · 거절 · 인증 실패 · 재생 거절 · 끊김 사유별 수를 올리고 `update` 마다 채운다
 *          (언리얼 NetDriver 통계 · 유니티 Transport NetworkMetrics 의 자리). 끊김 사유 시리즈는 `NetDisconnectReason` 의 열거에서 만든다 — 사유를 더하면 저절로 는다.
 *          접속 로그의 클라이언트 주소는 가린 형식(`NetAddress::toMaskedString`)이다.
 *          배포 빌드에는 개발 도구가 없어 감싸지 않는다.
 *
 *          서버 틱(서버 디버깅 S7): 전용 서버가 틱마다 `finishServerTick` 으로 방금 끝낸 틱 번호를 이력에 남기고 모두에게 보내고(비신뢰 순서, 엔진 영역 `NetSessionMessage`),
 *          클라이언트는 가장 새 번호를 `tryGetServerTick` 으로 답한다. 클라이언트는 이 번호로 자기 씬 해시를 이력에 남겨(`StateHashHistorySubsystem`) 서버 이력과 비교한다.
 *          번호는 메시지가 닿은 때의 것이라, 복제 지연이 있는 키트에서는 서버가 멈춘 동안(`pause` · `step`)이나 결정적 키트(락스텝)에서 두 이력이 맞는다.
 *
 *          수명: 엔진 서브시스템이다(엔진 서비스 표의 `NetSessionSubsystem`). 게임 인스턴스가 처음 설 때 `openFromLaunch` 로 열고, 게임 모듈 핫 리로드로
 *          인스턴스가 다시 서도 닫지 않는다 — 세션 코드와 소켓이 게임 모듈 밖(엔진)에 있어 연결이 리로드를 넘어간다(언리얼 넷 드라이버가 게임 코드가 아닌
 *          월드 소유인 것과 같은 자리). 엔진이 내려갈 때 닫는다.
 * @warning 리로드로 다시 선 키트는 이미 붙은 연결의 `Connected` 사건을 받지 못한다 — 처리기를 단 뒤 `getPeers().collectConnected` 로 받는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Task/TaskFuture.h"

#include "Engine/Base/Frame/EngineFrameHooks.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Network/Session/NetConnectSecurity.h"
#include "Engine/Network/Session/NetMessageBodyCodec.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Connection/ShardedNetPeers.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/Message/NetStatsReport.h"
#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/NetConnectionState.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Network/Transport/PlatformSocketUtil.h"
#include "Foundation/Reflection/ReflectionMacros.h"

/** @brief 클라이언트가 서버에 붙었을 때 남기는 줄의 로그 id 입니다. 에디터 멀티플레이 세션이 자식 클라이언트의 이 줄로 접속을 안다(`EditorNetPlaySessionSubsystem`). */
#define SW_LOG_ID_NET_SESSION_CONNECTED "Net.SessionConnected"
/** @brief 붙어 있던 클라이언트가 서버를 잃었을 때 남기는 줄의 로그 id 입니다. 에디터 멀티플레이 세션이 이 줄로 그 클라이언트를 붙은 수에서 뺀다. */
#define SW_LOG_ID_NET_SESSION_LOST_SERVER "NetSessionSubsystem.NetSessionLostServer"

namespace sw
{
    struct EngineFrameContext;
    struct EngineFrameHooks;
    struct NetEmulationReport;
    struct NetStatsReport;
    struct ServerConfig;

    class Component;
    class MetricCounter;
    class MetricGauge;
    class MetricRegistry;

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

    /** @brief 세션을 여는 인자입니다. */
    struct NetSessionParams
    {
        NetEndpointDesc  _hostSettings{};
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
        bool             _bLocalPlayer{ false };                               ///< 서버 — 이 프로세스에서 플레이하는 사람이 있다(리슨 호스트). 전용 서버가 아닌 프로세스의 기동 덮어쓰기만 켠다(`makeLaunchParams`)
        bool             _bStreamLink{ PlatformSocketUtil::kHasUDP == false }; ///< 클라이언트 — UDP 대신 스트림(TCP · WebSocket)으로 붙는다. 기본은 UDP 가 없는 플랫폼(웹)만
        /**
         * @brief 클라이언트 — 연결 때 내미는 접속 티켓입니다. 비어 있지 않으면 `_hostSettings._security` 가 암호화여야 합니다(`NetSessionSubsystem::tryMakeTicketClientParams` 가 둘을 함께 채운다).
         * @details 티켓을 내미는 클라이언트와 받는 서버는 프로토콜 id 의 기능 비트가 같아야 붙는다 — 자격 없이 붙는 클라이언트는 티켓 서버에 `SecurityMismatch` 로 거절된다.
         */
        NetConnectCredentials _credentials{};
    };

    /**
     * @brief 기동 상태가 세션에 대해 정한 것입니다(`NetSessionSubsystem::makeLaunchParams`).
     * @details 틀린 인자 · 설정은 "세션 없음" 과 다른 값이다 — 고른 역할을 열지 못한 게임을 혼자 하는 게임으로 띄우지 않는다.
     */
    ENUM()
    enum class NetSessionLaunch : uint8
    {
        None = 0, ///< 실행 인자도 서버 문맥도 없다 — 혼자 하는 게임
        Open,     ///< 인자가 정해졌다 — 이 인자로 연다
        Invalid,  ///< 실행 인자나 서버 설정이 틀렸다(로그를 남겼다) — 게임 인스턴스를 세우지 않는다
    };

    /** @brief 서버가 클라이언트에 알리는 끊김 사유입니다(`NetSessionSubsystem::sendShutdownNotification`). 선 형식이라 등록 열거자 밖 값은 본문 읽기가 거절한다. */
    ENUM()
    enum class NetShutdownReason : uint8
    {
        ServerRestart = 0, ///< 오케스트레이터의 종료 신호(재배포 · 스케일 인) — 곧 다시 뜬다. 클라이언트는 다시 접속을 시도해도 된다
        Maintenance,       ///< 점검으로 내려간다 — 점검이 끝날 때까지 다시 붙지 말라
        ServerStopped,     ///< 운영자가 내렸다(콘솔 · 관리 채널)
    };

    /** @brief 서버 종료 통지입니다. @p _graceSeconds 는 서버가 남은 접속을 기다려 주는 최대 시간으로 0 이면 바로 내려간다. 메시지 본문(`NetSessionShutdownNotificationMessage`)이기도 하다. */
    REFLECT()
    struct NetShutdownNotification
    {
        REFLECT_BODY();
        PROPERTY()
        NetShutdownReason _reason{ NetShutdownReason::ServerRestart };
        PROPERTY()
        uint32 _graceSeconds{ 0 };
    };

    /** @brief 서버 틱(서버 → 모두) 본문입니다 — 방금 끝낸 서버 틱 번호. */
    REFLECT()
    struct NetServerTickBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint64 _tick{ 0 };
    };

    /**
     * @brief 합성 해시 한 줄(클라이언트 → 서버) 본문입니다. 에셋 정체성(`AssetGUID` 의 두 반쪽)과 합성 결과 해시(`Hash::compute( 글, TextCase::Exact )`)를 싣는다.
     * @details 경로 대신 GUID 를 실어 줄 크기가 경로 길이에 매이지 않는다. 받는 쪽은 자기 색인(`AssetIndex::resolve`)으로 경로를 찾고, 모르는 GUID 면 그 연결을 끊는다.
     */
    REFLECT()
    struct NetAssetDigestBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint64 _guidHigh{ 0 };
        PROPERTY()
        uint64 _guidLow{ 0 };
        PROPERTY()
        uint64 _hash{ 0 };
    };

    /** @brief `net.traffic` 부하 본문의 상한입니다. */
    struct NetTrafficLimit
    {
        static constexpr int32 kMaxPaddingBytes = 1000; ///< 종류 바이트와 길이 칸을 더해도 메시지가 조각나지 않는다(`NetConnection::kMaxSingleMessageSize`)
    };

    /** @brief `net.traffic` 부하 본문입니다. 크기만 뜻이 있어 0 으로 채운다. */
    REFLECT()
    struct NetTrafficBody
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = NetTrafficLimit::kMaxPaddingBytes, Min = 0, Max = 255 )
        vector<uint8> _padding{};
    };

    class INetTransport;

    /** @brief 샤드 전송 데코레이터 — 샤드 번호와 안쪽 전송(소켓)을 받아 감싼 전송을 돌려준다(nullptr 이면 감싸지 않는다). */
    using NetSessionTransportDecoratorDelegate = Delegate<unique_ptr<INetTransport>( int32 shardIndex, INetTransport& inner )>;
    /** @brief 기동 덮어쓰기 — 실행 인자 · 서버 설정보다 먼저 세션 인자를 정한다. `None` 이면 덮어쓰지 않고 원래 길로 간다(@p outParams 는 그대로 둔다). */
    using NetSessionLaunchOverrideDelegate = Delegate<NetSessionLaunch( NetSessionParams& outParams )>;

    /**
     * @struct NetSessionMessage
     * @brief 엔진 세션이 쓰는 메시지 종류입니다(영역 `NetMessageRange::kEngine` — 키트 · 게임 영역과 겹치지 않는다). 값은 와이어 형식이라 바꾸면 `NetWireVersion::kCore` 를 올린다.
     */
    struct NetSessionMessage
    {
        static constexpr uint32 kMaxDigestPerPoll = 4096; ///< 한 연결이 `poll` 한 번에 보내는 합성 줄 상한 — 접속하자마자 모두 보내므로 연결의 총 상한(`AssetDigestComparer::kMaxLinesPerPeer`)과 같다

        using Table = NetMessageTable<NetMessageRange::kEngine,
                                      // 서버 → 모두. 방금 끝낸 서버 틱 번호
                                      NetMessageBodyDesc<struct NetSessionServerTickMessage, 0x00, NetMessageDirection::ToClient, NetChannelType::UnreliableSequenced, NetServerTickBody>,
                                      // 서버 → 모두. 서버가 내려가기 시작한다 — 사유 + 기다려 주는 시간(초)
                                      NetMessageBodyDesc<struct NetSessionShutdownNotificationMessage, 0x01, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, NetShutdownNotification>,
                                      // 클라이언트 → 서버(신뢰 순서). 로드 축 조건 · 덮어쓰기 층에 기댄 합성 한 줄씩 — 에셋 GUID(varuint 둘) + 합성 결과 해시(varuint,`Hash::compute( 글, TextCase::Exact )`). 접속하자마자 모두 보내고, 붙은 뒤 새로 읽거나 바뀐 합성을 그때마다 보낸다.
                                      // 서버가 같은 에셋을 다르게 합성했고 유예(`gv_netAssetDigestGraceSeconds`)가 지나도 다르면(품질 축이 시뮬레이션 값을 건드렸다 · 다른 모드 층) 그 연결을 끊는다. 일관성 검사이지 부정행위 방지가 아니다(클라이언트가 거짓을 보낼 수 있다).
                                      NetLimitedMessageDesc<NetMessageBodyDesc<struct NetSessionAssetDigestMessage, 0x02, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, NetAssetDigestBody>, kMaxDigestPerPoll>,
                                      // `net.traffic` 부하 메시지입니다. 처리기가 없어 받는 쪽 라우터가 버린다.
                                      // 재전송 수치를 보려고 신뢰 메시지를 흘리는 용도다 — 키트가 없는 게임(Hub)의 세션은 연결 유지 패킷만 오가서 다시 보낼 것이 없다.
                                      // 0x0F 는 라우터의 판 알림 종류다(`NetMessageRange::kRouterWireVersionType`) — 예전에 여기 있어 받는 라우터가 부하 메시지를 판 알림으로 읽었다(표가 이제 컴파일 오류로 막는다).
                                      NetHandledMessageDesc<NetMessageBodyDesc<struct NetSessionTrafficMessage, 0x0E, NetMessageDirection::Both, NetChannelType::ReliableOrdered, NetTrafficBody>, void>>;
    };

    /**
     * @brief 전역 세션의 와이어 버전에 섞는 것들입니다. 0 인 칸은 섞지 않는다(그 칸이 없는 실행의 와이어 버전은 바뀌지 않는다).
     * @details 섞는 규칙은 `NetSessionSubsystem::combineWireContent` 하나다 — 새로 섞을 것(키트 메시지 표 판 등)은 이 구조체에 칸을 더하고 그 함수에서 섞는다.
     */
    struct NetSessionWireContent
    {
        uint64 _contentConfigHash{ 0 };    ///< 콘텐츠 구성(켠 모드 등, `IContentConfiguration`)
        uint64 _replicatedSchemaHash{ 0 }; ///< 게임이 등록한 복제 타입의 스키마(`NetMessageChannel::computeSchemaHash`)

        bool operator==( const NetSessionWireContent& other ) const
        {
            return _contentConfigHash == other._contentConfigHash && _replicatedSchemaHash == other._replicatedSchemaHash;
        }
        bool operator!=( const NetSessionWireContent& other ) const { return ( *this == other ) == false; }
    };

    /**
     * @class NetSessionSubsystem
     * @brief 게임의 네트워크 호스트(포트 샤드마다 하나), 스레드, 메시지 라우터를 들고 있습니다. 엔진이 소유하고 게임 인스턴스가 열고 프레임마다 `update` 합니다.
     * @code
     *     NetSessionParams params;
     *     if ( session.openFromLaunch( wireContent ) == false ) return false; // 게임 인스턴스 initialize(이미 열렸으면 그대로, 틀린 인자면 멈춤)
     *     _subscription = session.getRouter().registerHandler( &replicationServer ); // 키트 — 보내기는 session.getPeers(). 구독이 사라지면 뗀다
     *     session.update();                                     // 프레임마다(게임 스레드)
     *     session.shutdown();
     * @endcode
     */
    REFLECT( DevReflect )
    class SW_API NetSessionSubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 네트워크 연결이다. 재생은 기록한 의도로 돈다
        SW_SUBSYSTEM_NAME( "NetSessionSubsystem", MemoryTag::EngineMisc );
        void        resetGameInstanceState( GameInstanceBoundary boundary ) override;
        const utf8* findGameInstanceStateName() const override;
        /** @brief 엔진 기동 때는 열지 않습니다 — 전용 서버의 서버 문맥은 게임 인스턴스 앞에 걸리므로 `openFromLaunch` 가 엽니다. */
        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        /**
         * @brief 세션을 닫습니다(엔진 종료의 앞 단계).
         * @details 연결의 봉인기(`INetAEAD`)는 암호 제공자의 모듈(GameFramework)이 만든 객체다 — 모듈 라이브러리가 내려간 뒤(`ModuleUnloadStage` 의 종료)에 닫으면 끊김 통지를 봉인하며 사라진 코드를 부른다.
         *          모든 서브시스템이 살아 있는 앞 단계에서 닫는다. 공용 모듈은 실행 중에 다시 읽히지 않으므로(`ModuleHotReloadManager` 가 거절한다) 종료만 본다.
         */
        void stopSubsystem() override { shutdown(); }
        void shutdownSubsystem() override { shutdown(); }
        /**
         * @brief `makeLaunchParams` 가 정한 역할(실행 인자, 없으면 전용 서버 설정)로 세션을 엽니다. 이미 열려 있으면 그대로 둡니다(리로드로 다시 선 게임 인스턴스).
         * @details 둘 다 없으면 열지 않고 true 다(혼자 하는 게임). 인자 · 설정이 틀렸거나 고른 역할을 열지 못하면(포트 사용 중) false 다 —
         *          게임 인스턴스는 기동을 멈춘다. 서버 · 클라이언트로 띄운 프로세스가 혼자 하는 게임으로 서 있으면 멀티 프로세스 재생과 테스트가 접속 줄을 기다리다 시간 초과로 진다.
         *          @p wireContent 는 이 실행의 콘텐츠 구성(켠 모드 등)과 복제 스키마이고 와이어 버전에 섞인다(`combineWireContent`) — 다른 상대는 핸드셰이크에서
         *          `VersionMismatch` 로 갈린다. 열린 세션을 이어받는 리로드가 다른 값이면 오류로 false 다(붙은 상대와 다른 콘텐츠 · 스키마로 계속 돌지 않는다).
         */
        [[nodiscard]] bool openFromLaunch( const NetSessionWireContent& wireContent );
        /** @brief 이 실행의 와이어 내용을 정합니다(`openFromLaunch` 가 부른다). 정하기 전에는 세션이 열리지 않는다 — 형식을 등록하기 전에 연 세션이 빈 내용으로 열려 상대와 다른 프로토콜이 되지 않게. */
        void setRunWireContent( const NetSessionWireContent& wireContent ) { _runWireContent = wireContent; }

        /** @brief 주소에 포트가 없을 때의 기본 게임 포트입니다. 언리얼 기본 포트와 같으며 `ServerConfig::_gamePort` 기본값도 같습니다. */
        static constexpr uint16 kDefaultPort = 7777;

        /** @brief @p composition 은 이 엔진의 합성 기록이다(코어 범위 — 이 세션보다 오래 산다). 서버가 받은 합성 줄을 맞댄다. */
        explicit NetSessionSubsystem( const AssetComposition& composition );
        ~NetSessionSubsystem() override;

        NetSessionSubsystem( const NetSessionSubsystem& )            = delete;
        NetSessionSubsystem& operator=( const NetSessionSubsystem& ) = delete;

        /**
         * @brief 접속 티켓을 내밀어 @p serverAddress 에 붙는 클라이언트 세션 인자를 만듭니다(OnlineKits F5 의 클라이언트 쪽).
         * @details 연결을 암호화하고 티켓의 세션 비밀에 묶는다. 주소는 서버 배정(`ServerDescriptor::pickPort`)이 정하고 티켓은 계정 키트의 `AccountClient::makeConnectCredentials` 가 만든다.
         *          그래서 실행 인자(`-gv_netConnectAddress`, 자격 없이 붙는 길)가 아니라 로그인 뒤 게임 코드가 이 인자로 `initialize` 한다.
         *          티켓이 비었거나 암호 제공자가 없으면(`getConnectSecurity().setProvider` 로 넣지 않았다) 오류 로그와 false 다 — 자격 없이 붙는 클라이언트로 대신 만들지 않는다.
         */
        [[nodiscard]] bool tryMakeTicketClientParams( const NetAddress& serverAddress, const NetConnectCredentials& credentials, NetSessionParams& outParams ) const;
        /**
         * @brief 클라이언트 세션을 여는 앞머리(`initialize`)의 알림입니다 — 앞 세션은 아직 닫히지 않았고 월드는 서버와 섞이기 전이다.
         * @details 게임 인스턴스가 혼자 하던 자리를 여기서 찍어 둔다 — 여는 길(온라인 흐름 · 개발 명령)마다 적지 않는다(언리얼 `UGameInstance::NotifyPreClientTravel`).
         */
        MulticastDelegate<void()>& onClientOpening() { return _onClientOpening; }
        /**
         * @brief 이 세션의 접속 보안 자리입니다 — 암호 제공자(게임 인스턴스가 넣는다)와 접속 인증기(서버 조립의 계정 키트가 묶는다).
         * @details 서버 설정 `_bGameConnectTicket` 이 켜졌을 때 `tryMakeServerParams` 가 이 자리를 세션의 인증기로 끼운다.
         */
        NetConnectSecurity& getConnectSecurity() { return _connectSecurity; }

        /**
         * @brief 소켓을 열고 역할을 시작합니다(서버는 샤드마다 listen, 클라이언트는 connectAsync). 하나라도 실패하면 연 것을 모두 닫고 로그를 남긴 뒤 false 를 반환합니다.
         * @details 와이어 버전에 이 실행의 와이어 내용(`openFromLaunch` 가 받은 것)을 섞는다 — 티켓으로 여는 세션이 빠뜨리면 같은 빌드의 서버와 `VersionMismatch` 로 갈린다.
         *          송신 상한과 속도 조절 계수는 @p requested 의 값 대신 엔진 설정 `_netSendThrottle` 이 정한다(`NetSendThrottleSettings`).
         */
        [[nodiscard]] bool initialize( const NetSessionParams& requested );
        /**
         * @brief `_bDeferListen` 으로 연 서버가 접속을 받기 시작합니다(샤드마다 `NetEndpoint::listen` 과 네트워크 스레드). 그 전에 온 패킷은 소켓에 쌓였다가 이때 읽힌다.
         * @details 기다리는 서버가 없거나, 티켓 게임 포트인데 인증기가 묶이지 않았으면(`NetConnectSecurity::registerAuthenticator`) 오류 로그와 false 이고 받지 않는다.
         *          묶이기 전에 받으면 모든 접속을 거절하는 포트가 되기 때문이다. 샤드를 시작하지 못하면 세션을 닫고 false 다.
         */
        [[nodiscard]] bool startListening();
        /** @brief `_bDeferListen` 으로 열고 아직 `startListening` 하지 않은 서버면 true 입니다. */
        bool isListenPending() const { return _state._deferredListen.has_value(); }
        /** @brief 모든 연결을 끊고 네트워크 스레드와 소켓을 닫습니다. 라우터의 처리기 등록도 모두 풀립니다(`NetMessageRouter::closeSession`). 두 번 불러도 됩니다. */
        void shutdown();
        /** @brief 쌓인 연결 이벤트와 받은 메시지를 처리기에 나눠 주고, 연결과 끊김을 로그에 남깁니다. 게임 스레드에서 프레임마다 부릅니다. */
        void update();
        /**
         * @brief 프레임 장벽이 있으면 네트워크 스레드 대신 게임 스레드가 엔드포인트를 엔진 시계로 돌립니다(재전송 · 타임아웃 · 유지가 시뮬레이션 시간을 읽는다). 장벽이 없으면 아무것도 하지 않습니다.
         * @details 호스트가 장벽 보고 앞에서 부르고(지난 프레임의 보낼 것을 소켓에 싣는다) `update` 가 받기 앞에서 부른다.
         */
        void pollTransport();

        bool           isActive() const { return _state._role != NetSessionRole::None; }
        NetSessionRole getRole() const { return _state._role; }
        /** @brief 세션이 서버(리슨 · 전용)로 열려 있으면 true 입니다. 호스트가 접속 수 · 종료 통지 · 페이싱을 볼 때 묻는다. */
        bool isListening() const { return _state._role == NetSessionRole::Server; }
        /** @brief 클라이언트가 붙은(붙는 중인) 서버 주소입니다. 클라이언트가 아니면 빈 주소입니다 — 다른 세션으로 옮겼다 돌아올 자리를 적어 둘 때 읽는다. */
        const NetAddress& getServerAddress() const { return _state._serverAddress; }
        /** @brief 클라이언트가 접속 티켓으로 붙은 세션이면 true 입니다 — 돌아올 때 새 티켓이 있어야 한다(티켓은 되쓰지 않는다). */
        bool isTicketBound() const { return _state._bTicketBound == SW_TRUE; }
        /** @brief 클라이언트의 접속 시도가 한 번이라도 실패했으면 true 입니다(시간 초과로 뒤에서 다시 시도하거나 거절). 붙은 뒤에도 남으므로 `getConnectedCount` 를 먼저 본다. 세션을 다시 열면 지워진다. */
        bool hasConnectFailed() const { return _state._bConnectFailureReported == SW_TRUE; }
        /**
         * @brief 서버가 없어진 까닭입니다 — 붙어 있던 서버를 잃었거나 서버가 거절했다. 붙는 중이거나(시간 초과는 다시 시도한다) 붙어 있으면 비어 있습니다.
         * @details 저절로 다시 붙지 않으므로 게임이 보고 정한다(`tryGetShutdownNotification` 의 사유와 함께). 남은 월드는 서버의 것이다(`SceneNetContextSubsystem::isServerWorld`).
         */
        const optional<NetDisconnectReason>& getLostReason() const { return _state._lostReason; }
        /** @brief 서버면 첫 샤드가 연 UDP 포트를 반환합니다(샤드 `n` 은 이 포트 + n, 한 포트를 나누면 모두 이 포트). 포트로 0 을 줬으면 운영체제가 고른 포트입니다. 클라이언트면 0 입니다. */
        uint16 getListenPort() const { return _state._listenPort; }
        /** @brief 포트 샤드 수입니다. 클라이언트와 샤딩하지 않는 서버는 1, 세션을 열지 않았으면 0 입니다. */
        int32 getShardCount() const { return static_cast<int32>( _listShard.size() ); }
        /** @brief 서버면 붙은 클라이언트 수(모든 샤드)를 반환하고, 클라이언트면 서버에 붙었을 때 1 을 반환합니다. */
        int32 getConnectedCount() const;
        /**
         * @brief 아직 정리가 남은 연결 수(모든 샤드)입니다 — 붙었거나 닫는 중이거나, 끊겼지만 그 사건을 `update` 가 처리기에 나눠 주지 않은 연결이다.
         * @details 서버를 내려도 되는지는 이것으로 본다. `getConnectedCount` 는 전송 스레드가 끊김을 받자마자 줄어, 그것으로 판정하면 마지막 접속자의
         *          끊김 처리(점수 · 상태 저장)가 돌기 전에 서버가 내려간다.
         */
        int32 getUnfinishedConnectionCount() const;
        /**
         * @brief 서버 운영 지표 레지스트리를 겁니다(전용 서버 조립이 게임 인스턴스보다 먼저 걸고, 레지스트리를 지우기 전에 `unlinkMetricRegistry` 로 푼다).
         * @details 서버 세션이 열려 있으면 곧바로, 아니면 다음 서버 `initialize` 가 샤드마다 시리즈를 올리고 `update` 가 채운다. 클라이언트 세션은 올리지 않는다.
         *          걸리지 않은 동안은 지표가 없는 실행(클라이언트 · 리슨 호스트 · 테스트)이다 — 레지스트리가 없는 서버 조립은 없다.
         */
        void linkMetricRegistry( MetricRegistry& registry );
        /** @brief 건 레지스트리를 풉니다(레지스트리가 지워지기 전). 들고 있던 시리즈를 버립니다. */
        void unlinkMetricRegistry();
        /** @brief 키트가 보내고 연결을 묻는 창구입니다(샤드 묶음 — 연결 ID 에 샤드 번호가 접혀 있다). 세션을 열지 않았으면 쓰면 안 됩니다(`isActive`). */
        INetPeers& getPeers() { return _peers; }
        /**
         * @brief 이 세션의 창구 · 라우터 · 역할을 씬의 넷 링크 값(`SceneNetContextSubsystem`)으로 묶습니다. 게임 인스턴스가 씬 매니저에 건다(`SceneSubsystem::setNetContext`) —
         *        네트워크 컴포넌트는 전역 세션이 아니라 자기 씬의 링크를 읽는다. 세션이 열려 있지 않으면(`isActive` 거짓) 쓰면 안 됩니다.
         */
        [[nodiscard]] SceneNetContext makeNetLink()
        {
            const bool bServer = _state._role == NetSessionRole::Server;
            return SceneNetContext{ &_peers, &_router, bServer ? NetPeerRole::Server : NetPeerRole::Client, _router.getSessionSerial(), bServer ? _state._bTicketBound : uint8{ SW_FALSE },
                                    _state._bLocalPlayer };
        }
        /** @brief 키트와 게임이 메시지 처리기를 다는 라우터입니다. `update` 가 모든 샤드를 poll 합니다. */
        NetMessageRouter& getRouter() { return _router; }
        /**
         * @brief 샤드 전송을 감싸는 데코레이터를 겁니다. 다음 `initialize` 가 샤드마다 부르고, 돌려준 전송을 그 샤드의 호스트가 쓴다(샤드가 소유 — 소켓보다 먼저 사라진다).
         * @details nullptr 을 돌려주면 감싸지 않는다. 개발 도구가 기동 확장에서 회선 흉내를 건다(엔진은 무엇인지 모른다 — 언리얼 PacketHandler 컴포넌트의 자리).
         */
        void setTransportDecorator( const NetSessionTransportDecoratorDelegate& decorator ) { _transportDecorator = decorator; }
        /** @brief 샤드 하나의 데코레이터입니다. 세션을 열지 않았거나 걸지 않았으면 nullptr 입니다. */
        INetTransport* findTransportDecorator( int32 shardIndex );
        /**
         * @brief 기동 덮어쓰기를 겁니다. 다음 `openFromLaunch` 가 실행 인자 · 서버 설정보다 먼저 묻는다.
         * @details 개발 도구가 기동 확장에서 리슨 포트 덮어쓰기를 건다(`setTransportDecorator` 와 같은 자리 — 엔진은 무엇인지 모른다). 배포에는 거는 쪽이 없다.
         */
        void setLaunchOverride( const NetSessionLaunchOverrideDelegate& launchOverride ) { _launchOverride = launchOverride; }

        /**
         * @brief 전용 서버 루프가 틱 @p tick 을 끝낼 때 부릅니다. 세션이 그 번호를 들고(`tryGetServerTick`), 로그의 틱 시계에 걸고, 상태 해시 이력이 켜져 있으면 그 번호로 씬 해시를 남긴 뒤 클라이언트에 번호를 보냅니다.
         *        서버 틱 번호를 받는 입구는 이것 하나다.
         * @details 이력의 틱과 보내는 틱이 한 값에서 나와야 클라이언트가 같은 번호로 자기 해시를 남긴다(S7). 언리얼 `UNetDriver::TickFlush` 자리다.
         *          번호는 비신뢰 순서로 가고 옛 번호는 받는 쪽이 버린다. 세션을 열지 않은 서버도 이력은 남긴다.
         */
        void finishServerTick( uint64 tick );
        /**
         * @brief 서버가 내려가기 시작함을 모든 클라이언트에 알립니다(신뢰 순서 — 서버 종료 드레인 O3). 서버가 아니면 아무 일도 없습니다.
         * @details 연결이 끊기기 전에 "왜" 를 전하는 길이다 — 끊김 패킷에는 사유가 실리지 않는다. 클라이언트는 `tryGetShutdownNotification` 로 읽고 사유에 맞게(재접속 · 점검 안내) 움직인다.
         */
        void sendShutdownNotification( const NetShutdownNotification& notification );
        /** @brief 클라이언트가 받은 서버 종료 통지입니다. 받지 못했거나 클라이언트가 아니면 false 입니다. 다시 접속하면 지워집니다. */
        [[nodiscard]] bool tryGetShutdownNotification( NetShutdownNotification& outNotification ) const;
        /**
         * @brief 클라이언트 호스트(App)의 프레임 훅입니다. 엔진이 기동 끝에 붙인다 — 전용 서버는 자기 틱 루프가 같은 일을 하므로(`ServerApp::run`) 붙이지 않는다.
         * @details 프레임 앞: 이 세션이 서버(리슨 호스트)이면 로그 줄마다 `[frame=N]` 을 붙이고(고정 틱이 없어 전용 서버의 `[tick=N]` 과 구분한다), 서버가 아니게 되면 뗀다.
         *          프레임 끝: 클라이언트 쪽 상태 해시 이력(서버 디버깅 S7, `-gv_stateHashHistory=N`)을 서버가 알린 틱 번호로 남긴다 — 서버 이력과 같은 틱끼리 비교한다(같은 틱은 한 번만 남는다).
         */
        [[nodiscard]] EngineFrameHooks makeClientHostFrameHooks();

        /** @brief 이쪽에서 모든 연결을 끊습니다(회선 조절의 "끊기"). 클라이언트는 저절로 다시 붙지 않습니다 — `reconnect` 를 부릅니다. */
        void disconnectPeers();
        /** @brief 끊긴 클라이언트가 서버에 다시 붙기 시작합니다. 서버이거나 이미 붙어 있거나 붙는 중이면 false 입니다. */
        [[nodiscard]] bool reconnect();
        /** @brief 연결들의 수치(다시 보냄 · 측정 손실 · RTT)를 보고에 모읍니다(`net.emulation stats` 의 연결 칸 — 흉내 칸은 흉내를 건 쪽이 채운다). */
        NetEmulationReport makeConnectionReport() const;
        /**
         * @brief 연결 통계와 라우터의 종류별 셈을 한 보고로 모읍니다(`net.stats` 의 답 — 에디터 Profiler 탭이 묻는다).
         * @details 이미 세고 있는 값을 읽는다(연결마다 `tryGetConnectionStats` 사본 하나). 복제 셈은 보고마다 "지난 보고 때 값"을 앞으로 옮기므로 const 가 아니다(묻는 쪽은 Profiler 탭 하나). 세션을 열지 않았으면 빈 보고입니다.
         */
        NetStatsReport makeStatsReport();
        /**
         * @brief @p component 가 사는 월드의 넷 링크(`SceneNetContextSubsystem`)가 이 세션의 창구일 때만 `setReplicaStats` 합니다. 월드에 붙은 복제 컴포넌트가 부르는 길입니다.
         * @details 표는 전역 세션의 것이라 하니스 · 에디터의 다른 월드(가상 서버 · 클라이언트) 셈은 올리지 않는다 — 같은 이름을 서로 덮는다.
         * @return 올렸으면 true 입니다. 다른 월드이거나 링크가 없으면 로그 없이 false 이고, 이름이 틀리면 `setReplicaStats` 처럼 경고와 false 입니다.
         */
        bool setWorldReplicaStats( const Component& component, string_view name, uint64 updateCount, uint64 byteCount );
        /** @brief 올릴 수 있는 이름의 수입니다(키트 수보다 넉넉하게 — 이름이 계속 늘면 결함이다). */
        static constexpr size_t kMaxReplicaSources = 32;

    private:
        /**
         * @brief 이 프로세스의 기동 상태에서 세션 인자를 만듭니다. 기동 덮어쓰기(`setLaunchOverride`)와 실행 인자(`-gv_netConnectAddress`)가 먼저이고, 없으면 전용 서버의
         *        서버 설정(`tryMakeServerParams`)입니다. 어느 것도 없으면 `None` 이며 세션을 열지 않습니다.
         * @details 덮어쓰기와 실행 인자가 둘 다 있거나, 덮어쓰기가 틀렸거나, 주소를 풀지 못하거나, 서버 설정이 틀리면 오류 로그와 `Invalid` 다 — 한쪽을 골라 대신 열지 않는다.
         */
        [[nodiscard]] NetSessionLaunch makeLaunchParams( NetSessionParams& outParams );
        /**
         * @brief 복제 키트가 이름 붙인 누적 셈(갱신 수 · 바이트)을 올립니다 — 스냅숏 크기 · 오브젝트별 복제 빈도처럼 공통 원천이 없는 값의 창구입니다.
         *        같은 이름을 다시 올리면 값을 덮고(누적값이므로 키트가 자기 합을 올린다), `makeStatsReport` 가 `replicas=` 칸에 상한(`NetStatsReport::kMaxReplicaEntry`) 안에서 싣는다.
         *        싣는 이름은 앞 절반이 "지난 보고 뒤 늘어난 바이트"가 큰 순서(Profiler 표의 초당 바이트와 같은 기준 — 총량이 작아도 지금 활발한 이름이 밀리지 않는다), 나머지가 누적 바이트가 큰 순서이다.
         * @details 읽는 쪽(에디터 Profiler 표, `EditorNetProfilerSample::computeReplicaRates`)과의 약속: 올린 값을 그대로 싣는다(키트가 다시 시작해 줄어든 값도 덮는다. 표는 줄어듦을 0 으로 읽는다).
         *          상위 상한 밖으로 밀렸다 돌아온 이름이나 처음 오른 이름은 표에서 한 번 0 이다(앞 보고에 없으면 기준선이 없다). 누적 값을 대신 눌러 앉히지 않는다.
         * @return 이름이 형식(`NetStatsReport::isValidReplicaName`)에 맞지 않거나, 올린 이름이 상한(`kMaxReplicaSources`)을 넘으면 false 입니다(조용히 버리지 않고 경고를 남긴다).
         */
        [[nodiscard]] bool setReplicaStats( string_view name, uint64 updateCount, uint64 byteCount );
        /**
         * @brief 와이어 버전 @p wireVersion 에 @p wireContent 의 칸을 차례로 섞습니다. 0 인 칸은 섞지 않는다 — 모드 · 복제 타입이 없는 실행의 와이어 버전은 바뀌지 않는다.
         * @details 언리얼이 콘텐츠 해시를 넷 버전에 섞는 자리(`FNetworkVersion::GetLocalNetworkVersionOverride`)와 같다(기억에 의존). 섞는 규칙은 이 함수 하나다.
         *          모드 구성 해시는 게임 인스턴스가 `IContentConfiguration::getContentConfigHash` 로 받아 `_contentConfigHash` 칸에 싣는다.
         */
        FUNCTION( TestCallable )
        static uint32 combineWireContent( uint32 wireVersion, const NetSessionWireContent& wireContent );
        /**
         * @brief 전용 서버 설정에서 서버 세션 인자를 만듭니다. `_listenAddress` 가 `127.0.0.1` 이면 루프백만, `0.0.0.0` 이면 모든 인터페이스입니다.
         * @details 다른 주소, 포트 범위 밖, 샤드 여럿에 포트 0, 샤드 여럿의 마지막 포트가 범위 밖, 리눅스가 아닌데 `_bGamePortReuse` 는 오류 로그와 false 입니다 —
         *          다른 값으로 대신 열지 않는다. 이 인자로 연 세션은 소켓만 묶고, 접속은 호스트가 `startListening` 을 부른 뒤에 받는다(`_bDeferListen`).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool tryMakeServerParams( const ServerConfig& config, NetSessionParams& outParams );
        /** @brief 가장 새 서버 틱 번호입니다. 전용 서버는 끝낸 틱(`finishServerTick`), 클라이언트는 받은 틱입니다. 아직 모르면 false 입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool tryGetServerTick( uint64& outTick ) const;

    private:
        struct Shard;
        /** @brief 샤드 하나의 운영 지표 시리즈입니다(레지스트리가 소유 — 걸지 않았으면 모두 nullptr). */
        struct ShardMetrics
        {
            MetricGauge*                                   _pConnectionGauge{ nullptr };              ///< net_connections
            MetricCounter*                                 _pRejectedCounter{ nullptr };              ///< net_rejected_packets_total
            MetricCounter*                                 _pAuthenticationFailureCounter{ nullptr }; ///< net_authentication_failures_total
            MetricCounter*                                 _pReplayRejectedCounter{ nullptr };        ///< net_replay_rejected_packets_total
            EnumArray<NetDisconnectReason, MetricCounter*> _arrDisconnectCounter{};                   ///< net_disconnects_total, 사유가 첨자(None 은 비었다)
        };
        /**
         * @brief 열린 세션 하나가 사는 동안의 상태입니다. 기본값이 곧 닫힌 세션이다.
         * @details `shutdown` 이 `_state = SessionState{}` 한 줄로 비운다. 칸마다 생성자와 `shutdown` 에 따로 적으면 새 칸의 비우기를 빠뜨린다(서버 주소가 닫은 뒤에도 남았다, 감사 NW-05).
         */
        struct SessionState
        {
            TaskFuture<NetConnectResult>  _connectFuture{};                                           ///< 클라이언트 — 기다리는 연결(결과를 알리면 비운다)
            NetAddress                    _serverAddress{};                                           ///< 클라이언트 — 붙은(붙는 중인) 서버. 서버 세션은 비었다
            NetConnectCredentials         _credentials{};                                             ///< 클라이언트 — 내미는 접속 티켓. 거절되면 지운다(옛 비밀을 들고 있지 않는다)
            uint64                        _latestServerTick{ 0 };                                     ///< 전용 서버는 끝낸 틱, 클라이언트는 받은 가장 새 틱(`_bServerTickKnown` 일 때만 뜻이 있다)
            optional<NetSessionParams>    _deferredListen{};                                          ///< 서버 — `startListening` 을 기다리는 인자(와이어 판을 섞은 것). 받기 시작하거나 닫으면 비운다
            NetSessionWireContent         _wireContent{};                                             ///< 열린 세션에 섞은 와이어 내용
            Subscription                  _worldTimeShare{};                                          ///< 열려 있는 동안 이 기계의 시간을 상대와 함께 쓴다(`GameTimeScaleSubsystem::shareWorldTime`)
            NetShutdownNotification       _shutdownNotification{};                                    ///< 클라이언트 — 받은 서버 종료 통지(`_bShutdownNotificationKnown` 일 때만 뜻이 있다)
            optional<NetDisconnectReason> _lostReason{};                                              ///< 클라이언트 — 서버를 잃었거나 거절당한 까닭
            uint64                        _digestSentRevision{ 0 };                                   ///< 클라이언트 — 합성 줄을 어디까지 보냈는가
            int32                         _digestServerConnection{ constant::invalid_index::kInt32 }; ///< 클라이언트 — 합성 줄을 보낼 연결. 음수면 붙어 있지 않다
            uint16                        _listenPort{ 0 };
            NetSessionRole                _role{ NetSessionRole::None };
            uint8                         _bTicketBound{ SW_FALSE };               ///< 티켓에 묶인 세션이다 — 서버는 모든 연결에 티켓을 요구하고, 클라이언트는 티켓을 내민다(티켓이 지워진 뒤에는 새 티켓 없이 다시 붙지 않는다)
            uint8                         _bLocalPlayer{ SW_FALSE };               ///< 서버 — 이 프로세스에서 플레이하는 사람이 있다(`NetSessionParams::_bLocalPlayer`)
            uint8                         _bConnectFailureReported{ SW_FALSE };    ///< 클라이언트 — 연결 실패를 한 번 알렸다(다시 시도하는 시간 초과는 처음만 알린다)
            uint8                         _bServerJoined{ SW_FALSE };              ///< 클라이언트 — 서버에 붙어 있다(`update` 가 본 사건으로)
            uint8                         _bShutdownNotificationKnown{ SW_FALSE }; ///< 클라이언트 — 서버 종료 통지를 받았다
            uint8                         _bServerTickKnown{ SW_FALSE };           ///< 서버 틱을 한 번이라도 끝냈거나(전용 서버) 받았다(클라이언트)
            uint8                         _bFrameClockShown{ SW_FALSE };           ///< 클라이언트 호스트 — 로그 꼬리표를 붙여 두었다(서버가 아니게 되면 뗀다)
        };
        /** @brief 올린 복제 셈과 지난 보고에 실은 바이트입니다(늘어난 양 = 지금 − 지난 보고 때). */
        struct ReplicaStat
        {
            NetStatsReplicaEntry _entry{};
            uint64               _reportedByteCount{ 0 };
        };

        /**
         * @class EngineMessageHandler
         * @brief 엔진 영역의 처리기(`INetMessageHandler`)입니다 — 클라이언트는 서버 틱 · 종료 통지를 받고 접속하자마자 합성 해시를 보내며, 서버는 합성 해시를 받는다.
         *        세션이 그 인터페이스를 상속하지 않고 이 멤버를 라우터에 단다(수명은 세션과 같다). 맡는 종류는 단기 전에 역할로 정한다(`setRole`).
         */
        class EngineMessageHandler final : public INetMessageHandler
        {
        public:
            explicit EngineMessageHandler( NetSessionSubsystem& owner )
                : _owner{ owner }
                , _role{ NetSessionRole::None }
            {
            }

            /** @brief 라우터에 달기 전에 역할을 정합니다 — 맡는 종류가 역할마다 다르다. */
            void                    setRole( NetSessionRole role ) { _role = role; }
            uint8                   getMessageRangeBase() const override { return NetSessionMessage::Table::kRangeBase; }
            uint32                  getWireVersion() const override { return NetSessionMessage::Table::computeWireVersion(); }
            uint16                  getMessageTypeMask() const override;
            NetMessageDirectionMask getMessageDirectionMask() const override;
            uint32                  getMaxPerPoll( uint8 type ) const override { return NetSessionMessage::Table::getMaxPerPollOf( type ); }
            /** @brief 클라이언트가 서버에 붙었다 — 합성 해시를 보낸다(`sendAssetDigest`). */
            void onConnectionOpened( int32 connectionID ) override;
            /** @brief 연결이 닫혔다 — 합성 대조의 그 연결 상태를 버린다. */
            void onConnectionClosed( int32 connectionID, NetDisconnectReason reason ) override;

        protected:
            /** @brief 표(`NetSessionMessage::Table`)가 종류를 세션의 `receive` 오버로드로 나눈다. */
            NetHandleResult handleNetMessage( const NetMessageContext& context, BitReader& body ) override;

        private:
            /** @brief 표의 방문자 — 종류 하나를 세션의 `receive` 오버로드로 넘긴다(지역 클래스는 템플릿 멤버를 가질 수 없어 여기 둔다). */
            struct ReceiveVisitor
            {
                NetSessionSubsystem&     _session;
                const NetMessageContext& _context;
                BitReader&               _body;

                template <typename TMessage>
                NetHandleResult visit()
                {
                    if constexpr ( NetMessageTraits<TMessage>::template isHandledBy<NetSessionSubsystem>() )
                        return NetMessageDelivery::deliver<TMessage>( _session, _context, _body );
                    else
                        return NetHandleResult::Handled; // 마스크 밖이라 오지 않는다
                }
            };

            NetSessionSubsystem& _owner;
            NetSessionRole       _role;
        };

        /** @brief 프레임 앞 훅입니다(`makeClientHostFrameHooks`). */
        void onClientHostFrameBegin( const EngineFrameContext& context );
        /** @brief 프레임 끝 훅입니다(`makeClientHostFrameHooks`). 종료 코드를 정하지 않습니다. */
        EngineFrameExit onClientHostFrameEnd( const EngineFrameContext& context );
        /** @brief 상태 해시 이력이 켜져 있고 서버 틱을 알면 그 번호로 씬 해시를 남기고 true 입니다(같은 틱은 한 번만 남는다). */
        bool recordStateHashAtServerTick() const;
        friend struct NetMessageDelivery; // 표 처리기가 본문을 다 읽은 뒤 아래 receive 를 부른다
        // 엔진 영역 메시지(`EngineMessageHandler::handleNetMessage` 가 표로 나눈다). 부하 메시지(`NetSessionTrafficMessage`)는 받는 처리기가 없다
        NetHandleResult receive( NetMessageKey<NetSessionServerTickMessage>, const NetMessageContext& context, const NetServerTickBody& body );
        NetHandleResult receive( NetMessageKey<NetSessionShutdownNotificationMessage>, const NetMessageContext& context, const NetShutdownNotification& body );
        NetHandleResult receive( NetMessageKey<NetSessionAssetDigestMessage>, const NetMessageContext& context, const NetAssetDigestBody& body );
        /** @brief 지난번 뒤에 바뀐 로드 축 조건 · 층 합성(`AssetComposition::collectTagDependentChanges`)을 한 줄씩 서버에 보냅니다(클라이언트). 접속 때는 번호를 0 으로 돌려 모두 보낸다. */
        void sendAssetDigest( int32 connectionID );
        /** @brief 합성 대조의 프레임 일입니다 — 클라이언트는 바뀐 줄을 보내고, 서버는 유예가 지나도 어긋난 연결을 끊는다. */
        void updateAssetDigest();

        /** @brief UDP 소켓을 엽니다. 실패하면 로그를 남기고 nullptr 입니다. */
        static unique_ptr<INetTransport> createUDPTransport( const NetSessionParams& params, uint16 transportPort );
        /** @brief @p transport 위에 (건 데코레이터로 감싼) 호스트를 세웁니다. @p transport 가 없거나 호스트를 세우지 못하면 nullptr 입니다(까닭은 만든 쪽 · 호스트가 남긴다). */
        unique_ptr<Shard> createShard( const NetSessionParams& params, unique_ptr<INetTransport> transport, int32 shardIndex );
        /** @brief 샤드를 돌립니다. 서버는 샤드마다 접속을 받기 시작하고, 모두 네트워크 스레드를 띄운다. 하나라도 지면 로그를 남기고 false 입니다(닫는 것은 부른 쪽). */
        [[nodiscard]] bool startShards( const NetSessionParams& params );
        /** @brief 서버가 받기 시작한 포트와 최종 와이어 버전을 로그에 남깁니다. 멀티 프로세스 재생과 세션 스크립트가 이 줄을 기다려 클라이언트를 띄운다. */
        void logListening( const NetSessionParams& params ) const;
        /** @brief 클라이언트 연결이 끝났으면 로그에 남깁니다. 시간 초과면 다시 시도하는데, 같이 띄운 서버가 아직 기동 중일 수 있기 때문입니다. */
        void reportConnectResult();
        /** @brief 클라이언트의 유일한 호스트입니다(클라이언트는 샤드가 하나다). */
        NetEndpoint& getClientHost();
        /** @brief 클라이언트의 연결 시도를 시작합니다. 티켓에 묶인 세션이면 티켓을 내밀고, 아니면 자격 없이 붙습니다. */
        TaskFuture<NetConnectResult> startClientConnect();
        /** @brief 사건을 어느 때 읽었는가 — 클라이언트가 서버를 잃은 것이 이상인지가 이것으로 갈린다. */
        ENUM()
        enum class EventPhase : uint8
        {
            Running, ///< 세션이 도는 중(update) — 서버를 잃으면 이상이라 경고다
            Closing, ///< 이 프로세스가 세션을 닫는 중(shutdown) — 같이 끝나는 서버가 먼저 나간 것이라 정보다
        };
        /** @brief 클라이언트가 서버에 붙고 잃은 것을 이번 사건에서 적습니다(`getLostReason`). */
        void recordServerLoss();
        /** @brief `_listEventScratch` 의 연결과 끊김을 로그 한 줄씩 남깁니다. 서버는 둘 다 남기고, 클라이언트는 끊김만 남깁니다(@p phase 가 무게를 정한다). */
        void logEvents( EventPhase phase ) const;
        /** @brief 샤드 @p shardIndex 의 지표 시리즈를 레지스트리에 올립니다. 레지스트리가 없으면 빈 값입니다. */
        ShardMetrics registerShardMetrics( int32 shardIndex ) const;
        /** @brief 열린 샤드마다 지표 시리즈를 지금 레지스트리로 다시 잡습니다(걸기 · 풀기). 셈의 기준은 그대로 둔다. */
        void refreshShardMetrics();
        /** @brief `_listEventScratch` 의 끊김을 사유별로 세고, 샤드마다 엔드포인트 셈(`NetEndpoint::getCounters`)의 늘어난 만큼을 지표에 옮깁니다(서버만). */
        void recordMetrics();

    private:
        vector<unique_ptr<Shard>>            _listShard;          ///< 포트 샤드마다 소켓 · 데코레이터 · 호스트 · 네트워크 스레드(클라이언트는 하나)
        Subscription                         _providerRetiring;   ///< 암호 제공자가 내려가기 전에 세션을 닫는다
        MulticastDelegate<void()>            _onClientOpening;    ///< 클라이언트 세션을 여는 앞머리의 알림(`onClientOpening`)
        NetSessionTransportDecoratorDelegate _transportDecorator; ///< `setTransportDecorator` 가 건 것(없으면 비었다)
        NetSessionLaunchOverrideDelegate     _launchOverride;     ///< `setLaunchOverride` 가 건 것(없으면 비었다)
        ShardedNetPeers                      _peers;              ///< `_listShard` 의 호스트를 키트에 하나로 보이는 묶음
        NetMessageRouter                     _router;
        EngineMessageHandler                 _engineMessageHandler;  ///< 클라이언트가 `_router` 의 엔진 영역에 다는 처리기(등록보다 먼저 선언 — 나중에 풀린다)
        Subscription                         _routerSubscription;    ///< 클라이언트 — `_engineMessageHandler` 를 엔진 영역 처리기로 `_router` 에 단 등록
        NetConnectSecurity                   _connectSecurity;       ///< 티켓 게임 포트의 암호 제공자 · 접속 인증기 자리(`getConnectSecurity`)
        NetMessageWriter                     _tickWriter;            ///< 서버 — `finishServerTick` 이 다시 쓴다
        SessionState                         _state;                 ///< 열린 세션 하나의 상태. `shutdown` 이 통째로 비운다
        vector<NetEndpointEvent>             _listEventScratch;      ///< `update` 가 다시 쓴다
        vector<ReplicaStat>                  _listReplicaStat;       ///< 복제 키트가 올린 셈(`setReplicaStats`)
        optional<NetSessionWireContent>      _runWireContent;        ///< 이 실행의 와이어 내용(`openFromLaunch` 가 적는다) — `initialize` 가 어느 길로 연 세션에든 섞는다
        MetricRegistry*                      _pMetricRegistry;       ///< 서버 — 운영 지표(`linkMetricRegistry`, 전용 서버가 소유). 걸리기 전 · 푼 뒤에만 비어 있다
        AssetDigestComparer                  _digestComparer;        ///< 서버 — 클라이언트마다 받은 합성 줄과 자기 합성을 맞댄다
        uint64                               _clientHostFrameNumber; ///< 클라이언트 호스트 — 프레임 앞 훅이 센 프레임 수(리슨 호스트의 `[frame=N]`)

        SW_SUBSYSTEM_SLOT( NetSessionSubsystem, Required, GameVisible );
    };
} // namespace sw
