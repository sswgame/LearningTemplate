// MailboxStoreLogicTest — 우편함 저장 규칙(메모리 저장소): 수령은 원장을 한 번만 움직이고(두 번째는 AlreadyClaimed), 받지 않은 첨부가 있는 우편은 지울 수 없고,
// 상한을 넘는 수령은 우편을 그대로 두며(kCapExceeded), 남의 우편은 kNotFound, 모두 받기는 상한에 걸린 우편만 남기고, 받은 우편은 보관 기간 뒤 만료 정리가 지운다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/String/fixed_string.h"

#include "Game/Framework/Kits/Feature/Online/Mailbox/Server/MailboxKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Server/MailboxStoreLogic.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Identity/Server/FakeAccountBlockList.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/OpenLedgerPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/Server/LedgerTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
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
        SW_EXPECT_TRUE( ServiceMailStore::stageSend( database, message, transaction, mailKey, bReplayed ) == LedgerResult::Ok );
        SW_EXPECT_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );
        return mailKey;
    }

    MailboxServiceResult claim( MemoryServiceDatabase& database, uint64 accountID, const string& mailKey, const ILedgerPolicy& policy )
    {
        MailboxStoreLogic::ClaimInput input;
        input._mailKey          = mailKey;
        input._accountID        = accountID;
        input._now              = kNow + Duration::fromMilliseconds( 1000 );
        input._claimedRetention = kClaimed;
        MailboxClaimReply reply;
        return MailboxStoreLogic::claim( database, input, policy, reply );
    }

    /** @brief @p senderID 의 금 @p amount 를 맡겨 @p recipientID 에게 보냅니다(만료 때 돌려주기). 보낸 계정에는 먼저 같은 양을 발행합니다. */
    string sendFromPlayer( MemoryServiceDatabase& database, uint64 senderID, uint64 recipientID, string_view idempotencyKey, int64 amount, UnixMilliseconds expires )
    {
        StringBuilder<constant::buffer::kMax128> journalKey;
        journalKey.appendFormat( "test/grant.%#", idempotencyKey );
        test::LedgerTestUtil::grant( database, test::OpenLedgerPolicy::get(), senderID, "gold", amount, journalKey.view(), kNow );
        ServiceMailMessage message;
        message._listAttachment.push_back( LedgerAssetAmount{ *LedgerAssetID::tryParse( "gold" ), amount } );
        message._titleKey           = "mail.player";
        message._idempotencyKey     = string( idempotencyKey );
        message._fundingHolder      = LedgerHolder::makeAccount( senderID );
        message._recipientAccountID = recipientID;
        message._instigatorID       = senderID;
        message._instigatorType     = LedgerInstigatorType::Player;
        message._created            = kNow;
        message._expires            = expires;
        message._expiryAction       = ServiceMailExpiryAction::ReturnToSender;
        ServiceTransaction transaction;
        string             mailKey;
        bool               bReplayed = false;
        const AccountContact contact{ senderID, recipientID, AccountBlockState::NotBlocked, AccountBlockState::NotBlocked };
        SW_EXPECT_TRUE( ServiceMailStore::stagePlayerSend( database, contact, message, transaction, mailKey, bReplayed ) == LedgerResult::Ok );
        SW_EXPECT_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );
        return mailKey;
    }

    size_t countRecords( MemoryServiceDatabase& database, const hashed_string& table )
    {
        vector<ServiceRecord> listRecord;
        SW_EXPECT_TRUE( ServiceStoreTestAccess::listRecords( database, table, { "", "", 1000 }, listRecord ) == ServiceStoreResult::Ok );
        return listRecord.size();
    }

    /** @brief 모든 자산이 이전 불가인 정책입니다(유료 재화만 있는 카탈로그). */
    class NoTransferPolicy final : public ILedgerPolicy
    {
    public:
        int64 getBalanceCap( string_view /*assetID*/ ) const override { return 0; }
        bool  isTransferable( string_view /*assetID*/ ) const override { return false; }
    };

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
        ServiceStoreResult commit( const ServiceTransaction& transaction, ServiceCommitResult* pOutInfo ) override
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

    constexpr uint64           kSender = 44;
    constexpr uint64           kPal    = 55;
    constexpr Duration         kDelay  = Duration::fromMilliseconds( 5000 );
    constexpr UnixMilliseconds kArrived{ 1700000005000ll }; ///< `kNow + kDelay`

    /** @brief 이름 "sender" · "pal" · "recipient" 만 아는 이름 색인입니다. */
    class ParcelNameIndex final : public IAccountNameIndex
    {
    public:
        ServiceStoreResult readIdentityByDisplayName( IServiceStoreConnection& /*connection*/, string_view displayName, AccountIdentity& outIdentity ) const override
        {
            if ( displayName == "recipient" )
                outIdentity._accountID = kRecipient;
            else if ( displayName == "sender" )
                outIdentity._accountID = kSender;
            else if ( displayName == "pal" )
                outIdentity._accountID = kPal;
            else
                return ServiceStoreResult::NotFound;
            return ServiceStoreResult::Ok;
        }
        ServiceStoreResult readIdentity( IServiceStoreConnection& /*connection*/, AccountID accountID, AccountIdentity& outIdentity ) const override
        {
            outIdentity._accountID   = accountID;
            outIdentity._displayName = "sender";
            return ServiceStoreResult::Ok;
        }
    };

    struct ParcelFixture
    {
        MemoryServiceDatabase      _database{};
        ParcelNameIndex            _nameIndex{};
        test::FakeAccountBlockList _blocks{};
        MailboxParcelSettings        _policy{};
        FixedCapPolicy             _ledgerPolicy{ 0 };

        ParcelFixture()
        {
            _policy._deliveryDelay     = kDelay;
            _policy._retention         = Duration::fromMilliseconds( 100000 );
            _policy._feeCurrency   = "gold";
            _policy._baseFee       = 5;
            _policy._attachmentFee = 1;
            _policy._insuranceFee      = 10;
            _policy._maxSendPerDay     = 3;
            test::LedgerTestUtil::grant( _database, test::OpenLedgerPolicy::get(), kSender, "gold", 100, "test/parcel.grant", kNow );
        }

        static MailboxParcelRequest makeRequest( string_view recipientName, int64 amount )
        {
            MailboxParcelRequest request;
            request._recipientName = string( recipientName );
            request._listAttachment.push_back( LedgerAssetAmount{ *LedgerAssetID::tryParse( "gold" ), amount } );
            return request;
        }

        MailboxServiceResult send( const MailboxParcelRequest& request, uint64 key, int32 lossRoll = 999 )
        {
            const MailboxStoreLogic::ParcelInput input{ _policy, _nameIndex, &_blocks, kSender, 1, key, kNow, lossRoll };
            MailboxParcelReply       reply;
            return MailboxStoreLogic::sendParcel( _database, request, input, _ledgerPolicy, reply );
        }

        vector<MailView> list( uint64 accountID, UnixMilliseconds now )
        {
            MailboxListReply reply;
            SW_EXPECT_TRUE( MailboxStoreLogic::listMail( _database, accountID, now, {}, MailboxListRequest{}, reply ) == MailboxResult::Ok );
            return reply._listMail;
        }

        MailboxServiceResult claimAt( uint64 accountID, const string& mailKey, UnixMilliseconds now )
        {
            MailboxStoreLogic::ClaimInput input;
            input._mailKey          = mailKey;
            input._accountID        = accountID;
            input._now              = now;
            input._claimedRetention = kClaimed;
            MailboxClaimReply reply;
            return MailboxStoreLogic::claim( _database, input, _ledgerPolicy, reply );
        }
    };

    constexpr const utf8* kEquipment = test::OpenLedgerPolicy::kInstanceOnlyAsset;

    MailboxStoreLogic::ClaimInput makeEquipmentClaim( const string& mailKey, MailboxMailType type, uint64 issueSeed )
    {
        MailboxStoreLogic::ClaimInput input;
        input._mailKey          = mailKey;
        input._type             = type;
        input._accountID        = kRecipient;
        input._now              = kNow + Duration::fromMilliseconds( 1000 );
        input._claimedRetention = kClaimed;
        input._issueSeed        = issueSeed;
        return input;
    }

    MailboxServiceResult claimEquipment( IServiceStoreConnection& connection, const MailboxStoreLogic::ClaimInput& input )
    {
        MailboxClaimReply reply;
        return MailboxStoreLogic::claim( connection, input, test::OpenLedgerPolicy::get(), reply );
    }

    string createEquipmentCampaign( MemoryServiceDatabase& database )
    {
        ServiceMailCampaign campaign = makeCampaign( kNow + Duration::fromMilliseconds( 100000 ) );
        campaign._listAttachment     = { LedgerAssetAmount{ LedgerAssetID::parseOrEmpty( kEquipment ), 2 } };
        ServiceTransaction create;
        SW_EXPECT_TRUE( ServiceMailCampaign::stageCreate( campaign, create ) );
        SW_EXPECT_TRUE( database.commit( create ) == ServiceStoreResult::Ok );
        return MailboxCampaignMailKey{ kCampaignID }.str();
    }

    /** @brief 첫 커밋 바로 앞에 같은 우편의 다른 받기 요청(다른 난수)을 끝까지 끼워 넣는 연결입니다. */
    class RivalClaimConnection final : public IServiceStoreConnection
    {
    public:
        RivalClaimConnection( MemoryServiceDatabase& database, MailboxStoreLogic::ClaimInput rival )
            : _database{ database }
            , _rival{ std::move( rival ) }
        {
        }

        ServiceStoreResult readRecord( const hashed_string& table, string_view key, ServiceRecord& outRecord ) override { return _database.readRecord( table, key, outRecord ); }

    protected:
        ServiceStoreResult listRecords( const hashed_string& table, const ServiceListQuery& query, vector<ServiceRecord>& outListRecord ) override
        {
            return ServiceStoreTestAccess::listRecords( _database, table, query, outListRecord );
        }
        ServiceStoreResult commit( const ServiceTransaction& transaction, ServiceCommitResult* pOutInfo ) override
        {
            if ( _cutCount == 0 )
            {
                ++_cutCount;
                SW_EXPECT_TRUE( claimEquipment( _database, _rival ) == MailboxResult::Ok );
            }
            return ServiceCommitRunner::commitOnce( _database, transaction, pOutInfo );
        }

    private:
        MemoryServiceDatabase& _database;
        MailboxStoreLogic::ClaimInput _rival;
        int32                  _cutCount{ 0 };
    };
} // namespace

