// ServiceReportStoreTest — 신고 레코드: 코드 · 신고 규칙의 경계, 키 순서와 닫힌 신고의 처리 시각 읽기 · 처리한 때부터 세는 보존 쓸기, 열기 → 처리(열린 키를 지우고 닫힌 키로 옮김)와
// 두 GM 의 동시 처리, 잘못된 처리 요청 · 깨진 레코드 거절(건너뛰지 않는다)(nogpu). 채팅 신고 길은 ChatLogic 테스트가 본다.
#include "pch.h"

#include "Game/Framework/Runtime/Online/Report/Server/ServiceReportStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Report/Server/ServiceReportStoreTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestServiceReportStore )

using namespace sw;

namespace
{
    struct ServiceReportStoreTestUtil
    {
        static constexpr AccountID        kReporter = 0x11;
        static constexpr AccountID        kTarget   = 0x22;
        static constexpr AccountID        kGM       = 0x33;
        static constexpr UnixMilliseconds kNow{ 1700000000000ll };

        static ServiceReport makeReport( UnixMilliseconds created )
        {
            ServiceReport report;
            report._category        = "chat";
            report._reason          = "abuse.spam";
            report._context         = "ch.1";
            report._reporterID      = kReporter;
            report._targetID        = kTarget;
            report._created         = created;
            ServiceReportLine& line = report._listLine.emplace_back();
            line._senderName        = "target";
            line._text              = "buy gold";
            line._senderID          = kTarget;
            line._sent              = created - Duration::fromMilliseconds( 10 );
            return report;
        }

        /** @brief 열린 신고 하나를 커밋하고 그 키를 돌려줍니다. */
        static string open( MemoryServiceDatabase& database, UnixMilliseconds created, uint64 uniqueID )
        {
            ServiceReport      report = makeReport( created );
            ServiceTransaction transaction;
            SW_EXPECT_TRUE( ServiceReportStore::stageOpen( transaction, report, uniqueID ) );
            SW_EXPECT_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );
            return report._reportKey;
        }
    };
    using Util = ServiceReportStoreTestUtil;
} // namespace

/** @brief [ServiceReportStoreTest] 코드는 `[0-9a-z_.]` 1..상한, 신고는 줄 1..상한 · 문맥 상한 · 신고자 · 음수 아닌 시각을 요구한다 */
SW_TEST_CASE( ServiceReportStoreTest, CodeAndReportLimitsAreInclusive )
{
    // 틀리면: 문자 · 길이 · 줄 수 · 문맥 · 신고자 · 시각 검사 중 하나를 빼면 해당 거짓 단언이, 상한을 하나 줄이면 상한 그대로인 참 단언이 진다.
    SW_EXPECT_TRUE( ServiceReportStore::isValidCode( "abuse.spam_2", 16 ) );
    SW_EXPECT_TRUE( ServiceReportStore::isValidCode( string( 16, 'a' ), 16 ) );
    SW_EXPECT_FALSE( ServiceReportStore::isValidCode( string( 17, 'a' ), 16 ) );
    SW_EXPECT_FALSE( ServiceReportStore::isValidCode( "", 16 ) );
    SW_EXPECT_FALSE( ServiceReportStore::isValidCode( "Abuse", 16 ) );
    SW_EXPECT_FALSE( ServiceReportStore::isValidCode( "abuse-spam", 16 ) );

    SW_EXPECT_TRUE( ServiceReportStoreTestAccess::isValidReport( Util::makeReport( Util::kNow ) ) );

    ServiceReport fullLines = Util::makeReport( Util::kNow );
    fullLines._listLine.resize( static_cast<size_t>( ServiceReportConstant::kMaxLineCount ) );
    fullLines._context.assign( static_cast<size_t>( ServiceReportConstant::kMaxContextSize ), 'c' );
    SW_EXPECT_TRUE( ServiceReportStoreTestAccess::isValidReport( fullLines ) );

    ServiceReport tooManyLines = fullLines;
    tooManyLines._listLine.emplace_back();
    SW_EXPECT_FALSE( ServiceReportStoreTestAccess::isValidReport( tooManyLines ) );
    ServiceReport noLines = Util::makeReport( Util::kNow );
    noLines._listLine.clear();
    SW_EXPECT_FALSE( ServiceReportStoreTestAccess::isValidReport( noLines ) );
    ServiceReport longContext = fullLines;
    longContext._context.push_back( 'c' );
    SW_EXPECT_FALSE( ServiceReportStoreTestAccess::isValidReport( longContext ) );
    ServiceReport anonymous = Util::makeReport( Util::kNow );
    anonymous._reporterID   = kInvalidAccountID;
    SW_EXPECT_FALSE( ServiceReportStoreTestAccess::isValidReport( anonymous ) );
    SW_EXPECT_FALSE( ServiceReportStoreTestAccess::isValidReport( Util::makeReport( UnixMilliseconds{ -1 } ) ) );
}

