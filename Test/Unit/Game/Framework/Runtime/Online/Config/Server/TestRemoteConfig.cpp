#include "pch.h"

#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Config/Server/RemoteConfig.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Online/Audit/Server/ServiceOperatorTestUtil.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestRemoteConfig )

// RemoteConfigTest — 원격 설정: 다시 읽기 뒤 값 · 해시, 출시 비율(0 · 10000 · 5000)과 계정마다 늘 같은 쪽, 보이는 키만 해시에 듦,
// 낡은 판의 바꾸기는 Conflict(감사 줄 포함), 다시 읽기는 한 번에 하나, A/B 실험 값의 변형 비중 규칙, 키 규칙 · 틀린 바꾸기 거절(nogpu).

using namespace sw;

namespace
{
    /** @brief 저장소에 맡기고 아직 회수하지 않은 작업 수를 `PROPERTY( NoSave )` 개발 구성 칸 `_store` 로 읽는 테스트 창구입니다. */
    struct RemoteConfigTestAccess
    {
        static constexpr const utf8* kLastReloadResultField = "_lastReloadResult";
        static constexpr const utf8* kLastSetResultField = "_lastSetResult";
        static constexpr const utf8* kMapEntryField = "_mapEntry";
        static constexpr const utf8* kIsValidKey = "isValidKey";

        static constexpr const utf8* kStoreField = "_store";

        static int32              getPendingJobCount( const RemoteConfig& config ) { return test::ReflectedFieldRead::readReference<ServiceStoreTracker>( config, kStoreField ).getOpenCount(); }
        static ServiceStoreResult getLastReloadResult( const RemoteConfig& self ) { return test::ReflectedFieldRead::readReference<ServiceStoreResult>( self, kLastReloadResultField ); }
        static ServiceStoreResult getLastSetResult( const RemoteConfig& self ) { return test::ReflectedFieldRead::readReference<ServiceStoreResult>( self, kLastSetResultField ); }
        static int32              getValueCount( const RemoteConfig& self ) { return static_cast<int32>( test::ReflectedFieldRead::readReference<map<string, RemoteConfig::Entry>>( self, kMapEntryField ).size() ); }
        static bool               isValidKey( string_view key ) { return test::ReflectedMethod<bool( string_view )>::callStatic<RemoteConfig>( kIsValidKey, key ); }
    };

    ServiceAuditEntry makeAudit( int64 timeMs )
    {
        ServiceAuditEntry audit;
        audit._action  = "config.set";
        audit._subject = "config";
        audit._time    = UnixMilliseconds{ timeMs };
        return audit;
    }

    RemoteConfigValue makeInteger( int64 value, bool bClientVisible )
    {
        RemoteConfigValue configValue;
        configValue._type           = RemoteConfigValueType::Integer;
        configValue._integer        = value;
        configValue._bClientVisible = bClientVisible ? SW_TRUE : SW_FALSE;
        return configValue;
    }

    RemoteConfigValue makeFlag( int32 rolloutBasisPoints )
    {
        RemoteConfigValue configValue;
        configValue._type               = RemoteConfigValueType::Flag;
        configValue._integer            = 1;
        configValue._rolloutBasisPoints = rolloutBasisPoints;
        configValue._bClientVisible     = SW_TRUE;
        return configValue;
    }

    int32 countEnabled( const RemoteConfig& config, string_view flag )
    {
        int32 enabledCount = 0;
        for ( uint64 accountID = 1; accountID <= 1000; ++accountID )
        {
            if ( config.isFeatureEnabled( flag, accountID ) )
                ++enabledCount;
        }
        return enabledCount;
    }
} // namespace

