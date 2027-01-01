// PushDispatcherTest — 푸시 발송기(메모리 저장소 + 가짜 제공자): 기기마다 배달, 잘못된 토큰이면 기기 지우기, 일시 실패의 백오프와 상한, 제공자가 준 대기, 거절, 계정 도배 제한(서버 전체 창, 캐시가 세지 못하면 거절), 기기 한도와 밀어내기, 등록 · 해지의 완료, 토픽 한 번만.
// 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Duration.h"
#include "Core/Time/Clock.h"

#include "Dev/Features/LiveOps/Server/FakePushProvider.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/LiveOpsKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/PushNotificationDispatcher.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Feature/Online/LiveOps/Server/PushNotificationDispatcherTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/MemoryCacheFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineCompletionTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestPushNotificationDispatcher )

using namespace sw;

namespace
{
    /** @struct FakePushProviderTestAccess @brief `FakePushProvider` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FakePushProviderTestAccess
    {
        static constexpr const utf8* kMapTokenToScriptField = "_mapTokenToScript";
        static constexpr const utf8* kListSentField         = "_listSent";

        static void scriptResult( FakePushProvider& self, string_view deviceToken, PushDeliveryStatus status, int32 count = 1, Duration retryAfter = Duration::zero() )
        {
            FakePushProvider::Script& script = test::ReflectedFieldRead::edit<unordered_map<string, FakePushProvider::Script>>( self, kMapTokenToScriptField )[string( deviceToken )];
            script._status                   = status;
            script._remainingCount           = count;
            script._retryAfter               = retryAfter;
        }
        static const vector<FakePushProvider::SentRecord>& getSent( const FakePushProvider& self ) { return test::ReflectedFieldRead::readReference<vector<FakePushProvider::SentRecord>>( self, kListSentField ); }
    };

    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr AccountID        kAccount             = 42;
    constexpr int32            kMaxDevicePerAccount = 10; ///< 서버 설정 `_pushMaxDevicePerAccount` 와 같은 값

    /** @brief 서버 설정과 같은 운영 값을 든 발송기 설정입니다. */
    LiveOpsKitConfig makePushSettings()
    {
        LiveOpsKitConfig settings;
        settings._pushMaxDevicePerAccount   = kMaxDevicePerAccount;
        settings._pushMaxRetry              = 5;
        settings._pushFirstBackoff          = Duration::fromMilliseconds( 1000 );
        settings._pushAccountBurst          = 6;
        settings._pushAccountRefillInterval = Duration::fromMilliseconds( 600000 );
        return settings;
    }

    /** @brief 발송기 + 메모리 저장소 + 가짜 제공자입니다. */
    struct DispatcherFixture
    {
        MemoryServiceDatabase      _database;
        MemoryServiceStore         _store;
        FakePushProvider           _provider;
        test::MemoryCacheFixture   _cache; ///< 계정마다 알림 한도를 센다
        PushNotificationDispatcher _dispatcher;
        UnixMilliseconds           _now;

        explicit DispatcherFixture( const LiveOpsKitConfig& settings = makePushSettings() )
            : _database{}
            , _store{ &_database }
            , _provider{}
            , _cache{}
            , _dispatcher{}
            , _now{ kNow }
        {
            SW_EXPECT_TRUE( _dispatcher.initialize( &_store, settings ) );
            SW_EXPECT_TRUE( _dispatcher.registerProvider( &_provider ) );
            _dispatcher.attachCache( _cache._router );
        }

        void poll()
        {
            for ( int32 round = 0; round < 3; ++round )
            {
                (void)_cache._router.poll(); // 계정 한도 셈이 끝나야 기기를 읽는다
                while ( _store.pollCompletions() > 0 )
                {
                }
                _dispatcher.update( _now );
            }
            while ( _store.pollCompletions() > 0 )
            {
            }
        }

        void addDevice( string_view token, UnixMilliseconds registered = kNow, AccountID accountID = kAccount, string_view providerID = "fake" )
        {
            PushDeviceRegistration registration;
            registration._providerID   = string( providerID );
            registration._token        = string( token );
            registration._locale       = "ko-KR";
            registration._registeredMs = registered;
            _dispatcher.registerDevice( accountID, registration, 0 );
            poll();
        }

        void notify()
        {
            PushNotificationMessage message;
            message._titleKey = "title.key";
            _dispatcher.notifyAccount( kAccount, message, _now );
            poll();
        }

