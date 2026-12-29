#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/LedgerAuditReport.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/OpenLedgerPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/Server/LedgerTestUtil.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestLedgerStore )

// LedgerTest — 복식 원장의 돈 이동: 발행 · 계정 사이 이동, 잔액 부족 · 상한, 분개 키 멱등, 저장소 실패(커밋 거절 · 응답 유실)에서도 정확히 한 번.
// 매 케이스 끝에 감사(자산마다 보유 = 발행 - 소각)를 본다. 저장소는 메모리 구현이다(nogpu).

namespace
{
    constexpr uint64      kAlice = 101;
    constexpr uint64      kBob   = 202;
    constexpr const utf8* kGold  = "gold";

    /** @brief @p request(기본은 상한 없는 테스트 정책)에 금 다리 하나를 채웁니다. */
    sw::LedgerTransferRequest makeMove( const sw::LedgerHolder& from, const sw::LedgerHolder& to, int64 amount, sw::string_view journalKey,
                                        sw::LedgerTransferRequest request = sw::LedgerTransferRequest{ sw::test::OpenLedgerPolicy::get() } )
    {
        request.addPosting( from, to, sw::LedgerAssetID::parseOrEmpty( kGold ), amount );
        request._journalKey = sw::string( journalKey );
        request._reason     = "test.move";
        request._time       = sw::UnixMilliseconds{ 1700000000000ll };
        return request;
    }

    int64 readGold( sw::MemoryServiceDatabase& database, uint64 accountID )
    {
        return sw::test::LedgerTestUtil::readAccountBalance( database, accountID, kGold );
    }

    void expectAuditBalanced( sw::MemoryServiceDatabase& database )
    {
        sw::LedgerAuditReport report;
        SW_EXPECT_TRUE( sw::LedgerAuditReport::computeReport( database, report ) == sw::ServiceStoreResult::Ok );
        SW_EXPECT_TRUE( report.isBalanced() );
        SW_EXPECT_EQUAL( 0, report._unreadableRecordCount );
    }

    sw::LedgerResult move( sw::MemoryServiceDatabase& database, const sw::LedgerTransferRequest& request, sw::LedgerTransferResult& outResult )
    {
        return sw::LedgerStore::executeTransfer( database, request, outResult );
    }

    /** @brief 금 상한 50 인 정책입니다. */
    class GoldCapPolicy final : public sw::ILedgerPolicy
    {
    public:
        int64 getBalanceCap( sw::string_view assetID ) const override { return assetID == kGold ? 50 : sw::LedgerConstant::kMaxBalance; }
        bool  isTransferable( sw::string_view /*assetID*/ ) const override { return true; }
    };
} // namespace

/**
 * @brief [LedgerTest] 발행 → 계정, 계정 → 계정 이동이 잔액에 맞게 남고, 모자라면 아무것도 바꾸지 않는다
 */
SW_TEST_CASE( LedgerTest, MovesAndRefusesOverdraft )
{
    sw::MemoryServiceDatabase database;
    sw::LedgerTransferResult  result;
    SW_REQUIRE_TRUE( move( database, makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kAlice ), 100, "test/grant.1" ), result ) == sw::LedgerResult::Ok );
    SW_REQUIRE_TRUE( move( database, makeMove( sw::LedgerHolder::makeAccount( kAlice ), sw::LedgerHolder::makeAccount( kBob ), 30, "test/pay.1" ), result ) ==
                     sw::LedgerResult::Ok );
    SW_EXPECT_EQUAL( int64( 70 ), readGold( database, kAlice ) );
    SW_EXPECT_EQUAL( int64( 30 ), readGold( database, kBob ) );

    const uint64 commitsBefore = sw::MemoryServiceDatabaseTestAccess::getCommitCount( database );
    SW_EXPECT_TRUE( move( database, makeMove( sw::LedgerHolder::makeAccount( kBob ), sw::LedgerHolder::makeAccount( kAlice ), 31, "test/pay.2" ), result ) ==
                    sw::LedgerResult::InsufficientFunds );
    SW_EXPECT_TRUE( result._failedPostingIndex == 0 );
    SW_EXPECT_EQUAL( commitsBefore, sw::MemoryServiceDatabaseTestAccess::getCommitCount( database ) );
    SW_EXPECT_EQUAL( int64( 30 ), readGold( database, kBob ) );
    expectAuditBalanced( database );
}