SW_TEST_CASE( RemoteConfigTest, ReloadReadsValuesAndTheSnapshotHash )
{
    MemoryServiceDatabase database;
    MemoryServiceStore    front{ &database };
    RemoteConfig          writer;
    const uint64          emptyHash = writer.getSnapshotHash();
    writer.submitSet( front, test::ServiceOperatorTestUtil::makeAllowed(),"account.minimum_build.windows", makeInteger( 42, true ), makeAudit( 1 ) );
    RemoteConfigValue text;
    text._type = RemoteConfigValueType::Text;
    text._text = "maintenance at 10:00";
    writer.submitSet( front, test::ServiceOperatorTestUtil::makeAllowed(),"notice.banner", text, makeAudit( 2 ) );
    (void)front.pollCompletions();
    SW_EXPECT_TRUE( RemoteConfigTestAccess::getLastSetResult( writer ) == ServiceStoreResult::Ok );
    SW_EXPECT_NOT_EQUAL( emptyHash, writer.getSnapshotHash() );
    SW_EXPECT_EQUAL( 2, database.countRecords( ServiceAuditLog::getTable() ) );

    RemoteConfig reader; // 다른 서버 — 다시 읽어야 안다
    reader.requestReload( front );
    SW_EXPECT_EQUAL( 1, RemoteConfigTestAccess::getPendingJobCount( reader ) );
    (void)front.pollCompletions();
    SW_EXPECT_EQUAL( 0, RemoteConfigTestAccess::getPendingJobCount( reader ) );
    int64 minimumBuild = 0;
    SW_EXPECT_TRUE( reader.tryGetInteger( "account.minimum_build.windows", minimumBuild ) );
    SW_EXPECT_EQUAL( int64( 42 ), minimumBuild );
    string banner;
    SW_EXPECT_TRUE( reader.tryGetText( "notice.banner", banner ) );
    SW_EXPECT_EQUAL( banner, string( "maintenance at 10:00" ) );
    SW_EXPECT_FALSE( reader.tryGetInteger( "notice.banner", minimumBuild ) ); // 종류가 다르면 없는 것
    SW_EXPECT_EQUAL( writer.getSnapshotHash(), reader.getSnapshotHash() );
    front.shutdown();
}

SW_TEST_CASE( RemoteConfigTest, RolloutIsDeterministicPerAccount )
{
    MemoryServiceDatabase database;
    MemoryServiceStore    front{ &database };
    RemoteConfig          config;
    config.submitSet( front, test::ServiceOperatorTestUtil::makeAllowed(),"feature.none", makeFlag( 0 ), makeAudit( 1 ) );
    config.submitSet( front, test::ServiceOperatorTestUtil::makeAllowed(),"feature.all", makeFlag( 10000 ), makeAudit( 2 ) );
    config.submitSet( front, test::ServiceOperatorTestUtil::makeAllowed(),"feature.half", makeFlag( 5000 ), makeAudit( 3 ) );
    (void)front.pollCompletions();
    SW_EXPECT_EQUAL( 0, countEnabled( config, "feature.none" ) );
    SW_EXPECT_EQUAL( 1000, countEnabled( config, "feature.all" ) );
    const int32 halfCount = countEnabled( config, "feature.half" );
    SW_EXPECT_TRUE( 450 <= halfCount && halfCount <= 550 );
    for ( uint64 accountID = 1; accountID <= 50; ++accountID )
    {
        SW_EXPECT_EQUAL( config.isFeatureEnabled( "feature.half", accountID ), RemoteConfig::computeRolloutBucket( "feature.half", accountID ) < 5000 );
    }
    SW_EXPECT_TRUE( config.isFeatureEnabled( "feature.missing", 7, true ) ); // 없는 플래그는 기본값
    SW_EXPECT_FALSE( config.isFeatureEnabled( "feature.missing", 7, false ) );
    front.shutdown();
}