        LiveOpsServiceResult takeCompletion()
        {
            vector<LiveOpsCompletion> listCompletion;
            _dispatcher.takeCompletions( listCompletion );
            LiveOpsCompletion missing;
            missing._result = LiveOpsServiceResult::fail( OnlineError::kUnavailable );
            return test::OnlineCompletionTestUtil::takeOnly( listCompletion, missing )._result;
        }
    };
} // namespace

/** @brief [PushDispatcherTest] 계정의 기기마다 한 번씩 보내고 끝난다. 이 서버에 없는 제공자의 기기는 건너뛴다 */
SW_TEST_CASE( PushDispatcherTest, DeliversToEveryDevice )
{
    DispatcherFixture fixture;
    fixture.addDevice( "a" );
    fixture.addDevice( "b" );
    fixture.addDevice( "c", kNow, kAccount, "other" );
    fixture.addDevice( "d", kNow, kAccount + 1 );
    fixture.notify();
    SW_REQUIRE_EQUAL( size_t( 2 ), FakePushProviderTestAccess::getSent( fixture._provider ).size() );
    SW_EXPECT_EQUAL( uint64( 2 ), PushNotificationDispatcherTestAccess::getStats( fixture._dispatcher )._deliveredCount );
    SW_EXPECT_EQUAL( 0, PushNotificationDispatcherTestAccess::getInFlightCount( fixture._dispatcher ) );
}

/** @brief [PushDispatcherTest] 잘못된 토큰이면 그 기기만 저장소에서 지워 다음 알림이 보내지 않는다 */
SW_TEST_CASE( PushDispatcherTest, InvalidTokenRemovesTheDevice )
{
    DispatcherFixture fixture;
    fixture.addDevice( "dead" );
    fixture.addDevice( "alive" );
    FakePushProviderTestAccess::scriptResult( fixture._provider, "dead", PushDeliveryStatus::InvalidToken );
    fixture.notify();
    SW_EXPECT_EQUAL( uint64( 1 ), PushNotificationDispatcherTestAccess::getStats( fixture._dispatcher )._invalidTokenCount );
    SW_EXPECT_EQUAL( size_t( 2 ), FakePushProviderTestAccess::getSent( fixture._provider ).size() );

    fixture.notify();
    SW_REQUIRE_EQUAL( size_t( 3 ), FakePushProviderTestAccess::getSent( fixture._provider ).size() );
    SW_EXPECT_EQUAL( string( "alive" ), FakePushProviderTestAccess::getSent( fixture._provider )[2]._deviceToken );
}

/** @brief [PushDispatcherTest] 일시 실패는 지터를 섞어 두 배씩 느는 백오프로 다시 보내고 다섯 번 지면 버린다. 기기는 지우지 않는다 */
SW_TEST_CASE( PushDispatcherTest, TransientRetriesWithBackoffThenDrops )
{
    DispatcherFixture fixture;
    fixture.addDevice( "a" );
    FakePushProviderTestAccess::scriptResult( fixture._provider, "a", PushDeliveryStatus::Transient, 100, sw::Duration::fromMilliseconds( 1 ) ); // 1 ms 는 첫 지터가 0 이어도 같은 시각에 다시 보내지 않게 한다
    fixture.notify();
    SW_EXPECT_EQUAL( size_t( 1 ), FakePushProviderTestAccess::getSent( fixture._provider ).size() );

    const Duration firstBackoff = makePushSettings()._pushFirstBackoff;
    const Duration kOneTick     = Duration::fromMilliseconds( 1 );
    size_t         expectedSent = 1;
    Duration       minimum      = Duration::zero(); // 첫 대기는 [0, 첫 지연], 그다음은 [지연/2, 지연]
    for ( Duration maximum : { firstBackoff, firstBackoff, firstBackoff * 2, firstBackoff * 4 } )
    {
        if ( minimum > Duration::zero() )
        {
            fixture._now += minimum - kOneTick;
            fixture.poll();
            SW_EXPECT_EQUAL( expectedSent, FakePushProviderTestAccess::getSent( fixture._provider ).size() ); // 백오프 전이다
            fixture._now += maximum - ( minimum - kOneTick );
        }
        else
        {
            fixture._now += maximum;
        }
        fixture.poll();
        ++expectedSent;
        SW_EXPECT_EQUAL( expectedSent, FakePushProviderTestAccess::getSent( fixture._provider ).size() );
        minimum = expectedSent == 2 ? firstBackoff / 2 : minimum * 2;
    }
    fixture.poll();
    SW_EXPECT_EQUAL( uint64( 1 ), PushNotificationDispatcherTestAccess::getStats( fixture._dispatcher )._droppedCount );
    SW_EXPECT_EQUAL( 0, PushNotificationDispatcherTestAccess::getInFlightCount( fixture._dispatcher ) );

    FakePushProviderTestAccess::scriptResult( fixture._provider, "a", PushDeliveryStatus::Delivered, 0 );
    fixture.notify();
    SW_EXPECT_EQUAL( expectedSent + 1, FakePushProviderTestAccess::getSent( fixture._provider ).size() ); // 기기는 남아 있다
}

