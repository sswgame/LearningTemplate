#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"
#include "Engine/Network/Server/ServiceHealthRegistry.h"
#include "Engine/System/Config/Network/ServerConfig.h"

#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStoreDriver.h"
#include "Game/Framework/Runtime/Online/Directory/Server/ServerRegistration.h"
#include "Game/Framework/Runtime/Online/Directory/ServerRecord.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionListener.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IOfflinePushSink.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerRuntime.h"
#include "Game/Framework/Runtime/Online/Store/Server/IServiceStoreDriver.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Online/Server/OnlineConfigTestKitConfig.h"

SW_TEST_FILE_BEGIN( TestOnlineServerRuntime )

// OnlineServerRuntimeTest — 온라인 서비스 서버 조립: 키트를 이름 의존 순서로 세우고(설정 순서 · 이름 순서와 상관없이) 반대로 내린다, 앞 키트가 지역 범위에 건 인터페이스를
// 뒤 키트가 받는다, 모르는 키트 · 빠진 필수 키트 · 초기화와 시작 실패는 기동을 멈추고 만든 것을 되돌린다, 상태 검사(online_services)(nogpu).

using namespace sw;

namespace
{
    /** @struct OnlineServerRuntimeTestAccess @brief `OnlineServerRuntime` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct OnlineServerRuntimeTestAccess
    {
        static constexpr const utf8* kCollectKitNames = "collectKitNames";

        static void collectKitNames( const OnlineServerRuntime& self, vector<string>& outListName ) { test::ReflectedMethod<void( vector<string>& )>::call( self, kCollectKitNames, outListName ); }
    };

    /** @brief 키트가 남기는 사건 줄입니다. 픽스처가 케이스 앞뒤로 비운다(케이스 순서는 섞인다). */
    vector<string>& getKitEventLog()
    {
        static vector<string> s_listLine;
        return s_listLine;
    }

    void addKitEvent( const utf8* pName, const utf8* pEvent )
    {
        StringBuilder<constant::buffer::kMax128> line;
        line.appendFormat( "%#:%#", pName, pEvent );
        getKitEventLog().push_back( line.toString() );
    }

    /** @brief 테스트 제공 키트가 내놓는 디렉터리입니다. 제공 키트 상수가 테스트 키트 이름이라 받는 쪽의 의존 이름이 그것이 된다. */
    class ITestDirectory : public IAccountDirectory
    {
    public:
        static constexpr const utf8* kProviderKit = "test.provider";
    };

    /** @brief 이름은 제공 키트와 같지만 아무것도 걸지 않는 키트가 낼 것으로 적힌 인터페이스입니다. */
    class ITestSilent
    {
    public:
        static constexpr const utf8* kProviderKit           = "test.silent";
        static constexpr bool        kRequiredInMultiServer = true; ///< 서버끼리 나누는 인터페이스의 자리다(`AccountPresence` 와 같은 표식)

        ITestSilent()          = default;
        virtual ~ITestSilent() = default;

        ITestSilent( const ITestSilent& )            = delete;
        ITestSilent& operator=( const ITestSilent& ) = delete;
    };

    /** @brief 가짜 계정 디렉터리 — 앞 키트가 문맥에 내놓는 인터페이스 역할입니다. */
    class TestDirectory final : public ITestDirectory
    {
    public:
        [[nodiscard]] bool tryGetIdentity( AccountID accountID, AccountIdentity& outIdentity ) const override
        {
            outIdentity._accountID = accountID;
            return true;
        }
        [[nodiscard]] bool tryGetIdentityByDisplayName( string_view displayName, AccountIdentity& outIdentity ) const override
        {
            outIdentity._displayName = string( displayName );
            return false;
        }
        bool isAccountOnline( AccountID accountID ) const override { return accountID != kInvalidAccountID; }
    };

    /** @brief 신원을 내놓는 키트입니다. */
    class ProviderTestKit final : public OnlineServerKit<>
    {
    public:
        static constexpr const utf8* kName = ITestDirectory::kProviderKit;

        [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
        {
            addKitEvent( kName, context._pHost != nullptr && context._pStore != nullptr ? "init" : "init-without-base" );
            return exposeInterface<ITestDirectory>( context, entry, _directory );
        }
        expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& ) override
        {
            addKitEvent( kName, context._pRouter != nullptr ? "start" : "start-without-router" );
            return {};
        }
        const sw::IAccountDeletionListener* getAccountDeletionListener() const override { return nullptr; } // 테스트 키트는 표가 없다
        void                            stop() override { addKitEvent( kName, "stop" ); }
        void                            shutdown() override { addKitEvent( kName, "shutdown" ); }

    private:
        TestDirectory _directory;
    };

    /** @brief 앞 키트의 신원을 받아 쓰는 키트입니다(필수 의존). 설정 `_failStage` 가 `init` · `start` 이면 그 단계에 실패합니다. */
    class ConsumerTestKit final : public OnlineServerKit<OnlineKitRequired<ITestDirectory>>
    {
    public:
        static constexpr const utf8* kName = "test.consumer";

        ConsumerTestKit()
            : _bFailStart{ SW_FALSE }
        {
        }
        [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
        {
            (void)context;
            OnlineRuntimeTestKitConfig kitConfig;
            expected<void>             settings = entry.readSettings( kitConfig );
            if ( settings.has_value() == false )
                return settings;
            const string& failStage = kitConfig._failStage;
            if ( failStage == "init" )
                return sw::unexpected( Error{ Error::Type::InvalidArgument, "test init failure" } );
            _bFailStart = failStage == "start";
            addKitEvent( kName, "init" );
            return {};
        }
        expected<void> start( OnlineServerKitContext& context, const Dependencies& interfaces, const UnorderedDependencies& ) override
        {
            (void)context;
            if ( _bFailStart )
                return sw::unexpected( Error{ Error::Type::InvalidArgument, "test start failure" } );
            addKitEvent( kName, interfaces.get<ITestDirectory>().isAccountOnline( 7 ) ? "start" : "start-without-directory" );
            return {};
        }
        const sw::IAccountDeletionListener* getAccountDeletionListener() const override { return nullptr; } // 테스트 키트는 표가 없다
        void                            stop() override { addKitEvent( kName, isStarted() ? "stop" : "stop-unstarted" ); }
        void                            shutdown() override { addKitEvent( kName, "shutdown" ); }

    private:
        uint8 _bFailStart : 1;
    };