SW_TEST_CASE( RemoteConfigTest, ExperimentValuesFollowTheVariantRules )
{
    vector<RemoteConfig::Variant> listVariant;
    SW_EXPECT_TRUE( RemoteConfig::parseVariants( "control:5000;cheap_gems:5000", listVariant ) );
    SW_EXPECT_EQUAL( listVariant.size(), size_t( 2 ) );
    SW_EXPECT_FALSE( RemoteConfig::parseVariants( "control:5000;b:4000", listVariant ) ); // 합이 10000 이 아니다
    SW_EXPECT_FALSE( RemoteConfig::parseVariants( "control:5000;control:5000", listVariant ) );
    SW_EXPECT_FALSE( RemoteConfig::parseVariants( "Control:10000", listVariant ) );
    SW_EXPECT_FALSE( RemoteConfig::parseVariants( "a:0;b:10000", listVariant ) );
    SW_EXPECT_FALSE( RemoteConfig::parseVariants( "", listVariant ) );
    SW_EXPECT_FALSE( RemoteConfig::parseVariants( "a:x;b:10000", listVariant ) ); // 비중이 수가 아니다

    MemoryServiceDatabase database;
    MemoryServiceStore    front{ &database };
    RemoteConfig          server;
    RemoteConfigValue     experiment;
    experiment._type           = RemoteConfigValueType::Experiment;
    experiment._text           = "control:5000;cheap_gems:5000";
    experiment._bClientVisible = SW_TRUE;
    server.submitSet( front, test::ServiceOperatorTestUtil::makeAllowed(),"exp.gem_price", experiment, makeAudit( 1 ) );
    RemoteConfigValue broken = experiment;
    broken._text             = "control:9999";
    SW_EXPECT_LOG( "RemoteConfig.ChangeRejected" ); // 틀린 실험 값은 쓰기 전에 거절된다
    server.submitSet( front, test::ServiceOperatorTestUtil::makeAllowed(),"exp.broken", broken, makeAudit( 2 ) );
    (void)front.pollCompletions();
    SW_EXPECT_EQUAL( 1, RemoteConfigTestAccess::getValueCount( server ) ); // 맞는 실험만 들어갔다
    SW_EXPECT_EQUAL( 1, database.countRecords( RemoteConfig::getTable() ) );
    front.shutdown();
}

/** @brief [RemoteConfigTest] 해시는 클라이언트에 보이는 키만 본다. 숨은 키를 바꿔도 그대로이고, 보이는 키의 값이 바뀌면 바뀐다 */
SW_TEST_CASE( RemoteConfigTest, SnapshotHashCoversOnlyVisibleKeys )
{
    MemoryServiceDatabase database;
    MemoryServiceStore    front{ &database };
    RemoteConfig          server;
    server.submitSet( front, test::ServiceOperatorTestUtil::makeAllowed(),"client.max_party", makeInteger( 4, true ), makeAudit( 1 ) );
    (void)front.pollCompletions();
    const uint64 visibleHash = server.getSnapshotHash();
    server.submitSet( front, test::ServiceOperatorTestUtil::makeAllowed(),"server.secret_rate", makeInteger( 99, false ), makeAudit( 2 ) );
    (void)front.pollCompletions();
    SW_REQUIRE_EQUAL( 2, RemoteConfigTestAccess::getValueCount( server ) );
    SW_EXPECT_EQUAL( visibleHash, server.getSnapshotHash() );
    server.submitSet( front, test::ServiceOperatorTestUtil::makeAllowed(),"client.max_party", makeInteger( 5, true ), makeAudit( 3 ) );
    (void)front.pollCompletions();
    SW_EXPECT_NOT_EQUAL( visibleHash, server.getSnapshotHash() );
    front.shutdown();
}

