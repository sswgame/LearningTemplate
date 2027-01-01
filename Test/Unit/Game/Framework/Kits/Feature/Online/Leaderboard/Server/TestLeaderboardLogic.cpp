// LeaderboardLogicTest — 순위표 로직(메모리 저장소 + 메모리 캐시): 갱신 방식, 읽기 범위, 동점 순서(상위 · 주변 · 친구 · 정산이 같다), 캐시를 잃은 뒤 다시 채우기,
// 기간, 통계와 연결된 보드, 접속한 계정의 통계 메모리, 업적 한 번, 시즌 정산(순위 · 보상 · 다시 돌기 · 도중 실패 · 페이지 · 예약 작업).
// 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/Time/Duration.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Clock.h"
#include "Core/Time/TimePointFwd.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Server/LeaderboardKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Server/LeaderboardLogic.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Server/LeaderboardScoreSink.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"
#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailStore.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceScheduler.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotencyTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineCompletionTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestLeaderboardLogic )

using namespace sw;

namespace
{
    /** @struct LeaderboardLogicTestAccess @brief `LeaderboardLogic` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LeaderboardLogicTestAccess
    {
        static constexpr const utf8* kComputePeriodID = "computePeriodID";
        static constexpr const utf8* kMakeSettlementJobID = "makeSettlementJobID";
        static constexpr const utf8* kOnScheduledRun = "onScheduledRun";
        static constexpr const utf8* kComputeRankRetention = "computeRankRetention";

        static uint64   computePeriodID( const LeaderboardLogic& self, const LeaderboardDef& definition, UnixMilliseconds now ) { return test::ReflectedMethod<uint64( const LeaderboardDef&, UnixMilliseconds )>::call( self, kComputePeriodID, definition, now ); }
        static string   makeSettlementJobID( const ServiceKeySegment& boardID, uint32 seasonID ) { return test::ReflectedMethod<string( const ServiceKeySegment&, uint32 )>::callStatic<LeaderboardLogic>( kMakeSettlementJobID, boardID, seasonID ); }
        static void     onScheduledRun( LeaderboardLogic& self, const ScheduledRun& run ) { test::ReflectedMethod<void( const ScheduledRun& )>::call( self, kOnScheduledRun, run ); }
        static Duration computeRankRetention( const LeaderboardLogic& self, const LeaderboardDef& definition, uint64 periodID, UnixMilliseconds now ) { return test::ReflectedMethod<Duration( const LeaderboardDef&, uint64, UnixMilliseconds )>::call( self, kComputeRankRetention, definition, periodID, now ); }
    };

    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr int32            kMaxAroundRadius = 25;                                  ///< 서버 설정 `_maxAroundRadius` 와 같은 값
    constexpr Duration         kNameCacheTTL    = Duration::fromSeconds( 30 * 86400 ); ///< 서버 설정 `_nameCacheTTL` 와 같은 값(30 일)
    constexpr Duration         kDay             = Duration::fromSeconds( 86400 );
    constexpr UnixMilliseconds kSeasonStart{ 1000 };
    constexpr UnixMilliseconds kSeasonEnd{ 2000 };
    constexpr UnixMilliseconds kInSeason{ 1500 };

    /** @brief 정산 완료를 받습니다. */
    struct SettlementSink
    {
        int32 _doneCount{ 0 };
        int32 _succeededCount{ 0 };

        void onDone( bool bSucceeded )
        {
            ++_doneCount;
            if ( bSucceeded )
                ++_succeededCount;
        }
    };

    /** @brief 저장된 이름이 하나뿐인 이름 색인입니다. */
    struct LeaderboardTestNames final : public IAccountNameIndex
    {
        [[nodiscard]] ServiceStoreResult readIdentityByDisplayName( IServiceStoreConnection& /*connection*/, string_view /*displayName*/, AccountIdentity& /*outIdentity*/ ) const override
        {
            return ServiceStoreResult::NotFound;
        }
        [[nodiscard]] ServiceStoreResult readIdentity( IServiceStoreConnection& /*connection*/, AccountID accountID, AccountIdentity& outIdentity ) const override
        {
            outIdentity._accountID   = accountID;
            outIdentity._displayName = "stored name";
            return ServiceStoreResult::Ok;
        }
    };

    /** @brief 서버 하나입니다. 캐시는 자기 것이고 영속 데이터는 빌립니다 — 같은 데이터로 둘째를 만들면 "캐시를 잃고 다시 뜬 서버" 입니다. */
    struct LeaderboardFixture
    {
        MemoryCacheDatabase _cacheData;
        MemoryCacheStore    _cache;
        CacheStoreRouter    _router;
        MemoryServiceStore  _store;
        ServiceScheduler    _scheduler; ///< 시즌 정산 작업의 예약 테이블이다. 직접 `update` 하는 케이스만 갱신한다
        LeaderboardLogic    _service;
        uint64              _nextTag{ 1 };

        LeaderboardFixture( ManualClock& clock, MemoryServiceDatabase& database, const IAccountNameIndex* pNameIndex = nullptr )
            : _cacheData{ clock }
            , _cache{ &_cacheData }
            , _router{}
            , _store{ &database }
            , _scheduler{}
            , _service{}
        {
            _router.initialize( _cache );
            _scheduler.initialize( _store, 1 );
            LeaderboardLogic::Dependencies dependencies;
            dependencies._pStore     = &_store;
            dependencies._pRouter    = &_router;
            dependencies._pScheduler = &_scheduler;
            dependencies._pNameIndex = pNameIndex;
            _service.initialize( dependencies );
            _service.setReadPolicy( kMaxAroundRadius, kNameCacheTTL );
        }

        ~LeaderboardFixture()
        {
            poll();
            _service.shutdown();
            _router.shutdown();
        }

        void poll()
        {
            while ( _store.pollCompletions() + _router.poll() > 0 )
            {
            }
        }

        /** @brief 태그 하나의 완료를 꺼냅니다. 없으면 실패이며 빈 완료를 돌려줍니다. */
        LeaderboardCompletion take( uint64 tag )
        {
            poll();
            return test::OnlineCompletionTestUtil::takeSingle<LeaderboardCompletion>( _service, tag );
        }

        LeaderboardCompletion submit( string_view boardID, AccountID accountID, int64 score, UnixMilliseconds now = kNow, string_view name = "name",
                                      const NetIdempotencyKey& idempotencyKey = NetIdempotencyKey::create() )
        {
            const uint64 tag = _nextTag++;
            _service.submitScore( boardID, accountID, name, score, idempotencyKey, now, tag );
            return take( tag );
        }

        LeaderboardCompletion top( string_view boardID, int32 offset = 0, int32 count = 100, UnixMilliseconds now = kNow )
        {
            const uint64 tag = _nextTag++;
            _service.readTop( boardID, offset, count, now, tag );
            return take( tag );
        }

        LeaderboardCompletion around( string_view boardID, AccountID accountID, int32 radius )
        {
            const uint64 tag = _nextTag++;
            _service.readAround( boardID, accountID, radius, kNow, tag );
            return take( tag );
        }

        LeaderboardCompletion queryScores( string_view boardID, const vector<AccountID>& listAccountID )
        {
            const uint64 tag = _nextTag++;
            _service.readScoresOf( boardID, listAccountID, kNow, tag );
            return take( tag );
        }

        LeaderboardCompletion stat( AccountID accountID, string_view statName, int64 value, LeaderboardScoreUpdateMode update )
        {
            const uint64 tag = _nextTag++;
            _service.changeStat( accountID, "name", statName, value, update, NetIdempotencyKey::create(), kNow, tag );
            return take( tag );
        }

        LeaderboardCompletion seasonResult( string_view boardID, uint32 seasonID, AccountID accountID )
        {
            const uint64 tag = _nextTag++;
            _service.readSeasonResult( boardID, seasonID, accountID, tag );
            return take( tag );
        }

        SettlementSink settle( string_view boardID, uint32 seasonID )
        {
            SettlementSink sink;
            _service.settleSeason( boardID, seasonID, kSeasonEnd, SW_DELEGATE_METHOD( SettlementDelegate, &SettlementSink::onDone, &sink ) );
            poll();
            return sink;
        }

        void addBoard( string_view boardID, LeaderboardSortOrder order = LeaderboardSortOrder::Descending, LeaderboardScoreUpdateMode update = LeaderboardScoreUpdateMode::Best, LeaderboardResetPeriod reset = LeaderboardResetPeriod::None )
        {
            LeaderboardDef board;
            board._boardID = string( boardID );
            board._order   = order;
            board._update  = update;
            board._reset   = reset;
            SW_REQUIRE_TRUE( _service.registerBoard( board ) );
        }

        /** @brief 시즌 하나짜리 보드입니다. 1 ~ @p rewardedRankTo 등은 젬 10, 1 등은 따로 100 입니다. */
        void addSeasonBoard( string_view boardID, int32 rewardedRankTo, LeaderboardSortOrder order = LeaderboardSortOrder::Descending )
        {
            LeaderboardRewardTier first;
            first._assetID      = LedgerAssetID::parseOrEmpty( "cur.gem" );
            first._mailTitleKey = "lb.first";
            first._amount       = 100;
            first._rankFrom     = 1;
            first._rankTo       = 1;
            LeaderboardRewardTier rest;
            rest._assetID      = LedgerAssetID::parseOrEmpty( "cur.gem" );
            rest._mailTitleKey = "lb.rest";
            rest._amount       = 10;
            rest._rankFrom     = 2;
            rest._rankTo       = rewardedRankTo;
            LeaderboardSeason season;
            season._seasonID = 1;
            season._start    = kSeasonStart;
            season._end      = kSeasonEnd;
            season._listRewardTier.push_back( first );
            if ( rewardedRankTo >= 2 )
                season._listRewardTier.push_back( rest );
            LeaderboardDef board;
            board._boardID = string( boardID );
            board._order   = order;
            board._reset   = LeaderboardResetPeriod::Season;
            board._listSeason.push_back( season );
            SW_REQUIRE_TRUE( _service.registerBoard( board ) );
        }

        void addAchievement( string_view id, string_view statName, int64 threshold, bool bHidden = false, int64 rewardAmount = 5 )
        {
            OnlineAchievementDef achievement;
            achievement._achievementID = string( id );
            achievement._statName      = string( statName );
            achievement._threshold     = threshold;
            achievement._bHidden       = bHidden;
            if ( rewardAmount > 0 )
            {
                achievement._rewardAssetID = LedgerAssetID::parseOrEmpty( "cur.gem" );
                achievement._rewardAmount  = rewardAmount;
                achievement._mailTitleKey  = "ach.title";
            }
            SW_REQUIRE_TRUE( _service.registerAchievement( achievement ) );
        }
    };

    /** @brief 시계와 영속 데이터를 들고 서버 하나를 띄운 묶음입니다. */
    struct LeaderboardWorld
    {
        ManualClock           _clock;
        MemoryServiceDatabase _database;
        LeaderboardFixture    _rig;

        LeaderboardWorld()
            : _clock{ MonotonicMilliseconds{ 1000 } }
            , _database{}
            , _rig{ _clock, _database }
        {
        }

        int32 countMail() const { return _database.countRecords( ServiceMailStore::getMailTable() ); }
    };

    /** @brief 완료를 맡긴 차례와 거꾸로 돌려주는 저장소 앞입니다. 워커가 여럿이면 먼저 읽은 일의 완료가 나중 쓰기의 완료보다 늦을 수 있다. */
    class ReversedServiceStore final : public ServiceStore
    {
    public:
        explicit ReversedServiceStore( MemoryServiceDatabase& database )
            : _database{ database }
        {
        }