    /** @brief 제공 키트 이름(`test.silent`)으로 서지만 그 인터페이스를 걸지 않는 키트입니다. */
    class SilentTestKit final : public OnlineServerKit<>
    {
    public:
        static constexpr const utf8* kName = ITestSilent::kProviderKit;

        [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
        {
            (void)context;
            (void)entry;
            addKitEvent( kName, "init" );
            return {};
        }
        expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& ) override
        {
            (void)context;
            return {};
        }
        const sw::IAccountDeletionListener* getAccountDeletionListener() const override { return nullptr; } // 테스트 키트는 표가 없다
        void                            stop() override { addKitEvent( kName, "stop" ); }
        void                            shutdown() override { addKitEvent( kName, "shutdown" ); }
    };

    /** @brief 걸리지 않은 인터페이스를 필수로 받는 키트입니다. 런타임이 이 키트의 `initialize` 를 부르면 안 된다. */
    class NeedsSilentTestKit final : public OnlineServerKit<OnlineKitRequired<ITestSilent>>
    {
    public:
        static constexpr const utf8* kName = "test.needsSilent";

        [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
        {
            (void)context;
            (void)entry;
            addKitEvent( kName, "init" );
            return {};
        }
        expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& ) override
        {
            (void)context;
            return {};
        }
        const sw::IAccountDeletionListener* getAccountDeletionListener() const override { return nullptr; } // 테스트 키트는 표가 없다
        void                            stop() override { addKitEvent( kName, "stop" ); }
    };

    /** @brief 서버끼리 나누는 인터페이스(`ITestSilent`)를 선택으로 받는 키트입니다. 서버 한 대에서는 없어도 서고, 여러 대에서는 서지 않아야 한다. */
    class OptionalSharedTestKit final : public OnlineServerKit<OnlineKitRequired<>, OnlineKitOptional<ITestSilent, const ILedgerPolicy>>
    {
    public:
        static constexpr const utf8* kName = "test.optionalShared";

        [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& interfaces ) override
        {
            (void)context;
            (void)entry;
            addKitEvent( kName, interfaces.find<ITestSilent>() != nullptr ? "init" : "init-without-shared" );
            return {};
        }
        expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& ) override
        {
            (void)context;
            return {};
        }
        const sw::IAccountDeletionListener* getAccountDeletionListener() const override { return nullptr; } // 테스트 키트는 표가 없다
        void                            stop() override {}
    };

    /** @brief 디렉터리를 순서 없이 받는 키트입니다. 의존이 아니어도 `start` 는 모든 키트의 `initialize` 뒤라 찾는다. */
    class UnorderedTestKit final : public OnlineServerKit<OnlineKitRequired<>, OnlineKitOptional<>, OnlineKitUnordered<ITestDirectory>>
    {
    public:
        static constexpr const utf8* kName = "test.unordered";

        [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
        {
            (void)context;
            (void)entry;
            addKitEvent( kName, "init" );
            return {};
        }
        expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& unordered ) override
        {
            (void)context;
            addKitEvent( kName, unordered.find<ITestDirectory>() != nullptr ? "start" : "start-without-directory" );
            return {};
        }
        const sw::IAccountDeletionListener* getAccountDeletionListener() const override { return nullptr; } // 테스트 키트는 표가 없다
        void                            stop() override {}
    };

    /**
     * @brief 의존 이름이 형식 목록에서만 나오는지 보는 키트입니다(조립에 올리지 않는다).
     * @details 선언하지 않은 형식을 꺼내면(`interfaces.find<AccountPresence>()`) `static_assert` 로 컴파일이 멈추므로 실행 테스트로는 재지 않는다.
     */
    class TypeListTestKit final
        : public OnlineServerKit<OnlineKitRequired<ITestDirectory, IAccountDirectory>, OnlineKitOptional<const IAccountBlockList, IOfflinePushSink>, OnlineKitUnordered<const ILedgerPolicy>>
    {
    public:
        [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
        {
            (void)context;
            (void)entry;
            return {};
        }
        expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& ) override
        {
            (void)context;
            return {};
        }
        const sw::IAccountDeletionListener* getAccountDeletionListener() const override { return nullptr; } // 테스트 키트는 표가 없다
        void                            stop() override {}
    };

    /** @brief 여러 키트가 저마다 하나씩 내는 인터페이스입니다(`IConnectAdmission` 의 모양). 목록 밖 키트(`test.other`)는 걸지 못한다. */
    class ITestImplementation
    {
    public:
        static constexpr const utf8* kArrProviderKit[] = { "test.implA", "test.implB" };

        ITestImplementation()          = default;
        virtual ~ITestImplementation() = default;

        ITestImplementation( const ITestImplementation& )            = delete;
        ITestImplementation& operator=( const ITestImplementation& ) = delete;
    };

    struct TestImplementationKitA
    {
        static constexpr const utf8* kName = "test.implA";
    };
    struct TestImplementationKitB
    {
        static constexpr const utf8* kName = "test.implB";
    };
    struct TestImplementationKitOther
    {
        static constexpr const utf8* kName = "test.other";
    };

    /** @brief 구현 하나를 거는 키트입니다. 이름은 @p TKitName 의 `kName` 입니다. */
    template <class TKitName>
    class ImplementationTestKit final : public OnlineServerKit<>
    {
    public:
        static constexpr const utf8* kName = TKitName::kName;

        [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
        {
            addKitEvent( kName, "init" );
            return exposeInterface<ITestImplementation>( context, entry, _implementation );
        }
        expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& ) override
        {
            (void)context;
            return {};
        }
        const sw::IAccountDeletionListener* getAccountDeletionListener() const override { return nullptr; } // 테스트 키트는 표가 없다
        void                            stop() override {}

    private:
        ITestImplementation _implementation;
    };

    /** @brief 구현 목록을 받는 키트입니다. 받은 수를 사건 줄에 남깁니다. */
    class ImplementationListTestKit final : public OnlineServerKit<OnlineKitRequired<>, OnlineKitOptional<>, OnlineKitUnordered<>, OnlineKitImplementationList<const ITestImplementation>>
    {
    public:
        static constexpr const utf8* kName = "test.receiver";