SW_TEST_CASE( RemoteConfigTest, StaleSetConflictsAndOnlyTheWinnerIsWritten )
{
    MemoryServiceDatabase database;
    MemoryServiceStore    frontA{ &database };
    MemoryServiceStore    frontB{ &database };
    RemoteConfig          configA;
    RemoteConfig          configB;
    configA.requestReload( frontA );
    configB.requestReload( frontB );
    (void)frontA.pollCompletions();
    (void)frontB.pollCompletions();

    configA.submitSet( frontA, test::ServiceOperatorTestUtil::makeAllowed(),"feature.trade_enabled", makeFlag( 10000 ), makeAudit( 1 ) );
    (void)frontA.pollCompletions();
    SW_EXPECT_TRUE( RemoteConfigTestAccess::getLastSetResult( configA ) == ServiceStoreResult::Ok );
    configB.submitSet( frontB, test::ServiceOperatorTestUtil::makeAllowed(),"feature.trade_enabled", makeFlag( 0 ), makeAudit( 2 ) ); // B 는 그새 바뀐 것을 모른다
    (void)frontB.pollCompletions();
    SW_EXPECT_TRUE( RemoteConfigTestAccess::getLastSetResult( configB ) == ServiceStoreResult::Conflict );
    SW_EXPECT_EQUAL( 1, database.countRecords( ServiceAuditLog::getTable() ) ); // 진 쪽은 감사 줄도 없다

    configB.requestReload( frontB ); // 다시 읽으면(서버는 주기로 다시 읽는다) 이긴 값이 보이고, 다시 바꿀 수 있다
    (void)frontB.pollCompletions();
    SW_EXPECT_TRUE( configB.isFeatureEnabled( "feature.trade_enabled", 7 ) );
    configB.submitSet( frontB, test::ServiceOperatorTestUtil::makeAllowed(),"feature.trade_enabled", makeFlag( 0 ), makeAudit( 3 ) );
    (void)frontB.pollCompletions();
    SW_EXPECT_TRUE( RemoteConfigTestAccess::getLastSetResult( configB ) == ServiceStoreResult::Ok );
    SW_EXPECT_FALSE( configB.isFeatureEnabled( "feature.trade_enabled", 7 ) );
    frontA.shutdown();
    frontB.shutdown();
}

/** @brief [RemoteConfigTest] 권한 가드가 허락하지 않거나 가드가 없으면 값이 바뀌지 않고 거절 감사 줄만 남는다. 행위자는 부르는 쪽 글이 아니라 운영자 id 다 */
SW_TEST_CASE( RemoteConfigTest, SetWithoutPermissionIsDeniedAndAudited )
{
    constexpr uint64      kStranger = 8;
    MemoryServiceDatabase database;
    MemoryServiceStore    front{ &database };
    RemoteConfig          config;
    SW_EXPECT_LOG( "RemoteConfig.ChangeForbidden" );
    SW_EXPECT_LOG( "RemoteConfig.WriteWithoutGuard" );

    ServiceAuditEntry audit = makeAudit( 1 );
    audit._instigator       = "gm.0000000000000001"; // 남의 이름
    config.submitSet( front, test::ServiceOperatorTestUtil::makeDenied( kStranger ), "feature.trade_enabled", makeFlag( 0 ), audit );
    config.submitSet( front, ServiceOperator{ kStranger, nullptr }, "feature.trade_enabled", makeFlag( 0 ), makeAudit( 2 ) );
    (void)front.pollCompletions();
    SW_EXPECT_TRUE( RemoteConfigTestAccess::getLastSetResult( config ) == ServiceStoreResult::NotFound );
    SW_EXPECT_EQUAL( 0, RemoteConfigTestAccess::getValueCount( config ) );
    SW_EXPECT_EQUAL( 0, database.countRecords( RemoteConfig::getTable() ) );

    vector<ServiceAuditEntry> listEntry;
    string                    nextCursor;
    SW_EXPECT_TRUE( ServiceAuditLog::listEntries( database, "config/", "", 16, listEntry, nextCursor ) == ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 2 ), listEntry.size() );
    for ( const ServiceAuditEntry& entry : listEntry )
    {
        SW_EXPECT_EQUAL( string( "config.set.denied" ), entry._action );
        SW_EXPECT_EQUAL( ServiceAuditLog::makeOperatorInstigator( kStranger ), entry._instigator );
    }
    front.shutdown();
}