        void submit( unique_ptr<ServiceStoreJob> job ) override
        {
            job->execute( _database, _commitContext );
            _listDone.push_back( std::move( job ) );
        }
        int32 pollCompletions() override
        {
            vector<unique_ptr<ServiceStoreJob>> listDone = std::move( _listDone );
            _listDone.clear();
            for ( size_t count = listDone.size(); count > 0; --count )
            {
                listDone[count - 1]->complete();
            }
            return static_cast<int32>( listDone.size() );
        }
        int32 getPendingCount() const override { return static_cast<int32>( _listDone.size() ); }
        void  shutdown() override {}

    private:
        MemoryServiceDatabase&              _database;
        vector<unique_ptr<ServiceStoreJob>> _listDone{};
    };

    /** @brief @p table 의 레코드 중 키에 계정 @p accountID(16진)가 든 것의 수입니다. */
    int32 countAccountKeys( MemoryServiceDatabase& database, const hashed_string& table, AccountID accountID )
    {
        vector<ServiceRecord> listRecord;
        SW_EXPECT_TRUE( ServiceStoreTestAccess::listRecords( database, table, { "", "", 1000 }, listRecord ) == ServiceStoreResult::Ok );
        const string accountHex = ServiceKeyUtil::makeHex64( accountID );
        int32        count      = 0;
        for ( const ServiceRecord& record : listRecord )
        {
            // 계정은 키의 첫 칸(통계 · 업적)이거나 끝 칸(점수 · 결과 · 색인)이다 — 가운데 칸의 시즌 id 1 이 계정 1 과 같은 16 진이라 부분 찾기는 셌다
            const string_view key        = record._key;
            const size_t      firstSlash = key.find( '/' );
            const size_t      lastSlash  = key.rfind( '/' );
            const bool        bFirst     = firstSlash != string_view::npos && key.substr( 0, firstSlash ) == accountHex;
            const bool        bLast      = lastSlash != string_view::npos && key.substr( lastSlash + 1 ) == accountHex;
            count += bFirst || bLast ? 1 : 0;
        }
        return count;
    }
} // namespace

/** @brief [LeaderboardLogicTest] TTL 규칙: 지난 기간 점수는 기간 끝(시즌은 정산 창 끝) 뒤에 지우고, 초기화 없는 보드의 점수는 남긴다(감사 O-9) */
SW_TEST_CASE( LeaderboardLogicTest, PastScoresExpireAfterPeriodAndSettlementWindow )
{
    constexpr Duration  kSettlementSpan = 7 * kDay;
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addBoard( "daily", LeaderboardSortOrder::Descending, LeaderboardScoreUpdateMode::Best, LeaderboardResetPeriod::Daily );
    fixture.addBoard( "best" );
    fixture.addSeasonBoard( "season", 2 );
    SW_REQUIRE_TRUE( fixture.submit( "daily", 1, 10 )._result == LeaderboardResult::Ok );
    SW_REQUIRE_TRUE( fixture.submit( "daily", 2, 20 )._result == LeaderboardResult::Ok );
    SW_REQUIRE_TRUE( fixture.submit( "daily", 2, 30 )._result == LeaderboardResult::Ok ); // 다시 써도 색인 줄은 처음 한 번이다
    SW_REQUIRE_TRUE( fixture.submit( "best", 1, 10 )._result == LeaderboardResult::Ok );
    SW_REQUIRE_TRUE( fixture.submit( "season", 1, 10, kInSeason )._result == LeaderboardResult::Ok );
    SW_REQUIRE_TRUE( fixture.submit( "season", 2, 20, kInSeason )._result == LeaderboardResult::Ok );
    const hashed_string& scoreTable = LeaderboardLogic::getScoreTable().getName();
    SW_REQUIRE_EQUAL( 5, world._database.countRecords( scoreTable ) );
    SW_EXPECT_EQUAL( 4, world._database.countRecords( LeaderboardLogic::getScoreExpiryTable() ) );

    ServiceTTLRule        scoreRule = LeaderboardLogic::makeScoreTTLRule( sw::Duration::fromSeconds( 1 ) );
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( world._database, scoreRule, kSeasonEnd + kDay, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, report._deletedCount ); // 정산 창 안이다 - 정산이 읽을 점수를 지우지 않는다
    SW_EXPECT_EQUAL( 1, fixture.settle( "season", 1 )._succeededCount );
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( world._database, scoreRule, kNow + 2 * kDay, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 4, report._deletedCount );
    SW_EXPECT_EQUAL( 1, world._database.countRecords( scoreTable ) ); // 초기화 없는 보드다

    const hashed_string& resultTable = LeaderboardLogic::getSeasonResultTable().getName();
    ServiceTTLRule       resultRule  = LeaderboardLogic::makeSeasonResultTTLRule( sw::Duration::fromSeconds( 1 ) );
    SW_REQUIRE_EQUAL( 2, world._database.countRecords( resultTable ) );
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( world._database, resultRule, kSeasonEnd + kSettlementSpan + Duration::fromMilliseconds( 500 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 2, world._database.countRecords( resultTable ) ); // 창이 닫힌 뒤부터 잰다
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( world._database, resultRule, kSeasonEnd + kSettlementSpan + Duration::fromMilliseconds( 2000 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, world._database.countRecords( resultTable ) );
}

/** @brief [LeaderboardLogicTest] 색인보다 먼저 쓴 점수 · 시즌 결과도 백필이 보드 정의의 사본으로 줄을 채워 지운다(감사 O-9). 초기화 없는 보드의 점수는 남는다 */
SW_TEST_CASE( LeaderboardLogicTest, LegacyScoresAreBackfilledFromTheBoardCatalog )
{
    constexpr Duration  kSettlementSpan = 7 * kDay; // 서비스의 정산 창과 같다(LeaderboardLogic.cpp)
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addBoard( "daily", LeaderboardSortOrder::Descending, LeaderboardScoreUpdateMode::Best, LeaderboardResetPeriod::Daily );
    fixture.addBoard( "best" );
    fixture.addSeasonBoard( "season", 2 );
    SW_REQUIRE_TRUE( fixture.submit( "daily", 1, 10 )._result == LeaderboardResult::Ok );
    SW_REQUIRE_TRUE( fixture.submit( "best", 1, 10 )._result == LeaderboardResult::Ok );
    SW_REQUIRE_TRUE( fixture.submit( "season", 1, 10, kInSeason )._result == LeaderboardResult::Ok );
    SW_EXPECT_EQUAL( 1, fixture.settle( "season", 1 )._succeededCount );
    for ( const hashed_string* pTable : { &LeaderboardLogic::getScoreExpiryTable().getName(), &LeaderboardLogic::getSeasonResultExpiryTable().getName() } ) // 색인보다 먼저 쓴 레코드로 만든다
    {
        vector<ServiceRecord> listIndex;
        SW_REQUIRE_TRUE( ServiceStoreTestAccess::listRecords( world._database, *pTable, { "", "", 100 }, listIndex ) == ServiceStoreResult::Ok );
        ServiceTransaction dropIndex;
        for ( const ServiceRecord& entry : listIndex )
        {
            dropIndex.erase( *pTable, entry._key );
        }
        SW_REQUIRE_TRUE( world._database.commit( dropIndex ) == ServiceStoreResult::Ok );
    }
    vector<LeaderboardDef> listBoard;
    for ( const utf8* pBoardID : { "daily", "best", "season" } )
    {
        const LeaderboardDef* pBoard = fixture._service.findBoard( pBoardID );
        SW_REQUIRE_TRUE( pBoard != nullptr );
        listBoard.push_back( *pBoard );
    }

    ServiceTTLRule scoreRule   = LeaderboardLogic::makeScoreTTLRule( sw::Duration::fromSeconds( 1 ) );
    scoreRule._pBackfillSource = LeaderboardLogic::makeScoreBackfillSource( listBoard );
    scoreRule._backfillVersion = 0;
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( world._database, scoreRule, kNow + 2 * kDay, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 2, report._backfilledCount ); // 일간 · 시즌 점수 - 초기화 없는 보드의 점수는 줄이 없다
    SW_EXPECT_EQUAL( 2, report._deletedCount );
    SW_EXPECT_EQUAL( 1, world._database.countRecords( LeaderboardLogic::getScoreTable() ) );

    ServiceTTLRule resultRule   = LeaderboardLogic::makeSeasonResultTTLRule( sw::Duration::fromSeconds( 1 ) );
    resultRule._pBackfillSource = LeaderboardLogic::makeSeasonResultBackfillSource( listBoard );
    resultRule._backfillVersion = 0;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( world._database, resultRule, kSeasonEnd + kSettlementSpan + Duration::fromMilliseconds( 2000 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._backfilledCount );
    SW_EXPECT_EQUAL( 0, world._database.countRecords( LeaderboardLogic::getSeasonResultTable() ) );
}

/** @brief [LeaderboardLogicTest] 규칙에 맞지 않는 보드 · 업적은 등록하지 않는다 — 통계에 연결된 Sum 보드는 누적값을 또 더하므로 거절한다 */
SW_TEST_CASE( LeaderboardLogicTest, RegistrationRefusesBrokenDefinitions )
{
    SW_EXPECT_LOG( "LeaderboardLogic.BoardRefused" );
    SW_EXPECT_LOG( "LeaderboardLogic.AchievementRefused" );
    LeaderboardWorld  world;
    LeaderboardLogic& service = world._rig._service;

    LeaderboardDef board;
    board._boardID = "Bad Id";
    SW_EXPECT_FALSE( service.registerBoard( board ) );

    board._boardID    = "linked";
    board._sourceStat = "kills";
    board._update     = LeaderboardScoreUpdateMode::Sum;
    SW_EXPECT_FALSE( service.registerBoard( board ) );
    board._update = LeaderboardScoreUpdateMode::Best;
    SW_EXPECT_TRUE( service.registerBoard( board ) );

    board._resetMinuteOfDay = 1440;
    SW_EXPECT_FALSE( service.registerBoard( board ) ); // 칸의 범위(0~1439) 밖이다

    LeaderboardDef seasons;
    seasons._boardID = "seasons";
    LeaderboardSeason season;
    season._seasonID = 1;
    season._start    = UnixMilliseconds{ 10 };
    season._end      = UnixMilliseconds{ 20 };
    seasons._listSeason.push_back( season );
    SW_EXPECT_FALSE( service.registerBoard( seasons ) ); // Season 보드가 아닌데 시즌이 있다
    seasons._reset = LeaderboardResetPeriod::Season;
    SW_EXPECT_TRUE( service.registerBoard( seasons ) );
    seasons._listSeason.push_back( season );
    SW_EXPECT_FALSE( service.registerBoard( seasons ) ); // 시즌 id 가 겹친다
    seasons._listSeason.pop_back();
    seasons._listSeason[0]._end = UnixMilliseconds{ 10 };
    SW_EXPECT_FALSE( service.registerBoard( seasons ) ); // 시작이 끝보다 앞서야 한다

    OnlineAchievementDef achievement;
    achievement._achievementID = "ok";
    achievement._statName      = "kills";
    achievement._rewardAssetID = LedgerAssetID::parseOrEmpty( "cur.gem" ); // 보상이 있으면 수량과 제목이 있어야 한다
    SW_EXPECT_FALSE( service.registerAchievement( achievement ) );
    achievement._rewardAmount = 1;
    achievement._mailTitleKey = "t";
    SW_EXPECT_TRUE( service.registerAchievement( achievement ) );
    achievement._statName = "Bad Stat";
    SW_EXPECT_FALSE( service.registerAchievement( achievement ) );
}

/** @brief [LeaderboardLogicTest] 같은 멱등 키로 다시 낸 Sum · Latest 제출은 다시 더하지 · 덮지 않고 그때의 값을 돌려준다(감사 O-5 — 커밋 결과를 모른 채 재시도해도 한 번만 든다) */
SW_TEST_CASE( LeaderboardLogicTest, RetriedSumWithSameKeyCountsOnce )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addBoard( "sum", LeaderboardSortOrder::Descending, LeaderboardScoreUpdateMode::Sum );
    fixture.addBoard( "latest", LeaderboardSortOrder::Descending, LeaderboardScoreUpdateMode::Latest );
    const NetIdempotencyKey key = NetIdempotencyKey::create();

    SW_EXPECT_EQUAL( int64( 10 ), fixture.submit( "sum", 1, 10, kNow, "name", key )._score );
    SW_EXPECT_EQUAL( int64( 10 ), fixture.submit( "sum", 1, 10, kNow, "name", key )._score ); // 재시도 — 20 이 아니다
    SW_EXPECT_EQUAL( int64( 15 ), fixture.submit( "sum", 1, 5 )._score );                     // 다른 요청은 더한다

    const NetIdempotencyKey latestKey = NetIdempotencyKey::create();
    SW_EXPECT_EQUAL( int64( 7 ), fixture.submit( "latest", 1, 7, kNow, "name", latestKey )._score );
    SW_EXPECT_EQUAL( int64( 3 ), fixture.submit( "latest", 1, 3 )._score );
    SW_EXPECT_EQUAL( int64( 7 ), fixture.submit( "latest", 1, 7, kNow, "name", latestKey )._score ); // 늦게 온 재시도가 새 값을 덮지 않는다
    SW_EXPECT_EQUAL( 0, fixture._service.getPendingCount() );
}

/** @brief [LeaderboardLogicTest] 게임 서버의 제출: 등록하지 않은 보드 · 빈 계정 · 빈 키는 맡기지 않고, 맡긴 점수는 순위와 이름(계정 이름 색인)까지 남으며 같은 키의 재시도는 두 번 세지 않는다 */
SW_TEST_CASE( LeaderboardLogicTest, GameServerScoresCarryTheAccountName )
{
    ManualClock           clock{ MonotonicMilliseconds{ 1000 } };
    MemoryServiceDatabase database;
    LeaderboardTestNames  names;
    LeaderboardFixture    fixture{ clock, database, &names };
    fixture.addBoard( "sum", LeaderboardSortOrder::Descending, LeaderboardScoreUpdateMode::Sum );
    LeaderboardScoreSink    sender{ fixture._service };
    const NetIdempotencyKey key = NetIdempotencyKey::create();

    SW_EXPECT_TRUE( sender.submitScore( "nope", 7, 3, key, kNow ) == LeaderboardResult::UnknownBoard );
    SW_EXPECT_TRUE( sender.submitScore( "sum", kInvalidAccountID, 3, key, kNow ) == LeaderboardResult::NotAllowed );
    SW_EXPECT_TRUE( sender.submitScore( "sum", 7, 3, NetIdempotencyKey{}, kNow ) == LeaderboardResult::NotAllowed );

    SW_REQUIRE_TRUE( sender.submitScore( "sum", 7, 3, key, kNow ) == LeaderboardResult::Ok );
    SW_EXPECT_TRUE( fixture.take( LeaderboardScoreSink::kRequestTag )._result == LeaderboardResult::Ok );
    SW_REQUIRE_TRUE( sender.submitScore( "sum", 7, 3, key, kNow ) == LeaderboardResult::Ok );
    SW_EXPECT_EQUAL( int64( 3 ), fixture.take( LeaderboardScoreSink::kRequestTag )._score );

    const LeaderboardCompletion top = fixture.top( "sum" );
    SW_REQUIRE_TRUE( top._listEntry.size() == 1 );
    SW_EXPECT_EQUAL( int64( 3 ), top._listEntry[0]._score );
    SW_EXPECT_EQUAL( string( "stored name" ), top._listEntry[0]._displayName );
}

/** @brief [LeaderboardLogicTest] 게임 서버의 누적 통계: 빈 계정 · 빈 키 · 규칙 밖 이름은 맡기지 않고, 맡긴 값은 판마다 더해지며 같은 키의 재시도는 두 번 세지 않는다 */
SW_TEST_CASE( LeaderboardLogicTest, GameServerStatsAddUp )
{
    LeaderboardWorld        world;
    LeaderboardFixture&     fixture = world._rig;
    LeaderboardScoreSink    sender{ fixture._service };
    const NetIdempotencyKey key = NetIdempotencyKey::create();

    SW_EXPECT_TRUE( sender.addStat( "Bad Stat", 7, 3, key, kNow ) == LeaderboardResult::NotAllowed );
    SW_EXPECT_TRUE( sender.addStat( "kills", kInvalidAccountID, 3, key, kNow ) == LeaderboardResult::NotAllowed );
    SW_EXPECT_TRUE( sender.addStat( "kills", 7, 3, NetIdempotencyKey{}, kNow ) == LeaderboardResult::NotAllowed );

    SW_REQUIRE_TRUE( sender.addStat( "kills", 7, 3, key, kNow ) == LeaderboardResult::Ok );
    SW_EXPECT_EQUAL( int64( 3 ), fixture.take( LeaderboardScoreSink::kRequestTag )._score );
    SW_REQUIRE_TRUE( sender.addStat( "kills", 7, 3, key, kNow ) == LeaderboardResult::Ok );
    SW_EXPECT_EQUAL( int64( 3 ), fixture.take( LeaderboardScoreSink::kRequestTag )._score );
    SW_REQUIRE_TRUE( sender.addStat( "kills", 7, 4, NetIdempotencyKey::create(), kNow ) == LeaderboardResult::Ok );
    SW_EXPECT_EQUAL( int64( 7 ), fixture.take( LeaderboardScoreSink::kRequestTag )._score );
}

/** @brief [LeaderboardLogicTest] 갱신 방식: Best 는 정렬 방향으로 더 좋을 때만, Latest 는 덮어쓰기, Sum 은 더하되 상한에서 멈춘다 */
SW_TEST_CASE( LeaderboardLogicTest, UpdateModesApply )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addBoard( "best" );
    fixture.addBoard( "fastest", LeaderboardSortOrder::Ascending );
    fixture.addBoard( "latest", LeaderboardSortOrder::Descending, LeaderboardScoreUpdateMode::Latest );
    fixture.addBoard( "sum", LeaderboardSortOrder::Descending, LeaderboardScoreUpdateMode::Sum );

    SW_EXPECT_EQUAL( int64( 10 ), fixture.submit( "best", 1, 10 )._score );
    SW_EXPECT_EQUAL( int64( 10 ), fixture.submit( "best", 1, 5 )._score );
    SW_EXPECT_EQUAL( int64( 20 ), fixture.submit( "best", 1, 20 )._score );

    SW_EXPECT_EQUAL( int64( 10 ), fixture.submit( "fastest", 1, 10 )._score );
    SW_EXPECT_EQUAL( int64( 10 ), fixture.submit( "fastest", 1, 20 )._score );
    SW_EXPECT_EQUAL( int64( 5 ), fixture.submit( "fastest", 1, 5 )._score );

    SW_EXPECT_EQUAL( int64( 10 ), fixture.submit( "latest", 1, 10 )._score );
    SW_EXPECT_EQUAL( int64( 3 ), fixture.submit( "latest", 1, 3 )._score );

    SW_EXPECT_EQUAL( int64( 10 ), fixture.submit( "sum", 1, 10 )._score );
    SW_EXPECT_EQUAL( int64( 7 ), fixture.submit( "sum", 1, -3 )._score );
    SW_EXPECT_EQUAL( LeaderboardLimit::kMaxAbsScore, fixture.submit( "sum", 2, LeaderboardLimit::kMaxAbsScore )._score );
    SW_EXPECT_EQUAL( LeaderboardLimit::kMaxAbsScore, fixture.submit( "sum", 2, 5 )._score );
    SW_EXPECT_EQUAL( 0, fixture._service.getPendingCount() );
}

/** @brief [LeaderboardLogicTest] 틀린 제출은 저장소에 닿지 않고 까닭을 돌려준다. 태그가 0 이면 완료가 없다 */
SW_TEST_CASE( LeaderboardLogicTest, InvalidSubmitsAreRefused )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addBoard( "best" );
    fixture.addSeasonBoard( "season", 1 );
    const uint64 commitsBefore = MemoryServiceDatabaseTestAccess::getCommitCount( world._database );

    SW_EXPECT_TRUE( fixture.submit( "nope", 1, 1 )._result == LeaderboardResult::UnknownBoard );
    SW_EXPECT_TRUE( fixture.submit( "best", kInvalidAccountID, 1 )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.submit( "best", 1, LeaderboardLimit::kMaxAbsScore + 1 )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.submit( "best", 1, -LeaderboardLimit::kMaxAbsScore - 1 )._result.hasError( OnlineError::kInvalidRequest ) );
    const string longName( static_cast<size_t>( OnlineLimit::kMaxDisplayNameSize ) + 1, 'x' );
    SW_EXPECT_TRUE( fixture.submit( "best", 1, 1, kNow, longName )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.submit( "season", 1, 1, kSeasonEnd )._result == LeaderboardResult::NotRanked ); // 끝 시각은 시즌 밖이다
    SW_EXPECT_EQUAL( commitsBefore, MemoryServiceDatabaseTestAccess::getCommitCount( world._database ) );

    fixture._service.submitScore( "nope", 1, "", 1, NetIdempotencyKey::create(), kNow, 0 );
    fixture.poll();
    vector<LeaderboardCompletion> listCompletion;
    fixture._service.takeCompletions( listCompletion );
    SW_EXPECT_TRUE( listCompletion.empty() );
}