        [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& interfaces ) override
        {
            (void)context;
            (void)entry;
            static constexpr const utf8* kArrEvent[] = { "init-0", "init-1", "init-2" };
            const size_t                 count       = interfaces.getImplementationList<const ITestImplementation>().size();
            addKitEvent( kName, kArrEvent[count < 2 ? count : 2] );
            return {};
        }
        expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& ) override
        {
            (void)context;
            return {};
        }
        const sw::IAccountDeletionListener* getAccountDeletionListener() const override { return nullptr; } // 테스트 키트는 표가 없다
        void                            stop() override {}
    };

    /** @brief 서버 색인 읽기의 답을 받아 둡니다(라우터 델리게이트는 멤버 함수다). */
    struct DirectoryIndexTestState
    {
        int32 _replyCount{ 0 };
        int32 _memberCount{ 0 };
        void  onReply( const CacheReply& reply )
        {
            ++_replyCount;
            _memberCount = static_cast<int32>( reply._listMember.size() );
        }
    };

    /** @brief 서버 기록 읽기의 답을 받아 둡니다. */
    struct DirectoryRecordTestState
    {
        int32        _replyCount{ 0 };
        ServerStatus _status{};
        void         onReply( const CacheReply& reply )
        {
            ++_replyCount;
            SW_EXPECT_TRUE( ServerRegistration::decode( reply, _status ) );
        }
    };

    /** @brief 캐시 읽기의 결과를 받아 둡니다. */
    struct CacheResultTestState
    {
        int32              _replyCount{ 0 };
        ServiceStoreResult _result{ ServiceStoreResult::Unavailable };
        void               onReply( const CacheReply& reply )
        {
            ++_replyCount;
            _result = reply._result;
        }
    };

    /** @brief 케이스마다 두 테스트 키트를 레지스트리에 올리고 사건 줄을 비웁니다. 소멸자가 둘 다 되돌립니다. */
    struct OnlineServerRuntimeTest
    {

        const OnlineServerKitAutoRegister<ConsumerTestKit> _consumer{ ConsumerTestKit::kName };
        const OnlineServerKitAutoRegister<ProviderTestKit> _provider{ ProviderTestKit::kName };
        MetricRegistry                                     _metricRegistry{};
        LoopbackStreamNetwork                              _network{};
        unique_ptr<IStreamTransport>                       _transport{ _network.createTransport() };
        OnlineServerRuntimeTest() { getKitEventLog().clear(); }
        ~OnlineServerRuntimeTest() { getKitEventLog().clear(); }

        /** @brief 런타임 설정입니다. 전송은 루프백, TLS 는 끈다. */
        OnlineServerRuntime::Desc makeSettings( std::initializer_list<const utf8*> listKitName )
        {
            OnlineServerRuntime::Desc settings;
            settings._bTLS                                    = SW_FALSE;
            settings._pMetricRegistry                         = &_metricRegistry;
            settings._pTransport                              = _transport.get();
            settings._config._ioThreadCount                   = 0;
            settings._config._serverType                      = "game"; // 아래는 온라인 서버 설정 파일의 값 — 필수 칸이다
            settings._config._region                          = "local";
            settings._config._capacity                        = 100;
            settings._config._maxConnections                  = 4096;
            settings._config._storeWorkerCount                = 4;
            settings._config._requestBurstPerRemote           = 1000000; // 테스트 클라이언트는 모두 127.0.0.1 이고, 요청 창은 서비스 시각으로 닫히는데 케이스의 시각은 거의 흐르지 않는다
            settings._config._requestBurstPerAccount          = 1000000;
            settings._config._maxConnectionsPerRemote         = 64;
            settings._config._handshakeTimeout                = Duration::fromSeconds( 10 );
            settings._config._maxPendingCallsPerService       = 100000; // 온라인 서버 설정 파일의 값 — 필수 칸이다
            settings._config._maxTotalPendingReceiveBytes     = 64 * 1024 * 1024;
            settings._config._sendStallTimeout                = Duration::fromSeconds( 60 );
            settings._config._maxDecompressRatio              = 256;
            settings._config._maxPingsPerSecond               = 4;
            settings._config._maxOutstandingPings             = 4;
            settings._config._maxRequestTimeout               = Duration::fromSeconds( 300 );
            settings._config._maxRefusedRequestsPerSecond     = 128;
            settings._config._maxReadsPerEvent                = 16;
            settings._config._maxReadBytesPerEvent            = 256 * 1024;
            settings._config._maxHTTP2ControlRepliesPerSecond = 32;
            settings._store._driver                           = OnlineServerStoreDesc::kMemoryDriverName;
            settings._cache._driver                           = OnlineServerStoreDesc::kMemoryDriverName;
            for ( const utf8* pName : listKitName )
            {
                settings._config._mapKit[string( pName )] = string(); // 설정을 적지 않은 키트는 빈 객체로 읽는다
            }
            return settings;
        }

        /** @brief 서비스 시각 @p now 에 캐시 키 @p key 를 읽은 결과입니다. 답이 올 때까지 같은 시각으로 돌린다. */
        static ServiceStoreResult readCacheKey( OnlineServerRuntime& runtime, string_view key, UnixMilliseconds now )
        {
            runtime.update( now );
            CacheStoreRouter&    router = *runtime.getContext()._pRouter;
            const Subscription   owner  = router.createReplySubscription();
            CacheResultTestState testState;
            router.submit( CacheRequest::makeGet( key ), owner, [&testState]( const CacheReply& reply )
            { testState.onReply( reply ); } );
            for ( int32 tick = 0; tick < 10 && testState._replyCount == 0; ++tick )
            {
                runtime.update( now );
            }
            SW_EXPECT_EQUAL( testState._replyCount, int32( 1 ) );
            return testState._result;
        }
    };
} // namespace