/** @brief [RemoteConfigTest] 앞 다시 읽기의 완료가 오기 전에는 다시 읽기를 맡기지 않는다. 느린 저장소에 표 전체 읽기가 쌓이거나 옛 읽기가 늦게 끝나 새 표를 덮지 않는다 */
SW_TEST_CASE( RemoteConfigTest, ReloadIsNotQueuedWhileOneIsInFlight )
{
    // 틀리면: 막지 않으면 둘째 요청도 일이 되어 남은 일 수 단언이 2 로 진다. 완료에서 표지를 풀지 않으면 마지막 요청이 맡겨지지 않아 남은 일 수 단언이 0 으로 진다.
    MemoryServiceDatabase database;
    MemoryServiceStore    front{ &database };
    RemoteConfig          config;
    config.requestReload( front );
    config.requestReload( front );
    SW_EXPECT_EQUAL( 1, RemoteConfigTestAccess::getPendingJobCount( config ) );
    (void)front.pollCompletions();
    SW_EXPECT_EQUAL( 0, RemoteConfigTestAccess::getPendingJobCount( config ) );
    config.requestReload( front ); // 끝난 뒤에는 다시 맡긴다
    SW_EXPECT_EQUAL( 1, RemoteConfigTestAccess::getPendingJobCount( config ) );
    (void)front.pollCompletions();
    SW_EXPECT_TRUE( RemoteConfigTestAccess::getLastReloadResult( config ) == ServiceStoreResult::Ok );
    front.shutdown();
}

/** @brief [RemoteConfigTest] 키는 `[0-9a-z_.]` 1 자 이상이다. 틀린 키 · 범위 밖 출시 비율 · 상한을 넘는 글은 쓰기 전에 거절되고 아무것도 바뀌지 않는다 */
SW_TEST_CASE( RemoteConfigTest, InvalidKeysAndValuesAreRejectedBeforeTheWrite )
{
    SW_EXPECT_TRUE( RemoteConfigTestAccess::isValidKey( "feature.trade_enabled" ) );
    SW_EXPECT_TRUE( RemoteConfigTestAccess::isValidKey( "a" ) );
    SW_EXPECT_FALSE( RemoteConfigTestAccess::isValidKey( "" ) );
    SW_EXPECT_FALSE( RemoteConfigTestAccess::isValidKey( "Feature.Trade" ) );
    SW_EXPECT_FALSE( RemoteConfigTestAccess::isValidKey( "feature trade" ) );
    SW_EXPECT_FALSE( RemoteConfigTestAccess::isValidKey( "feature-trade" ) );

    MemoryServiceDatabase database;
    MemoryServiceStore    front{ &database };
    RemoteConfig          config;
    RemoteConfigValue     tooLong;
    tooLong._type = RemoteConfigValueType::Text;
    tooLong._text.assign( static_cast<size_t>( RemoteConfigValue::kMaxTextSize ) + 1, 'x' );
    SW_EXPECT_LOG( "RemoteConfig.ChangeRejected" );
    config.submitSet( front, test::ServiceOperatorTestUtil::makeAllowed(),"Bad.Key", makeInteger( 1, true ), makeAudit( 1 ) );
    config.submitSet( front, test::ServiceOperatorTestUtil::makeAllowed(),"feature.over", makeFlag( RemoteConfigValue::kFullRolloutPoints + 1 ), makeAudit( 2 ) );
    config.submitSet( front, test::ServiceOperatorTestUtil::makeAllowed(),"notice.long", tooLong, makeAudit( 3 ) );
    RemoteConfigValue notANumber;
    notANumber._type = RemoteConfigValueType::Real;
    notANumber._real = std::numeric_limits<float64>::quiet_NaN();
    config.submitSet( front, test::ServiceOperatorTestUtil::makeAllowed(),"rate.nan", notANumber, makeAudit( 4 ) );
    (void)front.pollCompletions();
    SW_EXPECT_EQUAL( 0, RemoteConfigTestAccess::getValueCount( config ) );
    SW_EXPECT_EQUAL( 0, database.countRecords( RemoteConfig::getTable() ) );
    SW_EXPECT_EQUAL( 0, database.countRecords( ServiceAuditLog::getTable() ) );
    front.shutdown();
}

SW_TEST_FILE_END()
