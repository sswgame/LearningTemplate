#include "pch.h"

#include "Game/Framework/Runtime/Online/Server/OnlineServerRuntime.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/ReadResult.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/Clock.h"
#include "Core/Time/Deadline.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Network/Server/IServerService.h"
#include "Engine/Network/Server/ServiceHealthRegistry.h"
#include "Engine/System/Config/Network/ServerConfig.h"
#include "Engine/System/Config/Server/ServerSecret.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Bus/Server/CacheServerBus.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStoreDriver.h"
#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"
#include "Game/Framework/Runtime/Online/Config/Server/RemoteConfig.h"
#include "Game/Framework/Runtime/Online/Directory/Server/ServerRegistration.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailStore.h"
#include "Game/Framework/Runtime/Online/Report/Server/ServiceReportStore.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServicePeriodicJob.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceScheduler.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceTTLMonitor.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"
#include "Game/Framework/Runtime/Online/Store/Server/IServiceStoreDriver.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Foundation/Network/Transport/Stream/ProxyProtocolAcceptTransport.h"
#include "Foundation/Network/Transport/Stream/WebSocketAcceptTransport.h"

namespace sw
{
    namespace
    {
        struct OnlineServerRuntimeInternal
        {
            /** @brief 원격 설정을 저장소에서 다시 읽는 간격입니다. 바꾼 서버는 버스로 바로 알리므로, 이것은 버스를 놓친 서버의 늦은 따라잡기다. */
            static constexpr Duration kRemoteConfigReload = Duration::fromSeconds( 60 );
            /** @brief 종료 드레인이 무엇을 기다리는지 남기는 간격입니다. */
            static constexpr Duration kDrainReport = Duration::fromSeconds( 10 );

            static bool isMemoryDriver( string_view driver ) { return driver == OnlineServerStoreDesc::kMemoryDriverName; }

            /** @brief 서비스 시각 @p now 를 메모리 캐시 시계의 시각으로 옮깁니다. 캐시는 같은 시계 안의 차이만 재므로 기준점(1970)을 그대로 둔다. */
            static MonotonicMilliseconds toCacheTime( UnixMilliseconds now ) { return MonotonicMilliseconds{ now.count() }; }

            /** @brief memory 캐시에 건 링크 지연을 거절합니다(늦출 링크가 없어 말없이 버려진다). 설정 읽기와 캐시 만들기가 함께 부른다. @p target 은 오류의 대상 이름이다. */
            [[nodiscard]] static expected<void> validateCacheLinkDelay( string_view driver, Duration linkDelay, string_view target )
            {
                if ( linkDelay > Duration::zero() && isMemoryDriver( driver ) )
                    return unexpected( Error{ Error::Type::InvalidArgument, "_linkDelay needs a network cache driver (resp) - the memory cache has no link to delay", target } );
                return {};
            }

            /**
             * @brief 서버 설정의 항목 표에서 @p name 을 찾고 그 항목의 비밀을 @p outSecret 에 읽습니다.
             *        비었거나 없거나 비밀 환경 변수가 비었으면 오류입니다(첫 항목이나 메모리로 대신하지 않는다).
             */
            template <typename TEntry>
            [[nodiscard]] static expected<const TEntry*> findEntry( const map<string, TEntry>& mapEntry, const string& name, const utf8* pNameField, const utf8* pMapField, SecretText& outSecret )
            {
                if ( name.empty() )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the online service config must name its entry (use a 'memory' driver entry for an in-process one)", pNameField } );
                const auto iter = mapEntry.find( name );
                if ( iter == mapEntry.end() )
                {
                    Error error{ Error::Type::NotFound, "the named entry is not in the server config table", name };
                    error.appendDetail( " (" ).appendDetail( pNameField ).appendDetail( " in " ).appendDetail( pMapField ).appendDetail( ")" );
                    return unexpected( error );
                }
                if ( ServerSecret::read( iter->second._secretEnvironment, Requirement::Optional, outSecret ) == false )
                    return unexpected( Error{ Error::Type::NotFound, "the secret environment variable of the entry is not set", name } );
                return &iter->second;
            }

            /** @brief 키트 @p kitName 의 @p pPhase 단계 오류에 키트 이름을 붙입니다(종류 · 문장은 키트가 준 그대로, 대상 앞에 "kit '<이름>' <단계>: "). */
            static Error makeKitError( const Error& inner, const string& kitName, const utf8* pPhase )
            {
                Error error{ inner.type(), inner.messageText(), "kit '" };
                error.appendDetail( kitName ).appendDetail( "' " ).appendDetail( pPhase ).appendDetail( ": " ).appendDetail( inner.detail() );
                return error;
            }

            /** @brief 기반 규칙 @p rule 에 설정 @p config 의 쓸기 상한을 넣어 @p inoutListRule 에 붙입니다. 기간 0 은 그 표를 지우지 않는다는 뜻이라 붙이지 않는다. */
            static void addBaseRule( vector<ServiceTTLRule>& inoutListRule, ServiceTTLRule rule, const ServiceTTLConfig& config )
            {
                if ( config._expireAfterDays == 0 )
                    return;
                config.applySweepLimits( rule );
                inoutListRule.push_back( std::move( rule ) );
            }

            /**
             * @brief 설정의 기반 표 TTL(감사 · 원장 · 닫힌 신고 · 보낸 우편)로 쓸기 규칙을 만듭니다. 넷 다 TTL 색인 규칙이고, 색인 없는 옛 레코드는 백필이 한 번 채운다.
             * @details 원장 내역은 따로 규칙을 두지 않는다 — 분개를 지우는 트랜잭션이 그 내역 줄을 함께 지운다(`LedgerStore::makeJournalTTLRule`).
             */
            static vector<ServiceTTLRule> makeTTLRules( const OnlineServerConfig& config )
            {
                vector<ServiceTTLRule> listRule;
                addBaseRule( listRule, ServiceAuditLog::makeTTLRule( config._auditRetention.getExpireAfter() ), config._auditRetention );
                addBaseRule( listRule, LedgerStore::makeJournalTTLRule( config._ledgerRetention.getExpireAfter() ), config._ledgerRetention ); // 지우는 분개의 공급 합을 이월에 남긴다
                addBaseRule( listRule, ServiceReportStore::makeClosedTTLRule( config._closedReportTTL.getExpireAfter() ), config._closedReportTTL );
                // 우편 자체는 우편함 만료 정리가 지운다. 보낸 기록은 멱등 창이라 따로 둔다
                addBaseRule( listRule, ServiceMailStore::makeSentTTLRule( config._mailSentTTL.getExpireAfter() ), config._mailSentTTL );
                addBaseRule( listRule, ServiceScheduler::makeRunTTLRule( config._scheduleRunTTL.getExpireAfter() ), config._scheduleRunTTL );
                return listRule;
            }
        };