/** @brief [LeaderboardLogicTest] 상위 조회: 순위 · 점수 · 이름 · 쪽 나누기. 오름차순 보드는 작은 값이 1 등이고 점수를 원래 부호로 돌려준다 */
SW_TEST_CASE( LeaderboardLogicTest, TopReadsRanksScoresAndNames )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addBoard( "best" );
    fixture.addBoard( "fastest", LeaderboardSortOrder::Ascending );
    (void)fixture.submit( "best", 1, 10, kNow, "one" );
    (void)fixture.submit( "best", 2, 30, kNow, "two" );
    (void)fixture.submit( "best", 3, 20, kNow, "three" );
    (void)fixture.submit( "fastest", 11, 10 );
    (void)fixture.submit( "fastest", 12, 30 );

    const LeaderboardCompletion all = fixture.top( "best" );
    SW_EXPECT_TRUE( all._result == LeaderboardResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 3 ), all._listEntry.size() );
    SW_EXPECT_EQUAL( uint64( 2 ), all._listEntry[0]._accountID );
    SW_EXPECT_EQUAL( int64( 30 ), all._listEntry[0]._score );
    SW_EXPECT_EQUAL( 1, all._listEntry[0]._rank );
    SW_EXPECT_EQUAL( string( "two" ), all._listEntry[0]._displayName );
    SW_EXPECT_EQUAL( uint64( 1 ), all._listEntry[2]._accountID );
    SW_EXPECT_EQUAL( 3, all._listEntry[2]._rank );

    const LeaderboardCompletion page = fixture.top( "best", 1, 1 );
    SW_REQUIRE_EQUAL( size_t( 1 ), page._listEntry.size() );
    SW_EXPECT_EQUAL( uint64( 3 ), page._listEntry[0]._accountID );
    SW_EXPECT_EQUAL( 2, page._listEntry[0]._rank );
    SW_EXPECT_TRUE( fixture.top( "best", 9, 5 )._listEntry.empty() );

    const LeaderboardCompletion fastest = fixture.top( "fastest" );
    SW_REQUIRE_EQUAL( size_t( 2 ), fastest._listEntry.size() );
    SW_EXPECT_EQUAL( uint64( 11 ), fastest._listEntry[0]._accountID );
    SW_EXPECT_EQUAL( int64( 10 ), fastest._listEntry[0]._score );

    SW_EXPECT_TRUE( fixture.top( "nope" )._result == LeaderboardResult::UnknownBoard );
    SW_EXPECT_TRUE( fixture.top( "best", -1, 5 )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.top( "best", 0, 0 )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.top( "best", 0, LeaderboardLimit::kMaxPage + 1 )._result.hasError( OnlineError::kInvalidRequest ) );
}