/** @brief [OnlineServerRuntimeTest] 설정에 거꾸로 적고 이름 순으로도 소비자가 앞이지만 필수 의존이 내놓는 키트를 먼저 세우고, 내릴 때는 반대 순서다 */
SW_TEST_CASE_F( OnlineServerRuntimeTest, KitsStartInOrderShareInterfacesAndStopInReverse )
{
    ServiceHealthRegistry     health{ Duration::fromSeconds( 10 ) };
    OnlineServerRuntime::Desc settings = makeSettings( { ConsumerTestKit::kName, ProviderTestKit::kName } );
    settings._pHealthRegistry          = &health;
    settings._listenAddress            = NetAddress::makeLoopback( 7451 );
    {
        OnlineServerRuntime runtime;
        {
            const expected<void> result = runtime.initialize( settings, UnixMilliseconds{ 1000 } );
            SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
        }
        SW_EXPECT_EQUAL( runtime.getListenPort(), uint16( 7451 ) );
        vector<string> listKitName;
        OnlineServerRuntimeTestAccess::collectKitNames( runtime, listKitName );
        SW_REQUIRE_EQUAL( listKitName.size(), size_t( 2 ) );
        SW_EXPECT_EQUAL( listKitName[0], string( ProviderTestKit::kName ) );
        SW_EXPECT_TRUE( runtime.getContext()._pBus != nullptr && runtime.getContext()._pRouter != nullptr );
        health.markTick( MonotonicNanoseconds{} + Duration::fromMilliseconds( 10 ) );
        SW_EXPECT_TRUE( health.isReady( MonotonicNanoseconds{} + Duration::fromMilliseconds( 10 ) ) ); // 조립이 끝나면 online_services 검사가 Ok
        runtime.update( UnixMilliseconds{ 1100 } );
        runtime.shutdown();
        SW_EXPECT_FALSE( health.isReady( MonotonicNanoseconds{} + Duration::fromMilliseconds( 10 ) ) ); // 내리면 다시 Failing
    }
    const vector<string>& listLine = getKitEventLog();
    SW_REQUIRE_EQUAL( listLine.size(), size_t( 8 ) );
    SW_EXPECT_EQUAL( listLine[0], string( "test.provider:init" ) );
    SW_EXPECT_EQUAL( listLine[1], string( "test.consumer:init" ) );
    SW_EXPECT_EQUAL( listLine[2], string( "test.provider:start" ) );
    SW_EXPECT_EQUAL( listLine[3], string( "test.consumer:start" ) );
    SW_EXPECT_EQUAL( listLine[4], string( "test.consumer:stop" ) );
    SW_EXPECT_EQUAL( listLine[5], string( "test.provider:stop" ) );
    SW_EXPECT_EQUAL( listLine[6], string( "test.consumer:shutdown" ) ); // 저장소를 내리고 남은 완료를 돌린 뒤
    SW_EXPECT_EQUAL( listLine[7], string( "test.provider:shutdown" ) );
}

/** @brief [OnlineServerRuntimeTest] 필수 인터페이스를 내놓을 키트가 설정에 없으면 기동 오류다(빈 칸으로 돌지 않는다) */
SW_TEST_CASE_F( OnlineServerRuntimeTest, MissingRequiredKitStopsStartup )
{
    {
        OnlineServerRuntime  runtime;
        const expected<void> failed1 = runtime.initialize( makeSettings( { ConsumerTestKit::kName } ), UnixMilliseconds{ 1000 } );
        SW_REQUIRE_FALSE( failed1.has_value() );
        StringBuilder<constant::buffer::kMax512> error1Builder;
        error1Builder.appendFormat( "%#", failed1.error() );
        const sw::string error1( error1Builder.view() );
        SW_EXPECT_TRUE( error1.find( "needs test.provider" ) != string::npos );
        runtime.shutdown();
    }
    SW_EXPECT_TRUE( getKitEventLog().empty() );
}

/** @brief [OnlineServerRuntimeTest] 설정을 코드로 채운 길도 memory 캐시에 건 링크 지연을 거절한다(설정 읽기를 거치지 않아도 말없이 버리지 않는다) */
SW_TEST_CASE_F( OnlineServerRuntimeTest, MemoryCacheLinkDelayStopsStartup )
{
    OnlineServerRuntime::Desc settings = makeSettings( { ProviderTestKit::kName } );
    settings._cacheLinkDelay           = Duration::fromMilliseconds( 40 );
    OnlineServerRuntime  runtime;
    const expected<void> failed = runtime.initialize( settings, UnixMilliseconds{ 1000 } );
    SW_REQUIRE_FALSE( failed.has_value() );
    StringBuilder<constant::buffer::kMax512> errorBuilder;
    errorBuilder.appendFormat( "%#", failed.error() );
    SW_EXPECT_TRUE( errorBuilder.toString().find( "_linkDelay" ) != string::npos );
    runtime.shutdown();
}

/** @brief [OnlineServerRuntimeTest] 의존 키트 이름은 받는 인터페이스 형식의 제공 키트 상수에서만 나온다 — 필수 · 선택은 형식 순서대로, 순서 없는 목록은 이름에 들지 않는다 */
SW_TEST_CASE_F( OnlineServerRuntimeTest, ProviderKitNamesComeFromTheInterfaceTypeList )
{
    TypeListTestKit               kit; // 조립에 올리지 않고 이름 목록만 본다
    const span<const utf8* const> listRequired = kit.getRequiredKits();
    SW_REQUIRE_EQUAL( listRequired.size(), size_t( 2 ) );
    SW_EXPECT_EQUAL( string_view( listRequired[0] ), string_view( "test.provider" ) );
    SW_EXPECT_EQUAL( string_view( listRequired[1] ), string_view( OnlineServerKitName::kAccount ) );
    const span<const utf8* const> listOptional = kit.getOptionalKits();
    SW_REQUIRE_EQUAL( listOptional.size(), size_t( 2 ) );
    SW_EXPECT_EQUAL( string_view( listOptional[0] ), string_view( OnlineServerKitName::kSocial ) );
    SW_EXPECT_EQUAL( string_view( listOptional[1] ), string_view( OnlineServerKitName::kLiveOps ) );

    ProviderTestKit noDependency;
    SW_EXPECT_EQUAL( noDependency.getRequiredKits().size(), size_t( 0 ) );
    SW_EXPECT_EQUAL( noDependency.getOptionalKits().size(), size_t( 0 ) );

    ImplementationListTestKit     receiver; // 구현 목록의 제공 키트는 선택 의존처럼 먼저 선다
    const span<const utf8* const> listImplementationKit = receiver.getOptionalKits();
    SW_REQUIRE_EQUAL( listImplementationKit.size(), size_t( 2 ) );
    SW_EXPECT_EQUAL( string_view( listImplementationKit[0] ), string_view( "test.implA" ) );
    SW_EXPECT_EQUAL( string_view( listImplementationKit[1] ), string_view( "test.implB" ) );
}