        /**
         * @class OnlineServerKitSubsystem
         * @brief 키트 하나를 지역 컬렉션의 노드로 둡니다. 의존은 공통 기반 + 필수 키트 + 설정에 있는 선택 키트입니다.
         */
        class OnlineServerKitSubsystem final : public Subsystem
        {
        public:
            static constexpr MemoryTag kSubsystemMemoryTag = MemoryTag::Game;

            OnlineServerKitSubsystem( unique_ptr<IOnlineServerKit> kit, const utf8* pName, OnlineServerKitEntry entry, vector<const utf8*> listDependency,
                                      OnlineServerKitContext& context, optional<Error>& startupError )
                : _kit{ std::move( kit ) }
                , _entry{ std::move( entry ) }
                , _listDependency{ std::move( listDependency ) }
                , _context{ context }
                , _startupError{ startupError }
                , _pName{ pName }
            {
            }

            SubsystemInitResult initializeSubsystem() override
            {
                const expected<void> result = _kit->initializeKit( _context, _entry );
                if ( result.has_value() )
                {
                    const IAccountDeletionListener* pListener = _kit->getAccountDeletionListener();
                    if ( pListener != nullptr )
                        _context._listAccountDeletionListener.push_back( AccountDeletionListenerEntry{ pListener, _entry._name } );
                    return SubsystemInitResult::Succeeded;
                }
                _startupError = OnlineServerRuntimeInternal::makeKitError( result.error(), _entry._name, "initialize" );
                return SubsystemInitResult::Failed;
            }
            void stopSubsystem() override { _kit->stop(); }
            void shutdownSubsystem() override { _kit->shutdown(); }

            const utf8*             getSubsystemName() const override { return _pName; }
            span<const utf8* const> getSubsystemDependencies() const override { return { _listDependency.data(), _listDependency.size() }; }

            [[nodiscard]] expected<void> start()
            {
                const expected<void> result = _kit->startKit( _context );
                if ( result.has_value() )
                    return {};
                return unexpected( OnlineServerRuntimeInternal::makeKitError( result.error(), _entry._name, "start" ) );
            }
            void          update( UnixMilliseconds now ) { _kit->update( now ); }
            int32         getOpenJobCount() const { return _kit->getOpenJobCount(); }
            void          beginShutdown( const ServerShutdownNotification& notification ) { _kit->beginShutdown( notification ); }
            const string& getKitName() const { return _entry._name; }

            /**
             * @brief 의존이 없는 키트끼리의 순서를 이름 역순으로 못 박습니다(`OnlineServerRuntime::Desc::_bReverseIndependentKitOrder`).
             * @details 컬렉션은 준비된 노드가 여럿이면 이름 순으로 세운다. 이름 역순으로 고른 위상 순서대로 앞 노드를 의존에 더해, 이름 순에 기댄 조립(적지 않은 의존)이
             *          테스트에서 드러나게 한다. 순환이 있으면 거기서 멈춘다 — 그 오류는 컬렉션 정렬이 알린다.
             */
            static void chainReverseNameOrder( vector<unique_ptr<OnlineServerKitSubsystem>>& inoutListNode )
            {
                vector<string_view> listPlacedName; // 키트 이름은 노드마다 하나다(설정 표의 키)
                const utf8*         pPrevious = nullptr;
                while ( listPlacedName.size() < inoutListNode.size() )
                {
                    OnlineServerKitSubsystem* pPick = nullptr;
                    for ( const unique_ptr<OnlineServerKitSubsystem>& node : inoutListNode )
                    {
                        const bool bCandidate = VectorUtil::contains( listPlacedName, string_view( node->_pName ) ) == false && node->isReady( listPlacedName );
                        const bool bLaterName = pPick == nullptr || string_view( node->_pName ) > string_view( pPick->_pName );
                        if ( bCandidate && bLaterName )
                            pPick = node.get();
                    }
                    if ( pPick == nullptr )
                        return;
                    if ( pPrevious != nullptr )
                        pPick->_listDependency.push_back( pPrevious );
                    listPlacedName.push_back( pPick->_pName );
                    pPrevious = pPick->_pName;
                }
            }

        private:
            /** @brief 의존(기반 노드 말고)이 모두 @p listPlacedName 에 있는지입니다. */
            bool isReady( const vector<string_view>& listPlacedName ) const
            {
                const auto isWaiting = [&listPlacedName]( const utf8* pDependency )
                { return string_view( pDependency ) != OnlineServerKitName::kBase && VectorUtil::contains( listPlacedName, string_view( pDependency ) ) == false; };
                return ContainerUtil::containsIf( _listDependency, isWaiting ) == false;
            }

        private:
            unique_ptr<IOnlineServerKit> _kit;
            OnlineServerKitEntry         _entry;
            vector<const utf8*>          _listDependency; ///< 이 노드가 살아 있는 동안 컬렉션이 읽는다
            OnlineServerKitContext&      _context;
            optional<Error>&             _startupError; ///< 런타임의 기동 오류 칸(컬렉션 오류는 어느 노드인지만 적는다)
            const utf8*                  _pName;        ///< 팩토리의 이름(키트 모듈 라이브러리의 상수, 노드보다 오래 산다)
        };
    } // namespace

    /** @brief 조립의 부품입니다. 키트 범위가 키트와 기반 노드를 소유하고, `shutdown` 이 범위를 비운 뒤에야 나머지 부품이 사라집니다. */
    struct OnlineServerRuntime::Parts
    {
        MemoryServiceDatabase _memoryDatabase{};