/** @brief [PushDispatcherTest] 제공자가 늦추라고 한 시간이 백오프보다 길면 그 시간을 따르고, 그 뒤 성공하면 끝난다 */
SW_TEST_CASE( PushDispatcherTest, RateLimitedHonorsTheProviderDelay )
{
    DispatcherFixture fixture;
    fixture.addDevice( "a" );
    FakePushProviderTestAccess::scriptResult( fixture._provider, "a", PushDeliveryStatus::RateLimited, 1, sw::Duration::fromSeconds( 60 ) );
    fixture.notify();
    fixture._now += Duration::fromMilliseconds( 59999 );
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 1 ), FakePushProviderTestAccess::getSent( fixture._provider ).size() );
    fixture._now += Duration::fromMilliseconds( 1 );
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 2 ), FakePushProviderTestAccess::getSent( fixture._provider ).size() );
    SW_EXPECT_EQUAL( uint64( 1 ), PushNotificationDispatcherTestAccess::getStats( fixture._dispatcher )._deliveredCount );
    SW_EXPECT_EQUAL( 0, PushNotificationDispatcherTestAccess::getInFlightCount( fixture._dispatcher ) );
}

/** @brief [PushDispatcherTest] 거절은 경고를 남기고 다시 보내지 않으며 기기도 지우지 않는다 */
SW_TEST_CASE( PushDispatcherTest, RejectedIsDroppedOnce )
{
    SW_EXPECT_LOG( "PushNotificationDispatcher.PushDispatcherProviderRejectedNotification" );
    DispatcherFixture fixture;
    fixture.addDevice( "a" );
    FakePushProviderTestAccess::scriptResult( fixture._provider, "a", PushDeliveryStatus::Rejected );
    fixture.notify();
    fixture._now += Duration::fromMilliseconds( 100000 );
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 1 ), FakePushProviderTestAccess::getSent( fixture._provider ).size() );
    SW_EXPECT_EQUAL( uint64( 1 ), PushNotificationDispatcherTestAccess::getStats( fixture._dispatcher )._droppedCount );
    fixture.notify();
    SW_EXPECT_EQUAL( size_t( 2 ), FakePushProviderTestAccess::getSent( fixture._provider ).size() );
}

/** @brief [PushDispatcherTest] 계정마다 서버 전체 창 하나에 보낼 수 있는 상한이 있고 넘으면 보내지 않고 센다 */
SW_TEST_CASE( PushDispatcherTest, AccountBurstIsLimited )
{
    LiveOpsKitConfig settings  = makePushSettings();
    settings._pushAccountBurst = 4; // 서버 전체 창은 2 개다
    DispatcherFixture fixture( settings );
    fixture.addDevice( "a" );
    fixture.addDevice( "b", kNow, kAccount + 1 );
    PushNotificationMessage message;
    fixture._dispatcher.notifyAccount( kAccount, message, UnixMilliseconds{ fixture._now } );
    fixture._dispatcher.notifyAccount( kAccount, message, UnixMilliseconds{ fixture._now } );
    fixture._dispatcher.notifyAccount( kAccount, message, UnixMilliseconds{ fixture._now } );
    fixture._dispatcher.notifyAccount( kAccount + 1, message, UnixMilliseconds{ fixture._now } ); // 다른 계정은 따로 센다
    fixture.poll();
    SW_EXPECT_EQUAL( uint64( 1 ), PushNotificationDispatcherTestAccess::getStats( fixture._dispatcher )._rateLimitedCount );
    SW_EXPECT_EQUAL( size_t( 3 ), FakePushProviderTestAccess::getSent( fixture._provider ).size() );
}