/** @brief [MailboxStoreLogicTest] 수령은 원장을 한 번만 움직인다 — 두 번째 수령은 AlreadyClaimed 이고 잔액이 그대로다(분개 키가 막는다) */
SW_TEST_CASE( MailboxStoreLogicTest, ClaimMovesTheLedgerOnce )
{
    MemoryServiceDatabase database;
    const FixedCapPolicy  policy{ 0 };
    const string          mailKey = sendReward( database, "reward.once", "gold", 50 );
    SW_EXPECT_TRUE( claim( database, kRecipient, mailKey, policy ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( test::LedgerTestUtil::readAccountBalance( database, kRecipient, "gold" ), int64( 50 ) );
    SW_EXPECT_TRUE( claim( database, kRecipient, mailKey, policy ) == MailboxResult::AlreadyClaimed );
    SW_EXPECT_EQUAL( test::LedgerTestUtil::readAccountBalance( database, kRecipient, "gold" ), int64( 50 ) );
}

/** @brief [MailboxStoreLogicTest] 남의 우편은 받을 수도 지울 수도 없다(NotFound — 있는지도 알리지 않는다) */
SW_TEST_CASE( MailboxStoreLogicTest, OtherAccountsSeeNotFound )
{
    MemoryServiceDatabase database;
    const FixedCapPolicy  policy{ 0 };
    const string          mailKey = sendReward( database, "reward.other", "gold", 5 );
    SW_EXPECT_TRUE( claim( database, kStranger, mailKey, policy ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( MailboxStoreLogic::deleteMail( database, kStranger, mailKey ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_EQUAL( test::LedgerTestUtil::readAccountBalance( database, kStranger, "gold" ), int64( 0 ) );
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
    SW_EXPECT_EQUAL( database.countRecords( ServiceMailStore::getMailTable() ), 0 );
}

/** @brief [MailboxStoreLogicTest] 상한을 넘는 수령은 kCapExceeded 이고 우편 · 잔액이 그대로다. 모두 받기는 상한 안의 우편만 받고 나머지를 남긴다 */
SW_TEST_CASE( MailboxStoreLogicTest, CapExceededLeavesTheMail )
{
    MemoryServiceDatabase database;
    const FixedCapPolicy  policy{ 100 };
    const string          small = sendReward( database, "reward.small", "gold", 60 );
    const string          large = sendReward( database, "reward.large", "gold", 90 );
    SW_EXPECT_TRUE( claim( database, kRecipient, small, policy ) == MailboxResult::Ok );
    const uint64 hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( database );
    SW_EXPECT_TRUE( claim( database, kRecipient, large, policy ).hasError( OnlineError::kCapExceeded ) );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( database ), hashBefore );
    SW_EXPECT_EQUAL( test::LedgerTestUtil::readAccountBalance( database, kRecipient, "gold" ), int64( 60 ) );

    MemoryServiceDatabase batch;
    (void)sendReward( batch, "batch.a", "gold", 60 );
    (void)sendReward( batch, "batch.b", "gold", 90 );
    (void)sendReward( batch, "batch.c", "gems", 3 );
    MailboxClaimReply reply;
    SW_EXPECT_TRUE( MailboxStoreLogic::claimAll( batch, kRecipient, kNow + Duration::fromMilliseconds( 1000 ), kClaimed, 1, 16, 500, policy, reply ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( reply._claimedCount, 2 ); // 금 하나 + 보석, 남은 금 우편은 상한에 걸린다
    SW_EXPECT_TRUE( test::LedgerTestUtil::readAccountBalance( batch, kRecipient, "gold" ) <= 100 );
    SW_EXPECT_EQUAL( test::LedgerTestUtil::readAccountBalance( batch, kRecipient, "gems" ), int64( 3 ) );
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
    SW_EXPECT_EQUAL( database.countRecords( ServiceMailStore::getExpiryTable() ), 2 ); // 둘 다 "받은 뒤 보관 기간" 색인 하나씩이다

    const UnixMilliseconds claimedExpiry = kNow + Duration::fromMilliseconds( 1000 ) + kClaimed;
    MailboxSweepStats      stats;
    MailboxStoreLogic::sweepExpired( database, claimedExpiry - Duration::fromMilliseconds( 1 ), 16, {}, stats );
    SW_EXPECT_EQUAL( database.countRecords( ServiceMailStore::getMailTable() ), 2 ); // 원래 만료(+100 초)가 지났어도 받은 우편은 보관 기간까지 남는다

    MailboxStoreLogic::sweepExpired( database, claimedExpiry, 16, {}, stats );
    SW_EXPECT_EQUAL( stats._removedCount, 2 );
    SW_EXPECT_EQUAL( stats._pass._failedCount, 0 );
    SW_EXPECT_EQUAL( database.countRecords( ServiceMailStore::getMailTable() ), 0 );
    SW_EXPECT_EQUAL( database.countRecords( ServiceMailStore::getExpiryTable() ), 0 );
    SW_EXPECT_EQUAL( test::LedgerTestUtil::readAccountBalance( database, kRecipient, "gold" ), int64( 12 ) );
    SW_EXPECT_TRUE( claim( database, kRecipient, expiring, policy ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_EQUAL( test::LedgerTestUtil::readAccountBalance( database, kRecipient, "gold" ), int64( 12 ) );
}

/** @brief [MailboxStoreLogicTest] 받은 우편을 사용자가 지우면 보관 기간 색인도 함께 지워진다. 보관 기간이 없는 수령은 거절된다(설정 필수 값) */
SW_TEST_CASE( MailboxStoreLogicTest, ClaimedMailDeleteAndMissingRetention )
{
    MemoryServiceDatabase database;
    const FixedCapPolicy  policy{ 0 };
    const string          mailKey = sendReward( database, "reward.delete", "gold", 3 );
    MailboxStoreLogic::ClaimInput input;
    input._mailKey   = mailKey;
    input._accountID = kRecipient;
    input._now       = kNow + Duration::fromMilliseconds( 1000 );
    MailboxClaimReply reply;
    SW_EXPECT_TRUE( MailboxStoreLogic::claim( database, input, policy, reply ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( test::LedgerTestUtil::readAccountBalance( database, kRecipient, "gold" ), int64( 0 ) );

    SW_EXPECT_TRUE( claim( database, kRecipient, mailKey, policy ) == MailboxResult::Ok );
    SW_EXPECT_TRUE( MailboxStoreLogic::deleteMail( database, kRecipient, mailKey ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( database.countRecords( ServiceMailStore::getMailTable() ), 0 );
    SW_EXPECT_EQUAL( database.countRecords( ServiceMailStore::getExpiryTable() ), 0 );
}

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
    SW_EXPECT_EQUAL( size_t{ 0 }, countRecords( database, ServiceMailStore::getMailTable() ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, countRecords( database, ServiceMailStore::getSentTable() ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, countRecords( database, ServiceMailStore::getExpiryTable() ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, countRecords( database, ServiceMailStore::getNotificationTable() ) );
    vector<LedgerBalance> listEscrow;
    SW_REQUIRE_TRUE( LedgerStore::listBalances( database, ServiceMailStore::makeEscrowHolder( playerMail ), listEscrow ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listEscrow.empty() );
    SW_EXPECT_EQUAL( int64( 0 ), test::LedgerTestUtil::readAccountBalance( database, kStranger, "gold" ) );                                                                      // 받는 사람이 지워졌다 — 맡긴 것은 소각이지 반송이 아니다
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
    LedgerStore::stageAccountDeletion( kStranger, ( kNow + Duration::fromMilliseconds( 1 ) ).count(), deletion );
    SW_REQUIRE_TRUE( database.commit( deletion ) == ServiceStoreResult::Ok );

    MailboxSweepStats stats;
    MailboxStoreLogic::sweepExpired( database, kNow + Duration::fromMilliseconds( 6000 ), 16, {}, stats );
    SW_EXPECT_EQUAL( 0, stats._pass._failedCount );
    SW_EXPECT_EQUAL( 0, stats._returnedCount );
    SW_EXPECT_EQUAL( 1, stats._discardedCount );
    SW_EXPECT_EQUAL( size_t{ 0 }, countRecords( database, ServiceMailStore::getExpiryTable() ) );
    vector<LedgerBalance> listEscrow;
    SW_REQUIRE_TRUE( LedgerStore::listBalances( database, ServiceMailStore::makeEscrowHolder( playerMail ), listEscrow ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listEscrow.empty() );
}

/**
 * @brief [MailboxStoreLogicTest] 만료 색인 머리에 정리할 수 없는 우편이 있어도 다음 묶음이 그 뒤에서 잇고, 한 바퀴에 한 번만 시도해 남긴 수를 센다. 키 형식이 틀린 줄은 지운다
 * @details 변이: 커서를 넘기지 않으면 묶음 1 이 남은 줄만 되풀이해 받은 우편이 남고, 실패한 시도를 상한에 세지 않으면(옛 코드) 두 번째 묶음이 한 번에 뒤까지 지워 진다.
 */
SW_TEST_CASE( MailboxStoreLogicTest, SweepPassContinuesBehindStuckEntries )
{
    MemoryServiceDatabase database;
    const FixedCapPolicy  policy{ 0 };
    const string          claimed = sendReward( database, "reward.behind", "gold", 5 );
    SW_REQUIRE_TRUE( claim( database, kRecipient, claimed, policy ) == MailboxResult::Ok );
    const string stuck = sendFromPlayer( database, kStranger, kRecipient, "player.stuck", 30, kNow + Duration::fromMilliseconds( 500 ) );
    SW_REQUIRE_TRUE( LedgerStore::burnEscrow( database, ServiceMailStore::makeEscrowHolder( stuck ), "test/burn.", kNow ) == ServiceStoreResult::Ok ); // 맡긴 첨부가 없어 돌려주기가 늘 진다
    ServiceTransaction malformed;
    malformed.put( ServiceMailStore::getExpiryTable(), "-malformed" ); // 저장소 키 글자 가운데 `-` 는 시각 키보다 앞에 놓인다(`ServiceTransaction::isValidKey`)
    SW_REQUIRE_TRUE( database.commit( malformed ) == ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t{ 3 }, countRecords( database, ServiceMailStore::getExpiryTable() ) );

    const UnixMilliseconds now = kNow + Duration::fromMilliseconds( 1000 ) + kClaimed;
    MailboxSweepStats      stats;
    MailboxStoreLogic::sweepExpired( database, now, 1, {}, stats ); // 틀린 줄만 지운다
    SW_EXPECT_EQUAL( size_t{ 2 }, countRecords( database, ServiceMailStore::getExpiryTable() ) );
    SW_EXPECT_EQUAL( 0, stats._pass._failedCount );
    SW_REQUIRE_TRUE( stats._pass.hasMore() );

    ServiceTTLDuePass pass = stats._pass;
    MailboxStoreLogic::sweepExpired( database, now, 1, pass, stats ); // 돌려주지 못한 우편 하나로 묶음이 찬다
    SW_EXPECT_EQUAL( 1, stats._pass._failedCount );
    SW_EXPECT_EQUAL( 0, stats._removedCount );
    SW_REQUIRE_TRUE( stats._pass.hasMore() );

    pass = stats._pass;
    MailboxStoreLogic::sweepExpired( database, now, 2, pass, stats );
    SW_EXPECT_EQUAL( 1, stats._removedCount );
    SW_EXPECT_FALSE( stats._pass.hasMore() );
    SW_EXPECT_EQUAL( 1, stats._pass._failedCount ); // 바퀴 전체의 수다 - 예약 회차가 이것으로 실패를 적는다
    SW_EXPECT_EQUAL( size_t{ 1 }, countRecords( database, ServiceMailStore::getExpiryTable() ) );

    pass = stats._pass;
    MailboxStoreLogic::sweepExpired( database, now, 2, pass, stats ); // 새 바퀴는 0 부터 센다
    SW_EXPECT_EQUAL( 1, stats._pass._failedCount );
}

/**
 * @brief [MailboxStoreLogicTest] 다른 계정이 맡긴 이전 불가 자산은 받지 못한다 — 수령 · 모두 받기가 거절되고 원장이 그대로이며, 만료가 보낸 계정에 돌려준다.
 *        발행 재원(보상 우편)의 같은 자산은 계정 사이 이동이 아니라 받는다.
 */
SW_TEST_CASE( MailboxStoreLogicTest, NonTransferablePlayerMailIsNotClaimed )
{
    MemoryServiceDatabase  database;
    const NoTransferPolicy policy;
    const string           playerMail = sendFromPlayer( database, kStranger, kRecipient, "player.paid", 30, kNow + Duration::fromMilliseconds( 5000 ) );
    const uint64           hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( database );
    SW_EXPECT_TRUE( claim( database, kRecipient, playerMail, policy ).hasError( OnlineError::kInvalidRequest ) );
    MailboxClaimReply reply;
    SW_EXPECT_TRUE( MailboxStoreLogic::claimAll( database, kRecipient, kNow + Duration::fromMilliseconds( 1000 ), kClaimed, 1, 16, 500, policy, reply ).hasError( OnlineError::kInvalidRequest ) );
    SW_EXPECT_EQUAL( 0, reply._claimedCount );
    SW_EXPECT_EQUAL( MemoryServiceDatabaseTestAccess::computeContentHash( database ), hashBefore );
    SW_EXPECT_EQUAL( int64( 0 ), test::LedgerTestUtil::readAccountBalance( database, kRecipient, "gold" ) );

    MailboxSweepStats stats;
    MailboxStoreLogic::sweepExpired( database, kNow + Duration::fromMilliseconds( 6000 ), 16, {}, stats );
    SW_EXPECT_EQUAL( 1, stats._returnedCount );
    SW_EXPECT_EQUAL( int64( 30 ), test::LedgerTestUtil::readAccountBalance( database, kStranger, "gold" ) );

    const string reward = sendReward( database, "reward.paid", "gold", 5 );
    SW_EXPECT_TRUE( claim( database, kRecipient, reward, policy ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( int64( 5 ), test::LedgerTestUtil::readAccountBalance( database, kRecipient, "gold" ) );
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
    SW_EXPECT_TRUE( MailboxStoreLogic::claimAll( database, kRecipient, kNow + Duration::fromMilliseconds( 1000 ), kClaimed, 1, 16, 500, policy, reply ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( 3, reply._claimedCount );
    SW_EXPECT_FALSE( reply._bMoreRemaining );
    SW_EXPECT_EQUAL( test::LedgerTestUtil::readAccountBalance( database, kRecipient, "gold" ), int64( 30 ) );
}

/** @brief [MailboxStoreLogicTest] 캠페인을 읽은 뒤 커밋 전에 운영자가 끝낸 캠페인은 지급하지 않는다 — 캠페인 읽기가 커밋 조건이라 다시 읽고 Expired 다(감사 "다음 할 일" 5 번) */
SW_TEST_CASE( MailboxStoreLogicTest, CampaignEndedBetweenReadAndCommitIsNotPaid )
{
    MemoryServiceDatabase database;
    ServiceTransaction    create;
    SW_REQUIRE_TRUE( ServiceMailCampaign::stageCreate( makeCampaign( kNow + Duration::fromMilliseconds( 100000 ) ), create ) );
    SW_REQUIRE_TRUE( database.commit( create ) == ServiceStoreResult::Ok );

    CampaignEndingConnection connection( database );
    MailboxStoreLogic::ClaimInput input;
    input._mailKey          = MailboxCampaignMailKey{ kCampaignID }.str();
    input._type             = MailboxMailType::Campaign;
    input._accountID        = kRecipient;
    input._now              = kNow + Duration::fromMilliseconds( 1000 ); // 끼운 일이 끝 시각을 kNow + Duration::fromMilliseconds( 500 ) 으로 당긴다
    input._claimedRetention = kClaimed;
    MailboxClaimReply    reply;
    const FixedCapPolicy policy{ 0 };
    SW_EXPECT_TRUE( MailboxStoreLogic::claim( connection, input, policy, reply ) == MailboxResult::Expired );
    SW_EXPECT_EQUAL( int64( 0 ), test::LedgerTestUtil::readAccountBalance( database, kRecipient, "gold" ) );
}

/** @brief [MailboxStoreLogicTest] 소포는 도착 전에는 받는 쪽에 없고, 같은 멱등 키의 재전송은 다시 옮기지 않으며, 도착 뒤 한 번 받는다 */
SW_TEST_CASE( MailboxStoreLogicTest, ParcelArrivesOnceAndReplayDoesNotCharge )
{
    ParcelFixture                  fixture;
    const MailboxParcelRequest request = ParcelFixture::makeRequest( "recipient", 20 );
    SW_REQUIRE_TRUE( fixture.send( request, 1 ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( int64( 74 ), test::LedgerTestUtil::readAccountBalance( fixture._database, kSender, "gold" ) ); // 100 - 20 - (5 + 1)
    const uint64 hashAfter = MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database );
    SW_EXPECT_TRUE( fixture.send( request, 1 ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( hashAfter, MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database ) );

    SW_EXPECT_TRUE( fixture.list( kRecipient, kNow ).empty() );
    const vector<MailView> listArrived = fixture.list( kRecipient, kArrived );
    SW_REQUIRE_EQUAL( size_t( 1 ), listArrived.size() );
    SW_EXPECT_TRUE( fixture.claimAt( kRecipient, listArrived[0]._mailKey, kNow ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( fixture.claimAt( kStranger, listArrived[0]._mailKey, kArrived ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( fixture.claimAt( kRecipient, listArrived[0]._mailKey, kArrived ) == MailboxResult::Ok );
    SW_EXPECT_TRUE( fixture.claimAt( kRecipient, listArrived[0]._mailKey, kArrived ) == MailboxResult::AlreadyClaimed );
    SW_EXPECT_EQUAL( int64( 20 ), test::LedgerTestUtil::readAccountBalance( fixture._database, kRecipient, "gold" ) );
}

/** @brief [MailboxStoreLogicTest] 차단 · 모르는 차단 상태 · 모르는 이름 · 자기 자신 · 이전 불가 · 잔액 부족 · 하루 상한은 거절하고 아무것도 옮기지 않는다 */
SW_TEST_CASE( MailboxStoreLogicTest, ParcelRefusalsMoveNothing )
{
    ParcelFixture fixture;
    const uint64  hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database );
    SW_EXPECT_TRUE( fixture.send( ParcelFixture::makeRequest( "nobody", 1 ), 1 ) == MailboxResult::UnknownRecipient );
    SW_EXPECT_TRUE( fixture.send( ParcelFixture::makeRequest( "sender", 1 ), 2 ) == MailboxResult::UnknownRecipient );
    SW_EXPECT_TRUE( fixture.send( ParcelFixture::makeRequest( "recipient", 100 ), 3 ) == MailboxResult::NotEnoughFunds ); // 첨부는 되지만 요금이 모자란다
    SW_EXPECT_TRUE( fixture.send( ParcelFixture::makeRequest( "recipient", 0 ), 4 ).hasError( OnlineError::kInvalidRequest ) );
    // 어느 쪽이 막았든 없는 이름과 같은 답이다. 재원이 모자란 소포도 같아야 재원 답으로 막음을 알아내지 못한다
    for ( const pair<AccountID, AccountID>& blocked : { make_pair( AccountID{ kRecipient }, AccountID{ kSender } ), make_pair( AccountID{ kSender }, AccountID{ kRecipient } ) } )
    {
        fixture._blocks._listBlocked = { blocked };
        SW_EXPECT_TRUE( fixture.send( ParcelFixture::makeRequest( "recipient", 1 ), 5 ) == MailboxResult::UnknownRecipient );
        SW_EXPECT_TRUE( fixture.send( ParcelFixture::makeRequest( "recipient", 100 ), 5 ) == MailboxResult::UnknownRecipient );
    }
    fixture._blocks._bReadFails = true;
    SW_EXPECT_TRUE( fixture.send( ParcelFixture::makeRequest( "pal", 1 ), 6 ).hasError( OnlineError::kUnavailable ) );
    fixture._blocks._bReadFails = false;

    const NoTransferPolicy   paidOnly;
    const MailboxStoreLogic::ParcelInput input{ fixture._policy, fixture._nameIndex, nullptr, kSender, 1, 7, kNow, 999 };
    MailboxParcelReply       reply;
    SW_EXPECT_TRUE( MailboxStoreLogic::sendParcel( fixture._database, ParcelFixture::makeRequest( "pal", 1 ), input, paidOnly, reply ) == MailboxResult::NotTradable );
    SW_EXPECT_EQUAL( hashBefore, MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database ) );

    SW_EXPECT_TRUE( fixture.send( ParcelFixture::makeRequest( "pal", 1 ), 8 ) == MailboxResult::Ok );
    SW_EXPECT_TRUE( fixture.send( ParcelFixture::makeRequest( "pal", 1 ), 9 ) == MailboxResult::Ok );
    SW_EXPECT_TRUE( fixture.send( ParcelFixture::makeRequest( "pal", 1 ), 10 ) == MailboxResult::Ok );
    SW_EXPECT_TRUE( fixture.send( ParcelFixture::makeRequest( "pal", 1 ), 11 ) == MailboxResult::SendLimitReached );
    SW_EXPECT_EQUAL( int64( 79 ), test::LedgerTestUtil::readAccountBalance( fixture._database, kSender, "gold" ) ); // 세 번 * (1 + 6)
}

/** @brief [MailboxStoreLogicTest] 착불은 모두 받기가 건너뛰고, 요금이 모자라면 받지 못하며, 낼 수 있으면 첨부와 함께 한 번에 옮긴다 */
SW_TEST_CASE( MailboxStoreLogicTest, ParcelCashOnDeliveryIsPaidAtClaim )
{
    ParcelFixture            fixture;
    MailboxParcelRequest request = ParcelFixture::makeRequest( "recipient", 3 );
    request._bCashOnDelivery     = SW_TRUE;
    SW_REQUIRE_TRUE( fixture.send( request, 1 ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( int64( 97 ), test::LedgerTestUtil::readAccountBalance( fixture._database, kSender, "gold" ) ); // 보낼 때는 요금이 없다
    const vector<MailView> listArrived = fixture.list( kRecipient, kArrived );
    SW_REQUIRE_EQUAL( size_t( 1 ), listArrived.size() );
    SW_EXPECT_EQUAL( int64( 6 ), listArrived[0]._feeDue._amount );

    MailboxClaimReply reply;
    (void)MailboxStoreLogic::claimAll( fixture._database, kRecipient, kArrived, kClaimed, 1, 16, 500, fixture._ledgerPolicy, reply );
    SW_EXPECT_EQUAL( 0, reply._claimedCount );
    const uint64 hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database );
    SW_EXPECT_TRUE( fixture.claimAt( kRecipient, listArrived[0]._mailKey, kArrived ) == MailboxResult::NotEnoughFunds ); // 받는 금화 3 만으로는 요금 6 을 못 낸다
    SW_EXPECT_EQUAL( hashBefore, MemoryServiceDatabaseTestAccess::computeContentHash( fixture._database ) );

    (void)sendReward( fixture._database, "reward.cod", "gold", 4 );
    for ( const MailView& mail : fixture.list( kRecipient, kArrived ) )
    {
        if ( mail._titleKey == "mail.reward" )
            (void)fixture.claimAt( kRecipient, mail._mailKey, kArrived );
    }
    SW_EXPECT_TRUE( fixture.claimAt( kRecipient, listArrived[0]._mailKey, kArrived ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( int64( 1 ), test::LedgerTestUtil::readAccountBalance( fixture._database, kRecipient, "gold" ) ); // 4 + 3 - 6
}

/** @brief [MailboxStoreLogicTest] 잃은 소포는 첨부와 요금을 소각하고 보낸 쪽에 알림만 남긴다. 보험 소포는 잃지 않는다 */
SW_TEST_CASE( MailboxStoreLogicTest, ParcelLossBurnsAndInsurancePrevents )
{
    ParcelFixture fixture;
    fixture._policy._lossPermille = 1000;
    SW_REQUIRE_TRUE( fixture.send( ParcelFixture::makeRequest( "recipient", 20 ), 1, 0 ) == MailboxResult::Ok );
    SW_EXPECT_TRUE( fixture.list( kRecipient, kArrived ).empty() );
    const vector<MailView> listLostMail = fixture.list( kSender, kArrived );
    SW_REQUIRE_EQUAL( size_t( 1 ), listLostMail.size() );
    SW_EXPECT_EQUAL( string( "mail.parcel.lost" ), listLostMail[0]._titleKey );
    SW_EXPECT_EQUAL( int64( 74 ), test::LedgerTestUtil::readAccountBalance( fixture._database, kSender, "gold" ) );

    MailboxParcelRequest insured = ParcelFixture::makeRequest( "recipient", 20 );
    insured._bInsured            = SW_TRUE;
    SW_REQUIRE_TRUE( fixture.send( insured, 2, 0 ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture.list( kRecipient, kArrived ).size() );
}

/** @brief [MailboxStoreLogicTest] 받는 쪽만 돌려보낼 수 있고, 돌려보내면 첨부가 보낸 계정에 한 번 돌아온다 */
SW_TEST_CASE( MailboxStoreLogicTest, ParcelReturnGoesBackOnce )
{
    ParcelFixture fixture;
    SW_REQUIRE_TRUE( fixture.send( ParcelFixture::makeRequest( "recipient", 20 ), 1 ) == MailboxResult::Ok );
    const string                mailKey = fixture.list( kRecipient, kArrived )[0]._mailKey;
    vector<LedgerBalanceChange> listChange;
    SW_EXPECT_TRUE( MailboxStoreLogic::returnParcel( fixture._database, kSender, mailKey, kArrived, listChange ).hasError( OnlineError::kNotFound ) );
    SW_EXPECT_TRUE( MailboxStoreLogic::returnParcel( fixture._database, kRecipient, mailKey, kNow, listChange ).hasError( OnlineError::kNotFound ) );
    SW_REQUIRE_TRUE( MailboxStoreLogic::returnParcel( fixture._database, kRecipient, mailKey, kArrived, listChange ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( int64( 94 ), test::LedgerTestUtil::readAccountBalance( fixture._database, kSender, "gold" ) ); // 요금은 돌려주지 않는다
    SW_EXPECT_FALSE( listChange.empty() );
    SW_EXPECT_TRUE( MailboxStoreLogic::returnParcel( fixture._database, kRecipient, mailKey, kArrived, listChange ).hasError( OnlineError::kNotFound ) );
    MailboxSweepStats stats;
    MailboxStoreLogic::sweepExpired( fixture._database, kNow + Duration::fromMilliseconds( 200000 ), 16, {}, stats );
    SW_EXPECT_EQUAL( int64( 94 ), test::LedgerTestUtil::readAccountBalance( fixture._database, kSender, "gold" ) );
}

/** @brief [MailboxStoreLogicTest] 모두 받기 한 번의 우편 수는 설정이 정한다 — 상한을 1 로 주면 하나만 받고 남았다고 알린다 */
SW_TEST_CASE( MailboxStoreLogicTest, ClaimAllCountComesFromSettings )
{
    MemoryServiceDatabase database;
    const FixedCapPolicy  policy{ 100 };
    (void)sendReward( database, "one.a", "gems", 1 );
    (void)sendReward( database, "one.b", "gems", 1 );
    MailboxClaimReply reply;
    SW_EXPECT_TRUE( MailboxStoreLogic::claimAll( database, kRecipient, kNow + Duration::fromMilliseconds( 1000 ), kClaimed, 1, 1, 500, policy, reply ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( reply._claimedCount, 1 );
    SW_EXPECT_TRUE( reply._bMoreRemaining == SW_TRUE );
}

/** @brief [MailboxStoreLogicTest] 장비 첨부는 받을 때 개체로 발행된다. 난수 없이는 받지 못하고, 새 난수를 뽑은 재시도는 AlreadyClaimed 이며 개체가 늘지 않는다(우편 · 캠페인) */
SW_TEST_CASE( MailboxStoreLogicTest, EquipmentMailIssuesInstancesOnce )
{
    MemoryServiceDatabase mail;
    const string          mailKey    = sendReward( mail, "reward.equip", kEquipment, 2 );
    const uint64          hashBefore = MemoryServiceDatabaseTestAccess::computeContentHash( mail );
    // 난수는 요청이 아니라 서버(`MailboxService` 의 `SecureRandom`)가 뽑는다. 없는 것은 요청 잘못이 아니라 `toResult( LedgerResult::Invalid )` 의 `kUnavailable` 이다
    SW_EXPECT_TRUE( claimEquipment( mail, makeEquipmentClaim( mailKey, MailboxMailType::Account, 0 ) ).hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( hashBefore, MemoryServiceDatabaseTestAccess::computeContentHash( mail ) );
    SW_REQUIRE_TRUE( claimEquipment( mail, makeEquipmentClaim( mailKey, MailboxMailType::Account, 5 ) ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( 2, test::LedgerTestUtil::countAccountItems( mail, kRecipient ) );
    SW_EXPECT_EQUAL( int64( 0 ), test::LedgerTestUtil::readAccountBalance( mail, kRecipient, kEquipment ) ); // 수량으로는 들어가지 않는다
    const uint64 hashClaimed = MemoryServiceDatabaseTestAccess::computeContentHash( mail );
    SW_EXPECT_TRUE( claimEquipment( mail, makeEquipmentClaim( mailKey, MailboxMailType::Account, 6 ) ) == MailboxResult::AlreadyClaimed );
    SW_EXPECT_EQUAL( hashClaimed, MemoryServiceDatabaseTestAccess::computeContentHash( mail ) );

    MemoryServiceDatabase campaign;
    const string          campaignKey = createEquipmentCampaign( campaign );
    SW_REQUIRE_TRUE( claimEquipment( campaign, makeEquipmentClaim( campaignKey, MailboxMailType::Campaign, 5 ) ) == MailboxResult::Ok );
    SW_EXPECT_TRUE( claimEquipment( campaign, makeEquipmentClaim( campaignKey, MailboxMailType::Campaign, 6 ) ) == MailboxResult::AlreadyClaimed );
    SW_EXPECT_EQUAL( 2, test::LedgerTestUtil::countAccountItems( campaign, kRecipient ) );
}

/**
 * @brief [MailboxStoreLogicTest] 같은 장비 우편을 두 요청이 함께 받으면 하나만 발행하고 늦은 쪽은 AlreadyClaimed 다
 * @details 요청마다 난수가 달라 늦은 쪽의 분개는 재생이 아니라 다른 내용이다. 변이: 그 답을 그대로 돌려주면 이미 받은 우편이 잘못된 요청으로 보인다.
 */
SW_TEST_CASE( MailboxStoreLogicTest, RivalEquipmentClaimsIssueOnce )
{
    MemoryServiceDatabase mail;
    const string          mailKey = sendReward( mail, "reward.rival", kEquipment, 2 );
    RivalClaimConnection  mailConnection( mail, makeEquipmentClaim( mailKey, MailboxMailType::Account, 5 ) );
    SW_EXPECT_TRUE( claimEquipment( mailConnection, makeEquipmentClaim( mailKey, MailboxMailType::Account, 6 ) ) == MailboxResult::AlreadyClaimed );
    SW_EXPECT_EQUAL( 2, test::LedgerTestUtil::countAccountItems( mail, kRecipient ) );

    MemoryServiceDatabase campaign;
    const string          campaignKey = createEquipmentCampaign( campaign );
    RivalClaimConnection  campaignConnection( campaign, makeEquipmentClaim( campaignKey, MailboxMailType::Campaign, 5 ) );
    SW_EXPECT_TRUE( claimEquipment( campaignConnection, makeEquipmentClaim( campaignKey, MailboxMailType::Campaign, 6 ) ) == MailboxResult::AlreadyClaimed );
    SW_EXPECT_EQUAL( 2, test::LedgerTestUtil::countAccountItems( campaign, kRecipient ) );
}

/** @brief [MailboxStoreLogicTest] 모두 받기는 난수 하나로 우편마다 다른 개체를 낸다. 같은 난수를 그대로 쓰면 둘째 우편의 id 가 겹쳐 원장이 거절한다 */
SW_TEST_CASE( MailboxStoreLogicTest, ClaimAllIssuesDistinctEquipment )
{
    MemoryServiceDatabase database;
    (void)sendReward( database, "equip.a", kEquipment, 1 );
    (void)sendReward( database, "equip.b", kEquipment, 1 );
    MailboxClaimReply reply;
    SW_EXPECT_TRUE( MailboxStoreLogic::claimAll( database, kRecipient, kNow + Duration::fromMilliseconds( 1000 ), kClaimed, 5, 16, 500, test::OpenLedgerPolicy::get(), reply ) == MailboxResult::Ok );
    SW_EXPECT_EQUAL( 2, reply._claimedCount );
    SW_EXPECT_EQUAL( 2, test::LedgerTestUtil::countAccountItems( database, kRecipient ) );
}

SW_TEST_FILE_END()