        /// 메모리 캐시의 만료를 재는 시계. 서비스 시각(`initialize` · `update` 의 `now`)만 따른다 — 기록의 시한과 그 기록을 다시 쓰는 주기(하트비트 · 접속 상태 · 임대)가 한 시계다.
        /// 바깥 캐시(Valkey)도 만료를 제 벽시계로 잰다(시계를 앞으로 옮기면 키가 바로 만료한다 — https://valkey.io/commands/expire/). 서비스 시각이 벽시계인 운영에서는 둘이 같은 박자다.
        ManualClock                       _serviceClock;
        MetricRegistry&                   _metricRegistry;                ///< 설정이 준 지표 레지스트리(키트 문맥과 버스 읽기 기록이 나눠 쓴다)
        ServerBusReadLog                  _busReadLog{ _metricRegistry }; ///< 버스 읽기 거절 지표다. 키트에 가는 앞과 호스트의 앞이 함께 받는다
        unique_ptr<MemoryCacheDatabase>   _memoryCacheDatabase{};         ///< 캐시 드라이버가 메모리일 때만 있다
        OnlineServerConfig                _config{};
        SubsystemCollection               _kitScope{};                                                        ///< 기반 노드와 키트 노드를 소유하고, 키트가 내놓은 인터페이스를 타입으로 찾게 한다
        OnlineServerKitContext            _context{ _kitScope, ClockReference::realTime(), _metricRegistry }; ///< 외부 HTTP 시한은 실제 시계로 잰다. 바깥 서버의 답은 벽시계로 온다
        unique_ptr<ServiceStore>          _store{};
        unique_ptr<ICacheStore>           _cache{};
        unique_ptr<IStreamTransport>      _ownedTransport{};
        unique_ptr<IStreamTransport>      _ownedAdminTransport{};
        unique_ptr<ITLSContext>           _tlsContext{};
        ServiceScheduler                  _scheduler{};
        ServiceTTLMonitor                 _ttlMonitor{};
        RemoteConfig                      _remoteConfig{};
        OnlineServiceHost                 _host{};
        unique_ptr<CacheServerBus>        _bus{};
        unique_ptr<ServerBus>             _busFront{}; ///< 키트 문맥에 넘기는 타입 있는 앞이다. 전송(`_bus`)은 호스트만 받는다
        ServerRegistration                _registration{};
        vector<OnlineServerKitSubsystem*> _listKit{};      ///< 초기화한 키트(초기화 순서). 소유는 `_kitScope`
        optional<Error>                   _startupError{}; ///< 노드가 남긴 기동 오류(어느 키트 · 무엇)
        ServiceHealthRegistry*            _pHealthRegistry{ nullptr };
        UnixMilliseconds                  _nextRemoteConfigReloadMs{ 0 }; ///< 벽시계 틱이라 `ServicePeriodicJob::isPeriodDue` 로 되돌림을 견뎌 잰다
        optional<int32>                   _gameConnectionCount{};         ///< 게임 포트에 붙은 접속 수(`setGameConnectionCount`). 없으면 게임 포트를 열지 않는 서버다
        optional<UnixMilliseconds>        _nextDrainReportMs;             ///< 종료를 알린 뒤에만 값이 있다
        optional<int32>                   _healthCheckIndex;              ///< 헬스 표에 올린 검사(표가 없으면 비어 있다)
        int32                             _reportedLoad{ 0 };             ///< 마지막으로 등록에 알린 부하 — 늘어난 만큼 서버 사이의 좌석 예약을 확정한다
        Parts( UnixMilliseconds now, MetricRegistry& metricRegistry )
            : _serviceClock{ OnlineServerRuntimeInternal::toCacheTime( now ) }
            , _metricRegistry{ metricRegistry }
        {
        }
    };

    /**
     * @class OnlineServerRuntime::BaseNode
     * @brief 공통 기반(저장소 · 캐시 · 버스 · 예약 작업 · 호스트)의 노드입니다. 모든 키트가 이것에 의존하므로 처음 서고, 키트가 모두 멈춘 뒤 멈추며, 키트가 모두 종료한 뒤 종료합니다.
     * @details 호스트는 이 노드의 `initialize` 가 아니라 키트 `initialize` 뒤에 런타임이 띄운다(키트가 바인딩을 먼저 등록한다). 내리는 것은 이 노드의 `stop` 이다.
     */
    class OnlineServerRuntime::BaseNode final : public Subsystem
    {
    public:
        /** @p settings 는 `initialize` 의 인자이고 그 함수가 도는 동안(컬렉션 초기화)만 읽는다. */
        BaseNode( OnlineServerRuntime& runtime, Desc& settings, UnixMilliseconds now )
            : _runtime{ runtime }
            , _settings{ settings }
            , _now{ now }
        {
        }

        SubsystemInitResult initializeSubsystem() override
        {
            expected<void> result = _runtime.createStores( _settings, _now );
            if ( result.has_value() )
                return SubsystemInitResult::Succeeded;
            _runtime._parts->_startupError = std::move( result ).error();
            // 컬렉션은 초기화에 실패한 노드를 종료하지 않는다 — 반쯤 만든 저장소 · 캐시를 여기서 내린다.
            stopSubsystem();
            shutdownSubsystem();
            return SubsystemInitResult::Failed;
        }

        void stopSubsystem() override
        {
            // 키트가 모두 멈춘 뒤다. 시작하지 않았어도 종료해도 된다 — 호스트는 자기 초기화 비트를 보고, 스케줄러는 목록과 저장소 포인터를 비울 뿐이다.
            Parts& parts = *_runtime._parts;
            parts._host.shutdown();
            parts._ttlMonitor.shutdown(); // 저장소가 살아 있을 때 맡긴 쓸기를 회수한다
            parts._scheduler.shutdown();
            if ( parts._store != nullptr )
            {
                // 맡은 쓰기(접속자의 마지막 저장 포함)가 저장소에 닿은 뒤 멈춘다 — `shutdown` 은 돌지 못한 일을 닫힌 연결로 끝내 쓰기를 잃는다.
                if ( parts._store->drain( Deadline::after( ClockReference::realTime(), ServiceStore::kStopDrain ) ) == false )
                {
                    SW_LOG_ERROR_ID( "OnlineServerRuntime.StoreDrainTimedOut", "Online services are stopping with %# store job(s) unfinished after %# ms - their writes are lost", parts._store->getPendingCount(),
                                     ServiceStore::kStopDrain.toMilliseconds() );
                }
                parts._store->shutdown();
                (void)parts._store->pollCompletions(); // 남은 완료가 로그인 서비스 같은 로직을 부른다 — 키트 shutdown 전에
            }
        }

