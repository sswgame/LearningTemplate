/**
 * @file OnlineServerRuntime.h
 * @brief 온라인 서비스 서버 조립입니다. 저장소, 캐시, 버스, 예약 작업, 원격 설정, 서비스 호스트를 만들고 로드된 키트(`IOnlineServerKit`)를 설정대로 연결합니다.
 * @details - 전용 서버는 서버 서비스(`OnlineServerService`)로 이것을 띄웁니다. 부하 테스트 봇의 `--local-server` 와 끝단 테스트도 같은 조립을 씁니다.
 *          - 공통 기반(저장소 · 캐시 · 버스 · 예약 작업 · 호스트)과 키트는 지역 `SubsystemCollection` 의 노드입니다. 모든 키트가 기반 노드(`OnlineServerKitName::kBase`)에
 *            의존하고 키트끼리는 이름 의존(키트가 받는 인터페이스 형식 목록의 제공 키트 상수 — `OnlineServerKit`)으로 정렬되어, 순서를 손으로 적는 곳이 없습니다.
 *          - 시작: 기반 `initialize`(저장소와 캐시, 버스) → 키트 `initialize`(바인딩을 등록하고 인터페이스를 건다) → 호스트(전송, TLS) → 버스를 라우터에 연결
 *            → 키트 `start`(초기화 순서) → 서버 등록입니다. 종료: 서버 등록 → 컬렉션 `shutdownAll` 이 키트 `stop`(역순) → 기반 stop(호스트 → 예약 작업 → 저장소와
 *            남은 완료) → 키트 `shutdown`(역순) → 기반 shutdown(캐시)을 돕니다. 온라인 기반의 종료 계약과 같습니다.
 *          - `start` 는 컬렉션의 단계가 아니라 런타임이 초기화 순서(`getInitializedIndices`)로 부릅니다 — 호스트 기동이 모든 키트의 `initialize` 와 `start` 사이에 있어서다.
 *          - 버스는 캐시 위 버스(`CacheServerBus`)이고 캐시 앞은 호스트의 라우터로 서비스와 나눠 씁니다. 메모리 캐시이면 이 프로세스 안에서만 돌므로 서버 여러 대 구성(`OnlineServerTopology::MultiServer`)은 거절합니다.
 *          - 서비스 스레드 하나(`update` 를 부르는 스레드)에서 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Data/Serialization/Serializer/SecretText.h"

#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct OnlineServerKitContext;
    struct ServerConfig;
    struct ServerShutdownNotification;

    class IStreamTransport;
    class MetricRegistry;
    class OnlineServiceHost;
    class ServiceHealthRegistry;
    class SubsystemCollection;

    /** @brief 저장소나 캐시 하나의 드라이버 항목입니다. 비밀은 이미 환경 변수에서 읽은 값입니다. */
    struct OnlineServerStoreDesc
    {
        /** @brief 서버 설정의 `memory` 드라이버 이름입니다(저장소 · 캐시 공통). 그 런타임 안에서만 나눠 쓰는 메모리 구현을 서버 조립이 직접 만든다. */
        static constexpr const utf8* kMemoryDriverName = "memory";

        string     _driver{};     ///< 필수. 프로세스 안 저장소도 `kMemoryDriverName` 이라고 적는다 - 비면 런타임이 기동을 멈춘다
        string     _connection{}; ///< 저장소의 접속 문자열 · 캐시의 엔드포인트
        SecretText _secret{};     ///< 런타임이 드라이버에 넘긴 뒤 지운다. 설정 사본도 사라질 때 지운다
    };

    /** @brief 런타임 설정입니다. 전용 서버는 서버 설정과 온라인 설정에서 채우고, 테스트와 봇은 직접 채웁니다. */
    struct OnlineServerRuntimeDesc
    {
        OnlineServerConfig     _config{};
        OnlineServerStoreDesc  _store{};
        OnlineServerStoreDesc  _cache{};
        Duration               _cacheLinkDelay{};                                    ///< 캐시 링크의 개발 지연(`ServerCacheEntry::_linkDelay`). 저장소 링크에는 이 칸이 없다
        NetAddress             _listenAddress{ NetAddress::makeLoopback( 0 ) };      ///< 포트 0 = 아무 포트(`getListenPort`)
        NetAddress             _adminListenAddress{ NetAddress::makeLoopback( 0 ) }; ///< `_bAdminListener` 일 때 GM 리슨이 받을 주소
        string                 _tlsCertificateFile{};                                ///< `_bTLS` 일 때. 둘 다 비면 Dev 만 개발용 인증서
        string                 _tlsPrivateKeyFile{};
        SecretText             _tlsPrivateKeyPassphrase{};  ///< 런타임이 쓰고 나면 지운다
        IStreamTransport*      _pTransport{ nullptr };      ///< 빌려 쓴다. null 이면 플랫폼 전송을 만든다
        IStreamTransport*      _pAdminTransport{ nullptr }; ///< `_bAdminListener` 일 때 GM 리슨의 전송. 빌려 쓴다. null 이면 플랫폼 전송을 만든다
        MetricRegistry*        _pMetricRegistry{ nullptr }; ///< 필수. 비면 `initialize` 가 멈춘다(전용 서버는 관측 레지스트리, 테스트 · 봇은 자기 것을 넘긴다). 빌려 쓴다
        ServiceHealthRegistry* _pHealthRegistry{ nullptr };
        uint16                 _gamePort{ 0 };                           ///< 디렉터리에 알릴 게임(UDP) 포트(샤드 여럿이면 첫 포트)
        uint8                  _gamePortCount{ 1 };                      ///< 디렉터리에 알릴 게임 포트 수(`ServerDescriptor::_portCount` — 연이은 포트 샤드 수, 한 포트를 나누면 1)
        uint8                  _bTLS{ SW_TRUE };                         ///< 서비스 스트림을 TLS 1.3 으로 받는다(테스트와 봇은 끈다)
        uint8                  _bAdminListener{ SW_FALSE };              ///< GM 리슨을 따로 연다(`OnlineServiceExposure`). 끄면 GM 서비스를 올리지 못한다
        uint8                  _bReverseIndependentKitOrder{ SW_FALSE }; ///< 의존이 없는 키트끼리를 이름 역순으로 세운다(테스트 — 적지 않은 의존을 이름 순서가 가리는지 잡는다)
    };

    /**
     * @class OnlineServerRuntime
     * @brief 온라인 서비스 서버 하나입니다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API OnlineServerRuntime
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr const utf8* kHealthCheckName = "online_services";

        OnlineServerRuntime();
        ~OnlineServerRuntime();

        OnlineServerRuntime( const OnlineServerRuntime& )            = delete;
        OnlineServerRuntime& operator=( const OnlineServerRuntime& ) = delete;

        /**
         * @brief 온라인 설정이 고른 저장소 · 캐시 항목을 서버 설정에서 찾아 @p outSettings 의 `_store` · `_cache` 를 채우고 비밀을 환경 변수에서 읽습니다.
         * @details 전용 서버와 설정 파일로 서는 테스트(`OnlineRuntimeFixture`)가 같은 규칙을 지납니다. 이름이 비었거나 목록에 없으면 오류입니다 - 다른 항목이나 메모리로 대신하지 않습니다.
         */
        [[nodiscard]] static expected<void> resolveStores( const ServerConfig& serverConfig, const OnlineServerConfig& onlineConfig, OnlineServerRuntimeDesc& outSettings );

        /**
         * @brief 조립하고 받기 시작합니다. 실패하면 오류이며, 만든 것은 `shutdown` 이 정리합니다. @p now 는 서비스 시각입니다.
         * @details 메모리 캐시의 만료도 서비스 시각(@p now 와 `update` 의 `now`)으로 잰다. 캐시 시계를 따로 받으면 기록의 시한과 그 기록을 다시 쓰는 주기가
         *          다른 시계로 흘러, 한쪽만 느린 실행(고정 걸음 · 가짜 시각)에서 갱신 전에 기록이 사라진다.
         */
        [[nodiscard]] expected<void> initialize( OnlineServerRuntimeDesc settings, UnixMilliseconds now );
        /** @brief 만든 역순으로 종료합니다. 두 번 불러도 됩니다. */
        void shutdown();
        /**
         * @brief 게임 포트에 붙은 접속 수를 받습니다. 게임 포트를 연 전용 서버가 갱신마다 부릅니다.
         * @details 디렉터리의 정원은 게임 포트의 자리 수이므로 부하도 이 수로 알린다(Agones · GameLift 의 플레이어 세션 수). 서비스 연결을 세던 때는 서비스에 붙지 않고 티켓으로만
         *          들어온 매치 서버의 부하가 늘 0 이라, 예약 창이 끝나면 매칭이 찬 서버에 다음 사람을 또 배정했다. 부르지 않는 서버(게임 포트 없음)는 서비스 연결 수다.
         */
        void setGameConnectionCount( int32 connectionCount );
        /** @brief 메모리 캐시의 시각을 @p now 로 옮기고 호스트, 예약 작업, 키트, 서버 등록 하트비트를 돌립니다. */
        void update( UnixMilliseconds now );

        bool   isInitialized() const { return _bInitialized == SW_TRUE; }
        uint16 getListenPort() const;
        int32  getConnectionCount() const;
        /** @brief 키트들의 진행 중인 일 수 합입니다(`IOnlineServerKit::getOpenJobCount`). 종료 드레인이 0 이 될 때까지 기다린다. */
        int32 getOpenJobCount() const;
        /** @brief 종료 드레인 시작을 키트마다 알립니다(초기화 순서). */
        void beginShutdown( const ServerShutdownNotification& notification );
        /** @brief 키트가 내놓은 인터페이스와 기반을 가진 문맥입니다(테스트와 진단). */
        const OnlineServerKitContext& getContext() const;
        /** @brief 키트가 인터페이스를 건 지역 범위입니다. 게임 모듈 창구(`publish` · `withdraw`)와 테스트가 봅니다 — 키트는 형식 목록 묶음으로만 받는다(`OnlineServerKit`). */
        SubsystemCollection& getKitScope() const;

    private:
        /** @brief 붙은 키트 이름입니다(시작 순서). */
        FUNCTION( TestCallable )
        void collectKitNames( vector<string>& outListName ) const;

    private:
        struct Parts;

        class BaseNode;

        [[nodiscard]] expected<void> createStores( OnlineServerRuntimeDesc& settings, UnixMilliseconds now );
        /** @brief 설정의 키트를 만들어 노드로 더합니다(모르는 키트 · 두 번 적은 키트 · 설정에 없는 필수 키트는 오류). */
        [[nodiscard]] expected<void> addKits( bool bReverseIndependentOrder );
        [[nodiscard]] expected<void> startHost( OnlineServerRuntimeDesc& settings );
        [[nodiscard]] expected<void> registerServer( UnixMilliseconds now );

    private:
        unique_ptr<Parts> _parts;
        uint8             _bInitialized;
    };
} // namespace sw