/** @brief [LeaderboardLogicTest] 주변 조회: 나를 포함해 위아래 반경이고 맨 위에서는 위가 잘린다. 점수가 없으면 NotRanked */
SW_TEST_CASE( LeaderboardLogicTest, AroundReadsNeighbours )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addBoard( "best" );
    for ( uint64 accountID = 1; accountID <= 5; ++accountID )
    {
        (void)fixture.submit( "best", accountID, static_cast<int64>( accountID ) * 10 ); // 5 번이 1 등
    }
    const LeaderboardCompletion middle = fixture.around( "best", 3, 1 );
    SW_REQUIRE_EQUAL( size_t( 3 ), middle._listEntry.size() );
    SW_EXPECT_EQUAL( uint64( 4 ), middle._listEntry[0]._accountID );
    SW_EXPECT_EQUAL( 2, middle._listEntry[0]._rank );
    SW_EXPECT_EQUAL( uint64( 3 ), middle._listEntry[1]._accountID );
    SW_EXPECT_EQUAL( 3, middle._listEntry[1]._rank );

    const LeaderboardCompletion topEdge = fixture.around( "best", 5, 2 );
    SW_REQUIRE_EQUAL( size_t( 3 ), topEdge._listEntry.size() );
    SW_EXPECT_EQUAL( 1, topEdge._listEntry[0]._rank );

    SW_EXPECT_TRUE( fixture.around( "best", 99, 1 )._result == LeaderboardResult::NotRanked );
    SW_EXPECT_TRUE( fixture.around( "best", 3, kMaxAroundRadius + 1 )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.around( "best", 3, -1 )._result.hasError( OnlineError::kInvalidRequest ) );
}

/** @brief [LeaderboardLogicTest] 같은 점수의 순서는 상위 · 주변 · 친구 조회 · 정산 모두 계정 id 오름차순이다 — 순위표의 2 등이 정산에서 1 등 보상을 받으면 안 된다 */
SW_TEST_CASE( LeaderboardLogicTest, TiesRankTheSameEverywhere )
{
    for ( const LeaderboardSortOrder order : { LeaderboardSortOrder::Descending, LeaderboardSortOrder::Ascending } )
    {
        LeaderboardWorld    world;
        LeaderboardFixture& fixture = world._rig;
        fixture.addSeasonBoard( "season", 1, order );
        for ( const uint64 accountID : { uint64( 7 ), uint64( 3 ), uint64( 5 ) } )
        {
            (void)fixture.submit( "season", accountID, 50, kInSeason );
        }
        const LeaderboardCompletion top = fixture.top( "season", 0, 100, kInSeason );
        SW_REQUIRE_EQUAL( size_t( 3 ), top._listEntry.size() );
        SW_EXPECT_EQUAL( uint64( 3 ), top._listEntry[0]._accountID );
        SW_EXPECT_EQUAL( uint64( 5 ), top._listEntry[1]._accountID );
        SW_EXPECT_EQUAL( uint64( 7 ), top._listEntry[2]._accountID );

        const uint64 aroundTag = 900;
        fixture._service.readAround( "season", 5, 0, kInSeason, aroundTag );
        const LeaderboardCompletion around = fixture.take( aroundTag );
        SW_REQUIRE_EQUAL( size_t( 1 ), around._listEntry.size() );
        SW_EXPECT_EQUAL( 2, around._listEntry[0]._rank );

        const uint64 friendsTag = 901;
        fixture._service.readScoresOf( "season", vector<AccountID>{ 7, 3, 5 }, kInSeason, friendsTag );
        const LeaderboardCompletion friends = fixture.take( friendsTag );
        SW_REQUIRE_EQUAL( size_t( 3 ), friends._listEntry.size() );
        SW_EXPECT_EQUAL( uint64( 3 ), friends._listEntry[0]._accountID );

        SW_EXPECT_EQUAL( 1, fixture.settle( "season", 1 )._succeededCount );
        const LeaderboardCompletion result = fixture.seasonResult( "season", 1, 3 );
        SW_REQUIRE_EQUAL( size_t( 1 ), result._listEntry.size() );
        SW_EXPECT_EQUAL( 1, result._listEntry[0]._rank );
        SW_EXPECT_EQUAL( 1, world.countMail() );
    }
}

/** @brief [LeaderboardLogicTest] 캐시를 잃은 서버는 첫 읽기에서 영속 점수로 다시 채운다 — 순위 · 점수가 그대로이고, 그동안 온 읽기와 쓴 점수도 잃지 않는다 */
SW_TEST_CASE( LeaderboardLogicTest, RebuildsRanksAfterCacheLoss )
{
    LeaderboardWorld world;
    world._rig.addBoard( "fastest", LeaderboardSortOrder::Ascending );
    (void)world._rig.submit( "fastest", 1, 30 );
    (void)world._rig.submit( "fastest", 2, 10 );

    LeaderboardFixture restarted{ world._clock, world._database };
    restarted.addBoard( "fastest", LeaderboardSortOrder::Ascending );
    restarted._service.submitScore( "fastest", 3, "late", 20, NetIdempotencyKey::create(), kNow, 0 ); // 완료는 다시 채우는 동안 온다
    restarted._service.readTop( "fastest", 0, 10, kNow, 1 );
    restarted._router.poll();                                   // 준비 표시가 없어 다시 채우기를 맡긴다
    restarted._service.readTop( "fastest", 0, 1, kNow, 2 );     // 그동안 온 읽기는 기다린다
    SW_EXPECT_EQUAL( 2, restarted._service.getPendingCount() ); // 쓰기 하나 + 다시 채우기 하나
    restarted.poll();

    vector<LeaderboardCompletion> listCompletion;
    restarted._service.takeCompletions( listCompletion );
    SW_REQUIRE_EQUAL( size_t( 2 ), listCompletion.size() );
    const LeaderboardCompletion& full = listCompletion[0]._requestTag == 1 ? listCompletion[0] : listCompletion[1];
    SW_REQUIRE_EQUAL( size_t( 3 ), full._listEntry.size() );
    SW_EXPECT_EQUAL( uint64( 2 ), full._listEntry[0]._accountID );
    SW_EXPECT_EQUAL( int64( 10 ), full._listEntry[0]._score );
    SW_EXPECT_EQUAL( uint64( 3 ), full._listEntry[1]._accountID );
    SW_EXPECT_EQUAL( uint64( 1 ), full._listEntry[2]._accountID );
    SW_EXPECT_EQUAL( 0, restarted._service.getPendingCount() );
}

/** @brief [LeaderboardLogicTest] 영속 읽기가 실패하면 기다리던 읽기는 Unavailable 이고, 다음 읽기가 다시 채운다 */
SW_TEST_CASE( LeaderboardLogicTest, RebuildFailureReportsThenRecovers )
{
    LeaderboardWorld world;
    world._rig.addBoard( "best" );
    (void)world._rig.submit( "best", 1, 30 );

    LeaderboardFixture restarted{ world._clock, world._database };
    restarted.addBoard( "best" );
    MemoryServiceDatabaseTestAccess::armFault( world._database, ServiceStoreFault::RejectRead );
    SW_EXPECT_TRUE( restarted.top( "best" )._result.hasError( OnlineError::kUnavailable ) );
    const LeaderboardCompletion recovered = restarted.top( "best" );
    SW_EXPECT_TRUE( recovered._result == LeaderboardResult::Ok );
    SW_EXPECT_EQUAL( size_t( 1 ), recovered._listEntry.size() );
}

/** @brief [LeaderboardLogicTest] 쓰기가 실패하면 Unavailable 이고 순위에 나타나지 않는다 */
SW_TEST_CASE( LeaderboardLogicTest, FailedWriteDoesNotReachRanks )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addBoard( "best" );
    MemoryServiceDatabaseTestAccess::armFault( world._database, ServiceStoreFault::RejectCommit );
    SW_EXPECT_TRUE( fixture.submit( "best", 1, 30 )._result.hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( fixture.top( "best" )._listEntry.empty() );
}

/** @brief [LeaderboardLogicTest] 기간: 초기화 분이 지나면 빈 보드로 시작하고, 기간 id 는 기간 시작 시각이며, 순위 캐시는 기간 끝 + 하루까지만 남긴다 */
SW_TEST_CASE( LeaderboardLogicTest, DailyBoardsResetAtTheirMinute )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addBoard( "daily", LeaderboardSortOrder::Descending, LeaderboardScoreUpdateMode::Best, LeaderboardResetPeriod::Daily );
    const LeaderboardDef* pBoard = fixture._service.findBoard( "daily" );
    SW_REQUIRE_TRUE( pBoard != nullptr );

    const uint64 periodID = LeaderboardLogicTestAccess::computePeriodID( fixture._service, *pBoard, kNow );
    SW_EXPECT_TRUE( static_cast<int64>( periodID ) <= kNow.count() && kNow < UnixMilliseconds{ static_cast<int64>( periodID ) } + kDay );
    SW_EXPECT_EQUAL( uint64( 0 ), periodID % static_cast<uint64>( kDay.toMilliseconds() ) ); // 초기화 분이 0 이면 UTC 자정이다

    const UnixMilliseconds nextPeriod = UnixMilliseconds{ static_cast<int64>( periodID ) } + kDay; // 기간 id 는 기간 시작 시각의 틱 수다
    SW_EXPECT_EQUAL( periodID, fixture.submit( "daily", 1, 10 )._periodID );
    SW_EXPECT_EQUAL( static_cast<uint64>( nextPeriod.count() ), fixture.submit( "daily", 1, 5, nextPeriod )._periodID );

    const LeaderboardCompletion today = fixture.top( "daily" );
    SW_REQUIRE_EQUAL( size_t( 1 ), today._listEntry.size() );
    SW_EXPECT_EQUAL( int64( 10 ), today._listEntry[0]._score );
    const LeaderboardCompletion tomorrow = fixture.top( "daily", 0, 10, nextPeriod );
    SW_REQUIRE_EQUAL( size_t( 1 ), tomorrow._listEntry.size() );
    SW_EXPECT_EQUAL( int64( 5 ), tomorrow._listEntry[0]._score );

    SW_EXPECT_EQUAL( ( nextPeriod + kDay - kNow ).toMilliseconds(), LeaderboardLogicTestAccess::computeRankRetention( fixture._service, *pBoard, periodID, kNow ).toMilliseconds() );
    SW_EXPECT_EQUAL( int64( 1 ), LeaderboardLogicTestAccess::computeRankRetention( fixture._service, *pBoard, periodID, nextPeriod + 2 * kDay ).toMilliseconds() );

    LeaderboardDef forever;
    forever._boardID = "forever";
    SW_EXPECT_EQUAL( int64( 0 ), LeaderboardLogicTestAccess::computeRankRetention( fixture._service, forever, 0, kNow ).toMilliseconds() );
    SW_EXPECT_EQUAL( uint64( 0 ), LeaderboardLogicTestAccess::computePeriodID( fixture._service, forever, kNow ) );
}