        void shutdownSubsystem() override
        {
            Parts& parts = *_runtime._parts;
            if ( parts._cache != nullptr )
                parts._cache->shutdown();
        }

        SW_SUBSYSTEM_NAME( OnlineServerKitName::kBase, MemoryTag::Game );

    private:
        OnlineServerRuntime& _runtime;
        Desc&                _settings;
        UnixMilliseconds     _now;
    };

    OnlineServerRuntime::OnlineServerRuntime()
        : _parts{}
        , _bInitialized{ SW_FALSE }
    {
    }

    OnlineServerRuntime::~OnlineServerRuntime()
    {
        shutdown();
    }

    expected<void> OnlineServerRuntime::resolveStores( const ServerConfig& serverConfig, const OnlineServerConfig& onlineConfig, Desc& outSettings )
    {
        using Internal = OnlineServerRuntimeInternal;
        // 비밀은 런타임이 드라이버에 넘긴 뒤 지운다
        const expected<const ServerStoreEntry*> pStore = Internal::findEntry( serverConfig._mapStore, onlineConfig._storeName, "_storeName", "_mapStore", outSettings._store._secret );
        if ( pStore.has_value() == false )
            return unexpected( pStore.error() );
        outSettings._store._driver                     = ( *pStore )->_driver;
        outSettings._store._connection                 = ( *pStore )->_connection;
        const expected<const ServerCacheEntry*> pCache = Internal::findEntry( serverConfig._mapCache, onlineConfig._cacheName, "_cacheName", "_mapCache", outSettings._cache._secret );
        if ( pCache.has_value() == false )
            return unexpected( pCache.error() );
        outSettings._cache._driver          = ( *pCache )->_driver;
        outSettings._cache._connection      = ( *pCache )->_endpoint;
        const expected<void> linkDelayCheck = Internal::validateCacheLinkDelay( ( *pCache )->_driver, ( *pCache )->_linkDelay, onlineConfig._cacheName );
        if ( linkDelayCheck.has_value() == false )
            return unexpected( linkDelayCheck.error() );
        outSettings._cacheLinkDelay = ( *pCache )->_linkDelay;
        return {};
    }

    expected<void> OnlineServerRuntime::initialize( Desc settings, UnixMilliseconds now )
    {
        SW_ASSERT( _bInitialized == SW_FALSE );
        if ( settings._pMetricRegistry == nullptr )
            return unexpected( Error{ Error::Type::InvalidArgument, "the online runtime needs a metric registry (_pMetricRegistry)" } );
        _parts        = make_unique<Parts>( now, *settings._pMetricRegistry );
        _bInitialized = SW_TRUE; // 실패해도 `shutdown` 이 만든 것까지 정리한다
        Parts& parts  = *_parts;

        parts._config          = std::move( settings._config ); // 이 뒤로 설정은 `parts._config` 만 읽는다(`settings` 는 저장소 · 전송 · TLS 칸만 쓴다)
        parts._pHealthRegistry = settings._pHealthRegistry;
        if ( parts._pHealthRegistry != nullptr )
            parts._healthCheckIndex = parts._pHealthRegistry->registerCheck( kHealthCheckName, true );

        SubsystemCollection& collection = parts._kitScope;
        const Subsystem&     baseNode   = collection.add( make_unique<BaseNode>( *this, settings, now ) );
        expected<void>       kits       = addKits( settings._bReverseIndependentKitOrder == SW_TRUE );
        if ( kits.has_value() == false )
            return kits;
        if ( collection.initializeAll( SubsystemHostMask::All ) == false )
        {
            if ( parts._startupError.has_value() )
                return unexpected( *parts._startupError );
            return unexpected( Error{ Error::Type::Cycle, "the online kits could not be ordered", collection.getError() } ); // 정렬 오류(순환)는 컬렉션 글이다
        }
        for ( const uint32 index : collection.getInitializedIndices() )
        {
            Subsystem& node = collection.getSubsystem( index );
            if ( &node != &baseNode )
                parts._listKit.push_back( static_cast<OnlineServerKitSubsystem*>( &node ) );
        }
        {
            // 기반 규칙 뒤에 키트가 `initialize` 에서 올린 자기 테이블 규칙을 붙인다 — 런타임은 키트 테이블을 모른다.
            using Internal                  = OnlineServerRuntimeInternal;
            vector<ServiceTTLRule> listRule = Internal::makeTTLRules( parts._config );
            for ( ServiceTTLRule& rule : parts._context._listTTLRule )
            {
                listRule.push_back( std::move( rule ) );
            }
            for ( ServiceTTLRule& rule : listRule )
            {
                rule._backfillRollout = parts._config.getBackfillRollout(); // 배포 창은 서버 전체에 하나다. 옛 판 서버가 내려가는 시간은 표와 상관없다
            }
            parts._context._listTTLRule.clear();
            if ( parts._ttlMonitor.initialize( *parts._store, parts._scheduler, std::move( listRule ), parts._config._ttlSweepMinuteOfDay ) == false )
                return unexpected( Error{ Error::Type::ExternalFailure, "the TTL sweep job could not be scheduled" } );
        }
        expected<void> host = startHost( settings );
        if ( host.has_value() == false )
            return host;
        for ( OnlineServerKitSubsystem* pKit : parts._listKit )
        {
            expected<void> started = pKit->start();
            if ( started.has_value() == false )
                return started;
        }
        expected<void> registered = registerServer( now );
        if ( registered.has_value() == false )
            return registered;

        if ( parts._pHealthRegistry != nullptr && parts._healthCheckIndex.has_value() )
            parts._pHealthRegistry->setCheck( *parts._healthCheckIndex, HealthState::Ok, "" );
        vector<string> listKitName;
        collectKitNames( listKitName );
        const string kitText = StringUtil::join( listKitName, ", " );
        SW_LOG_INFO_ID( "OnlineServerRuntime.OnlineServicesListeningPort", "Online services listening on port %# (admin port %#, server %#, kits: %#)", parts._host.getListenPort(), parts._host.getAdminListenPort(),
                        parts._context._serverID, kitText.empty() ? "none" : kitText.c_str() );
        return {};
    }