/** @brief [ServiceReportStoreTest] 열린 키는 시각 순으로 정렬되고, 보존 쓸기는 닫힌 신고에서만 처리한 시각을 읽는다(열린 · 깨진 키는 거절) */
SW_TEST_CASE( ServiceReportStoreTest, KeysSortByTimeAndOnlyClosedKeysCarryARetentionTime )
{
    // 틀리면: 시각을 고정폭 16 진으로 쓰지 않으면 순서 단언이, 키의 만든 시각을 읽으면 처리한 시각 단언이, 접두 검사를 빼면 열린 키 단언이, 16 진 검사를 빼면 깨진 키 단언이 진다.
    const string earlierKey = ServiceReportStore::OpenKey{ UnixMilliseconds{ 0x0f }, Util::kReporter, uint64( 1 ) }.str();
    const string laterKey   = ServiceReportStore::OpenKey{ UnixMilliseconds{ 0x100 }, Util::kReporter, uint64( 0 ) }.str();
    SW_EXPECT_TRUE( earlierKey < laterKey );
    SW_EXPECT_EQUAL( string( "open/000000000000000f/0000000000000011.0000000000000001" ), earlierKey );

    MemoryServiceDatabase database;
    const string          openKey = Util::open( database, UnixMilliseconds{ 0x1234 }, 7 );
    ServiceTransaction    transaction;
    ServiceReport         resolved;
    SW_REQUIRE_TRUE( ServiceReportStore::stageResolve( database, openKey, ServiceReportStatus::Dismissed, Util::kGM, "", Util::kNow, transaction, resolved ) ==
                     ServiceStoreResult::Ok );
    SW_REQUIRE_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );

    ServiceRecord    record;
    UnixMilliseconds time{};
    SW_REQUIRE_TRUE( database.readRecord( ServiceReportStoreTestAccess::getTable(), resolved._reportKey, record ) == ServiceStoreResult::Ok );
    record._key = resolved._reportKey; // 읽기는 키를 채우지 않는다(쓸기도 이렇게 채운다)
    SW_REQUIRE_TRUE( ServiceReportStoreTestAccess::readClosedTimeMs( record, time ) );
    SW_EXPECT_EQUAL( Util::kNow.count(), time.count() ); // 만든 시각 0x1234 가 아니다
    record._key = openKey;
    SW_EXPECT_FALSE( ServiceReportStoreTestAccess::readClosedTimeMs( record, time ) );
    record._key = "closed/not-a-time-at-all/0";
    SW_EXPECT_FALSE( ServiceReportStoreTestAccess::readClosedTimeMs( record, time ) );
    record._key = "closed/12";
    SW_EXPECT_FALSE( ServiceReportStoreTestAccess::readClosedTimeMs( record, time ) );
}