/**
 * @brief [LedgerTest] 같은 분개 키를 다시 보내면 한 번만 적용되고(재생), 같은 키에 다른 내용이면 거절한다
 */
SW_TEST_CASE( LedgerTest, JournalKeyIsIdempotent )
{
    sw::MemoryServiceDatabase       database;
    sw::LedgerTransferResult        result;
    const sw::LedgerTransferRequest grant = makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kAlice ), 40, "test/grant.once" );
    SW_REQUIRE_TRUE( move( database, grant, result ) == sw::LedgerResult::Ok );
    SW_EXPECT_FALSE( result._bReplayed );
    SW_REQUIRE_TRUE( move( database, grant, result ) == sw::LedgerResult::Ok );
    SW_EXPECT_TRUE( result._bReplayed );
    SW_EXPECT_EQUAL( int64( 40 ), readGold( database, kAlice ) );

    const sw::LedgerTransferRequest different = makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kAlice ), 41, "test/grant.once" );
    SW_EXPECT_TRUE( move( database, different, result ) == sw::LedgerResult::JournalKeyReused );
    SW_EXPECT_EQUAL( int64( 40 ), readGold( database, kAlice ) );
    expectAuditBalanced( database );
}

/**
 * @brief [LedgerTest] 저장소가 커밋을 거절하면 적용되지 않고(Unavailable), 응답만 잃으면 분개로 적용을 알아챈다 — 같은 키로 다시 해도 돈은 한 번만 움직인다
 */
SW_TEST_CASE( LedgerTest, ExactlyOnceUnderStoreFaults )
{
    sw::MemoryServiceDatabase database;
    sw::LedgerTransferResult  result;

    const sw::LedgerTransferRequest rejected = makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kAlice ), 10, "test/grant.rejected" );
    sw::MemoryServiceDatabaseTestAccess::armFault( database, sw::ServiceStoreFault::RejectCommit );
    SW_EXPECT_TRUE( move( database, rejected, result ) == sw::LedgerResult::Unavailable );
    SW_EXPECT_EQUAL( int64( 0 ), readGold( database, kAlice ) );
    SW_REQUIRE_TRUE( move( database, rejected, result ) == sw::LedgerResult::Ok ); // 같은 키로 다시
    SW_EXPECT_EQUAL( int64( 10 ), readGold( database, kAlice ) );

    const sw::LedgerTransferRequest lost = makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kAlice ), 5, "test/grant.lostreply" );
    sw::MemoryServiceDatabaseTestAccess::armFault( database, sw::ServiceStoreFault::LoseCommitReply );
    SW_EXPECT_TRUE( move( database, lost, result ) == sw::LedgerResult::Ok ); // 적용됐다 — 분개가 있다
    SW_EXPECT_TRUE( result._bReplayed );
    SW_REQUIRE_TRUE( move( database, lost, result ) == sw::LedgerResult::Ok );
    SW_EXPECT_EQUAL( int64( 15 ), readGold( database, kAlice ) );
    expectAuditBalanced( database );
}

/**
 * @brief [LedgerTest] 계정 잔액 상한을 넘는 이동은 거절하고, 잘못된 이동(같은 보유자끼리 · 0 이하 금액)은 Invalid 다
 */
SW_TEST_CASE( LedgerTest, CapAndInvalidRequests )
{
    sw::MemoryServiceDatabase       database;
    sw::LedgerTransferResult        result;
    const GoldCapPolicy             policy;
    const sw::LedgerTransferRequest overCap =
        makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kAlice ), 51, "test/grant.cap", sw::LedgerTransferRequest{ policy } );
    SW_EXPECT_TRUE( move( database, overCap, result ) == sw::LedgerResult::CapExceeded );
    SW_EXPECT_EQUAL( int64( 0 ), readGold( database, kAlice ) );

    // 정책 없이 만든 요청(맡김 · 소각용)은 계정에 넣지 못한다. 상한을 볼 수 없기 때문이다
    const sw::LedgerTransferRequest noPolicy =
        makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kAlice ), 51, "test/grant.nopolicy", sw::LedgerTransferRequest::makeWithoutPolicy() );
    SW_EXPECT_TRUE( move( database, noPolicy, result ) == sw::LedgerResult::Invalid );
    SW_EXPECT_TRUE( result._failedPostingIndex == 0 );
    SW_EXPECT_EQUAL( int64( 0 ), readGold( database, kAlice ) );

    SW_EXPECT_TRUE( move( database, makeMove( sw::LedgerHolder::makeAccount( kAlice ), sw::LedgerHolder::makeAccount( kAlice ), 1, "test/self" ), result ) ==
                    sw::LedgerResult::Invalid );
    SW_EXPECT_TRUE( move( database, makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kAlice ), 0, "test/zero" ), result ) ==
                    sw::LedgerResult::Invalid );
    SW_EXPECT_TRUE( move( database, makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kAlice ), -5, "test/negative" ), result ) ==
                    sw::LedgerResult::Invalid );
    expectAuditBalanced( database );
}