/** @brief [PushDispatcherTest] 캐시가 알림을 세지 못하거나 캐시를 붙이지 않았으면 보내지 않는다(fail-closed) */
SW_TEST_CASE( PushDispatcherTest, AccountLimitRefusesWhenTheCacheCannotCount )
{
    DispatcherFixture fixture;
    fixture.addDevice( "a" );
    fixture._cache._store.shutdown(); // 이 뒤의 셈은 모두 Unavailable 로 돌아온다
    fixture.notify();
    SW_EXPECT_TRUE( FakePushProviderTestAccess::getSent( fixture._provider ).empty() );
    SW_EXPECT_EQUAL( uint64( 1 ), PushNotificationDispatcherTestAccess::getStats( fixture._dispatcher )._rateLimitedCount );

    fixture._dispatcher.detachCache();
    fixture.notify();
    SW_EXPECT_TRUE( FakePushProviderTestAccess::getSent( fixture._provider ).empty() );
    SW_EXPECT_EQUAL( uint64( 2 ), PushNotificationDispatcherTestAccess::getStats( fixture._dispatcher )._rateLimitedCount );
}

/** @brief [PushDispatcherTest] 기기 한도를 넘으면 가장 오래 등록된 기기를 밀어내고, 같은 토큰을 다시 등록하면 덮어쓴다 */
SW_TEST_CASE( PushDispatcherTest, DeviceLimitEvictsTheOldest )
{
    DispatcherFixture fixture;
    for ( int32 index = 0; index < kMaxDevicePerAccount; ++index )
    {
        fixed_string<constant::buffer::kMax16> token;
        formatstring( token, "t%#", index );
        fixture.addDevice( token.view(), kNow + Duration::fromMilliseconds( index ) );
    }
    fixture.addDevice( "t5", kNow + Duration::fromMilliseconds( 5 ) ); // 덮어쓰기 — 밀어내지 않는다
    fixture.addDevice( "new", kNow + Duration::fromMilliseconds( 100 ) );
    fixture.notify();
    const vector<FakePushProvider::SentRecord>& listSent = FakePushProviderTestAccess::getSent( fixture._provider );
    SW_EXPECT_EQUAL( static_cast<size_t>( kMaxDevicePerAccount ), listSent.size() );
    for ( const FakePushProvider::SentRecord& sent : listSent )
    {
        SW_EXPECT_NOT_EQUAL( string( "t0" ), sent._deviceToken );
    }
}

/** @brief [PushDispatcherTest] 등록 · 해지의 완료: 형식이 틀리면 Invalid, 없는 기기 해지는 NotFound, 맞으면 Ok 이고 해지한 기기에는 보내지 않는다. 태그 0 은 완료가 없다 */
SW_TEST_CASE( PushDispatcherTest, RegistrationCompletions )
{
    DispatcherFixture      fixture;
    PushDeviceRegistration registration;
    registration._providerID = "fake";
    registration._token      = "a";
    fixture._dispatcher.registerDevice( kAccount, registration, 1 );
    fixture.poll();
    SW_EXPECT_TRUE( fixture.takeCompletion() == LiveOpsResult::Ok );

    PushDeviceRegistration noToken = registration;
    noToken._token.clear();
    fixture._dispatcher.registerDevice( kAccount, noToken, 2 );
    SW_EXPECT_TRUE( fixture.takeCompletion().hasError( OnlineError::kInvalidRequest ) );
    PushDeviceRegistration badProvider = registration;
    badProvider._providerID            = "Bad Name";
    fixture._dispatcher.registerDevice( kAccount, badProvider, 3 );
    SW_EXPECT_TRUE( fixture.takeCompletion().hasError( OnlineError::kInvalidRequest ) );
    fixture._dispatcher.registerDevice( kInvalidAccountID, registration, 4 );
    SW_EXPECT_TRUE( fixture.takeCompletion().hasError( OnlineError::kInvalidRequest ) );

    fixture._dispatcher.unregisterDevice( kAccount, "fake", "none", 5 );
    fixture.poll();
    SW_EXPECT_TRUE( fixture.takeCompletion().hasError( OnlineError::kNotFound ) );
    fixture._dispatcher.unregisterDevice( kAccount, "fake", "a", 6 );
    fixture.poll();
    SW_EXPECT_TRUE( fixture.takeCompletion() == LiveOpsResult::Ok );

    fixture.notify();
    SW_EXPECT_TRUE( FakePushProviderTestAccess::getSent( fixture._provider ).empty() );
}