/** @brief [ServiceReportStoreTest] 닫힌 신고의 보존 기간은 처리한 때부터 센다. 기간보다 오래 열려 있던 신고도 처리 뒤 기간 동안 남는다 */
SW_TEST_CASE( ServiceReportStoreTest, RetentionCountsFromResolutionNotCreation )
{
    // 틀리면: 색인 줄이나 시각 읽기가 만든 시각을 쓰면 처리 하루 뒤 쓸기가 신고를 지워 첫 지운 수 단언이 진다. 처리 시각도 안 지나면 둘째 단언이 진다.
    constexpr Duration    kDay = Duration::fromSeconds( 86400 );
    MemoryServiceDatabase database;
    const string          openKey    = Util::open( database, Util::kNow, 1 );
    const UnixMilliseconds resolvedAt = Util::kNow + 100 * kDay; // 보존 기간(90 일)보다 오래 열려 있었다
    ServiceTransaction    transaction;
    ServiceReport         resolved;
    SW_REQUIRE_TRUE( ServiceReportStore::stageResolve( database, openKey, ServiceReportStatus::Resolved, Util::kGM, "muted", resolvedAt, transaction, resolved ) ==
                     ServiceStoreResult::Ok );
    SW_REQUIRE_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );

    ServiceTTLRule        rule = ServiceReportStore::makeClosedTTLRule( 90 * kDay );
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, rule, resolvedAt + kDay, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, report._deletedCount );
    SW_EXPECT_EQUAL( 1, database.countRecords( ServiceReportStoreTestAccess::getTable() ) );

    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, rule, resolvedAt + 91 * kDay, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._deletedCount );
    SW_EXPECT_EQUAL( 0, database.countRecords( ServiceReportStoreTestAccess::getTable() ) );
}

/** @brief [ServiceReportStoreTest] 처리 시각 색인 전에 닫힌 신고(만든 시각 색인 줄만 있다)는 백필 판 1 이 처리 시각 줄을 넣어, 처리한 뒤 기간이 지나야 지운다 */
SW_TEST_CASE( ServiceReportStoreTest, LegacyCreationTimeIndexIsBackfilledWithTheResolutionTime )
{
    // 틀리면: 백필 판을 올리지 않으면 쓸기가 옛 줄만 지우고 새 줄이 없어 신고가 끝내 남아 마지막 지운 수 단언이 진다.
    constexpr Duration    kDay = Duration::fromSeconds( 86400 );
    MemoryServiceDatabase database;
    ServiceTTLRule        legacyRule = ServiceReportStore::makeClosedTTLRule( 90 * kDay );
    legacyRule._backfillVersion      = 0;
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, legacyRule, Util::kNow, 100, 100, report ) == ServiceStoreResult::Ok ); // 옛 빌드가 빈 표에서 판 0 을 끝냈다

    // 옛 빌드가 처리한 신고다: 색인 줄이 만든 시각이다
    const string           openKey    = Util::open( database, Util::kNow, 1 );
    const UnixMilliseconds resolvedAt = Util::kNow + 50 * kDay;
    ServiceTransaction     transaction;
    ServiceReport          resolved;
    SW_REQUIRE_TRUE( ServiceReportStore::stageResolve( database, openKey, ServiceReportStatus::Resolved, Util::kGM, "", resolvedAt, transaction, resolved ) ==
                     ServiceStoreResult::Ok );
    SW_REQUIRE_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );
    ServiceTransaction legacyIndex;
    legacyIndex.erase( ServiceReportStoreTestAccess::getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( resolvedAt, resolved._reportKey ), ServiceRecord::kAnyVersion );
    legacyIndex.put( ServiceReportStoreTestAccess::getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( Util::kNow, resolved._reportKey ), ServiceRecord::kAnyVersion );
    SW_REQUIRE_TRUE( database.commit( legacyIndex ) == ServiceStoreResult::Ok );

    ServiceTTLRule rule = ServiceReportStore::makeClosedTTLRule( 90 * kDay );
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, rule, Util::kNow + 91 * kDay, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._backfilledCount );
    SW_EXPECT_EQUAL( 0, report._deletedCount ); // 옛 줄은 기간이 지났지만 처리한 지 41 일이다
    SW_EXPECT_EQUAL( 1, database.countRecords( ServiceReportStoreTestAccess::getTable() ) );

    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( database, rule, resolvedAt + 91 * kDay, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._deletedCount );
    SW_EXPECT_EQUAL( 0, database.countRecords( ServiceReportStoreTestAccess::getTable() ) );
}