    expected<void> OnlineServerRuntime::createStores( Desc& settings, UnixMilliseconds now )
    {
        using Internal = OnlineServerRuntimeInternal;
        Parts& parts   = *_parts;
        // 드라이버는 필수다 - 항목을 빠뜨린 설정이 재시작에 데이터를 잃는 저장소로 정상 기동하지 않게 한다.
        // 비밀(`SecretText`)은 실패로 돌아가도 `initialize` 의 설정 사본이 사라질 때 지워진다. 드라이버에 넘긴 뒤에는 바로 지운다.
        if ( settings._store._driver.empty() || settings._cache._driver.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "the online runtime needs a store and a cache driver (use 'memory' for an in-process one)" } );
        // 프로세스 안 저장소 · 캐시는 다른 서버가 보지 못한다 — 버스 · 접속 상태 · 로그인 시도 제한 · 일회용 nonce · 세션 끊기가 서버마다 따로 돈다.
        const bool bProcessLocal = Internal::isMemoryDriver( settings._store._driver ) || Internal::isMemoryDriver( settings._cache._driver );
        if ( parts._config._topology == OnlineServerTopology::MultiServer && bProcessLocal )
            return unexpected( Error{ Error::Type::InvalidArgument, "the multi-server topology needs a store and a cache every server shares ('memory' is in-process)" } );
        if ( Internal::isMemoryDriver( settings._store._driver ) )
        {
            parts._store = make_unique<MemoryServiceStore>( &parts._memoryDatabase );
        }
        else
        {
            IServiceStoreDriver* const pDriver = GameInstanceSubsystem::findSubsystem<IServiceStoreDriver>();
            if ( pDriver == nullptr )
                return unexpected( Error{ Error::Type::Unsupported, "the store driver needs a storage kit (Game_Server_SQLStore) that is not loaded", settings._store._driver } );
            expected<unique_ptr<ServiceStore>> store =
                pDriver->createServiceStore( settings._store._driver, settings._store._connection, settings._store._secret.reveal(), parts._config._storeWorkerCount, now );
            settings._store._secret.secureZero();
            if ( store.has_value() == false )
                return unexpected( store.error() );
            parts._store = std::move( *store );
        }
        parts._store->setMaxRecordBytes( parts._config._limit._maxRecordBytes );

        if ( Internal::isMemoryDriver( settings._cache._driver ) )
        {
            // 설정을 코드로 채운 길(테스트 · 봇)도 여기를 지나므로 거절은 이 자리에서 한다.
            const expected<void> linkDelayCheck = Internal::validateCacheLinkDelay( settings._cache._driver, settings._cacheLinkDelay, settings._cache._driver );
            if ( linkDelayCheck.has_value() == false )
                return unexpected( linkDelayCheck.error() );
            parts._memoryCacheDatabase = make_unique<MemoryCacheDatabase>( parts._serviceClock );
            parts._cache               = make_unique<MemoryCacheStore>( parts._memoryCacheDatabase.get() );
        }
        else
        {
            ICacheStoreDriver* const pDriver = GameInstanceSubsystem::findSubsystem<ICacheStoreDriver>();
            if ( pDriver == nullptr )
                return unexpected( Error{ Error::Type::Unsupported, "the cache driver needs a storage kit (Game_Server_CacheStore) that is not loaded", settings._cache._driver } );
            expected<unique_ptr<ICacheStore>> cache =
                pDriver->createCacheStore( settings._cache._driver, settings._cache._connection, settings._cache._secret.reveal(), settings._cacheLinkDelay );
            settings._cache._secret.secureZero();
            if ( cache.has_value() == false )
                return unexpected( cache.error() );
            parts._cache = std::move( *cache );
        }

        const uint64 serverID = static_cast<uint64>( parts._config._serverID );
        parts._bus            = make_unique<CacheServerBus>( nullptr, serverID ); // 라우터는 호스트가 연 뒤에 묶는다
        parts._busFront       = make_unique<ServerBus>( *parts._bus, parts._busReadLog );
        parts._scheduler.initialize( *parts._store, serverID );
        // 키트가 구간 작업을 등록하기 전이다. 보존 쓸기는 키트가 규칙을 올린 뒤 `initialize` 가 등록한다
        parts._scheduler.setRunTTL( parts._config._scheduleRunTTL.getExpireAfter() );
        parts._nextRemoteConfigReloadMs = now + Internal::kRemoteConfigReload; // 첫 주기는 기동 때 읽는 이것이다
        parts._remoteConfig.requestReload( *parts._store );