/** @brief [OnlineServerRuntimeTest] 여러 키트가 내는 인터페이스는 설정에 있는 제공 키트가 건 것을 모두 받고(설정 순서와 상관없이 먼저 선다), 없는 키트 몫은 빠진다 */
SW_TEST_CASE_F( OnlineServerRuntimeTest, ImplementationListCollectsEveryListedProvider )
{
    const OnlineServerKitAutoRegister<ImplementationTestKit<TestImplementationKitA>> implA{ TestImplementationKitA::kName };
    const OnlineServerKitAutoRegister<ImplementationTestKit<TestImplementationKitB>> implB{ TestImplementationKitB::kName };
    const OnlineServerKitAutoRegister<ImplementationListTestKit>                     receiver{ ImplementationListTestKit::kName };
    {
        OnlineServerRuntime  runtime;
        const expected<void> result = runtime.initialize( makeSettings( { ImplementationListTestKit::kName, TestImplementationKitB::kName, TestImplementationKitA::kName } ), UnixMilliseconds{ 1000 } );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
        runtime.shutdown();
    }
    {
        OnlineServerRuntime  runtime;
        const expected<void> result = runtime.initialize( makeSettings( { ImplementationListTestKit::kName, TestImplementationKitA::kName } ), UnixMilliseconds{ 1000 } );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
        runtime.shutdown();
    }
    const vector<string>& listLine = getKitEventLog();
    SW_REQUIRE_EQUAL( listLine.size(), size_t( 5 ) );
    SW_EXPECT_EQUAL( listLine[0], string( "test.implA:init" ) );
    SW_EXPECT_EQUAL( listLine[1], string( "test.implB:init" ) );
    SW_EXPECT_EQUAL( listLine[2], string( "test.receiver:init-2" ) );
    SW_EXPECT_EQUAL( listLine[3], string( "test.implA:init" ) );
    SW_EXPECT_EQUAL( listLine[4], string( "test.receiver:init-1" ) );
}

/** @brief [OnlineServerRuntimeTest] 제공 키트 목록에 없는 키트가 구현을 걸면 기동 오류다 — 받는 쪽보다 늦게 서서 몰래 빠지는 구현을 남기지 않는다 */
SW_TEST_CASE_F( OnlineServerRuntimeTest, ImplementationFromAnUnlistedKitStopsStartup )
{
    const OnlineServerKitAutoRegister<ImplementationTestKit<TestImplementationKitOther>> other{ TestImplementationKitOther::kName };
    {
        OnlineServerRuntime  runtime;
        const expected<void> failed = runtime.initialize( makeSettings( { TestImplementationKitOther::kName } ), UnixMilliseconds{ 1000 } );
        SW_REQUIRE_FALSE( failed.has_value() );
        StringBuilder<constant::buffer::kMax512> errorBuilder;
        errorBuilder.appendFormat( "%#", failed.error() );
        const sw::string error( errorBuilder.view() );
        SW_EXPECT_TRUE( error.find( "does not name it" ) != string::npos );
        runtime.shutdown();
    }
}

/** @brief [OnlineServerRuntimeTest] 제공 키트가 설정에 있어도 필수 인터페이스를 걸지 않았으면 받는 키트의 initialize 를 부르지 않고 기동 오류다(null 로 돌지 않는다) */
SW_TEST_CASE_F( OnlineServerRuntimeTest, RequiredInterfaceTheProviderDidNotExposeStopsStartup )
{
    const OnlineServerKitAutoRegister<SilentTestKit>      silent{ SilentTestKit::kName };
    const OnlineServerKitAutoRegister<NeedsSilentTestKit> needsSilent{ NeedsSilentTestKit::kName };
    {
        OnlineServerRuntime  runtime;
        const expected<void> failed1 = runtime.initialize( makeSettings( { NeedsSilentTestKit::kName, SilentTestKit::kName } ), UnixMilliseconds{ 1000 } );
        SW_REQUIRE_FALSE( failed1.has_value() );
        StringBuilder<constant::buffer::kMax512> error1Builder;
        error1Builder.appendFormat( "%#", failed1.error() );
        const sw::string error1( error1Builder.view() );
        SW_EXPECT_TRUE( error1.find( "did not expose" ) != string::npos && error1.find( "test.silent" ) != string::npos );
        runtime.shutdown();
    }
    const vector<string>& listLine = getKitEventLog();
    SW_REQUIRE_EQUAL( listLine.size(), size_t( 3 ) ); // 받는 키트는 init 을 받지 않았으므로 stop 도 받지 않는다
    SW_EXPECT_EQUAL( listLine[0], string( "test.silent:init" ) );
    SW_EXPECT_EQUAL( listLine[1], string( "test.silent:stop" ) );
    SW_EXPECT_EQUAL( listLine[2], string( "test.silent:shutdown" ) );
}

/** @brief [OnlineServerRuntimeTest] 순서 없는 목록은 의존이 아니어서 이름 역순으로 제공 키트보다 먼저 서도 start 에서는 그 인터페이스를 받는다 */
SW_TEST_CASE_F( OnlineServerRuntimeTest, UnorderedInterfaceIsFoundAtStartWithoutOrdering )
{
    const OnlineServerKitAutoRegister<UnorderedTestKit> unordered{ UnorderedTestKit::kName };
    OnlineServerRuntime::Desc                           settings = makeSettings( { ProviderTestKit::kName, UnorderedTestKit::kName } );
    settings._bReverseIndependentKitOrder                        = SW_TRUE; // test.unordered 가 test.provider 보다 먼저 선다
    {
        OnlineServerRuntime runtime;
        {
            const expected<void> result = runtime.initialize( settings, UnixMilliseconds{ 1000 } );
            SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
        }
        runtime.shutdown();
    }
    const vector<string>& listLine = getKitEventLog();
    SW_REQUIRE_TRUE( listLine.size() >= size_t( 4 ) );
    SW_EXPECT_EQUAL( listLine[0], string( "test.unordered:init" ) );
    SW_EXPECT_EQUAL( listLine[1], string( "test.provider:init" ) );
    SW_EXPECT_EQUAL( listLine[2], string( "test.unordered:start" ) );
    SW_EXPECT_EQUAL( listLine[3], string( "test.provider:start" ) );
}