/** @brief [ServiceReportStoreTest] 처리는 열린 키를 지우고 닫힌 키에 처리 결과를 쓰며, 같은 판을 읽은 두 번째 GM 의 처리는 Conflict 다 */
SW_TEST_CASE( ServiceReportStoreTest, ResolveMovesTheReportOnceEvenWithTwoGMs )
{
    // 틀리면: 열린 키를 버전 조건 없이 지우면 두 번째 커밋이 Ok 라 Conflict 단언이, 옮기지 않으면 열린 · 닫힌 목록 단언이 진다.
    MemoryServiceDatabase database;
    const string          openKey = Util::open( database, Util::kNow, 1 );

    ServiceTransaction first;
    ServiceTransaction second;
    ServiceReport      firstReport;
    ServiceReport      secondReport;
    SW_REQUIRE_TRUE( ServiceReportStore::stageResolve( database, openKey, ServiceReportStatus::Resolved, Util::kGM, "muted", Util::kNow + Duration::fromMilliseconds( 5 ), first, firstReport ) ==
                     ServiceStoreResult::Ok );
    SW_REQUIRE_TRUE( ServiceReportStore::stageResolve( database, openKey, ServiceReportStatus::Dismissed, Util::kGM + 1, "", Util::kNow + Duration::fromMilliseconds( 6 ), second, secondReport ) ==
                     ServiceStoreResult::Ok );
    SW_REQUIRE_TRUE( database.commit( first ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( database.commit( second ) == ServiceStoreResult::Conflict );

    vector<ServiceReport> listReport;
    string                cursor;
    SW_REQUIRE_TRUE( ServiceReportStore::listReports( database, true, "", 10, listReport, cursor ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listReport.empty() );
    SW_REQUIRE_TRUE( ServiceReportStore::listReports( database, false, "", 10, listReport, cursor ) == ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), listReport.size() );
    SW_EXPECT_TRUE( listReport[0]._status == ServiceReportStatus::Resolved );
    SW_EXPECT_EQUAL( Util::kGM, listReport[0]._resolverID );
    SW_EXPECT_EQUAL( string( "muted" ), listReport[0]._resolutionMemo );
    SW_EXPECT_EQUAL( firstReport._reportKey, listReport[0]._reportKey );
    SW_EXPECT_EQUAL( string( "buy gold" ), listReport[0]._listLine[0]._text );

    ServiceTransaction again; // 이미 닫힌 신고를 다시 처리하면 열린 키가 없다
    ServiceReport      againReport;
    SW_EXPECT_TRUE( ServiceReportStore::stageResolve( database, openKey, ServiceReportStatus::Resolved, Util::kGM, "", Util::kNow, again, againReport ) ==
                    ServiceStoreResult::NotFound );
}

/** @brief [ServiceReportStoreTest] GM 이 보낸 처리 요청은 믿지 않는다: Open 으로 처리 · 열린 키가 아닌 키 · 키 규칙 위반 · 상한을 넘는 메모는 읽기 전에 Invalid 다 */
SW_TEST_CASE( ServiceReportStoreTest, ResolveRejectsBadRequestsBeforeReading )
{
    // 틀리면: 상태 · 접두 · 키 규칙 · 메모 검사 중 하나를 빼면 그 줄이 Ok(쓰기가 붙는다) 또는 NotFound 라 해당 단언과 isEmpty 단언이 진다.
    MemoryServiceDatabase database;
    const string          openKey = Util::open( database, Util::kNow, 1 );
    const string          atLimitMemo( static_cast<size_t>( ServiceReportConstant::kMaxMemoSize ), 'm' );
    const string          oversizedMemo( static_cast<size_t>( ServiceReportConstant::kMaxMemoSize ) + 1, 'm' );
    ServiceTransaction    transaction;
    ServiceReport         report;

    SW_EXPECT_TRUE( ServiceReportStore::stageResolve( database, openKey, ServiceReportStatus::Open, Util::kGM, "", Util::kNow, transaction, report ) ==
                    ServiceStoreResult::Invalid );
    string closedKey{ "closed/" };
    closedKey.append( openKey.substr( 5 ) );
    SW_EXPECT_TRUE( ServiceReportStore::stageResolve( database, closedKey, ServiceReportStatus::Resolved, Util::kGM, "", Util::kNow, transaction,
                                                      report ) == ServiceStoreResult::Invalid );
    SW_EXPECT_TRUE( ServiceReportStore::stageResolve( database, "open/ABC", ServiceReportStatus::Resolved, Util::kGM, "", Util::kNow, transaction, report ) ==
                    ServiceStoreResult::Invalid );
    SW_EXPECT_TRUE( ServiceReportStore::stageResolve( database, openKey, ServiceReportStatus::Resolved, Util::kGM, oversizedMemo, Util::kNow, transaction, report ) ==
                    ServiceStoreResult::Invalid );
    SW_EXPECT_TRUE( transaction.isEmpty() );

    SW_EXPECT_TRUE( ServiceReportStore::stageResolve( database, openKey, ServiceReportStatus::Resolved, Util::kGM, atLimitMemo, Util::kNow, transaction, report ) ==
                    ServiceStoreResult::Ok );
}

/** @brief [ServiceReportStoreTest] 규칙 밖 신고는 트랜잭션에 아무것도 넣지 않는다 */
SW_TEST_CASE( ServiceReportStoreTest, InvalidReportIsNotStaged )
{
    // 틀리면: stageOpen 이 검사 없이 쓰면 false 단언과 isEmpty 단언이 진다.
    ServiceReport report = Util::makeReport( Util::kNow );
    report._reason       = "Spam";
    ServiceTransaction transaction;
    SW_EXPECT_FALSE( ServiceReportStore::stageOpen( transaction, report, 1 ) );
    SW_EXPECT_TRUE( transaction.isEmpty() );
}

/** @brief [ServiceReportStoreTest] 깨진 신고 레코드는 목록에서 건너뛰지 않고 Invalid 이며, 처리도 Invalid 다 */
SW_TEST_CASE( ServiceReportStoreTest, CorruptRecordIsInvalidNotSkipped )
{
    // 틀리면: 목록이 깨진 레코드를 건너뛰거나 처리가 빈 신고로 옮기면 해당 Invalid 단언이 진다.
    SW_EXPECT_LOG( "ServiceRecordUtil.DurableRecordVersionBytes" );
    MemoryServiceDatabase database;
    Util::open( database, Util::kNow, 1 );
    const string       brokenKey = ServiceReportStore::OpenKey{ Util::kNow + Duration::fromMilliseconds( 1 ), Util::kReporter, uint64( 2 ) }.str();
    ServiceTransaction seed;
    ServiceStoreTestAccess::putBytes( seed, ServiceReportStoreTestAccess::getTable(), brokenKey, vector<uint8>{ 0, 0, 0, 0 } ); // 버전 머리만 있고 몸이 없다
    SW_REQUIRE_TRUE( database.commit( seed ) == ServiceStoreResult::Ok );

    vector<ServiceReport> listReport;
    string                cursor;
    SW_EXPECT_TRUE( ServiceReportStore::listReports( database, true, "", 10, listReport, cursor ) == ServiceStoreResult::Invalid );

    ServiceTransaction transaction;
    ServiceReport      report;
    SW_EXPECT_TRUE( ServiceReportStore::stageResolve( database, brokenKey, ServiceReportStatus::Resolved, Util::kGM, "", Util::kNow, transaction, report ) ==
                    ServiceStoreResult::Invalid );
    SW_EXPECT_TRUE( transaction.isEmpty() );
}

SW_TEST_FILE_END()