/** @brief [PushDispatcherTest] 저장소가 없으면 등록 · 해지 모두 Unavailable 이다 — 맞는 요청을 잘못된 요청으로 답하지 않는다 */
SW_TEST_CASE( PushDispatcherTest, NoStoreAnswersUnavailableForBothWrites )
{
    PushNotificationDispatcher dispatcher;
    PushDeviceRegistration     registration;
    registration._providerID = "fake";
    registration._token      = "a";
    dispatcher.registerDevice( kAccount, registration, 1 );
    dispatcher.unregisterDevice( kAccount, "fake", "a", 2 );
    vector<LiveOpsCompletion> listCompletion;
    dispatcher.takeCompletions( listCompletion );
    SW_REQUIRE_EQUAL( size_t( 2 ), listCompletion.size() );
    SW_EXPECT_TRUE( listCompletion[0]._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( listCompletion[1]._result.hasError( OnlineError::kUnavailable ) );
}

/** @brief [PushDispatcherTest] 저장소를 읽지 못한 알림은 버린다(배달은 최대 한 번) — 멈추거나 빈 목록으로 기기를 지우지 않는다 */
SW_TEST_CASE( PushDispatcherTest, StoreFailureDropsTheNotification )
{
    DispatcherFixture fixture;
    fixture.addDevice( "a" );
    MemoryServiceDatabaseTestAccess::armFault( fixture._database, ServiceStoreFault::RejectRead );
    fixture.notify();
    SW_EXPECT_TRUE( FakePushProviderTestAccess::getSent( fixture._provider ).empty() );
    SW_EXPECT_EQUAL( 0, PushNotificationDispatcherTestAccess::getPendingJobCount( fixture._dispatcher ) );
    fixture.notify();
    SW_EXPECT_EQUAL( size_t( 1 ), FakePushProviderTestAccess::getSent( fixture._provider ).size() );
}

/** @brief [PushDispatcherTest] 토픽: 같은 표로는 한 번만 보내고, 잘못된 표 키는 보내지 않고 센다. 토픽의 일시 실패도 다시 보내며 기기를 건드리지 않는다 */
SW_TEST_CASE( PushDispatcherTest, TopicClaimSendsOnce )
{
    DispatcherFixture                               fixture;
    const PushNotificationMessage                   message;
    const PushNotificationDispatcher::TopicClaimKey claimKey{ string_view( "event.1" ), kNow, uint64( 7 ) };
    fixture._dispatcher.notifyTopicOnce( claimKey, "news", message, UnixMilliseconds{ fixture._now } );
    fixture._dispatcher.notifyTopicOnce( claimKey, "news", message, UnixMilliseconds{ fixture._now } );
    fixture._dispatcher.notifyTopicOnce( PushNotificationDispatcher::TopicClaimKey{ string_view( "BAD KEY" ), kNow, uint64( 7 ) }, "news", message, UnixMilliseconds{ fixture._now } );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), FakePushProviderTestAccess::getSent( fixture._provider ).size() );
    SW_EXPECT_EQUAL( string( "news" ), FakePushProviderTestAccess::getSent( fixture._provider )[0]._topic );
    SW_EXPECT_EQUAL( uint64( 1 ), PushNotificationDispatcherTestAccess::getStats( fixture._dispatcher )._topicClaimedCount );
    SW_EXPECT_EQUAL( uint64( 2 ), PushNotificationDispatcherTestAccess::getStats( fixture._dispatcher )._topicSkippedCount );

    FakePushProviderTestAccess::scriptResult( fixture._provider, "again", PushDeliveryStatus::Transient );
    SW_EXPECT_EQUAL( 1, PushNotificationDispatcherTestAccess::notifyTopic( fixture._dispatcher, "again", message, UnixMilliseconds{ fixture._now } ) );
    fixture.poll();
    fixture._now += Duration::fromMilliseconds( 1000 );
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 3 ), FakePushProviderTestAccess::getSent( fixture._provider ).size() );
    SW_EXPECT_EQUAL( 0, PushNotificationDispatcherTestAccess::getInFlightCount( fixture._dispatcher ) );
}