/** @brief [OnlineServerRuntimeTest] 초기화에 실패한 키트는 스스로 되돌리므로 종료를 받지 않고, 먼저 선 키트만 역순으로 내린다 */
SW_TEST_CASE_F( OnlineServerRuntimeTest, KitInitializeFailureSkipsItsOwnShutdown )
{
    {
        OnlineServerRuntime::Desc settings                         = makeSettings( { ProviderTestKit::kName, ConsumerTestKit::kName } );
        settings._config._mapKit[string( ConsumerTestKit::kName )] = R"({ "_failStage": "init" })";
        OnlineServerRuntime  runtime;
        const expected<void> failed1 = runtime.initialize( settings, UnixMilliseconds{ 1000 } );
        SW_REQUIRE_FALSE( failed1.has_value() );
        StringBuilder<constant::buffer::kMax512> error1Builder;
        error1Builder.appendFormat( "%#", failed1.error() );
        const sw::string error1( error1Builder.view() );
        SW_EXPECT_TRUE( error1.find( "test.consumer" ) != string::npos && error1.find( "test init failure" ) != string::npos );
        runtime.shutdown();
    }
    const vector<string>& listLine = getKitEventLog();
    SW_REQUIRE_EQUAL( listLine.size(), size_t( 3 ) );
    SW_EXPECT_EQUAL( listLine[0], string( "test.provider:init" ) );
    SW_EXPECT_EQUAL( listLine[1], string( "test.provider:stop" ) );
    SW_EXPECT_EQUAL( listLine[2], string( "test.provider:shutdown" ) );
}

/** @brief [OnlineServerRuntimeTest] 빌드에 없는 키트 이름은 기동 오류이고 반쯤 만든 것도 내린다(두 번 불러도 된다) */
SW_TEST_CASE_F( OnlineServerRuntimeTest, UnknownKitStopsStartup )
{
    OnlineServerRuntime  runtime;
    const expected<void> failed1 = runtime.initialize( makeSettings( { ProviderTestKit::kName, "test.missing" } ), UnixMilliseconds{ 1000 } );
    SW_REQUIRE_FALSE( failed1.has_value() );
    StringBuilder<constant::buffer::kMax512> error1Builder;
    error1Builder.appendFormat( "%#", failed1.error() );
    const sw::string error1( error1Builder.view() );
    SW_EXPECT_TRUE( error1.find( "test.missing" ) != string::npos && error1.find( "not in this build" ) != string::npos );
    runtime.shutdown();
    runtime.shutdown();
    SW_EXPECT_FALSE( runtime.isInitialized() );
}

/** @brief [OnlineServerRuntimeTest] 시작에 실패한 키트도 (초기화에 성공했으므로) stop · shutdown 을 받되 isStarted 는 false 이고, 먼저 선 키트는 반대 순서로 내린다 */
SW_TEST_CASE_F( OnlineServerRuntimeTest, KitStartFailureUnwindsEveryKit )
{
    {
        OnlineServerRuntime::Desc settings                         = makeSettings( { ProviderTestKit::kName, ConsumerTestKit::kName } );
        settings._config._mapKit[string( ConsumerTestKit::kName )] = R"({ "_failStage": "start" })";
        settings._listenAddress                                    = NetAddress::makeLoopback( 7452 );
        OnlineServerRuntime  runtime;
        const expected<void> failed1 = runtime.initialize( settings, UnixMilliseconds{ 1000 } );
        SW_REQUIRE_FALSE( failed1.has_value() );
        StringBuilder<constant::buffer::kMax512> error1Builder;
        error1Builder.appendFormat( "%#", failed1.error() );
        const sw::string error1( error1Builder.view() );
        SW_EXPECT_TRUE( error1.find( "test.consumer" ) != string::npos && error1.find( "test start failure" ) != string::npos );
        runtime.shutdown();
    }
    const vector<string>& listLine = getKitEventLog();
    SW_REQUIRE_EQUAL( listLine.size(), size_t( 7 ) );
    SW_EXPECT_EQUAL( listLine[2], string( "test.provider:start" ) );
    SW_EXPECT_EQUAL( listLine[3], string( "test.consumer:stop-unstarted" ) );
    SW_EXPECT_EQUAL( listLine[4], string( "test.provider:stop" ) );
    SW_EXPECT_EQUAL( listLine[5], string( "test.consumer:shutdown" ) );
    SW_EXPECT_EQUAL( listLine[6], string( "test.provider:shutdown" ) );
}

/** @brief [OnlineServerRuntimeTest] 지표 레지스트리가 없으면 아무것도 만들지 않고 기동 오류다(세지 않고 서는 길은 없다) */
SW_TEST_CASE_F( OnlineServerRuntimeTest, MissingMetricRegistryStopsStartup )
{
    OnlineServerRuntime::Desc settings = makeSettings( { ProviderTestKit::kName } );
    settings._pMetricRegistry          = nullptr;
    OnlineServerRuntime  runtime;
    const expected<void> failed = runtime.initialize( settings, UnixMilliseconds{ 1000 } );
    SW_REQUIRE_FALSE( failed.has_value() );
    SW_EXPECT_TRUE( sw::string( failed.error().message() ).find( "_pMetricRegistry" ) != string::npos );
    SW_EXPECT_FALSE( runtime.isInitialized() );
    SW_EXPECT_TRUE( getKitEventLog().empty() );
}

/** @brief [OnlineServerRuntimeTest] 키트 목록이 비면 빌드의 키트를 모두 띄우지 않고 기동 오류다 */
SW_TEST_CASE_F( OnlineServerRuntimeTest, EmptyKitListStopsStartup )
{
    OnlineServerRuntime  runtime;
    const expected<void> failed1 = runtime.initialize( makeSettings( {} ), UnixMilliseconds{ 1000 } );
    SW_REQUIRE_FALSE( failed1.has_value() );
    StringBuilder<constant::buffer::kMax512> error1Builder;
    error1Builder.appendFormat( "%#", failed1.error() );
    const sw::string error1( error1Builder.view() );
    SW_EXPECT_TRUE( error1.find( "lists no kits" ) != string::npos );
    runtime.shutdown();
    SW_EXPECT_TRUE( getKitEventLog().empty() );
}