/** @brief [LeaderboardLogicTest] 통계: 방식대로 바뀌고 연결된 보드에 누적값이 들어가며, 안 바뀌면 보드도 그대로다. 틀린 이름은 Invalid */
SW_TEST_CASE( LeaderboardLogicTest, StatsFeedLinkedBoards )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    LeaderboardDef      linked;
    linked._boardID    = "kills_board";
    linked._sourceStat = "kills";
    linked._update     = LeaderboardScoreUpdateMode::Latest;
    SW_REQUIRE_TRUE( fixture._service.registerBoard( linked ) );

    SW_EXPECT_EQUAL( int64( 3 ), fixture.stat( 1, "kills", 3, LeaderboardScoreUpdateMode::Sum )._score );
    SW_EXPECT_EQUAL( int64( 5 ), fixture.stat( 1, "kills", 2, LeaderboardScoreUpdateMode::Sum )._score );
    LeaderboardCompletion top = fixture.top( "kills_board" );
    SW_REQUIRE_EQUAL( size_t( 1 ), top._listEntry.size() );
    SW_EXPECT_EQUAL( int64( 5 ), top._listEntry[0]._score ); // 3 + 5 로 부풀지 않는다

    SW_EXPECT_EQUAL( int64( 9 ), fixture.stat( 1, "max_hit", 9, LeaderboardScoreUpdateMode::Best )._score );
    SW_EXPECT_EQUAL( int64( 9 ), fixture.stat( 1, "max_hit", 4, LeaderboardScoreUpdateMode::Best )._score ); // 통계의 Best 는 큰 값이다

    SW_EXPECT_TRUE( fixture.stat( 1, "Bad Name", 1, LeaderboardScoreUpdateMode::Sum )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.stat( kInvalidAccountID, "kills", 1, LeaderboardScoreUpdateMode::Sum )._result.hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_TRUE( fixture.stat( 1, "kills", LeaderboardLimit::kMaxAbsScore + 1, LeaderboardScoreUpdateMode::Sum )._result.hasError( OnlineError::kInvalidRequest ) );

    fixture._service.readStats( 1, "", LeaderboardLimit::kMaxStatCount, 77 );
    const LeaderboardCompletion stats = fixture.take( 77 );
    SW_REQUIRE_EQUAL( size_t( 2 ), stats._listStat.size() );
    SW_EXPECT_EQUAL( string( "kills" ), stats._listStat[0]._name );
    SW_EXPECT_EQUAL( int64( 5 ), stats._listStat[0]._value );
}

/** @brief [LeaderboardLogicTest] 커밋이 적용된 뒤 응답을 잃은 쓰기의 재시도: 멱등 기록이 그때의 값을 돌려주고, 그 커밋 뒤에 못 한 연결 보드 쓰기를 다시 한다 */
SW_TEST_CASE( LeaderboardLogicTest, ReplayedStatWriteFeedsLinkedBoards )
{
    LeaderboardWorld        world;
    const NetIdempotencyKey key = NetIdempotencyKey::create();
    world._rig._service.changeStat( 1, "name", "kills", 3, LeaderboardScoreUpdateMode::Sum, key, kNow, 1 );
    SW_EXPECT_EQUAL( int64( 3 ), world._rig.take( 1 )._score ); // 연결 보드가 없는 서버다 — 커밋 뒤 처리를 못 한 첫 시도의 자리다

    LeaderboardFixture retry( world._clock, world._database );
    LeaderboardDef     linked;
    linked._boardID    = "kills_board";
    linked._sourceStat = "kills";
    linked._update     = LeaderboardScoreUpdateMode::Latest;
    SW_REQUIRE_TRUE( retry._service.registerBoard( linked ) );
    retry._service.changeStat( 1, "name", "kills", 3, LeaderboardScoreUpdateMode::Sum, key, kNow, 2 );
    SW_EXPECT_EQUAL( int64( 3 ), retry.take( 2 )._score ); // 다시 더하지 않는다
    const LeaderboardCompletion top = retry.top( "kills_board" );
    SW_REQUIRE_EQUAL( size_t( 1 ), top._listEntry.size() );
    SW_EXPECT_EQUAL( int64( 3 ), top._listEntry[0]._score );
}

/** @brief [LeaderboardLogicTest] 늦게 온 재시도: 답은 처음 적용한 때의 값이지만 메모리 통계 · 덮어쓰는 연결 보드 · 캐시 순위는 그 뒤의 쓰기가 만든 지금 값으로 남는다 */
SW_TEST_CASE( LeaderboardLogicTest, LateReplayDoesNotRollBackNewerValues )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addBoard( "sum", LeaderboardSortOrder::Descending, LeaderboardScoreUpdateMode::Sum );
    LeaderboardDef linked;
    linked._boardID    = "kills_board";
    linked._sourceStat = "kills";
    linked._update     = LeaderboardScoreUpdateMode::Latest;
    SW_REQUIRE_TRUE( fixture._service.registerBoard( linked ) );
    fixture._service.retainStats( 1 );
    fixture.poll();

    const NetIdempotencyKey statKey = NetIdempotencyKey::create();
    fixture._service.changeStat( 1, "name", "kills", 3, LeaderboardScoreUpdateMode::Sum, statKey, kNow, 901 );
    SW_EXPECT_EQUAL( int64( 3 ), fixture.take( 901 )._score );
    SW_EXPECT_EQUAL( int64( 7 ), fixture.stat( 1, "kills", 4, LeaderboardScoreUpdateMode::Sum )._score );
    fixture._service.changeStat( 1, "name", "kills", 3, LeaderboardScoreUpdateMode::Sum, statKey, kNow, 902 );
    SW_EXPECT_EQUAL( int64( 3 ), fixture.take( 902 )._score );
    int64 value = 0;
    SW_EXPECT_TRUE( fixture._service.findStat( 1, "kills", value ) == AccountStatLookupResult::Found );
    SW_EXPECT_EQUAL( int64( 7 ), value );
    const LeaderboardCompletion linkedTop = fixture.top( "kills_board" );
    SW_REQUIRE_EQUAL( size_t( 1 ), linkedTop._listEntry.size() );
    SW_EXPECT_EQUAL( int64( 7 ), linkedTop._listEntry[0]._score );

    const NetIdempotencyKey scoreKey = NetIdempotencyKey::create();
    (void)fixture.top( "sum" ); // 캐시 순위를 먼저 채운다 — 그 뒤의 순위는 쓰기가 실은 값이다
    SW_EXPECT_EQUAL( int64( 10 ), fixture.submit( "sum", 1, 10, kNow, "name", scoreKey )._score );
    SW_EXPECT_EQUAL( int64( 15 ), fixture.submit( "sum", 1, 5 )._score );
    SW_EXPECT_EQUAL( int64( 10 ), fixture.submit( "sum", 1, 10, kNow, "name", scoreKey )._score );
    const LeaderboardCompletion top = fixture.top( "sum" );
    SW_REQUIRE_EQUAL( size_t( 1 ), top._listEntry.size() );
    SW_EXPECT_EQUAL( int64( 15 ), top._listEntry[0]._score );
}

/** @brief [LeaderboardLogicTest] 접속 직후의 통계 쓰기: 읽기보다 먼저 끝난 쓰기를 읽은 옛 값이 덮지 않고, 떠났다 다시 들어온 계정은 앞선 접속의 읽기를 받지 않는다 */
SW_TEST_CASE( LeaderboardLogicTest, StatWriteDuringTheFirstReadIsKept )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    (void)fixture.stat( 1, "rating", 1500, LeaderboardScoreUpdateMode::Latest );

    ReversedServiceStore           store{ world._database };
    LeaderboardLogic               service;
    LeaderboardLogic::Dependencies dependencies;
    dependencies._pStore     = &store;
    dependencies._pRouter    = &fixture._router;
    dependencies._pScheduler = &fixture._scheduler;
    service.initialize( dependencies );

    int64 value = 0;
    service.retainStats( 1 ); // 1500 을 읽었고 완료는 아래 쓰기보다 늦다
    service.changeStat( 1, "name", "rating", 1600, LeaderboardScoreUpdateMode::Latest, NetIdempotencyKey::create(), kNow, 0 );
    (void)store.pollCompletions();
    SW_EXPECT_TRUE( service.findStat( 1, "rating", value ) == AccountStatLookupResult::Found );
    SW_EXPECT_EQUAL( int64( 1600 ), value );
    service.releaseStats( 1 );

    service.retainStats( 1 ); // 1600 을 읽는다
    service.releaseStats( 1 );
    service.changeStat( 1, "name", "rating", 1700, LeaderboardScoreUpdateMode::Latest, NetIdempotencyKey::create(), kNow, 0 );
    service.retainStats( 1 ); // 1700 을 읽는다. 앞선 읽기의 완료가 이것보다 늦게 온다
    (void)store.pollCompletions();
    SW_EXPECT_TRUE( service.findStat( 1, "rating", value ) == AccountStatLookupResult::Found );
    SW_EXPECT_EQUAL( int64( 1700 ), value );
    service.releaseStats( 1 );
    service.shutdown();
}

/** @brief [LeaderboardLogicTest] 통계 메모리: 읽기 전 NotLoaded, 읽은 뒤 Found · Missing, 바뀌면 같이 고친다. 잡은 쪽이 모두 놓아야 지운다. 읽기 실패는 경고하고 NotLoaded 로 남으며 다음 잡기가 다시 읽는다 */
SW_TEST_CASE( LeaderboardLogicTest, AccountStatCacheFollowsConnection )
{
    SW_EXPECT_LOG( "LeaderboardLogic.LeaderboardStatsAccountCould" );
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    (void)fixture.stat( 1, "rating", 1500, LeaderboardScoreUpdateMode::Latest );

    int64 value = 0;
    SW_EXPECT_TRUE( fixture._service.findStat( 1, "rating", value ) == AccountStatLookupResult::NotLoaded );
    fixture._service.retainStats( 1 );
    SW_EXPECT_TRUE( fixture._service.findStat( 1, "rating", value ) == AccountStatLookupResult::NotLoaded ); // 완료 전
    fixture.poll();
    SW_EXPECT_TRUE( fixture._service.findStat( 1, "rating", value ) == AccountStatLookupResult::Found );
    SW_EXPECT_EQUAL( int64( 1500 ), value );
    SW_EXPECT_TRUE( fixture._service.findStat( 1, "other", value ) == AccountStatLookupResult::Missing );

    (void)fixture.stat( 1, "rating", 1600, LeaderboardScoreUpdateMode::Latest );
    SW_EXPECT_TRUE( fixture._service.findStat( 1, "rating", value ) == AccountStatLookupResult::Found );
    SW_EXPECT_EQUAL( int64( 1600 ), value );

    fixture._service.retainStats( 1 ); // 줄 서는 쪽이 같이 잡는다 — 접속이 끊겨도 남는다
    fixture._service.releaseStats( 1 );
    SW_EXPECT_TRUE( fixture._service.findStat( 1, "rating", value ) == AccountStatLookupResult::Found );
    fixture._service.releaseStats( 1 );
    SW_EXPECT_TRUE( fixture._service.findStat( 1, "rating", value ) == AccountStatLookupResult::NotLoaded );

    MemoryServiceDatabaseTestAccess::armFault( world._database, ServiceStoreFault::RejectRead );
    fixture._service.retainStats( 1 );
    fixture.poll();
    SW_EXPECT_TRUE( fixture._service.findStat( 1, "rating", value ) == AccountStatLookupResult::NotLoaded );
    fixture._service.retainStats( 1 ); // 실패한 읽기를 다시 한다
    fixture.poll();
    SW_EXPECT_TRUE( fixture._service.findStat( 1, "rating", value ) == AccountStatLookupResult::Found );
    fixture._service.releaseStats( 1 );
    fixture._service.releaseStats( 1 );
}