/** @brief [PushDispatcherTest] 토픽 표는 창 끝에서 보존 기간이 지나면 지우고, 창이 남은 표와 창 끝을 읽을 수 없는 키는 남긴다(감사 O-9) */
SW_TEST_CASE( PushDispatcherTest, TopicClaimsExpireAfterWindow )
{
    DispatcherFixture             fixture;
    const PushNotificationMessage message;
    fixture._dispatcher.notifyTopicOnce( PushNotificationDispatcher::TopicClaimKey{ string_view( "event.1" ), kNow, uint64( 7 ) }, "news", message, UnixMilliseconds{ fixture._now } );
    fixture._dispatcher.notifyTopicOnce( PushNotificationDispatcher::TopicClaimKey{ string_view( "event.2" ), kNow + Duration::fromSeconds( 10 ), uint64( 7 ) }, "news", message, UnixMilliseconds{ fixture._now } );
    fixture.poll();
    ServiceTransaction unreadable; // 발송기는 모양 밖 키를 만들 수 없다 — 저장소에 바로 쓴다
    unreadable.put( PushNotificationDispatcher::getTopicClaimTable(), "event.3", ServiceRecord::kAbsentVersion );
    SW_REQUIRE_TRUE( fixture._database.commit( unreadable ) == ServiceStoreResult::Ok );
    const hashed_string& claimTable = PushNotificationDispatcher::getTopicClaimTable().getName();
    SW_REQUIRE_EQUAL( 3, fixture._database.countRecords( claimTable ) );

    ServiceTTLRule              rule = PushNotificationDispatcher::makeTopicClaimTTLRule( sw::Duration::fromSeconds( 1 ) );
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow + Duration::fromMilliseconds( 500 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 3, fixture._database.countRecords( claimTable ) );
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow + Duration::fromMilliseconds( 2000 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._deletedCount );
    SW_EXPECT_EQUAL( 2, fixture._database.countRecords( claimTable ) );
}