/** @brief [OnlineServerRuntimeTest] 서버끼리 나누는 인터페이스를 선택으로 받는 키트는 서버 한 대에서는 없이 서고, 여러 대 구성에서는 제공 키트가 설정에 없으면 기동 오류다 */
SW_TEST_CASE_F( OnlineServerRuntimeTest, MultiServerNeedsTheKitOfASharedInterface )
{
    const OnlineServerKitAutoRegister<OptionalSharedTestKit> optionalShared{ OptionalSharedTestKit::kName };
    OptionalSharedTestKit                                    kit; // 이름 목록만 본다 — 표식 없는 선택 인터페이스는 들지 않는다
    SW_REQUIRE_EQUAL( kit.getMultiServerKits().size(), size_t( 1 ) );
    SW_EXPECT_EQUAL( string_view( kit.getMultiServerKits()[0] ), string_view( ITestSilent::kProviderKit ) );
    {
        OnlineServerRuntime  runtime;
        const expected<void> started = runtime.initialize( makeSettings( { OptionalSharedTestKit::kName } ), UnixMilliseconds{ 1000 } );
        SW_REQUIRE_TRUE_MSG( started.has_value(), started.has_value() ? string_view{} : started.error().message() );
        runtime.shutdown();
    }
    SW_REQUIRE_EQUAL( getKitEventLog().size(), size_t( 1 ) );
    SW_EXPECT_EQUAL( getKitEventLog()[0], string( "test.optionalShared:init-without-shared" ) );
    getKitEventLog().clear();
    {
        OnlineServerRuntime::Desc settings = makeSettings( { OptionalSharedTestKit::kName } );
        settings._config._topology         = OnlineServerTopology::MultiServer;
        OnlineServerRuntime  runtime;
        const expected<void> failed = runtime.initialize( std::move( settings ), UnixMilliseconds{ 1000 } );
        SW_REQUIRE_FALSE( failed.has_value() );
        StringBuilder<constant::buffer::kMax512> error;
        error.appendFormat( "%#", failed.error() );
        SW_EXPECT_TRUE( error.view().find( "multi-server" ) != string_view::npos && error.view().find( "needs test.silent" ) != string_view::npos );
        runtime.shutdown();
    }
    SW_EXPECT_TRUE( getKitEventLog().empty() );
}

/** @brief [OnlineServerRuntimeTest] 서버 여러 대 구성은 프로세스 안 저장소 · 캐시로 서지 않는다(버스 · 시도 제한 · 세션 끊기가 서버마다 따로 돌지 않게) */
SW_TEST_CASE_F( OnlineServerRuntimeTest, MultiServerRefusesProcessLocalStores )
{
    OnlineServerRuntime::Desc settings = makeSettings( { ProviderTestKit::kName } );
    settings._config._topology         = OnlineServerTopology::MultiServer;
    OnlineServerRuntime  runtime;
    const expected<void> failed = runtime.initialize( std::move( settings ), UnixMilliseconds{ 1000 } );
    SW_REQUIRE_FALSE( failed.has_value() );
    StringBuilder<constant::buffer::kMax512> error;
    error.appendFormat( "%#", failed.error().message() );
    SW_EXPECT_TRUE( error.view().find( "every server shares" ) != string_view::npos );
    SW_EXPECT_TRUE( getKitEventLog().empty() );
}

/** @brief [OnlineServerRuntimeTest] 저장소 · 캐시 드라이버가 비면 메모리로 대신하지 않고 기동을 멈춘다(재시작에 데이터를 잃는 서버가 정상으로 뜨지 않게) */
SW_TEST_CASE_F( OnlineServerRuntimeTest, EmptyDriverStopsStartup )
{
    OnlineServerRuntime::Desc noStore = makeSettings( { ProviderTestKit::kName } );
    noStore._store._driver.clear();
    OnlineServerRuntime  runtime;
    const expected<void> failed1 = runtime.initialize( std::move( noStore ), UnixMilliseconds{ 1000 } );
    SW_REQUIRE_FALSE( failed1.has_value() );
    StringBuilder<constant::buffer::kMax512> error1Builder;
    error1Builder.appendFormat( "%#", failed1.error() );
    const sw::string error1( error1Builder.view() );
    SW_EXPECT_TRUE( error1.find( "store and a cache driver" ) != string::npos );
    runtime.shutdown();

    OnlineServerRuntime::Desc noCache = makeSettings( { ProviderTestKit::kName } );
    noCache._cache._driver.clear();
    OnlineServerRuntime runtimeNoCache;
    SW_EXPECT_FALSE( runtimeNoCache.initialize( std::move( noCache ), UnixMilliseconds{ 1000 } ) );
}

/** @brief [OnlineServerRuntimeTest] 온라인 설정이 이름으로 고른 항목만 쓴다 - 이름이 비었거나 표에 없으면 첫 항목으로 대신하지 않고 오류이다 */
SW_TEST_CASE_F( OnlineServerRuntimeTest, ResolveStoresNeedsNamedEntries )
{
    ServerConfig serverConfig;
    serverConfig._mapStore["first"]._driver = "sqlite";
    serverConfig._mapStore["local"]._driver = OnlineServerStoreDesc::kMemoryDriverName;
    serverConfig._mapCache["local"]._driver = OnlineServerStoreDesc::kMemoryDriverName;

    OnlineServerConfig        onlineConfig;
    OnlineServerRuntime::Desc settings;
    const expected<void>      failed1 = OnlineServerRuntime::resolveStores( serverConfig, onlineConfig, settings ); // 이름을 적지 않았다
    SW_REQUIRE_FALSE( failed1.has_value() );
    StringBuilder<constant::buffer::kMax512> error1Builder;
    error1Builder.appendFormat( "%#", failed1.error() );
    const sw::string error1( error1Builder.view() );
    SW_EXPECT_TRUE( error1.find( "_storeName" ) != string::npos );

    onlineConfig._storeName      = "missing";
    onlineConfig._cacheName      = "local";
    const expected<void> failed2 = OnlineServerRuntime::resolveStores( serverConfig, onlineConfig, settings );
    SW_REQUIRE_FALSE( failed2.has_value() );
    StringBuilder<constant::buffer::kMax512> error2Builder;
    error2Builder.appendFormat( "%#", failed2.error() );
    const sw::string error2( error2Builder.view() );
    SW_EXPECT_TRUE( error2.find( "missing" ) != string::npos );

    onlineConfig._storeName      = "local";
    onlineConfig._cacheName      = "";
    const expected<void> failed3 = OnlineServerRuntime::resolveStores( serverConfig, onlineConfig, settings );
    SW_REQUIRE_FALSE( failed3.has_value() );
    StringBuilder<constant::buffer::kMax512> error3Builder;
    error3Builder.appendFormat( "%#", failed3.error() );
    const sw::string error3( error3Builder.view() );
    SW_EXPECT_TRUE( error3.find( "_cacheName" ) != string::npos );

    onlineConfig._cacheName = "local";
    SW_REQUIRE_TRUE( OnlineServerRuntime::resolveStores( serverConfig, onlineConfig, settings ) );
    SW_EXPECT_EQUAL( string( OnlineServerStoreDesc::kMemoryDriverName ), settings._store._driver );
    SW_EXPECT_EQUAL( string( OnlineServerStoreDesc::kMemoryDriverName ), settings._cache._driver );

    serverConfig._mapCache["local"]._linkDelay = Duration::fromMilliseconds( 40 ); // memory 캐시에는 늦출 링크가 없다 — 말없이 버리지 않고 거절한다
    const expected<void> failed4               = OnlineServerRuntime::resolveStores( serverConfig, onlineConfig, settings );
    SW_REQUIRE_FALSE( failed4.has_value() );
    StringBuilder<constant::buffer::kMax512> error4Builder;
    error4Builder.appendFormat( "%#", failed4.error() );
    SW_EXPECT_TRUE( error4Builder.toString().find( "_linkDelay" ) != string::npos );
}

