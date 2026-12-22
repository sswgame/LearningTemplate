// MailboxStoreLogicTest — 우편함 저장 규칙(메모리 저장소): 수령은 원장을 한 번만 움직이고(두 번째는 AlreadyClaimed), 받지 않은 첨부가 있는 우편은 지울 수 없고,
// 상한을 넘는 수령은 우편을 그대로 두며(kCapExceeded), 남의 우편은 kNotFound, 모두 받기는 상한에 걸린 우편만 남기고, 받은 우편은 보관 기간 뒤 만료 정리가 지운다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/String/fixed_string.h"

#include "Game/Framework/Kits/Feature/Online/Mailbox/Server/MailboxStoreLogic.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/Ledger.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMail.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/OpenLedgerPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestMailboxStoreLogic )

using namespace sw;

namespace
{
    constexpr uint64           kRecipient = 22;
    constexpr uint64           kStranger  = 33;
    constexpr UnixMilliseconds kNow{ 1700000000000ll };
    constexpr Duration         kClaimed = Duration::fromMilliseconds( 1000000 ); ///< 받은 우편을 남기는 기간(테스트용으로 짧다)

    /** @brief 자산마다 같은 상한입니다(0 이하면 상한 없음). */
    class FixedCapPolicy final : public ILedgerPolicy
    {
    public:
        explicit FixedCapPolicy( int64 cap )
            : _cap{ cap }
        {
        }
        int64 getBalanceCap( string_view /*assetID*/ ) const override { return _cap; }
        bool  isTransferable( string_view /*assetID*/ ) const override { return true; }

    private:
        int64 _cap;
    };

    string sendReward( MemoryServiceDatabase& database, string_view idempotencyKey, string_view assetID, int64 amount, UnixMilliseconds expires = UnixMilliseconds{}, UnixMilliseconds created = kNow )
    {
        ServiceMailMessage message;
        if ( amount > 0 )
            message._listAttachment.push_back( LedgerAssetAmount{ *LedgerAssetID::tryParse( assetID ), amount } );
        message._titleKey           = "mail.reward";
        message._idempotencyKey     = string( idempotencyKey );
        message._fundingHolder      = LedgerHolder::makeMint();
        message._recipientAccountID = kRecipient;
        message._created            = created;
        message._expires            = expires;
        ServiceTransaction transaction;
        string             mailKey;
        bool               bReplayed = false;
        SW_EXPECT_TRUE( ServiceMail::stageSend( database, message, transaction, mailKey, bReplayed ) == LedgerResult::Ok );
        SW_EXPECT_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );
        return mailKey;
    }

    int64 readBalance( MemoryServiceDatabase& database, uint64 accountID, string_view assetID )
    {
        LedgerBalance balance;
        SW_EXPECT_TRUE( Ledger::readBalance( database, LedgerHolder::makeAccount( accountID ), *LedgerAssetID::tryParse( assetID ), balance ) == ServiceStoreResult::Ok );
        return balance._amount;
    }

    MailboxServiceResult claim( MemoryServiceDatabase& database, uint64 accountID, const string& mailKey, const ILedgerPolicy& policy )
    {
        MailboxClaimInput input;
        input._mailKey          = mailKey;
        input._accountID        = accountID;
        input._now              = kNow + Duration::fromMilliseconds( 1000 );
        input._claimedRetention = kClaimed;
        MailboxClaimReply reply;
        return MailboxStoreLogic::claim( database, input, policy, reply );
    }
} // namespace

