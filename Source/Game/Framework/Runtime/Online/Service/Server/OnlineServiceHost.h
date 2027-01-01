/**
 * @file OnlineServiceHost.h
 * @brief 프로세스 하나의 서비스 호스트를 정의합니다.
 * @details 호스트는 스트림 엔드포인트와 요청 서버를 갖는다.
 *          스키마 해시 비교, 인증 확인, 요청 보호(주소와 계정마다 서버 전체 창 `SharedWindowCounter`, 몸 상한)를 거친 뒤 메서드 영역을 맡은 서비스(`IOnlineServerService`)로 요청을 넘긴다.
 *          창은 캐시에서 세므로 요청마다 캐시 왕복이 하나 붙고, 캐시가 세지 못하면 요청을 `kUnavailable` 로 거절한다(fail-closed). Hello 는 세지 않는다.
 *          언리얼 Online Services 의 인터페이스 그룹, gRPC 서버의 서비스 등록과 같은 구조이다.
 *
 *          - 서비스 스레드 하나(`update` 를 부르는 스레드)에서 돈다. 서비스의 콜백은 모두 그 스레드에서 불린다.
 *            계정과 연결의 테이블을 갖고 알림(`sendPush`)을 보낸다.
 *          - 캐시 앞과 서버 버스의 소비자는 호스트 하나이다.
 *            캐시 답과 채널 메시지는 `getCacheRouter()` 가 요청 id 와 채널로, 버스 메시지는 `subscribeServerBus` 한 서비스에 나눠 준다.
 *            서비스가 `pollReplies` 나 `pollMessages` 를 직접 부르면 서로의 답을 가져간다.
 *          - 메서드 영역이 겹치는 서비스는 `registerServerService` 가 거절한다.
 *          - GM 리슨(`_pAdminTransport`)을 주면 리슨이 둘이 된다. 호스트 안의 묶음 전송(`ListenerTransport`)이 연결 핸들에 리슨 번호를 섞어 두 전송을 전송 하나로 보이므로
 *            엔드포인트 · 요청 서버 · 계정 표는 하나다(GM 이 GM 포트에서 로그인해도 같은 계정 표). 서비스의 노출(`getExposure`)과 연결이 들어온 리슨이 맞지 않는 요청은
 *            없는 메서드와 같은 `kInvalidRequest` 로 답한다(영역이 있는지 드러내지 않는다). Hello 는 두 리슨 모두 받는다.
 *          - Hello 의 성공 답은 이 서버의 바이트 상한(`OnlineLimitSettings`)이다. 클라이언트는 제 파일이 아니라 이 값으로 보내기 전 크기를 본다.
 *          - Hello 는 다른 어떤 바이트보다 먼저 온라인 스키마 해시(`OnlineProtocolRegistry`)를 비교한다. 다르면 `kVersionMismatch` 와 서버 해시로 답하고 연결을 닫는다.
 *            해시는 `initialize` 때 한 번 정한다. 이 비교는 B 형식이 아니라 고정된 작은 형식이라 스키마가 바뀌어도 늘 읽힌다.
 *          - 수명 계약: 서비스는 빌려 쓴다. 호스트 `shutdown` 이 서비스마다 `onHostShutdown` 을 한 번 불러 호스트 포인터와 구독을 떼게 한다.
 *            버스 구독은 `subscribeServerBus` 가 돌려준 구독(`Subscription`)이 소유한다 — 서비스가 먼저 사라지면 구독이 풀리고, 호스트가 먼저 내려가면 무효가 된다.
 *            그래서 서비스 객체는 호스트보다 먼저 종료돼도 늦게 종료돼도 된다.
 *            서비스 쪽에서 맡긴 비동기 일(캐시 라우터, 접속 상태 찾기)은 서비스 `shutdown` 이 `cancel` 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Log/LogRecord.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Bus/ServerBus.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/RateLimit/Server/SharedWindowCounter.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLimitSettings.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Request/NetRequestServer.h"
#include "Foundation/Network/Request/StreamMessageEndpoint.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class IAccountBlockList;
    class ICacheStore;
    class IStreamTransport;
    class MetricCounter;
    class MetricGauge;
    class MetricRegistry;
    class OnlineServiceHost;
    class RemoteConfig;
    class ServiceStore;
    class Subscription;

    /** @brief `OnlineServiceHost::linkAccount` 의 결과입니다. 까닭마다 계정 키트가 할 일이 다르므로 bool 로 줄이지 않는다. */
    ENUM()
    enum class AccountLinkResult : uint8
    {
        Linked = 0,
        ConnectionGone,            ///< 연결이 이미 닫혔다(로그인이 끝나기 전에 끊겼다). 다른 연결을 건드릴 까닭이 없다
        InvalidAccount,            ///< `kInvalidAccountID`
        AccountLinkedElsewhere,    ///< 그 계정이 이 프로세스의 다른 연결에 붙어 있다(중복 로그인)
        ConnectionHasOtherAccount, ///< 이 연결에 이미 다른 계정이 붙어 있다(한 연결에 계정 하나)
    };

    /** @brief 서비스가 요청 하나를 받을 때의 문맥입니다. 콜백 동안만 유효하므로, 나중에 답할 요청은 `_token` 을 복사해 두어야 합니다. */
    struct OnlineCallContext
    {
        NetRequestToken        _token{};
        NetIdempotencyKey      _idempotencyKey{};
        StreamConnectionHandle _connection{};
        AccountID              _accountID{ kInvalidAccountID }; ///< 로그인한 연결이면(`linkAccount` 로 붙인 주체)
        uint64                 _remoteKey{ 0 };                 ///< 원격 주소 해시(로그인 전 도배 제한 단위)
        LogTraceID             _traceID{};                      ///< 요청 추적 id(요청 머리 — 없으면 요청 서버가 만든다)
        UnixMilliseconds       _now{ 0 };                       ///< 서버 벽시계(마지막 `update` 의 시각)
        uint16                 _method{ 0 };
    };

    /**
     * @brief 서비스가 어느 리슨의 연결에서 요청을 받는지입니다(노출 면).
     * @details `Admin` 서비스는 GM 리슨(`OnlineServiceHost::Desc::_pAdminTransport`)의 연결만 받는다. GM 리슨 없이 `Admin` 서비스를 올리면 `initialize` · `registerServerService` 가
     *          거절한다 — 플레이어 포트가 GM 서비스를 받는 숨은 폴백은 두지 않는다(GM 도구를 공용 포트에 여는 설정 실수를 기동에서 잡는다).
     */
    ENUM()
    enum class OnlineServiceExposure : uint8
    {
        Player,         ///< 플레이어 리슨만
        Admin,          ///< GM 리슨만(GM 도구)
        PlayerAndAdmin, ///< 두 리슨 모두(계정 — GM 도 로그인한다)
    };

    /**
     * @class IServerBusListener
     * @brief 호스트의 버스 구독(`OnlineServiceHost::subscribeServerBus`)이 메시지를 넘기는 상대입니다. 클라이언트가 부르는 메서드가 없는 부품(게임 포트의 제재 정책)은 이것만 잇습니다.
     */
    class IServerBusListener
    {
    public:
        IServerBusListener()          = default;
        virtual ~IServerBusListener() = default;

        IServerBusListener( const IServerBusListener& )            = delete;
        IServerBusListener& operator=( const IServerBusListener& ) = delete;

        /**
         * @brief `subscribeServerBus` 한 주제의 메시지를 받습니다. 자기 서버가 낸 것도 오므로 `getOriginServerID` 로 거릅니다.
         * @param bus 메시지를 받은 호스트의 버스 앞입니다. 본문은 이 앞으로 주제 정의(`ServerBusTopic::read`)가 읽습니다 — 받는 쪽이 앞을 따로 찾지 않는다.
         */
        virtual void onServerBusMessage( OnlineServiceHost& host, const ServerBus& bus, const ServerBusMessage& message ) = 0;
    };

    /**
     * @class IOnlineServerService
     * @brief 메서드 영역 하나를 맡은 서비스입니다. 모든 콜백은 호스트 `update` 스레드에서 불립니다.
     */
    class SW_GAME_API IOnlineServerService : public IServerBusListener
    {
    public:
        IOnlineServerService()           = default;
        ~IOnlineServerService() override = default;

        IOnlineServerService( const IOnlineServerService& )            = delete;
        IOnlineServerService& operator=( const IOnlineServerService& ) = delete;

        /** @brief 이 서비스의 키트 프로토콜 항목입니다. 영역은 여기서 나오고, 항목은 온라인 스키마 해시에 섞입니다. */
        virtual const OnlineProtocolEntry& getProtocol() const = 0;
        uint16                             getMethodRange() const { return getProtocol().getMethodRange(); }
        /** @brief 이 서비스를 받는 리슨입니다. 기본값은 플레이어 리슨이며, GM 도구가 부르는 서비스는 `Admin` 으로 답해 플레이어 포트에서 닫습니다. */
        virtual OnlineServiceExposure getExposure() const { return OnlineServiceExposure::Player; }
        /** @brief 로그인 없이 부를 수 있는 메서드면 true 입니다. 기본값은 false 입니다. */
        virtual bool isAnonymousMethod( uint16 /*method*/ ) const
        {
            return false;
        }
        /** @brief 요청 하나를 받습니다. 바로 `host.respond*` 로 답하거나, 토큰을 보관했다가 저장 일이 끝난 뒤 답합니다. 답은 한 번만 할 수 있습니다. */
        virtual void onServiceRequest( OnlineServiceHost& host, const OnlineCallContext& context, BitReader& body ) = 0;
        /** @brief 서비스 스레드의 틱입니다. 완료를 거두고 시한을 처리합니다. */
        virtual void onServiceTick( OnlineServiceHost& /*host*/, UnixMilliseconds /*now*/ )
        {
        }
        /** @brief 계정이 이 프로세스의 연결에 처음 붙었을 때(`linkAccount`) 불립니다. 길드 붙이기처럼 접속한 계정마다 할 일을 맡깁니다. 같은 계정을 다시 붙이면 불리지 않습니다. */
        virtual void onAccountJoined( OnlineServiceHost& /*host*/, AccountID /*accountID*/ )
        {
        }
        /** @brief 계정이 이 프로세스에서 떠났을 때(로그아웃, 끊김, 밀려남) 불립니다. 거래를 취소하고 채널을 떠나는 처리를 합니다. */
        virtual void onAccountLeft( OnlineServiceHost& /*host*/, AccountID /*accountID*/ )
        {
        }
        /**
         * @brief 연결 하나가 닫힐 때 불립니다(계정을 묶었든 아니든, `onAccountLeft` 보다 먼저). 그 연결이 맡겨 둔 일 가운데 아직 커밋하지 않은 것을 버린다.
         * @details 로그인처럼 묶기 전에 맡긴 일은 `onAccountLeft` 로 알 수 없다. 받을 사람이 없는 커밋이 남의 세션을 바꾸지 않게 한다.
         */
        virtual void onConnectionClosed( OnlineServiceHost& /*host*/, StreamConnectionHandle /*connection*/ )
        {
        }
        /** @brief 버스를 듣지 않는 서비스의 기본 구현입니다. */
        void onServerBusMessage( OnlineServiceHost& /*host*/, const ServerBus& /*bus*/, const ServerBusMessage& /*message*/ ) override
        {
        }
        /**
         * @brief 호스트가 종료할 때 한 번 불립니다.
         * @details 기다리던 캐시 답(Unavailable)을 모두 알린 뒤, 버스 구독과 전송을 닫기 전에 불린다. 보관하던 호스트 포인터와 구독 목록을 버려야 한다.
         *          이 뒤로 서비스는 호스트를 부르지 않는다. 서비스 객체가 호스트보다 오래 살아도(늦게 `shutdown`) 사라진 호스트를 만지지 않는다.
         */
        virtual void onHostShutdown( OnlineServiceHost& /*host*/ ) {}
    };

    /**
     * @class OnlineServiceHost
     * @brief 서비스 호스트입니다.
     */
    class SW_GAME_API OnlineServiceHost final : public IStreamEndpointListener
    {
    public:
        /** @brief 호스트 설정입니다. 저장소, 캐시, 버스, 원격 설정은 빌려 쓰므로 호스트보다 오래 살아야 합니다. */
        struct Desc
        {
            /**
             * @brief `_ioThreadCount == 0` 이면 호스트 `update` 가 전송을 돈다(루프백 테스트). `_maxConnectionsPerRemote`(1 이상) · `_handshakeTimeout`(0 보다 큼)는 필수다(온라인 서버 설정).
             * @details 핸드셰이크 기한은 Hello 까지 잰다 — 호스트가 Hello 를 받으면 `markHandshakeComplete` 를 부른다. 한 주소에서 많이 붙이는 부하 봇은 주소당 상한을 올린다.
             */
            StreamTransportDesc  _transportSettings{};
            StreamEndpointDesc   _endpointSettings{};
            NetRequestServerDesc _requestSettings{};
            NetAddress           _listenAddress{ NetAddress::makeAnyInterface( OnlineProtocolConstant::kDefaultPort ) }; ///< 포트 0 = 아무 포트(`getListenPort`)
            NetAddress           _adminListenAddress{ NetAddress::makeLoopback( 0 ) };                                   ///< `_pAdminTransport` 가 받을 주소. 포트 0 = 아무 포트(`getAdminListenPort`)
            IStreamTransport*    _pAdminTransport{ nullptr };                                                            ///< 빌려 쓴다. 있으면 GM 리슨을 따로 열고 서비스의 노출(`getExposure`)대로 리슨을 가른다
            ServiceStore*        _pServiceStore{ nullptr };
            ICacheStore*         _pCacheStore{ nullptr };         ///< 필수이다(비면 `initialize` 가 거절한다). 요청 도배 제한을 서버 전체로 센다. 서버 한 대 구성은 로컬 메모리 캐시를 준다
            IServerBusTransport* _pServerBusTransport{ nullptr }; ///< 없으면 서버 한 대. 키트에는 호스트가 만든 앞(`getServerBus`)만 간다
            ServerBusReadLog*    _pServerBusReadLog{ nullptr };   ///< 전송이 있으면 필수(비면 `initialize` 가 거절한다). 호스트 앞의 읽기 거절을 센다 — 조립의 다른 앞과 같은 기록이다
            MetricRegistry*      _pMetricRegistry{ nullptr };     ///< 빌려 쓴다. 호스트의 `shutdown` 까지 살아 있어야 한다(내릴 때 마지막 누계를 올린다). 서비스 스트림의 지표(닫힘 사유마다 `service_stream_disconnects_total` · 전송 누계 · 받지 않은 수락 · 전송이 연 연결 수)를 올린다 — 게임 UDP 의 `net_disconnects_total` 자리. 서버 조립(`OnlineServerRuntime`)은 늘 주고, 호스트만 세우는 테스트는 비우면 세지 않는다
            RemoteConfig*        _pRemoteConfig{ nullptr };
            int32                _requestBurstPerAccount{ 0 };                                          ///< 필수(온라인 서버 설정) — 2 미만이면 `initialize` 가 거절한다(창 한도가 그 절반이다)
            int32                _requestBurstPerRemote{ 0 };                                           ///< 필수(온라인 서버 설정) — 로그인 전(주소마다). 2 이상이다
            Duration             _requestRefillIntervalPerAccount{ Duration::fromMilliseconds( 100 ) }; ///< 요청 하나가 다시 차는 간격
            Duration             _requestRefillIntervalPerRemote{ Duration::fromMilliseconds( 500 ) };
            OnlineLimitSettings  _limit{};            ///< 방어용 바이트 상한(온라인 서버 설정). 엔드포인트의 프레임 상한도 이것이 정하고, Hello 답으로 클라이언트에 알린다
            map<string, int32>   _mapRequestWeight{}; ///< 계정 창이 여러 번으로 셀 메서드(`OnlineServerConfig::_mapRequestWeight`). 비면 모두 1 이다
            /**
             * @brief 서비스 하나가 응답을 기다리게 둘 호출 상한입니다. 넘는 요청은 저장소에 맡기지 않고 `kBusy` 로 끝납니다(`OnlineProtocolService`). 필수 — 1 미만이면 `initialize` 가 거절한다.
             * @details 저장소 대기열(SQL 워커 큐)은 상한이 없어 로그인 폭주가 원장 · 우편 · 거래를 뒤에 세웠다(감사 O-3). 서비스마다 상한을 두면 대기열 길이가 서비스 수 × 상한으로 묶인다.
             *          상용: gRPC 의 `max_concurrent_streams` · Envoy 의 `max_pending_requests`(넘으면 바로 거절).
             */
            int32 _maxPendingCallsPerService{ 0 };

            /** @brief 로그인한 계정의 요청 창입니다. 버킷 (`_requestBurstPerAccount`, `_requestRefillIntervalPerAccount`) 보다 느슨하지 않게 옮긴다(`SharedWindowLimit::fromBucket`). */
            SharedWindowLimit getAccountRequestLimit() const { return SharedWindowLimit::fromBucket( _requestBurstPerAccount, _requestRefillIntervalPerAccount ); }
            /** @brief 로그인 전 주소의 요청 창입니다. */
            SharedWindowLimit getRemoteRequestLimit() const { return SharedWindowLimit::fromBucket( _requestBurstPerRemote, _requestRefillIntervalPerRemote ); }
        };

        OnlineServiceHost();
        ~OnlineServiceHost() override;

        OnlineServiceHost( const OnlineServiceHost& )            = delete;
        OnlineServiceHost& operator=( const OnlineServiceHost& ) = delete;

        /** @brief 전송(빌려 쓴다)을 띄우고 받기 시작합니다. `_pAdminTransport` 가 있으면 GM 리슨도 엽니다. 서비스는 그 전에 등록해야 합니다. */
        [[nodiscard]] expected<void> initialize( IStreamTransport* pTransport, const Desc& settings );
        void                         shutdown();

        /** @brief 서비스를 등록합니다. 빌려 쓰며, 영역이 이미 있거나 메서드 번호가 겹치면 오류 로그를 남기고 false 를 반환하고 아무것도 등록하지 않습니다. */
        [[nodiscard]] bool registerServerService( IOnlineServerService* pService );
        /** @brief 엔드포인트 poll, 요청 시한, 캐시 라우터, 서버 버스, 서비스 틱을 차례로 돌립니다. */
        void update( UnixMilliseconds now );

        // 답은 서비스가 부르며 한 번만 보낼 수 있다. 이미 답했거나 끝난 요청이면 false 를 반환한다.
        /**
         * @brief 이미 쓴 몸으로 성공 응답합니다. 키트 응답 형식이 있으면 `respondReply` 를 쓴다 — 몸을 먼저 써야 하는 서버(계정 키트)만 이 길을 쓰고 보존을 응답 형식의 판정으로 넘긴다.
         * @param retention 기본값을 두지 않는다 — 부르는 쪽이 결과가 다시 시도할 것인지 정한다(`NetResponseRetention`).
         */
        bool respondOk( const NetRequestToken& token, const BitWriter& body, NetResponseRetention retention );
        /**
         * @brief @p message 를 키트 메시지 목록 @p TMessages 로 써서 성공 응답으로 보냅니다. 범위 밖 값이 있어 쓰지 못하면 `kInternal` 오류로 응답합니다.
         * @details 쓰기가 범위 밖 값을 로그에 남기며, 고칠 곳은 그 값을 만든 서버 코드입니다. 결과 칸(`_result`)이 없는 메시지(상태 · 목록)를 보내는 길이며, 멱등 키가 있으면 응답을 기억합니다.
         *          키트 결과가 있는 응답은 `respondReply` 로 보낸다 — 다시 시도할 결과를 기억하지 않는 규칙이 그쪽에 있다.
         * @return 메시지를 썼으면 true 입니다. 연결이 그사이 닫혀 응답이 버려졌어도 true 입니다.
         */
        template <typename TMessages, typename TMessage>
        bool respondMessage( const NetRequestToken& token, const TMessage& message )
        {
            return writeAndRespond<TMessages>( token, message, NetResponseRetention::Keep );
        }
        /**
         * @brief 키트 응답 @p reply 를 성공 응답으로 보냅니다. 쓰기 규칙은 `respondMessage` 와 같습니다.
         * @details 응답의 업무 결과가 다시 시도할 결과(`OnlineResultRetry` — 대기 · 일시 장애, 같은 멱등 키로 다시 시도하라는 결과)면 응답을 기억하지 않아(`NetResponseRetention::Discard`) 재시도가 서비스에 다시 닿는다.
         *          규칙이 없는 결과 열거형은 늘 기억한다. 서버는 그 판정을 여기 한 곳에서만 쓴다.
         */
        template <typename TMessages, typename TReply>
        bool respondReply( const NetRequestToken& token, const TReply& reply )
        {
            return writeAndRespond<TMessages>( token, reply, OnlineReplyUtil::isRetryable( reply ) ? NetResponseRetention::Discard : NetResponseRetention::Keep );
        }
        /** @brief 공통 오류로 응답합니다. 다시 시도할 오류(`OnlineError::isRetryable`)는 멱등 키가 있어도 기억하지 않습니다. */
        bool respondError( const NetRequestToken& token, uint16 errorCode, const BitWriter* pDetail = nullptr );

        // 계정과 연결을 잇는다. 계정 키트가 로그인과 재접속 때 부른다.
        /** @brief 연결에 계정을 붙입니다. 실패하면 그 까닭이며, `AccountLinkedElsewhere` 일 때만 계정 키트가 앞 연결을 `unlinkAccount` 로 밀어낼 수 있습니다. */
        [[nodiscard]] AccountLinkResult linkAccount( StreamConnectionHandle connection, AccountID accountID );
        /** @brief 계정의 연결을 닫고 서비스들에 `onAccountLeft` 를 알립니다. */
        void               unlinkAccount( AccountID accountID );
        [[nodiscard]] bool tryGetConnection( AccountID accountID, StreamConnectionHandle& outConnection ) const;
        /** @brief 알림을 보냅니다. Message 프레임은 `[종류 u16][몸]` 이며, 종류는 영역에 0x80..0xFF 를 더한 값입니다. 그 계정이 이 프로세스에 없으면 false 입니다. */
        bool sendPush( AccountID accountID, uint16 type, const BitWriter& body );
        /**
         * @brief 계정 @p senderID 가 한 일(초대 같은)의 알림을 보냅니다. 받는 계정이 @p senderID 를 막았거나 그 관계를 아직 읽지 않았으면 보내지 않고 true 입니다(보낸 쪽에 막음을 드러내지 않는다).
         * @details 차단은 받는 계정이 붙은 이 서버가 메모리에서 판단한다(`setBlockList`). 그 계정이 이 프로세스에 없으면 `sendPush` 처럼 false 이고, 부르는 쪽은 보낸 계정을 실은 중계로 넘긴다.
         *          @p senderID 가 `kInvalidAccountID` 이거나 차단 목록이 없으면 `sendPush` 와 같다.
         */
        bool sendPushFrom( AccountID senderID, AccountID accountID, uint16 type, const BitWriter& body );
        /** @brief `sendPushFrom` 이 지키는 차단 목록입니다. 친구 키트가 `start` 에서 걸고 `stop` 에서 떼며, 호스트는 빌려 씁니다. nullptr 이면 차단을 보지 않습니다. */
        void setBlockList( const IAccountBlockList* pBlockList ) { _pBlockList = pBlockList; }
        /** @brief 이 프로세스에 붙은(로그인한) 모든 계정에 알림을 보내고 보낸 수를 반환합니다. 다른 서버는 각자 보내며, 서비스가 버스로 알립니다. */
        int32 sendPushToAll( uint16 type, const BitWriter& body );

        /** @brief 캐시 답과 채널 메시지를 나눠 주는 라우터입니다(캐시는 `initialize` 가 요구한다). 호스트 `update` 가 비웁니다. */
        CacheStoreRouter& getCacheRouter() { return _cacheRouter; }
        /**
         * @brief @p pListener 가 @p topic 의 버스 메시지를 받게 하고, 그 구독을 돌려줍니다. 구독이 사라지면 끊고, 그 주제를 듣는 쪽이 없으면 버스 구독도 닫습니다.
         * @details 같은 주제를 둘이 구독해도 버스에는 한 번만 구독한다. 버스가 없거나(서버 한 대 · `initialize` 전) 같은 상대가 같은 주제를 이미 구독했으면
         *          오류를 남기고 빈 구독을 돌려준다 — 서버 한 대인지는 부르는 쪽이 `getServerBus` 로 먼저 가른다. 호스트가 `shutdown` 하면 남은 구독은 무효가 된다.
         */
        [[nodiscard]] Subscription subscribeServerBus( string_view topic, IServerBusListener* pListener );
        /**
         * @brief 서비스 로직이 낸 주제 바뀜을 @p inoutMapSubscription(주제 → 구독)에 입힙니다. 구독은 아직 없는 주제만 새로 걸고, 해지는 구독을 놓아 끊습니다.
         * @details 버스가 없으면(서버 한 대) 구독은 건너뛰고 해지만 입힌다.
         */
        void applyServerBusTopicChanges( const vector<ServerBusTopicChange>& listChange, IOnlineServerService* pService, unordered_map<string, Subscription>& inoutMapSubscription );

        RemoteConfig* getRemoteConfig() const { return _settings._pRemoteConfig; }
        /** @brief 버스의 타입 있는 앞입니다. 버스가 없으면(서버 한 대) nullptr 입니다. `initialize` 뒤부터 있습니다. */
        ServerBus* getServerBus() const { return _pServerBus.get(); }
        uint16     getListenPort() const;
        /** @brief 서비스 하나가 응답을 기다리게 둘 호출 상한입니다(`Desc::_maxPendingCallsPerService`). */
        int32 getMaxPendingCallsPerService() const { return _settings._maxPendingCallsPerService; }
        /** @brief 이 서버의 방어용 바이트 상한입니다(`Desc::_limit`). */
        const OnlineLimitSettings& getLimits() const { return _settings._limit; }
        /** @brief GM 리슨의 포트입니다. GM 리슨이 없으면 0 입니다. */
        uint16 getAdminListenPort() const;
        int32  getConnectionCount() const { return static_cast<int32>( _mapConnection.size() ); }

        // IStreamEndpointListener 구현과 요청 처리 함수(`NetRequestFunction`)다. 호스트 `update` 안에서 불린다.
        void onEndpointOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override;
        void onEndpointFrame( StreamConnectionHandle handle, StreamFrameType type, const uint8* pBody, int32 bodySize ) override;
        void onEndpointClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override;

    private:
        void onNetRequest( NetRequestServer& server, const NetRequestContext& context );

    private:
        class ListenerTransport;

        struct ConnectionState
        {
            uint64    _remoteKey{ 0 };
            AccountID _accountID{ kInvalidAccountID };
            uint8     _bHelloDone{ SW_FALSE };
            uint8     _bAdminListener{ SW_FALSE }; ///< GM 리슨으로 들어온 연결
        };

        struct BusSubscription
        {
            string              _topic{};
            IServerBusListener* _pListener{ nullptr };
            uint64              _subscriptionID{ 0 }; ///< 이 항목을 소유하는 구독(`Subscription`)이 찾는 번호
        };

        struct WaitingRequest;

        /** @brief 서비스 스트림의 운영 지표입니다(`Desc::_pMetricRegistry`). 레지스트리가 없으면 모두 비어 세지 않는다. */
        struct StreamMetrics
        {
            EnumArray<StreamCloseReason, MetricCounter*>   _arrDisconnectCounter{}; ///< service_stream_disconnects_total, 사유가 첨자(None 은 비었다)
            EnumArray<StreamTransportStat, MetricCounter*> _arrTransportCounter{};  ///< 전송 누계 칸마다 지표 하나
            StreamTransportStats                           _reported{};             ///< 지표에 이미 더한 전송 누계(다음 갱신은 차이만 더한다)
            MetricGauge*                                   _pOpenGauge{ nullptr };  ///< service_stream_open_connections — 전송이 연 연결(핸드셰이크 중인 것 포함)
        };

        /** @brief `initialize` 가 도중에 실패했을 때와 `shutdown` 이 함께 쓰는 정리입니다 — 전송 · 요청 서버 · 엔드포인트를 해제하고 연결 테이블을 비웁니다. 아직 시작하지 않은 것을 해제해도 안전합니다. */
        void releaseTransportSide();

        /** @brief 구독 @p id 가 풀렸습니다. 그 항목을 지우고, 주제를 듣는 서비스가 더 없으면 버스 구독을 닫습니다. */
        void releaseSubscription( uint64 id );

        void handleHello( const NetRequestContext& context, ConnectionState& connection );
        /** @brief `Desc::_mapRequestWeight` 의 이름을 메서드 번호로 풀어 `_mapMethodWeight` 를 채웁니다. 없는 이름이나 계정 창에 맞지 않는 무게면 대상이 그 이름인 오류입니다. */
        [[nodiscard]] expected<void> resolveRequestWeights();
        /** @brief 요청 하나를 창 @p key 에서 @p weight 번으로 세고, 판정이 오면 `dispatchRequest` 로 넘깁니다. */
        void recordRequest( string_view key, const SharedWindowLimit& limit, int32 weight, WaitingRequest&& waiting );
        /** @brief 셈의 판정으로 요청을 거절하거나 서비스에 넘깁니다. 그사이 연결이 닫혔으면 버립니다. 연결 상태(계정 · 리슨)는 지금 값을 본다. */
        void dispatchRequest( const WaitingRequest& waiting, const SharedWindowDecision& windowReply );
        /**
         * @brief `[kVersionMismatch u16][서버 스키마 해시 u64]` 로 답합니다. 둘 다 리틀 엔디언 고정 형식입니다.
         * @details `respondError` 는 자세한 몸을 `BitWriter` 로 받아 비트 배치를 그 형식에 맡깁니다. 이 답은 어느 빌드도 바이트로 읽어야 하므로 `ByteOrderCodec` 로 직접 씁니다.
         */
        void respondVersionMismatch( const NetRequestToken& token );
        /** @brief `respondMessage` · `respondReply` 의 몸입니다. 쓰지 못하면 `kInternal` 오류로 응답하고 false 입니다. */
        template <typename TMessages, typename TMessage>
        bool writeAndRespond( const NetRequestToken& token, const TMessage& message, NetResponseRetention retention )
        {
            BitWriter body = BitWriter::makeSecret(); // 응답에 세션 토큰 · 게임 티켓이 실린다
            if ( TMessages::write( body, message ) == false )
            {
                (void)respondError( token, OnlineError::kInternal );
                return false;
            }
            (void)respondOk( token, body, retention );
            return true;
        }
        IOnlineServerService* findService( uint16 method ) const;
        /** @brief 영역 @p range 의 메서드를 모두 요청 서버에 올립니다. 하나라도 겹치면 올린 것을 되돌리고 false 입니다. */
        [[nodiscard]] bool registerMethodRange( uint16 range );
        bool               sendPushToConnection( StreamConnectionHandle connection, uint16 type, const BitWriter& body );
        void               dispatchServerBusMessage( const ServerBus& bus, const ServerBusMessage& message );
        void               notifyAccountLeft( AccountID accountID );
        /** @brief 스트림 지표의 시리즈를 @p registry 에 올립니다. 닫힘 사유는 열거에서 만든다 — 사유를 더하면 손대지 않아도 시리즈가 는다. */
        void registerStreamMetrics( MetricRegistry& registry );
        /** @brief 전송 누계가 지난 갱신 뒤로 늘어난 만큼을 지표에 더합니다(`update` 마다, 전송을 내린 뒤 한 번 더). */
        void recordStreamMetrics();

    private:
        Desc                                             _settings;
        StreamMessageEndpoint                            _endpoint;
        NetRequestServer                                 _requestServer;
        CacheStoreRouter                                 _cacheRouter;
        SharedWindowCounter                              _requestWindow; ///< 계정 · 주소마다 요청 창의 서버 전체 셈이다. 라우터 뒤에 둬 먼저 사라진다
        vector<IOnlineServerService*>                    _listService;
        vector<BusSubscription>                          _listBusSubscription;
        vector<ServerBusMessage>                         _listBusScratch;
        vector<uint8>                                    _responseBytes;
        unordered_map<uint64, ConnectionState>           _mapConnection; ///< 연결(packed) → 상태
        unordered_map<AccountID, StreamConnectionHandle> _mapAccountToConnection;
        unordered_map<uint16, int32>                     _mapMethodWeight;   ///< 메서드 번호 → 계정 창이 셀 수. 없는 메서드는 1 이다
        StreamMetrics                                    _streamMetrics;     ///< 서비스 스트림의 운영 지표(레지스트리가 없으면 비었다)
        unique_ptr<ServerBus>                            _pServerBus;        ///< `_settings._pServerBusTransport` 의 앞이다
        unique_ptr<ListenerTransport>                    _listenerTransport; ///< 빌린 전송(플레이어 · GM)을 묶은 것. 엔드포인트는 이것 하나를 본다
        const IAccountBlockList*                         _pBlockList;        ///< `sendPushFrom` 의 차단 목록(친구 키트, 빌려 쓴다). 없으면 nullptr
        UnixMilliseconds                                 _now;
        IDAllocator<uint64>                              _busSubscriptionIDAllocator; ///< 버스 구독 번호
        uint64                                           _schemaHash;                 ///< `initialize` 때 `OnlineProtocolRegistry::computeSchemaHash` 로 정한다
        uint8                                            _bInitialized;
        /** @brief 이 객체가 내준 구독입니다(믹스인 상속 대신 합성). 풀리면 `releaseSubscription` 이 불린다. 맨 끝 멤버라 먼저 사라져 남은 구독을 무효화한다. */
        Subscription::Target<uint64> _subscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &OnlineServiceHost::releaseSubscription, this ) };
    };
} // namespace sw