/**
 * @brief [LedgerTest] 보존 쓸기가 분개를 지워도 감사 균형이 맞는다 — 지운 분개의 발행 · 소각 합이 자산별 이월로 남고, 다음 쓸기는 이월에 더한다(감사 P0-7)
 */
SW_TEST_CASE( LedgerTest, AuditStaysBalancedAfterJournalSweep )
{
    constexpr sw::Duration    kRetention = sw::Duration::fromMilliseconds( 1000 );
    sw::MemoryServiceDatabase database;
    sw::LedgerTransferResult  result;
    sw::LedgerTransferRequest grant = makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kAlice ), 100, "test/grant.old" );
    SW_REQUIRE_TRUE( move( database, grant, result ) == sw::LedgerResult::Ok );
    SW_REQUIRE_TRUE( move( database, makeMove( sw::LedgerHolder::makeAccount( kAlice ), sw::LedgerHolder::makeSink(), 30, "test/burn.old" ), result ) ==
                     sw::LedgerResult::Ok );

    sw::ServiceTTLRule        rule = sw::LedgerStore::makeJournalTTLRule( kRetention );
    sw::ServiceTTLRule::SweepReport sweepReport;
    SW_REQUIRE_TRUE( sw::ServiceTTLRule::sweep( database, rule, grant._time + kRetention, 100, 100, sweepReport ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 2, sweepReport._deletedCount );
    sw::vector<sw::ServiceRecord> listJournal;
    SW_REQUIRE_TRUE( sw::ServiceStoreTestAccess::listRecords( database, sw::LedgerStore::getJournalTable(),{ "", "", 100 }, listJournal ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listJournal.empty() );
    SW_EXPECT_EQUAL( 0, database.countRecords( sw::LedgerStore::getHistoryTable() ) ); // 내역은 분개의 색인이라 같은 트랜잭션에서 지웠다

    sw::LedgerAuditReport report;
    SW_REQUIRE_TRUE( sw::LedgerAuditReport::computeReport( database, report ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( report.isBalanced() );
    const sw::LedgerAuditReport::AssetAudit* pGold = report.findAsset( sw::LedgerAssetID::parseOrEmpty( kGold ) );
    SW_REQUIRE_TRUE( pGold != nullptr );
    SW_EXPECT_EQUAL( int64( 100 ), pGold->_issued );
    SW_EXPECT_EQUAL( int64( 30 ), pGold->_burned );
    SW_EXPECT_EQUAL( int64( 70 ), pGold->_held );

    // 남은 분개 + 이월이 함께 맞고, 다음 쓸기는 이월에 더한다
    sw::LedgerTransferRequest later = makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kBob ), 5, "test/grant.later" );
    later._time                     = grant._time + kRetention * 2;
    SW_REQUIRE_TRUE( move( database, later, result ) == sw::LedgerResult::Ok );
    expectAuditBalanced( database );
    SW_REQUIRE_TRUE( sw::ServiceTTLRule::sweep( database, rule, later._time + kRetention, 100, 100, sweepReport ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, sweepReport._deletedCount );
    SW_REQUIRE_TRUE( sw::LedgerAuditReport::computeReport( database, report ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( report.isBalanced() );
    SW_EXPECT_EQUAL( 0, report._journalCount );
    pGold = report.findAsset( sw::LedgerAssetID::parseOrEmpty( kGold ) );
    SW_REQUIRE_TRUE( pGold != nullptr );
    SW_EXPECT_EQUAL( int64( 105 ), pGold->_issued );
}

/**
 * @brief [LedgerTest] 감사는 잔액 키의 보유자 종류로 센다 — 모르는 접두의 잔액 레코드는 음수 맡김이 아니라 읽지 못한 레코드이고 균형이 깨진다
 * @details 변이: 계정 접두만 보고 나머지를 맡김으로 세면 `_negativeEscrowCount` 가 1 이 되고 `_unreadableRecordCount` 단언이 진다.
 */
SW_TEST_CASE( LedgerTest, AuditRefusesBalanceOfUnknownHolderType )
{
    sw::MemoryServiceDatabase database;
    sw::LedgerTransferResult  result;
    SW_REQUIRE_TRUE( move( database, makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kAlice ), 10, "test/grant.audit" ), result ) == sw::LedgerResult::Ok );
    expectAuditBalanced( database );

    sw::LedgerBalanceRecord stray;
    stray._amount = -3;
    sw::ServiceTransaction write;
    write.put( sw::LedgerStore::getBalanceTable(), "debt.0000000000000065/gold", stray, sw::ServiceRecord::kAbsentVersion );
    SW_REQUIRE_TRUE( database.commit( write ) == sw::ServiceStoreResult::Ok );

    sw::LedgerAuditReport report;
    SW_REQUIRE_TRUE( sw::LedgerAuditReport::computeReport( database, report ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._unreadableRecordCount );
    SW_EXPECT_EQUAL( 0, report._negativeEscrowCount );
    SW_EXPECT_EQUAL( 0, report._debtBalanceCount );
    SW_EXPECT_FALSE( report.isBalanced() );
    const sw::LedgerAuditReport::AssetAudit* pGold = report.findAsset( sw::LedgerAssetID::parseOrEmpty( kGold ) );
    SW_REQUIRE_TRUE( pGold != nullptr );
    SW_EXPECT_EQUAL( int64( 10 ), pGold->_held ); // 읽지 못한 레코드는 보유에 더하지 않는다
}

/**
 * @brief [LedgerTest] 바깥에서 온 맡김 토큰(우편 멱등 키)이 다른 보유자의 토큰을 앞에 담아도 잔액 키 · 열거 접두가 겹치지 않고, 저장된 잔액 키는 같은 보유자로 읽힌다
 * @details 변이: 보유자 키에 원장 키 구분 글자 '/' 를 다시 쓰거나 접두를 손으로 붙여 `tryMakePrefix` 를 거치지 않으면 `lot` 의 열거가 `lot.x` · `lot/x` 의 잔액을 고르고 개수 단언이 진다.
 */
SW_TEST_CASE( LedgerTest, ExternalEscrowTokensCannotReachAnotherHoldersBalances )
{
    sw::MemoryServiceDatabase database;
    sw::LedgerTransferResult  result;
    const sw::LedgerHolder    shortToken  = sw::LedgerHolder::makeEscrow( "mail", "lot" );
    const sw::LedgerHolder    longerToken = sw::LedgerHolder::makeEscrow( "mail", "lot.x" );
    SW_REQUIRE_TRUE( move( database, makeMove( sw::LedgerHolder::makeMint(), shortToken, 5, "test/grant.lot" ), result ) == sw::LedgerResult::Ok );
    SW_REQUIRE_TRUE( move( database, makeMove( sw::LedgerHolder::makeMint(), longerToken, 7, "test/grant.lot_x" ), result ) == sw::LedgerResult::Ok );

    sw::vector<sw::LedgerBalance> listBalance;
    SW_REQUIRE_TRUE( sw::LedgerStore::listBalances( database, shortToken, listBalance ) == sw::ServiceStoreResult::Ok );
    SW_REQUIRE_TRUE( listBalance.size() == 1 );
    SW_EXPECT_EQUAL( int64( 5 ), listBalance[0]._amount );

    // 구분 글자를 담은 토큰은 보유자 규칙이 먼저 거절하고, 규칙을 비켜 와도 원장 키를 만들지 않는다
    const sw::LedgerHolder separatorToken = sw::LedgerHolder::makeEscrow( "mail", "lot/gold" );
    sw::LedgerBalance      balance;
    SW_EXPECT_TRUE( sw::LedgerStore::readBalance( database, separatorToken, sw::LedgerAssetID::parseOrEmpty( kGold ), balance ) == sw::ServiceStoreResult::Invalid );
    SW_EXPECT_TRUE( move( database, makeMove( sw::LedgerHolder::makeMint(), separatorToken, 1, "test/grant.separator" ), result ) == sw::LedgerResult::Invalid );

    sw::LedgerHolder              holder;
    sw::LedgerAssetID             assetID;
    sw::vector<sw::ServiceRecord> listRecord;
    SW_REQUIRE_TRUE( sw::ServiceRecordReader::readPage( database, sw::LedgerStore::getBalanceTable(), "", "", 16, sw::SortOrder::Ascending, listRecord )._result == sw::ServiceStoreResult::Ok );
    SW_REQUIRE_TRUE( listRecord.size() == 2 );
    for ( const sw::ServiceRecord& record : listRecord )
    {
        SW_REQUIRE_TRUE( sw::LedgerStore::parseBalanceKey( record._key, holder, assetID ) );
        SW_EXPECT_TRUE( holder == shortToken || holder == longerToken );
        SW_EXPECT_EQUAL( sw::string_view( kGold ), sw::string_view( assetID.getText() ) );
    }
    expectAuditBalanced( database );
}

/**
 * @brief [LedgerTest] 계정 삭제: 묘비가 선 계정은 어떤 이동에도 들 수 없고, 남은 잔액(자산 20 개 — 분개 둘로 나뉜다)과 빚은 소각 분개로 0 이 되며 감사 균형이 맞는다(감사 P0-7)
 * @details 변이: 소각을 빼면 잔액 레코드가 남고, 묘비 검사를 빼면 지운 계정에 다시 잔액이 생기고, 빚을 메우지 않으면 음수 잔액이 남아 진다.
 */
SW_TEST_CASE( LedgerTest, DeletedAccountIsBurnedAndStaysBalanced )
{
    sw::MemoryServiceDatabase database;
    sw::LedgerTransferResult  result;
    constexpr int32           kAssetCount = 20;
    for ( int32 assetIndex = 0; assetIndex < kAssetCount; ++assetIndex )
    {
        sw::StringBuilder<sw::constant::buffer::kMax16> assetIDBuilder;
        assetIDBuilder.appendFormat( "a%02d", assetIndex );
        const sw::string                                assetID( assetIDBuilder.view() );
        sw::StringBuilder<sw::constant::buffer::kMax32> journalKeyBuilder;
        journalKeyBuilder.appendFormat( "test/grant.%#", assetID );
        const sw::string          journalKey( journalKeyBuilder.view() );
        sw::LedgerTransferRequest grant = makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kAlice ), 10, journalKey );
        grant._listPosting[0]._assetID  = sw::LedgerAssetID::parseOrEmpty( assetID );
        SW_REQUIRE_TRUE( move( database, grant, result ) == sw::LedgerResult::Ok );
    }
    sw::LedgerTransferRequest debt = makeMove( sw::LedgerHolder::makeAccount( kAlice ), sw::LedgerHolder::makeSink(), 7, "test/refund.debt" );
    debt._bAllowDebt               = SW_TRUE;
    SW_REQUIRE_TRUE( move( database, debt, result ) == sw::LedgerResult::Ok );
    SW_REQUIRE_EQUAL( int64( -7 ), readGold( database, kAlice ) );
    SW_REQUIRE_TRUE( move( database, makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kBob ), 5, "test/grant.bob" ), result ) == sw::LedgerResult::Ok );

    sw::ServiceTransaction deletion;
    sw::LedgerStore::stageAccountDeletion( kAlice, 1700000001000ll, deletion );
    SW_REQUIRE_TRUE( database.commit( deletion ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( move( database, makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kAlice ), 1, "test/grant.late" ), result ) ==
                    sw::LedgerResult::AccountDeleted );
    SW_EXPECT_TRUE( move( database, makeMove( sw::LedgerHolder::makeAccount( kBob ), sw::LedgerHolder::makeAccount( kAlice ), 1, "test/gift.late" ), result ) ==
                    sw::LedgerResult::AccountDeleted );

    int32 burnedCount = 0;
    SW_REQUIRE_TRUE( sw::LedgerStore::burnDeletedAccounts( database, 1700000002000ll, 8, burnedCount ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, burnedCount );
    sw::vector<sw::LedgerBalance> listBalance;
    SW_REQUIRE_TRUE( sw::LedgerStore::listBalances( database, sw::LedgerHolder::makeAccount( kAlice ), listBalance ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listBalance.empty() );
    sw::vector<sw::ServiceRecord> listQueued;
    SW_REQUIRE_TRUE( sw::ServiceStoreTestAccess::listRecords( database, sw::LedgerStore::getDeletionQueueTable(),{ "", "", 10 }, listQueued ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listQueued.empty() );
    SW_EXPECT_EQUAL( int64( 5 ), readGold( database, kBob ) );
    expectAuditBalanced( database );
    sw::LedgerAuditReport report;
    SW_REQUIRE_TRUE( sw::LedgerAuditReport::computeReport( database, report ) == sw::ServiceStoreResult::Ok );
    const sw::LedgerAuditReport::AssetAudit* pGold = report.findAsset( sw::LedgerAssetID::parseOrEmpty( kGold ) );
    SW_REQUIRE_TRUE( pGold != nullptr );
    SW_EXPECT_EQUAL( int64( 5 ), pGold->_held ); // 빚은 메워졌고 Bob 만 남는다

    // 묘비는 남는다 — 소각 뒤에도 지운 계정에는 잔액이 생기지 않고, 다시 돌려도 할 일이 없다
    SW_EXPECT_TRUE( move( database, makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kAlice ), 1, "test/grant.later" ), result ) ==
                    sw::LedgerResult::AccountDeleted );
    SW_REQUIRE_TRUE( sw::LedgerStore::burnDeletedAccounts( database, 1700000003000ll, 8, burnedCount ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, burnedCount );
    expectAuditBalanced( database );

    // 소각 분개도 TTL 색인 줄을 넣는다 — 기간 뒤 분개 쓸기가 소각 분개까지 지우고(이월에 공급 합, 내역도 함께) 묘비는 남긴다
    sw::ServiceTTLRule        rule = sw::LedgerStore::makeJournalTTLRule( sw::Duration::fromSeconds( 1 ) );
    sw::ServiceTTLRule::SweepReport sweepReport;
    SW_REQUIRE_TRUE( sw::ServiceTTLRule::sweep( database, rule, sw::UnixMilliseconds{ 1700000010000ll }, 1000, 1000, sweepReport ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, database.countRecords( sw::LedgerStore::getJournalTable() ) );
    SW_EXPECT_EQUAL( 0, database.countRecords( sw::LedgerStore::getHistoryTable() ) );
    SW_EXPECT_EQUAL( 1, database.countRecords( sw::LedgerStore::getTombstoneTable() ) );
    SW_EXPECT_EQUAL( int64( 5 ), readGold( database, kBob ) );
    expectAuditBalanced( database );
}

/**
 * @brief [LedgerTest] 소각 대기 머리에 태울 수 없는 항목(깨진 키)이 상한만큼 있어도 뒤의 지운 계정을 태운다
 * @details 변이: 앞 `maxCount` 개만 읽으면(옛 코드) 깨진 키 하나가 상한 1 의 회차를 모두 채워 Alice 를 영영 태우지 못한다.
 */
SW_TEST_CASE( LedgerTest, BurnQueueSkipsStuckHeadEntries )
{
    SW_EXPECT_LOG( "Ledger.DeletionQueueKeyMalformed" );
    sw::MemoryServiceDatabase database;
    sw::LedgerTransferResult  result;
    SW_REQUIRE_TRUE( move( database, makeMove( sw::LedgerHolder::makeMint(), sw::LedgerHolder::makeAccount( kAlice ), 9, "test/grant.alice" ), result ) == sw::LedgerResult::Ok );
    sw::ServiceTransaction deletion;
    sw::LedgerStore::stageAccountDeletion( kAlice, 1700000001000ll, deletion );
    deletion.put( sw::LedgerStore::getDeletionQueueTable(), "aaa.malformed" ); // `acct.` 보다 앞에 놓인다
    SW_REQUIRE_TRUE( database.commit( deletion ) == sw::ServiceStoreResult::Ok );

    int32 burnedCount = 0;
    SW_REQUIRE_TRUE( sw::LedgerStore::burnDeletedAccounts( database, 1700000002000ll, 1, burnedCount ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, burnedCount );
    sw::vector<sw::LedgerBalance> listBalance;
    SW_REQUIRE_TRUE( sw::LedgerStore::listBalances( database, sw::LedgerHolder::makeAccount( kAlice ), listBalance ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listBalance.empty() );
    sw::vector<sw::ServiceRecord> listQueued;
    SW_REQUIRE_TRUE( sw::ServiceStoreTestAccess::listRecords( database, sw::LedgerStore::getDeletionQueueTable(),{ "", "", 10 }, listQueued ) == sw::ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listQueued.size() ); // 깨진 키는 남아 로그로 알린다
    SW_EXPECT_EQUAL( sw::string( "aaa.malformed" ), listQueued[0]._key );
    expectAuditBalanced( database );
}

SW_TEST_FILE_END()