/** @brief [MailboxStoreLogicTest] 수령은 원장을 한 번만 움직인다 — 두 번째 수령은 AlreadyClaimed 이고 잔액이 그대로다(분개 키가 막는다) */
SW_TEST_CASE( MailboxStoreLogicTest, ClaimMovesTheLedgerOnce )
{
    MemoryServiceDatabase database;
    const FixedCapPolicy  policy{ 0 };
    const string          mailKey = sendReward( database, "reward.once", "gold", 50 );
    SW_EXPECT_TRUE( claim( database, kRecipient, mailKey, policy ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( readBalance( database, kRecipient, "gold" ), int64( 50 ) );
    SW_EXPECT_TRUE( claim( database, kRecipient, mailKey, policy ) == MailboxResult::AlreadyClaimed );
    SW_EXPECT_EQUAL( readBalance( database, kRecipient, "gold" ), int64( 50 ) );
}

/** @brief [MailboxStoreLogicTest] 남의 우편은 받을 수도 지울 수도 없다(NotFound — 있는지도 알리지 않는다) */
SW_TEST_CASE( MailboxStoreLogicTest, OtherAccountsSeeNotFound )
{
    MemoryServiceDatabase database;
    const FixedCapPolicy  policy{ 0 };
    const string          mailKey = sendReward( database, "reward.other", "gold", 5 );
    SW_EXPECT_TRUE( claim( database, kStranger, mailKey, policy ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( MailboxStoreLogic::deleteMail( database, kStranger, mailKey ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_EQUAL( readBalance( database, kStranger, "gold" ), int64( 0 ) );
}

/** @brief [MailboxStoreLogicTest] 받지 않은 첨부가 있으면 지울 수 없고(재화가 사라진다), 받은 뒤 · 첨부 없는 우편은 지운다 */
SW_TEST_CASE( MailboxStoreLogicTest, DeleteRefusesUnclaimedAttachments )
{
    MemoryServiceDatabase database;
    const FixedCapPolicy  policy{ 0 };
    const string          withGold = sendReward( database, "reward.gold", "gold", 7 );
    const string          noteOnly = sendReward( database, "notice.only", "gold", 0 );
    SW_EXPECT_TRUE( MailboxStoreLogic::deleteMail( database, kRecipient, withGold ) == MailboxResult::HasAttachments );
    SW_EXPECT_TRUE( MailboxStoreLogic::deleteMail( database, kRecipient, noteOnly ) == MailboxResult::Ok );
    SW_EXPECT_TRUE( claim( database, kRecipient, withGold, policy ) == MailboxResult::Ok );
    SW_EXPECT_TRUE( MailboxStoreLogic::deleteMail( database, kRecipient, withGold ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( database.countRecords( ServiceMail::getMailTable() ), 0 );
}

/** @brief [MailboxStoreLogicTest] 상한을 넘는 수령은 kCapExceeded 이고 우편 · 잔액이 그대로다. 모두 받기는 상한 안의 우편만 받고 나머지를 남긴다 */
SW_TEST_CASE( MailboxStoreLogicTest, CapExceededLeavesTheMail )
{
    MemoryServiceDatabase database;
    const FixedCapPolicy  policy{ 100 };
    const string          small = sendReward( database, "reward.small", "gold", 60 );
    const string          large = sendReward( database, "reward.large", "gold", 90 );
    SW_EXPECT_TRUE( claim( database, kRecipient, small, policy ) == MailboxResult::Ok );
    const uint64 hashBefore = database.computeContentHash();
    SW_EXPECT_TRUE( claim( database, kRecipient, large, policy ).hasError( OnlineError::kCapExceeded ) );
    SW_EXPECT_EQUAL( database.computeContentHash(), hashBefore );
    SW_EXPECT_EQUAL( readBalance( database, kRecipient, "gold" ), int64( 60 ) );

    MemoryServiceDatabase batch;
    (void)sendReward( batch, "batch.a", "gold", 60 );
    (void)sendReward( batch, "batch.b", "gold", 90 );
    (void)sendReward( batch, "batch.c", "gems", 3 );
    MailboxClaimReply reply;
    SW_EXPECT_TRUE( MailboxStoreLogic::claimAll( batch, kRecipient, kNow + Duration::fromMilliseconds( 1000 ), kClaimed, 16, 500, policy, reply ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( reply._claimedCount, 2 ); // 금 하나 + 보석, 남은 금 우편은 상한에 걸린다
    SW_EXPECT_TRUE( readBalance( batch, kRecipient, "gold" ) <= 100 );
    SW_EXPECT_EQUAL( readBalance( batch, kRecipient, "gems" ), int64( 3 ) );
}

/** @brief [MailboxStoreLogicTest] 받은 우편(만료 있음 · 없음)은 받은 뒤 보관 기간이 지나면 만료 정리가 지운다. 그 전에는 남고, 지운 뒤 잔액은 그대로이며 다시 받으면 NotFound 이다 */
SW_TEST_CASE( MailboxStoreLogicTest, SweepRemovesClaimedMailAfterRetention )
{
    MemoryServiceDatabase database;
    const FixedCapPolicy  policy{ 0 };
    const string          expiring = sendReward( database, "reward.expiring", "gold", 5, kNow + Duration::fromMilliseconds( 100000 ) );
    const string          forever  = sendReward( database, "reward.forever", "gold", 7 );
    SW_EXPECT_TRUE( claim( database, kRecipient, expiring, policy ) == MailboxResult::Ok );
    SW_EXPECT_TRUE( claim( database, kRecipient, forever, policy ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( database.countRecords( ServiceMail::getExpiryTable() ), 2 ); // 둘 다 "받은 뒤 보관 기간" 색인 하나씩이다

    const UnixMilliseconds claimedExpiry = kNow + Duration::fromMilliseconds( 1000 ) + kClaimed;
    MailboxSweepStats      stats;
    MailboxStoreLogic::sweepExpired( database, claimedExpiry - Duration::fromMilliseconds( 1 ), 16, stats );
    SW_EXPECT_EQUAL( database.countRecords( ServiceMail::getMailTable() ), 2 ); // 원래 만료(+100 초)가 지났어도 받은 우편은 보관 기간까지 남는다

    MailboxStoreLogic::sweepExpired( database, claimedExpiry, 16, stats );
    SW_EXPECT_EQUAL( stats._removedCount, 2 );
    SW_EXPECT_EQUAL( stats._failedCount, 0 );
    SW_EXPECT_EQUAL( database.countRecords( ServiceMail::getMailTable() ), 0 );
    SW_EXPECT_EQUAL( database.countRecords( ServiceMail::getExpiryTable() ), 0 );
    SW_EXPECT_EQUAL( readBalance( database, kRecipient, "gold" ), int64( 12 ) );
    SW_EXPECT_TRUE( claim( database, kRecipient, expiring, policy ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_EQUAL( readBalance( database, kRecipient, "gold" ), int64( 12 ) );
}

/**
 * @brief [MailboxStoreLogicTest] 만료 색인 머리에 정리할 수 없는 줄(깨진 키)이 상한만큼 있어도 뒤의 만료를 정리하고, 정리할 것이 더 없으면 `_bMore` 를 켜지 않는다
 * @details 변이: 앞 `maxCount` 개만 읽으면(옛 코드) 상한 1 의 회차를 깨진 줄이 채워 받은 우편을 영영 지우지 못하고, 쪽이 가득 찼다며 `_bMore` 로 매 틱 다시 돈다.
 */
SW_TEST_CASE( MailboxStoreLogicTest, SweepSkipsStuckHeadEntries )
{
    MemoryServiceDatabase database;
    const FixedCapPolicy  policy{ 0 };
    const string          mailKey = sendReward( database, "reward.stuck", "gold", 5 );
    SW_REQUIRE_TRUE( claim( database, kRecipient, mailKey, policy ) == MailboxResult::Ok );
    ServiceTransaction stuck;
    stuck.put( ServiceMail::getExpiryTable(), "-malformed" ); // 저장소 키 글자 가운데 `-` 는 시각 키보다 앞에 놓인다(`ServiceTransaction::isValidKey`)
    SW_REQUIRE_TRUE( database.commit( stuck ) == ServiceStoreResult::Ok );

    MailboxSweepStats stats;
    MailboxStoreLogic::sweepExpired( database, kNow + Duration::fromMilliseconds( 1000 ) + kClaimed, 1, stats );
    SW_EXPECT_EQUAL( stats._removedCount, 1 );
    SW_EXPECT_EQUAL( stats._failedCount, 1 );
    SW_EXPECT_TRUE( stats._bMore == SW_FALSE );
    SW_EXPECT_EQUAL( database.countRecords( ServiceMail::getMailTable() ), 0 );
    SW_EXPECT_EQUAL( database.countRecords( ServiceMail::getExpiryTable() ), 1 ); // 깨진 줄은 남는다
}

/** @brief [MailboxStoreLogicTest] 받은 우편을 사용자가 지우면 보관 기간 색인도 함께 지워진다. 보관 기간이 없는 수령은 거절된다(설정 필수 값) */
SW_TEST_CASE( MailboxStoreLogicTest, ClaimedMailDeleteAndMissingRetention )
{
    MemoryServiceDatabase database;
    const FixedCapPolicy  policy{ 0 };
    const string          mailKey = sendReward( database, "reward.delete", "gold", 3 );
    MailboxClaimInput     input;
    input._mailKey   = mailKey;
    input._accountID = kRecipient;
    input._now       = kNow + Duration::fromMilliseconds( 1000 );
    MailboxClaimReply reply;
    SW_EXPECT_TRUE( MailboxStoreLogic::claim( database, input, policy, reply ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( readBalance( database, kRecipient, "gold" ), int64( 0 ) );

    SW_EXPECT_TRUE( claim( database, kRecipient, mailKey, policy ) == MailboxResult::Ok );
    SW_EXPECT_TRUE( MailboxStoreLogic::deleteMail( database, kRecipient, mailKey ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( database.countRecords( ServiceMail::getMailTable() ), 0 );
    SW_EXPECT_EQUAL( database.countRecords( ServiceMail::getExpiryTable() ), 0 );
}

namespace
{
    /** @brief @p senderID 의 금 @p amount 를 맡겨 @p recipientID 에게 보냅니다(만료 때 돌려주기). 보낸 계정에는 먼저 같은 양을 발행합니다. */
    string sendFromPlayer( MemoryServiceDatabase& database, uint64 senderID, uint64 recipientID, string_view idempotencyKey, int64 amount, UnixMilliseconds expires )
    {
        LedgerTransferRequest grant{ test::OpenLedgerPolicy::get() };
        grant.addPosting( LedgerHolder::makeMint(), LedgerHolder::makeAccount( senderID ), LedgerAssetID::parseOrEmpty( "gold" ), amount );
        StringBuilder<constant::buffer::kMax128> journalKey;
        journalKey.appendFormat( "test/grant.%#", idempotencyKey );
        grant._journalKey = string( journalKey.view() );
        grant._reason     = "test.grant";
        grant._time       = kNow;
        LedgerTransferResult grantResult;
        SW_EXPECT_TRUE( Ledger::executeTransfer( database, grant, grantResult ) == LedgerResult::Ok );
        ServiceMailMessage message;
        message._listAttachment.push_back( LedgerAssetAmount{ *LedgerAssetID::tryParse( "gold" ), amount } );
        message._titleKey           = "mail.player";
        message._idempotencyKey     = string( idempotencyKey );
        message._fundingHolder      = LedgerHolder::makeAccount( senderID );
        message._recipientAccountID = recipientID;
        message._instigatorID       = senderID;
        message._instigatorKind     = LedgerInstigatorKind::Player;
        message._created            = kNow;
        message._expires            = expires;
        message._expiryAction       = ServiceMailExpiryAction::ReturnToSender;
        ServiceTransaction transaction;
        string             mailKey;
        bool               bReplayed = false;
        SW_EXPECT_TRUE( ServiceMail::stageSend( database, message, transaction, mailKey, bReplayed ) == LedgerResult::Ok );
        SW_EXPECT_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );
        return mailKey;
    }

    size_t countRecords( MemoryServiceDatabase& database, const hashed_string& table )
    {
        vector<ServiceRecord> listRecord;
        SW_EXPECT_TRUE( ServiceStoreTestAccess::listRecords( database, table, { "", "", 1000 }, listRecord ) == ServiceStoreResult::Ok );
        return listRecord.size();
    }
} // namespace

/**
 * @brief [MailboxStoreLogicTest] 계정 삭제 → 우편함 키트에 그 계정의 레코드 0: 받은 우편 · 만료 색인 · 알림 · 보낸 기록이 모두 지워지고 맡긴 첨부는 소각된다(감사 P0-7)
 * @details 변이: 만료 색인이나 알림을 빼면 그 표에 받은 계정이 든 우편 키가 남고, 맡김 소각을 빼면 맡김 잔액이 남아 진다.
 */
SW_TEST_CASE( MailboxStoreLogicTest, AccountDeletionErasesTheMailbox )
{
    MemoryServiceDatabase database;
    (void)sendReward( database, "reward.kept", "gold", 10 );
    (void)sendReward( database, "reward.expiring", "gold", 20, kNow + Duration::fromMilliseconds( 5000 ) );
    const string playerMail = sendFromPlayer( database, kStranger, kRecipient, "player.gift", 30, kNow + Duration::fromMilliseconds( 5000 ) );

    SW_REQUIRE_TRUE( MailboxStoreLogic::deleteAccount( database, kRecipient, kNow + Duration::fromMilliseconds( 100 ) ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( size_t{ 0 }, countRecords( database, ServiceMail::getMailTable() ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, countRecords( database, ServiceMail::getSentTable() ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, countRecords( database, ServiceMail::getExpiryTable() ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, countRecords( database, ServiceMail::getNotificationTable() ) );
    vector<LedgerBalance> listEscrow;
    SW_REQUIRE_TRUE( Ledger::listBalances( database, ServiceMail::makeEscrowHolder( playerMail ), listEscrow ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listEscrow.empty() );
    SW_EXPECT_EQUAL( int64( 0 ), readBalance( database, kStranger, "gold" ) );                                                                      // 받는 사람이 지워졌다 — 맡긴 것은 소각이지 반송이 아니다
    SW_EXPECT_TRUE( MailboxStoreLogic::deleteAccount( database, kRecipient, kNow + Duration::fromMilliseconds( 200 ) ) == ServiceStoreResult::Ok ); // 멱등
}

/**
 * @brief [MailboxStoreLogicTest] 보낸 계정이 탈퇴로 지워진 우편의 만료는 돌려주지 않고 소각한다 — 돌려주기가 AccountDeleted 로 지면 만료 색인이 영영 남던 결함(감사 P0-7)
 */
SW_TEST_CASE( MailboxStoreLogicTest, ExpiryBurnsWhenTheSenderIsDeleted )
{
    MemoryServiceDatabase database;
    const string          playerMail = sendFromPlayer( database, kStranger, kRecipient, "player.orphan", 30, kNow + Duration::fromMilliseconds( 5000 ) );
    ServiceTransaction    deletion;
    Ledger::stageAccountDeletion( kStranger, ( kNow + Duration::fromMilliseconds( 1 ) ).count(), deletion );
    SW_REQUIRE_TRUE( database.commit( deletion ) == ServiceStoreResult::Ok );

    MailboxSweepStats stats;
    MailboxStoreLogic::sweepExpired( database, kNow + Duration::fromMilliseconds( 6000 ), 16, stats );
    SW_EXPECT_EQUAL( 0, stats._failedCount );
    SW_EXPECT_EQUAL( 0, stats._returnedCount );
    SW_EXPECT_EQUAL( 1, stats._discardedCount );
    SW_EXPECT_EQUAL( size_t{ 0 }, countRecords( database, ServiceMail::getExpiryTable() ) );
    vector<LedgerBalance> listEscrow;
    SW_REQUIRE_TRUE( Ledger::listBalances( database, ServiceMail::makeEscrowHolder( playerMail ), listEscrow ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listEscrow.empty() );
}

namespace
{
    /** @brief 모든 자산이 이전 불가인 정책입니다(유료 재화만 있는 카탈로그). */
    class NoTransferPolicy final : public ILedgerPolicy
    {
    public:
        int64 getBalanceCap( string_view /*assetID*/ ) const override { return 0; }
        bool  isTransferable( string_view /*assetID*/ ) const override { return false; }
    };
} // namespace

/**
 * @brief [MailboxStoreLogicTest] 다른 계정이 맡긴 이전 불가 자산은 받지 못한다 — 수령 · 모두 받기가 거절되고 원장이 그대로이며, 만료가 보낸 계정에 돌려준다.
 *        발행 재원(보상 우편)의 같은 자산은 계정 사이 이동이 아니라 받는다.
 */
SW_TEST_CASE( MailboxStoreLogicTest, NonTransferablePlayerMailIsNotClaimed )
{
    MemoryServiceDatabase  database;
    const NoTransferPolicy policy;
    const string           playerMail = sendFromPlayer( database, kStranger, kRecipient, "player.paid", 30, kNow + Duration::fromMilliseconds( 5000 ) );
    const uint64           hashBefore = database.computeContentHash();
    SW_EXPECT_TRUE( claim( database, kRecipient, playerMail, policy ).hasError( OnlineError::kInvalidRequest ) );
    MailboxClaimReply reply;
    SW_EXPECT_TRUE( MailboxStoreLogic::claimAll( database, kRecipient, kNow + Duration::fromMilliseconds( 1000 ), kClaimed, 16, 500, policy, reply ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( 0, reply._claimedCount );
    SW_EXPECT_EQUAL( database.computeContentHash(), hashBefore );
    SW_EXPECT_EQUAL( int64( 0 ), readBalance( database, kRecipient, "gold" ) );

    MailboxSweepStats stats;
    MailboxStoreLogic::sweepExpired( database, kNow + Duration::fromMilliseconds( 6000 ), 16, stats );
    SW_EXPECT_EQUAL( 1, stats._returnedCount );
    SW_EXPECT_EQUAL( int64( 30 ), readBalance( database, kStranger, "gold" ) );

    const string reward = sendReward( database, "reward.paid", "gold", 5 );
    SW_EXPECT_TRUE( claim( database, kRecipient, reward, policy ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( int64( 5 ), readBalance( database, kRecipient, "gold" ) );
}

/** @brief [MailboxStoreLogicTest] 모두 받기는 최근 한 쪽(50 통) 뒤의 첨부 우편도 받는다 — 최근 우편이 모두 첨부 없는 알림이어도 오래된 보상을 놓치지 않는다(감사 O-18) */
SW_TEST_CASE( MailboxStoreLogicTest, ClaimAllReachesPastTheFirstPage )
{
    MemoryServiceDatabase database;
    const FixedCapPolicy  policy{ 0 };
    for ( int32 index = 0; index < 3; ++index )
    {
        fixed_string<constant::buffer::kMax32> key;
        formatstring( key, "old.reward.%#", index );
        (void)sendReward( database, key.view(), "gold", 10, UnixMilliseconds{}, kNow - Duration::fromMilliseconds( 100000 ) + Duration::fromMilliseconds( index ) );
    }
    for ( int32 index = 0; index < 60; ++index )
    {
        fixed_string<constant::buffer::kMax32> key;
        formatstring( key, "notice.%#", index );
        (void)sendReward( database, key.view(), "gold", 0, UnixMilliseconds{}, kNow + Duration::fromMilliseconds( index ) ); // 첨부 없는 최근 알림
    }
    MailboxClaimReply reply;
    SW_EXPECT_TRUE( MailboxStoreLogic::claimAll( database, kRecipient, kNow + Duration::fromMilliseconds( 1000 ), kClaimed, 16, 500, policy, reply ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( 3, reply._claimedCount );
    SW_EXPECT_FALSE( reply._bMoreRemaining );
    SW_EXPECT_EQUAL( readBalance( database, kRecipient, "gold" ), int64( 30 ) );
}

namespace
{
    constexpr uint64 kCampaignID = 0x51;

    ServiceMailCampaign makeCampaign( UnixMilliseconds end )
    {
        ServiceMailCampaign campaign;
        campaign._campaignID = kCampaignID;
        campaign._titleKey   = "mail.campaign";
        campaign._start      = kNow;
        campaign._end        = end;
        campaign._listAttachment.push_back( LedgerAssetAmount{ *LedgerAssetID::tryParse( "gold" ), 10 } );
        return campaign;
    }

    /**
     * @brief 첫 커밋 바로 앞에 운영자가 캠페인을 끝내는 일을 한 번 끼워 넣는 연결입니다.
     * @details 메모리 저장소는 호출마다 직렬이라 "읽기와 커밋 사이" 의 변경이 저절로 나지 않는다. 이 연결이 그 틈을 만든다.
     */
    class CampaignEndingConnection final : public IServiceStoreConnection
    {
    public:
        explicit CampaignEndingConnection( MemoryServiceDatabase& database )
            : _database{ database }
        {
        }

        ServiceStoreResult readRecord( const hashed_string& table, string_view key, ServiceRecord& outRecord ) override { return _database.readRecord( table, key, outRecord ); }

    protected:
        ServiceStoreResult listRecords( const hashed_string& table, const ServiceListQuery& query, vector<ServiceRecord>& outListRecord ) override
        {
            return ServiceStoreTestAccess::listRecords( _database, table, query, outListRecord );
        }
        ServiceStoreResult commit( const ServiceTransaction& transaction, ServiceCommitResponse* pOutInfo ) override
        {
            if ( _cutCount == 0 )
            {
                ++_cutCount;
                ServiceTransaction ending;
                ending.put( ServiceMailCampaign::getCampaignTable(), ServiceKeyUtil::makeHex64( kCampaignID ), makeCampaign( kNow + Duration::fromMilliseconds( 500 ) ) );
                SW_EXPECT_TRUE( _database.commit( ending ) == ServiceStoreResult::Ok );
            }
            return ServiceCommitRunner::commitOnce( _database, transaction, pOutInfo );
        }

    private:
        MemoryServiceDatabase& _database;
        int32                  _cutCount{ 0 };
    };
} // namespace

/** @brief [MailboxStoreLogicTest] 캠페인을 읽은 뒤 커밋 전에 운영자가 끝낸 캠페인은 지급하지 않는다 — 캠페인 읽기가 커밋 조건이라 다시 읽고 Expired 다(감사 "다음 할 일" 5 번) */
SW_TEST_CASE( MailboxStoreLogicTest, CampaignEndedBetweenReadAndCommitIsNotPaid )
{
    MemoryServiceDatabase database;
    ServiceTransaction    create;
    SW_REQUIRE_TRUE( ServiceMailCampaign::stageCreate( makeCampaign( kNow + Duration::fromMilliseconds( 100000 ) ), create ) );
    SW_REQUIRE_TRUE( database.commit( create ) == ServiceStoreResult::Ok );

    CampaignEndingConnection connection( database );
    MailboxClaimInput        input;
    input._mailKey          = MailboxCampaignMailKey{ kCampaignID }.str();
    input._kind             = MailboxMailKind::Campaign;
    input._accountID        = kRecipient;
    input._now              = kNow + Duration::fromMilliseconds( 1000 ); // 끼운 일이 끝 시각을 kNow + Duration::fromMilliseconds( 500 ) 으로 당긴다
    input._claimedRetention = kClaimed;
    MailboxClaimReply    reply;
    const FixedCapPolicy policy{ 0 };
    SW_EXPECT_TRUE( MailboxStoreLogic::claim( connection, input, policy, reply ) == MailboxResult::Expired );
    LedgerBalance balance;
    SW_EXPECT_TRUE( Ledger::readBalance( database, LedgerHolder::makeAccount( kRecipient ), *LedgerAssetID::tryParse( "gold" ), balance ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( int64( 0 ), balance._amount );
}

/** @brief [MailboxStoreLogicTest] 모두 받기 한 번의 우편 수는 설정이 정한다 — 상한을 1 로 주면 하나만 받고 남았다고 알린다 */
SW_TEST_CASE( MailboxStoreLogicTest, ClaimAllCountComesFromSettings )
{
    MemoryServiceDatabase database;
    const FixedCapPolicy  policy{ 100 };
    (void)sendReward( database, "one.a", "gems", 1 );
    (void)sendReward( database, "one.b", "gems", 1 );
    MailboxClaimReply reply;
    SW_EXPECT_TRUE( MailboxStoreLogic::claimAll( database, kRecipient, kNow + Duration::fromMilliseconds( 1000 ), kClaimed, 1, 500, policy, reply ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( reply._claimedCount, 1 );
    SW_EXPECT_TRUE( reply._bMoreRemaining == SW_TRUE );
}

SW_TEST_FILE_END()