/** @brief [LeaderboardLogicTest] 업적: 임계값을 넘으면 알림과 보상 우편이 한 번만 나가고, 다시 넘어도 그대로다 */
SW_TEST_CASE( LeaderboardLogicTest, AchievementUnlocksOnce )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addAchievement( "ten_kills", "kills", 10 );

    (void)fixture.stat( 1, "kills", 9, LeaderboardScoreUpdateMode::Latest );
    vector<AchievementUnlock> listUnlock;
    fixture._service.pollAchievementUnlocks( listUnlock );
    SW_EXPECT_TRUE( listUnlock.empty() );
    SW_EXPECT_EQUAL( 0, world.countMail() );

    (void)fixture.stat( 1, "kills", 10, LeaderboardScoreUpdateMode::Latest );
    fixture._service.pollAchievementUnlocks( listUnlock );
    SW_REQUIRE_EQUAL( size_t( 1 ), listUnlock.size() );
    SW_EXPECT_EQUAL( uint64( 1 ), listUnlock[0]._accountID );
    SW_EXPECT_EQUAL( string( "ten_kills" ), listUnlock[0]._state._achievementID );
    SW_EXPECT_EQUAL( 1, world.countMail() );

    listUnlock.clear();
    (void)fixture.stat( 1, "kills", 20, LeaderboardScoreUpdateMode::Latest );
    fixture._service.pollAchievementUnlocks( listUnlock );
    SW_EXPECT_TRUE( listUnlock.empty() );
    SW_EXPECT_EQUAL( 1, world.countMail() );

    fixture._service.readAchievements( 1, "", LeaderboardLimit::kMaxAchievementCount, 77 );
    const LeaderboardCompletion achievements = fixture.take( 77 );
    SW_REQUIRE_EQUAL( size_t( 1 ), achievements._listAchievement.size() );
    SW_EXPECT_TRUE( achievements._listAchievement[0]._unlockedMs == kNow );
}

/** @brief [LeaderboardLogicTest] 업적 저장이 실패하면 달성도 우편도 없고, 다음 통계 변화에서 다시 시도한다 */
SW_TEST_CASE( LeaderboardLogicTest, AchievementRetriesAfterFailedCommit )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addAchievement( "ten_kills", "kills", 10 );
    MemoryServiceDatabaseTestAccess::armFault( world._database, ServiceStoreFault::RejectCommit, 1 ); // 통계 쓰기는 지나가고 업적 쓰기가 진다
    (void)fixture.stat( 1, "kills", 10, LeaderboardScoreUpdateMode::Latest );
    SW_EXPECT_EQUAL( 0, world.countMail() );

    (void)fixture.stat( 1, "kills", 11, LeaderboardScoreUpdateMode::Latest );
    vector<AchievementUnlock> listUnlock;
    fixture._service.pollAchievementUnlocks( listUnlock );
    SW_EXPECT_EQUAL( size_t( 1 ), listUnlock.size() );
    SW_EXPECT_EQUAL( 1, world.countMail() );
}

/** @brief [LeaderboardLogicTest] 업적 진행률: id 순서이고, 숨긴 업적은 달성 전에 id · 진행 · 임계값을 가리며, 달성 뒤에는 보인다 */
SW_TEST_CASE( LeaderboardLogicTest, ProgressMasksHiddenAchievements )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addAchievement( "b_open", "kills", 10 );
    fixture.addAchievement( "a_hidden", "kills", 20, true, 0 );
    (void)fixture.stat( 1, "kills", 5, LeaderboardScoreUpdateMode::Latest );

    fixture._service.readAchievementProgress( 1, 77 );
    const LeaderboardCompletion before = fixture.take( 77 );
    SW_REQUIRE_EQUAL( size_t( 2 ), before._listProgress.size() );
    SW_EXPECT_TRUE( before._listProgress[0]._bHidden == SW_TRUE );
    SW_EXPECT_TRUE( before._listProgress[0]._achievementID.empty() );
    SW_EXPECT_EQUAL( int64( 0 ), before._listProgress[0]._progress );
    SW_EXPECT_EQUAL( int64( 0 ), before._listProgress[0]._threshold );
    SW_EXPECT_EQUAL( string( "b_open" ), before._listProgress[1]._achievementID );
    SW_EXPECT_EQUAL( int64( 5 ), before._listProgress[1]._progress );
    SW_EXPECT_EQUAL( int64( 10 ), before._listProgress[1]._threshold );
    SW_EXPECT_TRUE( before._listProgress[1]._unlockedMs == UnixMilliseconds{} );

    (void)fixture.stat( 1, "kills", 25, LeaderboardScoreUpdateMode::Latest );
    fixture._service.readAchievementProgress( 1, 78 );
    const LeaderboardCompletion after = fixture.take( 78 );
    SW_REQUIRE_EQUAL( size_t( 2 ), after._listProgress.size() );
    SW_EXPECT_EQUAL( string( "a_hidden" ), after._listProgress[0]._achievementID );
    SW_EXPECT_EQUAL( int64( 25 ), after._listProgress[0]._progress );
    SW_EXPECT_TRUE( after._listProgress[0]._unlockedMs == kNow );
}

/** @brief [LeaderboardLogicTest] 친구 순위: 점수 없는 계정은 빠지고 같은 계정은 한 번이며, 영속 값이라 캐시를 잃어도 같다. 비었거나 상한을 넘으면 Invalid */
SW_TEST_CASE( LeaderboardLogicTest, ScoresOfRanksWithinTheList )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addBoard( "best" );
    (void)fixture.submit( "best", 1, 10, kNow, "one" );
    (void)fixture.submit( "best", 2, 30, kNow, "two" );
    (void)fixture.submit( "best", 3, 20, kNow, "three" );

    const LeaderboardCompletion friends = fixture.queryScores( "best", vector<AccountID>{ 1, 3, 3, 99 } );
    SW_REQUIRE_EQUAL( size_t( 2 ), friends._listEntry.size() );
    SW_EXPECT_EQUAL( uint64( 3 ), friends._listEntry[0]._accountID );
    SW_EXPECT_EQUAL( 1, friends._listEntry[0]._rank ); // 전체 2 등이어도 목록 안 1 등
    SW_EXPECT_EQUAL( string( "three" ), friends._listEntry[0]._displayName );
    SW_EXPECT_EQUAL( 2, friends._listEntry[1]._rank );

    LeaderboardFixture restarted{ world._clock, world._database };
    restarted.addBoard( "best" );
    SW_EXPECT_EQUAL( size_t( 2 ), restarted.queryScores( "best", vector<AccountID>{ 1, 3 } )._listEntry.size() );

    SW_EXPECT_TRUE( fixture.queryScores( "nope", vector<AccountID>{ 1 } )._result == LeaderboardResult::UnknownBoard );
    SW_EXPECT_TRUE( fixture.queryScores( "best", vector<AccountID>{} )._result.hasError( OnlineError::kInvalidRequest ) );
    const vector<AccountID> listTooMany( static_cast<size_t>( LeaderboardLimit::kMaxScoresOfCount ) + 1, 1 );
    SW_EXPECT_TRUE( fixture.queryScores( "best", listTooMany )._result.hasError( OnlineError::kInvalidRequest ) );
}

/** @brief [LeaderboardLogicTest] 정산: 순위와 점수를 남기고 구간대로 보상하며, 구간 밖은 결과만 남는다. 시즌 결과 조회의 오류 길도 본다 */
SW_TEST_CASE( LeaderboardLogicTest, SettlementRecordsRanksAndRewards )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addBoard( "plain" );
    fixture.addSeasonBoard( "season", 2 );
    (void)fixture.submit( "season", 1, 10, kInSeason );
    (void)fixture.submit( "season", 2, 30, kInSeason );
    (void)fixture.submit( "season", 3, 20, kInSeason );

    SW_EXPECT_TRUE( fixture.seasonResult( "season", 1, 2 )._result == LeaderboardResult::NotRanked ); // 정산 전
    const SettlementSink settled = fixture.settle( "season", 1 );
    SW_EXPECT_EQUAL( 1, settled._doneCount );
    SW_EXPECT_EQUAL( 1, settled._succeededCount );
    SW_EXPECT_EQUAL( 2, world.countMail() ); // 1 · 2 등만
    SW_EXPECT_EQUAL( 0, fixture._service.getPendingCount() );

    const LeaderboardCompletion third = fixture.seasonResult( "season", 1, 1 );
    SW_EXPECT_TRUE( third._result == LeaderboardResult::Ok );
    SW_EXPECT_EQUAL( uint64( 1 ), third._periodID );
    SW_REQUIRE_EQUAL( size_t( 1 ), third._listEntry.size() );
    SW_EXPECT_EQUAL( 3, third._listEntry[0]._rank );
    SW_EXPECT_EQUAL( int64( 10 ), third._listEntry[0]._score );
    SW_EXPECT_EQUAL( uint64( 1 ), third._listEntry[0]._accountID );

    SW_EXPECT_TRUE( fixture.seasonResult( "season", 1, 99 )._result == LeaderboardResult::NotRanked );
    SW_EXPECT_TRUE( fixture.seasonResult( "nope", 1, 1 )._result == LeaderboardResult::UnknownBoard );
    SW_EXPECT_TRUE( fixture.seasonResult( "plain", 1, 1 )._result.hasError( OnlineError::kInvalidRequest ) );

    const SettlementSink unknownSeason = fixture.settle( "season", 9 );
    SW_EXPECT_EQUAL( 1, unknownSeason._doneCount );
    SW_EXPECT_EQUAL( 0, unknownSeason._succeededCount );
}

/** @brief [LeaderboardLogicTest] 정산이 도중에 실패하면 실패로 끝나고, 다시 돌면 남은 사람만 처리한다 — 앞에서 보상받은 사람에게 두 번 주지 않는다. 다 끝난 뒤 또 돌아도 그대로다 */
SW_TEST_CASE( LeaderboardLogicTest, SettlementResumesWithoutDoublePaying )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addSeasonBoard( "season", 30 ); // 커밋은 쓰기 상한(64)이 차는 만큼 사람을 묶는다 — 30 명이면 여러 커밋이다
    for ( uint64 accountID = 1; accountID <= 30; ++accountID )
    {
        (void)fixture.submit( "season", accountID, static_cast<int64>( accountID ), kInSeason );
    }
    MemoryServiceDatabaseTestAccess::armFault( world._database, ServiceStoreFault::RejectCommit, 1 ); // 둘째 커밋이 진다
    const SettlementSink failed = fixture.settle( "season", 1 );
    SW_EXPECT_EQUAL( 1, failed._doneCount );
    SW_EXPECT_EQUAL( 0, failed._succeededCount );
    const int32 firstCommitMail = world.countMail(); // 첫 커밋 몫만 남았다(몇 명인지는 사람당 쓰기 수가 정한다)
    SW_EXPECT_TRUE( 0 < firstCommitMail && firstCommitMail < 30 );
    SW_EXPECT_EQUAL( 0, fixture._service.getPendingCount() );

    SW_EXPECT_EQUAL( 1, fixture.settle( "season", 1 )._succeededCount );
    SW_EXPECT_EQUAL( 30, world.countMail() );

    const uint64 hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( world._database );
    SW_EXPECT_EQUAL( 1, fixture.settle( "season", 1 )._succeededCount );
    SW_EXPECT_EQUAL( hashBefore, MemoryServiceDatabaseTestAccess::computeContentHash( world._database ) );
}