/** @brief [PushNotificationDispatcherTest] 계정 삭제 → 라이브 운영 키트에 그 계정의 레코드 0: 기기 목록(푸시 토큰)이 지워지고 다른 계정의 기기는 남는다(감사 P0-7) */
SW_TEST_CASE( PushNotificationDispatcherTest, AccountDeletionErasesDevices )
{
    // 기기는 등록 길로 넣는다 — 지우기가 레코드를 풀어 역색인 키를 찾으므로, 손으로 쓴 바이트는 깨진 레코드다
    DispatcherFixture fixture;
    fixture.addDevice( "token-a", kNow, 7 );
    fixture.addDevice( "token-b", kNow, 7 );
    fixture.addDevice( "token-c", kNow, 8 );
    SW_REQUIRE_TRUE( PushNotificationDispatcherTestAccess::deleteAccount( fixture._database, 7, UnixMilliseconds{ 0 } ) == ServiceStoreResult::Ok );
    vector<ServiceRecord> listRecord;
    SW_REQUIRE_TRUE( ServiceStoreTestAccess::listRecords( fixture._database, PushNotificationDispatcher::getDeviceTable(), { PushNotificationDispatcher::makeAccountPrefix( 7 ), "", 10 }, listRecord ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listRecord.empty() );
    SW_REQUIRE_TRUE( ServiceStoreTestAccess::listRecords( fixture._database, PushNotificationDispatcher::getDeviceTable(), { PushNotificationDispatcher::makeAccountPrefix( 8 ), "", 10 }, listRecord ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( size_t{ 1 }, listRecord.size() );
}

/**
 * @brief [PushNotificationDispatcherTest] 탈퇴 정리 뒤에는 재시도를 기다리던 그 계정의 배달이 지운 기기로 다시 나가지 않는다
 * @details 변이: `update` 가 탈퇴 계정 목록으로 배달을 버리지 않으면 백오프가 끝난 뒤 한 번 더 보내 보낸 수가 2 다.
 */
SW_TEST_CASE( PushNotificationDispatcherTest, AccountDeletionDropsPendingRetries )
{
    DispatcherFixture fixture;
    fixture.addDevice( "a" );
    FakePushProviderTestAccess::scriptResult( fixture._provider, "a", PushDeliveryStatus::Transient, 100, sw::Duration::fromMilliseconds( 1 ) );
    fixture.notify();
    SW_REQUIRE_EQUAL( size_t( 1 ), FakePushProviderTestAccess::getSent( fixture._provider ).size() );
    SW_REQUIRE_EQUAL( 1, PushNotificationDispatcherTestAccess::getInFlightCount( fixture._dispatcher ) ); // 재시도를 기다린다

    SW_REQUIRE_TRUE( fixture._dispatcher.deleteAccountWithDeliveries( fixture._database, kAccount, fixture._now ) == ServiceStoreResult::Ok );
    fixture._now += makePushSettings()._pushFirstBackoff * 2;
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 1 ), FakePushProviderTestAccess::getSent( fixture._provider ).size() );
    SW_EXPECT_EQUAL( 0, PushNotificationDispatcherTestAccess::getInFlightCount( fixture._dispatcher ) );
}

/** @brief [PushDispatcherTest] 같은 토큰을 다른 계정이 등록하면 앞 계정에서 빠진다 — 기기를 넘겨받은 사람에게 앞 계정의 알림이 가지 않는다(감사 O-15). 해지하면 역색인도 지운다 */
SW_TEST_CASE( PushDispatcherTest, SameTokenMovesToTheNewAccount )
{
    DispatcherFixture fixture;
    fixture.addDevice( "shared" );
    fixture.addDevice( "shared", kNow, kAccount + 1 );
    fixture.notify(); // kAccount 앞 알림
    SW_EXPECT_TRUE( FakePushProviderTestAccess::getSent( fixture._provider ).empty() );
    vector<ServiceRecord> listRecord;
    SW_REQUIRE_TRUE( ServiceStoreTestAccess::listRecords( fixture._database, PushNotificationDispatcher::getDeviceTable(), { PushNotificationDispatcher::makeAccountPrefix( kAccount + 1 ), "", 10 }, listRecord ) ==
                     ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( size_t{ 1 }, listRecord.size() );

    fixture._dispatcher.unregisterDevice( kAccount + 1, "fake", "shared", 0 );
    fixture.poll();
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( PushNotificationDispatcher::getDeviceOwnerTable() ) );
}

/** @brief [PushDispatcherTest] 기기 수 · 재시도 값은 설정이 정한다 — 적지 않은 키트 설정은 읽지 못하고, 값이 없는 발송기 설정으로는 서지 않는다 */
SW_TEST_CASE( PushDispatcherTest, DeviceAndRetryLimitsAreRequired )
{
    // 빠진 칸의 초기값(0)은 반사의 `Min` 밖이라 읽기 공통 끝도 칸마다 알린다 — 빠졌다는 오류와 함께 난다.
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    OnlineServerKitEntry entry;
    entry._name     = "liveops";
    entry._settings = R"({ "_pushClaimTTL": { "_expireAfterDays": 30, "_maxScanPerSweep": 1000, "_maxDeletePerSweep": 500 }, "_endedEventTTL": { "_expireAfterDays": 30, "_maxScanPerSweep": 1000, "_maxDeletePerSweep": 500 } })";
    LiveOpsKitConfig kitConfig;
    SW_EXPECT_FALSE( entry.readSettings( kitConfig ) );

    SW_EXPECT_LOG( "PushNotificationDispatcher.PushDispatcherNoLimits" );
    MemoryServiceDatabase      database;
    MemoryServiceStore         store( &database );
    PushNotificationDispatcher dispatcher;
    SW_EXPECT_FALSE( dispatcher.initialize( &store, LiveOpsKitConfig{} ) );
}

/** @brief [PushDispatcherTest] 기기 수 상한은 설정이 정한다 — 2 로 낮추면 세 번째 기기가 가장 오래된 것을 밀어내 둘에게만 간다 */
SW_TEST_CASE( PushDispatcherTest, DeviceLimitComesFromSettings )
{
    LiveOpsKitConfig settings         = makePushSettings();
    settings._pushMaxDevicePerAccount = 2;
    DispatcherFixture fixture( settings );
    fixture.addDevice( "first", kNow );
    fixture.addDevice( "second", kNow + Duration::fromMilliseconds( 1 ) );
    fixture.addDevice( "third", kNow + Duration::fromMilliseconds( 2 ) );
    fixture.notify();
    const vector<FakePushProvider::SentRecord>& listSent = FakePushProviderTestAccess::getSent( fixture._provider );
    SW_EXPECT_EQUAL( size_t( 2 ), listSent.size() );
    for ( const FakePushProvider::SentRecord& sent : listSent )
    {
        SW_EXPECT_NOT_EQUAL( string( "first" ), sent._deviceToken );
    }
}

SW_TEST_FILE_END()