        OnlineServerKitContext& context = parts._context;
        context._pHost                  = &parts._host;
        context._pStore                 = parts._store.get();
        // 전용 서버의 게임 모듈도 같은 저장소를 쓴다 — 키트 범위에 걸어 호스트 칸(`IServerKitLocator` · `ServerKitDependencies<ServerKitRequired<ServiceStore>, …>`)으로 찾게 한다(키트 인터페이스와 같은 길).
        if ( parts._kitScope.registerBorrowed<ServiceStore>( parts._store.get() ) == false )
            return unexpected( Error{ Error::Type::AlreadyExists, "the service store is already in the kit scope" } );
        if ( parts._kitScope.registerBorrowed<ServerBus>( parts._busFront.get() ) == false )
            return unexpected( Error{ Error::Type::AlreadyExists, "the server bus is already in the kit scope" } );
        context._pCache              = parts._cache.get();
        context._pBus                = parts._busFront.get();
        context._pScheduler          = &parts._scheduler;
        context._pRemoteConfig       = &parts._remoteConfig;
        context._pHealthRegistry     = settings._pHealthRegistry;
        context._pConfig             = &parts._config;
        context._serverID            = serverID;
        context._now                 = now;
        ServerDescriptor& descriptor = context._serverDescriptor;
        descriptor._serverID         = serverID;
        descriptor._type             = parts._config._serverType;
        descriptor._region           = parts._config._region;
        descriptor._address          = parts._config._publicAddress;
        descriptor._port             = settings._gamePort;
        descriptor._portCount        = settings._gamePortCount;
        descriptor._capacity         = parts._config._capacity;
        return {};
    }

    expected<void> OnlineServerRuntime::addKits( bool bReverseIndependentOrder )
    {
        Parts&                                      parts       = *_parts;
        const vector<const OnlineServerKitFactory*> listFactory = OnlineServerKitFactory::getEntries().getItems(); // 사본 — 키트를 만드는 동안 표가 바뀌어도 색인이 어긋나지 않는다
        vector<OnlineServerKitEntry>                listEntryByFactory( listFactory.size() );                      // 이름이 빈 칸은 설정에 없는 키트
        if ( parts._config._mapKit.empty() )
        {
            // 띄울 키트는 운영자가 고른다. 빌드에 포함된 키트를 모두 띄우면 데이터가 필요한 키트(경제의 카탈로그)가 기동을 막고, 띄울 생각이 없던 포트가 열린다.
            return unexpected( Error{ Error::Type::InvalidArgument, "the online service config lists no kits (_mapKit)" } );
        }
        for ( const auto& [name, settings] : parts._config._mapKit )
        {
            const string&          kitName      = name; // C++17 람다는 구조화 바인딩을 잡지 못한다
            const optional<size_t> factoryIndex = VectorUtil::findIndexIf( listFactory, [&kitName]( const OnlineServerKitFactory* pFactory )
            { return string_view( pFactory->_pName ) == kitName; } );
            if ( factoryIndex.has_value() == false )
            {
                string known;
                StringUtil::appendJoined( known, listFactory, ", ", []( const OnlineServerKitFactory* pFactory )
                { return string_view( pFactory->_pName ); } );
                Error error{ Error::Type::NotFound, "the online kit is not in this build", name };
                error.appendDetail( " (registered: " ).appendDetail( known.empty() ? string_view( "none" ) : string_view( known ) ).appendDetail( ")" );
                return unexpected( error );
            }
            listEntryByFactory[*factoryIndex]._name     = name;
            listEntryByFactory[*factoryIndex]._settings = settings;
        }
        // 순서는 설정에 적힌 순서가 아니라 노드의 이름 의존이 정한다(컬렉션의 위상 정렬).
        vector<unique_ptr<OnlineServerKitSubsystem>> listNode;
        for ( size_t factoryIndex = 0; factoryIndex < listFactory.size(); ++factoryIndex )
        {
            const OnlineServerKitEntry* pEntry = &listEntryByFactory[factoryIndex];
            if ( pEntry->_name.empty() )
                continue;
            unique_ptr<IOnlineServerKit> kit = listFactory[factoryIndex]->_pCreate();
            if ( kit == nullptr )
                return unexpected( Error{ Error::Type::ExternalFailure, "the online kit could not be created", pEntry->_name } );
            // 이름은 키트의 형식 목록에서 나온다(`OnlineServerKit`) — 한 키트가 인터페이스 여럿을 내면 같은 이름이 거듭되므로 한 번만 넣는다.
            vector<const utf8*> listDependency{ OnlineServerKitName::kBase };
            const auto          addDependency = [&listDependency]( const utf8* pName )
            {
                if ( ContainerUtil::containsIf( listDependency, [pName]( const utf8* pListed )
                { return string_view( pListed ) == pName; } ) == false )
                    listDependency.push_back( pName );
            };
            const auto isKitListed = [&parts]( const utf8* pName )
            { return ContainerUtil::contains( parts._config._mapKit, string_view( pName ) ); };
            for ( const utf8* pRequired : kit->getRequiredKits() )
            {
                if ( isKitListed( pRequired ) == false )
                {
                    Error error{ Error::Type::NotFound, "the online kit needs a kit the online service config does not list (_mapKit)", pEntry->_name };
                    error.appendDetail( " needs " ).appendDetail( pRequired );
                    return unexpected( error );
                }
                addDependency( pRequired );
            }
            // 서버끼리 나누는 인터페이스는 서버 여러 대에서 선택이 아니다 — 빠진 채 서면 서버마다 따로 돈다.
            for ( const utf8* pShared : kit->getMultiServerKits() )
            {
                const bool bMissing = parts._config._topology == OnlineServerTopology::MultiServer && isKitListed( pShared ) == false;
                if ( bMissing )
                {
                    Error error{ Error::Type::NotFound, "the multi-server topology needs a kit the online service config does not list (_topology, _mapKit)", pEntry->_name };
                    error.appendDetail( " needs " ).appendDetail( pShared );
                    return unexpected( error );
                }
            }
            for ( const utf8* pOptional : kit->getOptionalKits() )
            {
                if ( isKitListed( pOptional ) )
                    addDependency( pOptional );
            }
            listNode.push_back(
                make_unique<OnlineServerKitSubsystem>( std::move( kit ), listFactory[factoryIndex]->_pName, *pEntry, std::move( listDependency ), parts._context, parts._startupError ) );
        }
        if ( bReverseIndependentOrder )
            OnlineServerKitSubsystem::chainReverseNameOrder( listNode );
        for ( unique_ptr<OnlineServerKitSubsystem>& node : listNode )
        {
            (void)parts._kitScope.add( std::move( node ) );
        }
        return {};
    }

    expected<void> OnlineServerRuntime::startHost( Desc& settings )
    {
        Parts&                  parts = *_parts;
        OnlineServiceHost::Desc hostSettings;
        hostSettings._transportSettings._ioThreadCount              = parts._config._ioThreadCount;
        hostSettings._transportSettings._maxConnections             = parts._config._maxConnections;
        hostSettings._transportSettings._maxReadsPerEvent           = parts._config._maxReadsPerEvent;
        hostSettings._transportSettings._maxReadBytesPerEvent       = parts._config._maxReadBytesPerEvent;
        hostSettings._transportSettings._maxConnectionsPerRemote    = parts._config._maxConnectionsPerRemote;
        hostSettings._transportSettings._handshakeTimeout           = parts._config._handshakeTimeout;
        hostSettings._transportSettings._sendStallTimeout           = parts._config._sendStallTimeout;
        hostSettings._listenAddress                                 = settings._listenAddress;
        hostSettings._pServiceStore                                 = parts._store.get();
        hostSettings._pCacheStore                                   = parts._cache.get();
        hostSettings._pServerBusTransport                           = parts._bus.get();
        hostSettings._pServerBusReadLog                             = &parts._busReadLog;
        hostSettings._pMetricRegistry                               = &parts._metricRegistry; // 서비스 스트림의 닫힘 사유 · 받지 않은 수락 · 바이트를 올린다
        hostSettings._pRemoteConfig                                 = &parts._remoteConfig;
        hostSettings._requestBurstPerRemote                         = parts._config._requestBurstPerRemote;
        hostSettings._maxPendingCallsPerService                     = parts._config._maxPendingCallsPerService;
        hostSettings._requestBurstPerAccount                        = parts._config._requestBurstPerAccount;
        hostSettings._mapRequestWeight                              = parts._config._mapRequestWeight;
        hostSettings._limit                                         = parts._config._limit;
        hostSettings._endpointSettings._maxTotalPendingReceiveBytes = parts._config._maxTotalPendingReceiveBytes;
        hostSettings._endpointSettings._maxDecompressRatio          = parts._config._maxDecompressRatio;
        hostSettings._endpointSettings._maxPingsPerSecond           = parts._config._maxPingsPerSecond;
        hostSettings._endpointSettings._maxOutstandingPings         = parts._config._maxOutstandingPings;
        hostSettings._requestSettings._maxRequestTimeout            = parts._config._maxRequestTimeout;
        hostSettings._requestSettings._maxRefusedRequestsPerSecond  = parts._config._maxRefusedRequestsPerSecond;
        if ( settings._bTLS == SW_TRUE )
        {
            // 서비스 스트림은 TLS 1.3 이다. 경로가 둘 다 비면 Dev 만 개발용 인증서를 쓰고 Shipping 은 여기서 멈춘다.
            expected<unique_ptr<ITLSContext>> tlsContext =
                NetSecurity::createServerTLSContext( GameInstanceSubsystem::getSubsystem<INetSecurityProvider>(), settings._tlsCertificateFile, settings._tlsPrivateKeyFile, settings._tlsPrivateKeyPassphrase.reveal() );
            settings._tlsPrivateKeyPassphrase.secureZero();
            if ( tlsContext.has_value() == false )
                return unexpected( tlsContext.error() );
            parts._tlsContext                           = std::move( *tlsContext );
            hostSettings._endpointSettings._pTLSContext = parts._tlsContext.get();
        }
        IStreamTransport* pTransport = settings._pTransport;
        if ( pTransport == nullptr )
        {
            // 플레이어 서비스 리슨은 브라우저 클라이언트(WebSocket)도 받는다 — 첫 바이트로 가르는 장식자라 원시 TCP 클라이언트는 그대로 지난다.
            unique_ptr<IStreamTransport> platformTransport = StreamTransportFactory::createPlatformTransport();
            // 프록시 뒤 배치면 PROXY v2 머리가 TLS · WebSocket 보다 먼저 온다 — 그 장식자가 플랫폼 전송 바로 위에 선다(감사 O-17)
            if ( platformTransport != nullptr && parts._config._listTrustedProxy.empty() == false )
            {
                expected<vector<uint32>> listTrustedProxy = ProxyProtocolAcceptTransport::parseTrustedProxies( parts._config._listTrustedProxy );
                if ( listTrustedProxy.has_value() == false )
                    return unexpected( listTrustedProxy.error() );
                platformTransport = make_unique<ProxyProtocolAcceptTransport>( std::move( platformTransport ), std::move( *listTrustedProxy ) );
            }
            if ( platformTransport != nullptr )
                parts._ownedTransport = make_unique<WebSocketAcceptTransport>( std::move( platformTransport ) );
            pTransport = parts._ownedTransport.get();
        }
        if ( settings._bAdminListener == SW_TRUE )
        {
            // GM 리슨 — 서비스의 노출(`OnlineServiceExposure`)대로 GM 서비스는 이 리슨만, 플레이어 서비스는 서비스 리슨만 받는다.
            hostSettings._adminListenAddress = settings._adminListenAddress;
            hostSettings._pAdminTransport    = settings._pAdminTransport;
            if ( hostSettings._pAdminTransport == nullptr )
            {
                parts._ownedAdminTransport    = StreamTransportFactory::createPlatformTransport();
                hostSettings._pAdminTransport = parts._ownedAdminTransport.get();
            }
        }
        const bool bAdminTransportMissing = settings._bAdminListener == SW_TRUE && hostSettings._pAdminTransport == nullptr;
        if ( pTransport == nullptr || bAdminTransportMissing )
            return unexpected( Error{ Error::Type::Unsupported, "online services need a stream transport and this platform has none" } );
        expected<void> host = parts._host.initialize( pTransport, hostSettings );
        if ( host.has_value() == false )
            return host;
        parts._context._pRouter                  = &parts._host.getCacheRouter();
        [[maybe_unused]] const bool bRouterBound = parts._bus->linkRouter( parts._context._pRouter );
        SW_ASSERT( bRouterBound ); // 호스트를 띄우기 전에는 아무도 버스를 구독하지 않았다
        return {};
    }

    expected<void> OnlineServerRuntime::registerServer( UnixMilliseconds now )
    {
        Parts& parts = *_parts;
        if ( parts._config._publicAddress.empty() )
            return {}; // 서비스 전용 서버 — 게임 서버로 고를 대상이 아니다
        const ServerDescriptor& descriptor = parts._context._serverDescriptor;
        if ( parts._registration.initialize( parts._context._pRouter, descriptor ) == false )
        {
            Error error{ Error::Type::ExternalFailure, "this server could not be registered in the server directory", "type '" };
            error.appendDetail( descriptor._type ).appendDetail( "', region '" ).appendDetail( descriptor._region ).appendDetail( "'" );
            return unexpected( error );
        }
        parts._registration.setState( ServerState::Open );
        parts._registration.update( now ); // 기동 안에서 바로 쓴다 — 첫 틱에 서버 목록을 읽는 키트(매칭 · 디렉터리)가 이 서버를 본다. 첫 틱의 키트 뒤로 미루면 첫 읽기가 빈 목록을 받고 읽기 주기(벽시계)만큼 배정이 늦다
        return {};
    }

    void OnlineServerRuntime::shutdown()
    {
        if ( _bInitialized == SW_FALSE )
            return;
        _bInitialized = SW_FALSE;
        Parts& parts  = *_parts;
        parts._registration.shutdown(); // 등록하지 않은 서버(서비스 전용 · 기동 실패)면 할 일이 없다
        // 키트 stop(역순) → 기반 stop(호스트 → 예약 작업 → 저장소와 남은 완료) → 키트 shutdown(역순) → 기반 shutdown(캐시) → 역순 소멸.
        // 순서는 모든 키트가 기반 노드에 의존하는 것 하나에서 나온다. 초기화에 성공한 노드만 종료를 받는다.
        parts._listKit.clear();
        parts._kitScope.destroyAll();
        if ( parts._pHealthRegistry != nullptr && parts._healthCheckIndex.has_value() )
            parts._pHealthRegistry->setCheck( *parts._healthCheckIndex, HealthState::Failing, "stopped" );
        _parts.reset();
    }

    void OnlineServerRuntime::setGameConnectionCount( int32 connectionCount )
    {
        if ( _bInitialized == SW_TRUE )
            _parts->_gameConnectionCount = connectionCount;
    }

    void OnlineServerRuntime::update( UnixMilliseconds now )
    {
        if ( _bInitialized == SW_FALSE )
            return;
        Parts& parts = *_parts;
        parts._serviceClock.setMilliseconds( OnlineServerRuntimeInternal::toCacheTime( now ) ); // 이 틱의 서비스가 보는 시각과 캐시의 만료가 같은 값이다
        parts._host.update( now );
        parts._scheduler.update( now );
        for ( OnlineServerKitSubsystem* pKit : parts._listKit )
        {
            pKit->update( now );
        }
        if ( parts._registration.isActive() )
        {
            const int32 load = parts._gameConnectionCount.has_value() ? *parts._gameConnectionCount : parts._host.getConnectionCount();
            parts._registration.setCapacity( parts._context._serverDescriptor._capacity );
            parts._registration.setLoad( load );
            if ( load > parts._reportedLoad ) // 들어온 만큼 예약을 확정한다 — 부하와 예약을 두 번 세지 않게(누가 예약한 좌석인지는 가리지 않는다: 늘어난 부하는 예약된 사람이 먼저다)
                parts._registration.confirmSeats( load - parts._reportedLoad );
            parts._reportedLoad = load;
            parts._registration.update( now );
        }
        if ( ServicePeriodicJob::isPeriodDue( now, parts._nextRemoteConfigReloadMs, OnlineServerRuntimeInternal::kRemoteConfigReload ) )
        {
            parts._nextRemoteConfigReloadMs = now + OnlineServerRuntimeInternal::kRemoteConfigReload;
            parts._remoteConfig.requestReload( *parts._store );
        }
        if ( parts._nextDrainReportMs.has_value() && ServicePeriodicJob::isPeriodDue( now, *parts._nextDrainReportMs, OnlineServerRuntimeInternal::kDrainReport ) )
        {
            parts._nextDrainReportMs = now + OnlineServerRuntimeInternal::kDrainReport;
            StringBuilder<constant::buffer::kMax256> openKits;
            for ( const OnlineServerKitSubsystem* pKit : parts._listKit )
            {
                const int32 openCount = pKit->getOpenJobCount();
                if ( openCount > 0 )
                    openKits.appendFormat( " %# %#", pKit->getKitName().c_str(), openCount );
            }
            SW_LOG_INFO_ID( "OnlineServerRuntime.DrainWaiting", "종료 드레인: 온라인 서비스에 연결 %# 개가 남았다. 남은 일:%#", parts._host.getConnectionCount(), openKits.view().empty() ? " 없음" : openKits.c_str() );
        }
    }

    uint16 OnlineServerRuntime::getListenPort() const
    {
        return _bInitialized == SW_TRUE ? _parts->_host.getListenPort() : 0;
    }

    int32 OnlineServerRuntime::getConnectionCount() const
    {
        return _bInitialized == SW_TRUE ? _parts->_host.getConnectionCount() : 0;
    }

    int32 OnlineServerRuntime::getOpenJobCount() const
    {
        if ( _bInitialized == SW_FALSE )
            return 0;
        int32 count = 0;
        for ( const OnlineServerKitSubsystem* pKit : _parts->_listKit )
        {
            count += pKit->getOpenJobCount();
        }
        return count;
    }

    void OnlineServerRuntime::beginShutdown( const ServerShutdownNotification& notification )
    {
        if ( _bInitialized == SW_FALSE )
            return;
        for ( OnlineServerKitSubsystem* pKit : _parts->_listKit )
        {
            pKit->beginShutdown( notification );
        }
        _parts->_nextDrainReportMs = DeterministicRunUtil::nowUnixMilliseconds() + OnlineServerRuntimeInternal::kDrainReport;
    }

    void OnlineServerRuntime::collectKitNames( vector<string>& outListName ) const
    {
        outListName.clear();
        if ( _parts == nullptr )
            return;
        for ( const OnlineServerKitSubsystem* pKit : _parts->_listKit )
        {
            outListName.push_back( pKit->getKitName() );
        }
    }

    const OnlineServerKitContext& OnlineServerRuntime::getContext() const
    {
        return ::sw::internal::LowLevelReportUtil::requireNonNull( _parts.get(), SW_FUNCTION_SIGNATURE )._context;
    }

    SubsystemCollection& OnlineServerRuntime::getKitScope() const
    {
        return ::sw::internal::LowLevelReportUtil::requireNonNull( _parts.get(), SW_FUNCTION_SIGNATURE )._kitScope;
    }
} // namespace sw