/** @brief [OnlineServerRuntimeTest] 게임 서버(공개 주소가 있다)는 기동 안에서 디렉터리에 자기 기록을 쓴다 — 첫 틱에 서버 목록을 읽는 키트(매칭)가 이 서버를 본다.
 *         첫 틱의 키트 뒤에서 썼을 때는 첫 읽기가 빈 목록을 받아 읽기 주기(벽시계 2 초)만큼 배정이 늦었다(shooter3d.onlinematch 가 빠른 무인 실행에서 졌다). */
SW_TEST_CASE_F( OnlineServerRuntimeTest, GameServerIsInTheDirectoryBeforeTheFirstTick )
{
    OnlineServerRuntime::Desc settings = makeSettings( { ConsumerTestKit::kName, ProviderTestKit::kName } );
    settings._config._publicAddress    = "127.0.0.1";
    OnlineServerRuntime runtime;
    SW_REQUIRE_TRUE( runtime.initialize( settings, UnixMilliseconds{ 1000 } ).has_value() );
    CacheStoreRouter&       router = *runtime.getContext()._pRouter;
    const Subscription      owner  = router.createReplySubscription();
    DirectoryIndexTestState testState;
    router.submit( CacheRequest::makeScoreRange( ServerRecord::IndexKey{ settings._config._serverType }.view(), 0, 16 ),
                   owner, [&testState]( const CacheReply& reply )
    { testState.onReply( reply ); } );
    for ( int64 tick = 0; tick < 10 && testState._replyCount == 0; ++tick )
    {
        runtime.update( UnixMilliseconds{ 1000 + tick } );
    }
    SW_REQUIRE_EQUAL( testState._replyCount, int32( 1 ) );
    SW_EXPECT_EQUAL( testState._memberCount, int32( 1 ) );
    runtime.shutdown();
}

/** @brief [OnlineServerRuntimeTest] 게임 포트를 연 서버의 디렉터리 부하는 게임 접속 수다(결함: 서비스 연결을 세어, 티켓으로만 들어온 매치 서버의 부하가 늘 0 이었다) */
SW_TEST_CASE_F( OnlineServerRuntimeTest, DirectoryLoadIsTheGameConnectionCount )
{
    OnlineServerRuntime::Desc settings = makeSettings( { ConsumerTestKit::kName, ProviderTestKit::kName } );
    settings._config._publicAddress    = "127.0.0.1";
    OnlineServerRuntime runtime;
    SW_REQUIRE_TRUE( runtime.initialize( settings, UnixMilliseconds{ 1000 } ).has_value() );
    runtime.setGameConnectionCount( 3 );
    runtime.update( UnixMilliseconds{ 1001 } );
    CacheStoreRouter&        router = *runtime.getContext()._pRouter;
    const Subscription       owner  = router.createReplySubscription();
    DirectoryRecordTestState testState;
    router.submit( CacheRequest::makeGet( ServerRecord::RecordKey{ runtime.getContext()._serverID }.view() ),
                   owner, [&testState]( const CacheReply& reply )
    { testState.onReply( reply ); } );
    for ( int64 tick = 0; tick < 10 && testState._replyCount == 0; ++tick )
    {
        runtime.update( UnixMilliseconds{ 1002 + tick } );
    }
    SW_REQUIRE_EQUAL( testState._replyCount, int32( 1 ) );
    SW_EXPECT_EQUAL( testState._status._load, int32( 3 ) );
    runtime.shutdown();
}

/** @brief [OnlineServerRuntimeTest] 메모리 캐시의 시한은 서비스 시각으로 끝난다(결함: 캐시 시계를 따로 받아, 서비스 시각만 흐르는 실행에서 기록의 시한과 그 기록을 다시 쓰는 주기가 다른 시계로 흘렀다) */
SW_TEST_CASE_F( OnlineServerRuntimeTest, MemoryCacheExpiresOnServiceTime )
{
    constexpr string_view  kKey = "test.ttl";
    const UnixMilliseconds start{ 1000 };
    const Duration         ttl = Duration::fromSeconds( 10 );
    OnlineServerRuntime    runtime;
    SW_REQUIRE_TRUE( runtime.initialize( makeSettings( { ProviderTestKit::kName } ), start ).has_value() );
    runtime.getContext()._pRouter->submit( CacheRequest::makeSet( kKey, CacheValue::makeMarker(), ttl ) );
    SW_EXPECT_TRUE( readCacheKey( runtime, kKey, start + ttl - Duration::fromMilliseconds( 1 ) ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( readCacheKey( runtime, kKey, start + ttl ) == ServiceStoreResult::NotFound );
    runtime.shutdown();
}

/** @brief [OnlineServerRuntimeTest] 서버 기록은 서비스 시각이 시한의 두 배를 흘러도 하트비트로 살아 있다 — 시한과 하트비트 주기가 한 시계라 갱신 전에 사라지지 않는다 */
SW_TEST_CASE_F( OnlineServerRuntimeTest, RegistrationOutlivesItsTTLOnServiceTime )
{
    OnlineServerRuntime::Desc settings = makeSettings( { ConsumerTestKit::kName, ProviderTestKit::kName } );
    settings._config._publicAddress    = "127.0.0.1";
    OnlineServerRuntime runtime;
    UnixMilliseconds    now{ 1000 };
    SW_REQUIRE_TRUE( runtime.initialize( settings, now ).has_value() );
    const ServerRecord::RecordKey recordKey{ runtime.getContext()._serverID };
    for ( int32 second = 0; second < 30; ++second ) // 시한(15 초)의 두 배를 하트비트 주기(5 초)보다 짧은 걸음으로
    {
        now += Duration::fromSeconds( 1 );
        runtime.update( now );
    }
    SW_EXPECT_TRUE( readCacheKey( runtime, recordKey.view(), now ) == ServiceStoreResult::Ok );
    runtime.shutdown();
}

SW_TEST_FILE_END()