/** @brief [LeaderboardLogicTest] 쪽(600 명)을 넘는 정산도 순위가 이어진다 — 둘째 쪽 첫 사람은 601 등이다. 참가자가 없는 시즌은 할 일 없이 성공한다 */
SW_TEST_CASE( LeaderboardLogicTest, SettlementPagesKeepRanksContinuous )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addSeasonBoard( "empty", 1 );
    SW_EXPECT_EQUAL( 1, fixture.settle( "empty", 1 )._succeededCount );
    SW_EXPECT_EQUAL( 0, world.countMail() );

    fixture.addSeasonBoard( "season", 1 );
    constexpr uint64 kPlayers = 601;
    for ( uint64 accountID = 1; accountID <= kPlayers; ++accountID )
    {
        (void)fixture.submit( "season", accountID, static_cast<int64>( kPlayers + 1 - accountID ), kInSeason ); // 1 번이 1 등
    }
    SW_EXPECT_EQUAL( 1, fixture.settle( "season", 1 )._succeededCount );
    SW_EXPECT_EQUAL( 1, world.countMail() );
    const LeaderboardCompletion last = fixture.seasonResult( "season", 1, kPlayers );
    SW_REQUIRE_EQUAL( size_t( 1 ), last._listEntry.size() );
    SW_EXPECT_EQUAL( static_cast<int32>( kPlayers ), last._listEntry[0]._rank );
}

/** @brief [LeaderboardLogicTest] 예약 작업: 시즌이 끝나면 예약표가 정산을 부르고 다음 갱신에서 또 돌지 않는다. 작업 id 형식과 틀린 작업 id 도 본다 */
SW_TEST_CASE( LeaderboardLogicTest, SchedulerSettlesEndedSeasonOnce )
{
    const optional<ServiceKeySegment> boardKey = ServiceKeySegment::tryMake( "season" );
    SW_REQUIRE_TRUE( boardKey.has_value() );
    SW_EXPECT_EQUAL( string( "lb.settle.season.00000001" ), LeaderboardLogicTestAccess::makeSettlementJobID( *boardKey, 1 ) );

    LeaderboardWorld    world;
    LeaderboardFixture& fixture       = world._rig;
    ServiceScheduler&   scheduler = fixture._scheduler;
    fixture.addSeasonBoard( "season", 1 );
    fixture.addSeasonBoard( "season", 1 ); // 다시 등록해도 작업은 하나다
    (void)fixture.submit( "season", 1, 10, kInSeason );

    scheduler.update( kInSeason ); // 시즌 안 — 돌지 않는다
    fixture.poll();
    SW_EXPECT_TRUE( fixture.seasonResult( "season", 1, 1 )._result == LeaderboardResult::NotRanked );

    scheduler.update( kSeasonEnd + Duration::fromMilliseconds( 1 ) );
    fixture.poll();
    SW_EXPECT_TRUE( fixture.seasonResult( "season", 1, 1 )._result == LeaderboardResult::Ok );
    SW_EXPECT_EQUAL( 1, world.countMail() );

    const uint64 hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( world._database );
    scheduler.update( kSeasonEnd + Duration::fromMilliseconds( 2 ) );
    fixture.poll();
    SW_EXPECT_EQUAL( hashBefore, MemoryServiceDatabaseTestAccess::computeContentHash( world._database ) );

    SW_EXPECT_LOG( "ServiceScheduler.CouldNotRecordEnd" ); // 차지한 적 없는 회차라 끝을 적지 못한다
    ScheduledRun brokenRun;
    brokenRun._jobID = "lb.settle.nope.00000001"; // 없는 보드는 정산하지 않고 회차를 실패로 돌려준다
    LeaderboardLogicTestAccess::onScheduledRun( fixture._service, brokenRun );
    fixture.poll();
    SW_EXPECT_EQUAL( 0, fixture._service.getPendingCount() );
}

/** @brief [LeaderboardLogicTest] 작업 id 의 보드 칸은 뒤의 '.' 까지라 '.' · '/' 든 보드 id 는 키 칸 형식이 되지 못하고, 그런 보드는 등록되지 않는다 */
SW_TEST_CASE( LeaderboardLogicTest, SettlementJobIDRejectsDottedBoardID )
{
    // 틀리면: 키 칸 형식이 구분 글자를 받으면 "a.b" 가 작업 id 가 되어 읽기가 보드 "a" 로 잘라 다른 보드를 정산한다.
    SW_EXPECT_FALSE( ServiceKeySegment::tryMake( "a.b" ).has_value() );
    SW_EXPECT_FALSE( ServiceKeySegment::tryMake( "season." ).has_value() );
    SW_EXPECT_FALSE( ServiceKeySegment::tryMake( "a/b" ).has_value() );
    SW_EXPECT_FALSE( ServiceKeySegment::tryMake( "" ).has_value() );
    SW_EXPECT_TRUE( ServiceKeySegment::tryMake( "a_b" ).has_value() );
    SW_EXPECT_LOG( "LeaderboardLogic.BoardRefused" );
    LeaderboardLogic logic;
    LeaderboardDef   dotted;
    dotted._boardID = "a.b";
    SW_EXPECT_FALSE( logic.registerBoard( dotted ) );
}

/** @brief [LeaderboardLogicTest] 다시 시도할 공통 범주(일시 장애 · 경합)는 요청 층이 기억하지 않아 같은 멱등 키의 점수 제출 재시도가 서비스에 다시 닿고, 끝난 결과는 기억한다 */
SW_TEST_CASE( LeaderboardLogicTest, RetryableReplyReachesTheServiceAgain )
{
    test::ReplyRetentionFixture<LeaderboardProtocol, LeaderboardSubmitReply> fixture;
    LeaderboardSubmitReply                                                   finished;
    finished._result = LeaderboardResult::Ok;
    fixture.expectFailureReachesService( LeaderboardProtocol::Table::getIDOf<LeaderboardSubmitScoreMethod>(), OnlineError::kUnavailable, finished );
    fixture.expectFailureReachesService( LeaderboardProtocol::Table::getIDOf<LeaderboardSubmitScoreMethod>(), OnlineError::kBusy, finished );
}

/**
 * @brief [LeaderboardLogicTest] 계정 삭제 → 리더보드 키트에 그 계정의 레코드 0: 통계 · 점수(일간 · 초기화 없음 · 시즌)와 만료 색인 · 시즌 결과가 지워지고 다른 계정은 남는다(감사 P0-7)
 * @details 변이: 시즌 결과나 만료 색인을 빼면 그 표에 계정 키가 남고, 기간 걷기를 빼면 일간 점수가 남아 진다.
 */
SW_TEST_CASE( LeaderboardLogicTest, AccountDeletionErasesScoresAndStats )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture._service.setPastScoreRetention( 3 * kDay );
    fixture.addBoard( "daily", LeaderboardSortOrder::Descending, LeaderboardScoreUpdateMode::Best, LeaderboardResetPeriod::Daily );
    fixture.addBoard( "best" );
    fixture.addSeasonBoard( "season", 2 );
    for ( const AccountID accountID : { AccountID{ 1 }, AccountID{ 2 } } )
    {
        SW_REQUIRE_TRUE( fixture.submit( "daily", accountID, 10 )._result == LeaderboardResult::Ok );
        SW_REQUIRE_TRUE( fixture.submit( "daily", accountID, 10, kNow - kDay )._result == LeaderboardResult::Ok ); // 어제 기간
        SW_REQUIRE_TRUE( fixture.submit( "best", accountID, 10 )._result == LeaderboardResult::Ok );
        SW_REQUIRE_TRUE( fixture.submit( "season", accountID, 10, kInSeason )._result == LeaderboardResult::Ok );
        SW_REQUIRE_TRUE( fixture.stat( accountID, "kills", 3, LeaderboardScoreUpdateMode::Sum )._result == LeaderboardResult::Ok );
    }
    SW_REQUIRE_EQUAL( 1, fixture.settle( "season", 1 )._succeededCount );

    SW_REQUIRE_TRUE( fixture._service.deleteAccount( world._database, 1, kNow ) == ServiceStoreResult::Conflict ); // 캐시 정리를 기다린다
    fixture._service.removeDeletedAccountsFromCache( kNow );
    fixture.poll();
    SW_REQUIRE_TRUE( fixture._service.deleteAccount( world._database, 1, kNow ) == ServiceStoreResult::Ok );
    for ( const hashed_string* pTable : { &LeaderboardLogic::getScoreTable().getName(), &LeaderboardLogic::getScoreExpiryTable().getName(), &LeaderboardLogic::getSeasonResultTable().getName(), &LeaderboardLogic::getSeasonResultExpiryTable().getName(), &LeaderboardLogic::getStatTable().getName(), &LeaderboardLogic::getAchievementTable().getName() } )
    {
        SW_EXPECT_EQUAL( 0, countAccountKeys( world._database, *pTable, 1 ) );
    }
    SW_EXPECT_EQUAL( 4, countAccountKeys( world._database, LeaderboardLogic::getScoreTable(), 2 ) ); // 다른 계정은 그대로다(일간 둘 · 초기화 없음 · 시즌)
    SW_EXPECT_EQUAL( 1, countAccountKeys( world._database, LeaderboardLogic::getSeasonResultTable(), 2 ) );
    SW_EXPECT_TRUE( fixture._service.deleteAccount( world._database, 1, kNow ) == ServiceStoreResult::Conflict ); // 멱등: 다시 불러도 같은 차례를 밟는다
    fixture._service.removeDeletedAccountsFromCache( kNow );
    SW_EXPECT_TRUE( fixture._service.deleteAccount( world._database, 1, kNow ) == ServiceStoreResult::Ok );
}

/**
 * @brief [LeaderboardLogicTest] 계정 삭제는 그 계정이 낸 Sum 쓰기의 멱등 기록과 색인 줄도 지우고 다른 계정의 것은 남긴다
 * @details 범위는 점수 키 `<보드>/<기간>/<계정>` 라 계정이 앞에 없다. 주인 계정을 키 앞에 두지 않으면 접두어로 찾지 못해 기록이 남아 진다.
 */
SW_TEST_CASE( LeaderboardLogicTest, AccountDeletionErasesWriteIdempotency )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addBoard( "sum", LeaderboardSortOrder::Descending, LeaderboardScoreUpdateMode::Sum );
    for ( const AccountID accountID : { AccountID{ 1 }, AccountID{ 2 } } )
    {
        SW_REQUIRE_TRUE( fixture.submit( "sum", accountID, 10, kNow, "name", NetIdempotencyKey::create() )._result == LeaderboardResult::Ok );
    }
    SW_REQUIRE_EQUAL( 2, world._database.countRecords( ServiceIdempotencyTestAccess::getTable().getName() ) );

    SW_REQUIRE_TRUE( fixture._service.deleteAccount( world._database, 1, kNow ) == ServiceStoreResult::Conflict ); // 캐시 정리를 기다린다
    fixture._service.removeDeletedAccountsFromCache( kNow );
    fixture.poll();
    SW_REQUIRE_TRUE( fixture._service.deleteAccount( world._database, 1, kNow ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, world._database.countRecords( ServiceIdempotencyTestAccess::getTable().getName() ) );
    SW_EXPECT_EQUAL( 1, world._database.countRecords( ServiceIdempotencyTestAccess::getExpiryTable().getName() ) );
}

/**
 * @brief [LeaderboardLogicTest] 탈퇴한 계정은 초기화 없는 보드의 캐시 순위에서도 빠진다. 순위는 만료가 없어 영속 표만 지우면 Top 에 계속 남았다
 * @details 변이: `removeDeletedAccountsFromCache` 가 순위 멤버를 지우지 않으면 Top 이 두 줄이고, 첫 `deleteAccount` 가 Ok 면 캐시 정리 전에 탈퇴 대기열 줄이 지워진다.
 */
SW_TEST_CASE( LeaderboardLogicTest, DeletedAccountLeavesTheCachedRank )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addBoard( "best" );
    SW_REQUIRE_TRUE( fixture.submit( "best", 1, 10 )._result == LeaderboardResult::Ok );
    SW_REQUIRE_TRUE( fixture.submit( "best", 2, 20 )._result == LeaderboardResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 2 ), fixture.top( "best" )._listEntry.size() ); // 순위가 캐시에 채워졌다

    SW_EXPECT_TRUE( fixture._service.deleteAccount( world._database, 1, kNow ) == ServiceStoreResult::Conflict );
    fixture._service.removeDeletedAccountsFromCache( kNow );
    fixture.poll();
    const LeaderboardCompletion top = fixture.top( "best" );
    SW_REQUIRE_EQUAL( size_t( 1 ), top._listEntry.size() );
    SW_EXPECT_EQUAL( AccountID{ 2 }, top._listEntry[0]._accountID );
    SW_EXPECT_TRUE( fixture._service.deleteAccount( world._database, 1, kNow ) == ServiceStoreResult::Ok );
}

/**
 * @brief [LeaderboardLogicTest] 탈퇴한 계정은 끝났지만 보존 여유(하루) 안에 남은 어제 기간의 캐시 순위에서도 빠진다
 * @details 변이: `removeDeletedAccountsFromCache` 가 지금 기간만 지우면 어제 기간 Top 이 두 줄이다. 지난 점수 보존이 0 이라 영속 표의 어제 점수는 남으므로 캐시 순위만 이 차이를 낸다.
 */
SW_TEST_CASE( LeaderboardLogicTest, DeletedAccountLeavesThePreviousPeriodCachedRank )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addBoard( "daily", LeaderboardSortOrder::Descending, LeaderboardScoreUpdateMode::Best, LeaderboardResetPeriod::Daily );
    const UnixMilliseconds previousDay = kNow - kDay;
    SW_REQUIRE_TRUE( fixture.submit( "daily", 1, 10, previousDay )._result == LeaderboardResult::Ok );
    SW_REQUIRE_TRUE( fixture.submit( "daily", 2, 20, previousDay )._result == LeaderboardResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 2 ), fixture.top( "daily", 0, 100, previousDay )._listEntry.size() ); // 어제 기간 순위가 캐시에 채워졌다

    SW_EXPECT_TRUE( fixture._service.deleteAccount( world._database, 1, kNow ) == ServiceStoreResult::Conflict );
    fixture._service.removeDeletedAccountsFromCache( kNow );
    fixture.poll();
    const LeaderboardCompletion top = fixture.top( "daily", 0, 100, previousDay ); // 다른 서버의 늦은 시계나 경계 직후 읽기다
    SW_REQUIRE_EQUAL( size_t( 1 ), top._listEntry.size() );
    SW_EXPECT_EQUAL( AccountID{ 2 }, top._listEntry[0]._accountID );
}

/**
 * @brief [LeaderboardLogicTest] 계정의 통계가 한 쪽(256)보다 많아도 업적 진행률은 키 뒤쪽 통계의 값을 읽는다 — 옛 구현은 한 쪽만 읽어 진행률을 0 으로 보였다
 */
SW_TEST_CASE( LeaderboardLogicTest, ProgressReadsStatsPastOnePage )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addAchievement( "late_kills", "zz_kills", 100 );
    for ( int32 index = 0; index < LeaderboardLimit::kMaxStatCount + 44; ++index )
    {
        fixed_string<constant::buffer::kMax16> statName;
        formatstring( statName, "s%#", 1000 + index );
        (void)fixture.stat( 1, statName.view(), 1, LeaderboardScoreUpdateMode::Latest );
    }
    (void)fixture.stat( 1, "zz_kills", 42, LeaderboardScoreUpdateMode::Latest ); // 키 순서로 맨 뒤다

    fixture._service.readAchievementProgress( 1, 77 );
    const LeaderboardCompletion progress = fixture.take( 77 );
    SW_REQUIRE_EQUAL( size_t( 1 ), progress._listProgress.size() );
    SW_EXPECT_EQUAL( int64( 42 ), progress._listProgress[0]._progress );
}

/** @brief [LeaderboardLogicTest] 결함: 등록한 업적이 1024 개를 넘으면 진행률 응답을 쓰지 못했다. 업적 전부가 응답 본문을 왕복한다 */
SW_TEST_CASE( LeaderboardLogicTest, ProgressPastTheOldCapRoundTrips )
{
    LeaderboardProgressReply reply;
    for ( int32 index = 0; index < 1500; ++index )
    {
        reply._listProgress.emplace_back()._progress = index;
    }
    test::NetBodyTestUtil::expectPayloadRoundTrips( reply );
}

/**
 * @brief [LeaderboardLogicTest] 통계 300 개를 쪽 7 로 커서를 따라 읽으면 빠짐 · 겹침 없이 이름 순으로 끝까지 오고, 큰 쪽 크기는 서버 상한(`kMaxStatCount`)으로 잘리며 다음 커서가 잘림을 알린다
 * @details 옛 구현은 앞 256 개만 조용히 보였다. 1 보다 작은 쪽 크기 · 이름 규칙 밖 커서는 Invalid 다.
 */
SW_TEST_CASE( LeaderboardLogicTest, StatsPageWithACursorToTheEnd )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture        = world._rig;
    constexpr int32     kStatCount = 300;
    for ( int32 index = 0; index < kStatCount; ++index )
    {
        fixed_string<constant::buffer::kMax16> statName;
        formatstring( statName, "s%#", 1000 + index );
        (void)fixture.stat( 1, statName.view(), index, LeaderboardScoreUpdateMode::Latest );
    }

    vector<LeaderboardStat> listAll;
    string                  cursor;
    uint64                  tag = 100;
    for ( int32 pageCount = 0;; ++pageCount )
    {
        SW_REQUIRE_TRUE( pageCount <= kStatCount );
        fixture._service.readStats( 1, cursor, 7, tag );
        LeaderboardCompletion page = fixture.take( tag++ );
        SW_REQUIRE_TRUE( page._result == LeaderboardResult::Ok );
        SW_REQUIRE_TRUE( page._listStat.size() <= size_t( 7 ) );
        listAll.insert( listAll.end(), page._listStat.begin(), page._listStat.end() );
        if ( page._nextCursor.empty() )
            break;
        cursor = page._nextCursor;
    }
    SW_REQUIRE_EQUAL( size_t( kStatCount ), listAll.size() );
    for ( int32 index = 0; index < kStatCount; ++index )
    {
        fixed_string<constant::buffer::kMax16> statName;
        formatstring( statName, "s%#", 1000 + index );
        SW_EXPECT_EQUAL( statName.toString(), listAll[static_cast<size_t>( index )]._name );
        SW_EXPECT_EQUAL( int64( index ), listAll[static_cast<size_t>( index )]._value );
    }

    fixture._service.readStats( 1, "", 1000000, tag );
    const LeaderboardCompletion capped = fixture.take( tag++ );
    SW_EXPECT_EQUAL( size_t( LeaderboardLimit::kMaxStatCount ), capped._listStat.size() );
    SW_EXPECT_FALSE( capped._nextCursor.empty() );

    fixture._service.readStats( 1, "", 0, tag );
    SW_EXPECT_TRUE( fixture.take( tag++ )._result.hasError( OnlineError::kInvalidRequest ) );
    fixture._service.readStats( 1, "Bad Cursor", 5, tag );
    SW_EXPECT_TRUE( fixture.take( tag++ )._result.hasError( OnlineError::kInvalidRequest ) );
}

/**
 * @brief [LeaderboardLogicTest] 업적 목록도 커서로 쪽을 넘긴다 — 쪽 1 로 둘을 읽으면 첫 쪽은 다음 커서를 싣고 둘째 쪽에서 끝난다
 */
SW_TEST_CASE( LeaderboardLogicTest, AchievementsPageWithACursor )
{
    LeaderboardWorld    world;
    LeaderboardFixture& fixture = world._rig;
    fixture.addAchievement( "a_first", "kills", 1 );
    fixture.addAchievement( "b_second", "kills", 2 );
    (void)fixture.stat( 1, "kills", 5, LeaderboardScoreUpdateMode::Latest );

    fixture._service.readAchievements( 1, "", 1, 77 );
    const LeaderboardCompletion first = fixture.take( 77 );
    SW_REQUIRE_EQUAL( size_t( 1 ), first._listAchievement.size() );
    SW_EXPECT_EQUAL( string( "a_first" ), first._listAchievement[0]._achievementID );
    SW_REQUIRE_EQUAL( string( "a_first" ), first._nextCursor );

    fixture._service.readAchievements( 1, first._nextCursor, 1, 78 );
    const LeaderboardCompletion second = fixture.take( 78 );
    SW_REQUIRE_EQUAL( size_t( 1 ), second._listAchievement.size() );
    SW_EXPECT_EQUAL( string( "b_second" ), second._listAchievement[0]._achievementID );
    SW_EXPECT_FALSE( second._nextCursor.empty() ); // 쪽이 가득 찼다 — 다음 쪽이 비어 끝을 안다

    fixture._service.readAchievements( 1, second._nextCursor, 1, 79 );
    const LeaderboardCompletion last = fixture.take( 79 );
    SW_EXPECT_TRUE( last._listAchievement.empty() );
    SW_EXPECT_TRUE( last._nextCursor.empty() );
}

/** @brief [LeaderboardLogicTest] 둘레 읽기의 반지름 상한은 설정이 정한다 — 운영 값(`_maxAroundRadius` · `_nameCacheTTL`)을 적지 않은 키트 설정은 읽지 못한다 */
SW_TEST_CASE( LeaderboardLogicTest, KitConfigRequiresTheReadPolicy )
{
    // 빠진 칸의 초기값(0)은 반사의 `Min` 밖이라 읽기 공통 끝도 칸마다 알린다 — 빠졌다는 오류와 함께 난다.
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    OnlineServerKitEntry entry;
    entry._name     = "leaderboard";
    entry._settings = R"({ "_pastScoreTTL": { "_expireAfterDays": 30, "_maxScanPerSweep": 1000, "_maxDeletePerSweep": 500 },
"_seasonResultTTL": { "_expireAfterDays": 365, "_maxScanPerSweep": 1000, "_maxDeletePerSweep": 500 } })";
    LeaderboardKitConfig kitConfig;
    SW_EXPECT_FALSE( entry.readSettings( kitConfig ) );
}

/** @brief [LeaderboardLogicTest] 클라이언트 제출 보드에 시즌 보상이 붙으면 등록을 거절한다 — 위조한 순위가 보상(발행)으로 화폐를 만들지 못한다. 보상 없는 시즌 · 서버 점수 보드는 받는다 */
SW_TEST_CASE( LeaderboardLogicTest, ClientSubmitBoardCannotPaySeasonRewards )
{
    ManualClock           clock{ MonotonicMilliseconds{ 1000 } };
    MemoryServiceDatabase database;
    LeaderboardFixture    fixture( clock, database );
    LeaderboardRewardTier tier;
    tier._assetID      = LedgerAssetID::parseOrEmpty( "cur.gem" );
    tier._mailTitleKey = "lb.first";
    tier._amount       = 100;
    tier._rankFrom     = 1;
    tier._rankTo       = 1;
    LeaderboardSeason season;
    season._seasonID = 1;
    season._start    = kSeasonStart;
    season._end      = kSeasonEnd;
    season._listRewardTier.push_back( tier );
    LeaderboardDef board;
    board._boardID       = "casual";
    board._reset         = LeaderboardResetPeriod::Season;
    board._bClientSubmit = true;
    board._listSeason.push_back( season );
    {
        SW_EXPECT_LOG( "LeaderboardLogic.BoardRefused" );
        SW_EXPECT_FALSE( fixture._service.registerBoard( board ) );
    }

    board._listSeason[0]._listRewardTier.clear();
    SW_EXPECT_TRUE( fixture._service.registerBoard( board ) ); // 보상 없는 기록용 시즌
    board._boardID       = "ranked";
    board._bClientSubmit = false;
    board._listSeason[0]._listRewardTier.push_back( tier );
    SW_EXPECT_TRUE( fixture._service.registerBoard( board ) ); // 서버가 낸 점수만 받는 보드
}

SW_TEST_FILE_END()
