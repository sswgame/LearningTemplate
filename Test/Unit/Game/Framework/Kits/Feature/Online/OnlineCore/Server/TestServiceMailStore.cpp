#include "pch.h"

#include "Core/Serialization/ByteOrderCodec.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/LedgerAuditReport.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/OpenLedgerPolicy.h"
#include "Unit/Game/Framework/Runtime/Online/Ledger/Server/LedgerTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Mail/Server/ServiceMailStoreTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestServiceMailStore )

// ServiceMailTest — 우편 넣기(보상 · 플레이어 첨부 맡김), 멱등 키 재전송, 새 우편 알림이 한 번만 나가는지, 보낸 기록의 보존 기간 쓸기. (nogpu)

namespace
{
    constexpr uint64               kSender    = 11;
    constexpr uint64               kRecipient = 22;
    constexpr sw::UnixMilliseconds kNow{ 1700000000000ll };

    sw::ServiceMailMessage makeReward( sw::string_view idempotencyKey, int64 amount )
    {
        sw::ServiceMailMessage message;
        message._listAttachment.push_back( sw::LedgerAssetAmount{ *sw::LedgerAssetID::tryParse( "gold" ), amount } );
        message._titleKey           = "mail.reward";
        message._idempotencyKey     = sw::string( idempotencyKey );
        message._fundingHolder      = sw::LedgerHolder::makeMint();
        message._recipientAccountID = kRecipient;
        message._created            = kNow;
        return message;
    }

    sw::LedgerResult send( sw::MemoryServiceDatabase& database, const sw::ServiceMailMessage& message, sw::string& outMailKey, bool& outbReplayed )
    {
        sw::ServiceTransaction transaction;
        const sw::LedgerResult staged = sw::ServiceMailStore::stageSend( database, message, transaction, outMailKey, outbReplayed );
        if ( staged != sw::LedgerResult::Ok || outbReplayed )
            return staged;
        return database.commit( transaction ) == sw::ServiceStoreResult::Ok ? sw::LedgerResult::Ok : sw::LedgerResult::Unavailable;
    }

    /** @brief `kSender` 가 제 금을 맡겨 `kRecipient` 에게 보내는 우편입니다. */
    sw::ServiceMailMessage makePlayerMail( sw::string_view idempotencyKey, int64 amount )
    {
        sw::ServiceMailMessage message = makeReward( idempotencyKey, amount );
        message._fundingHolder         = sw::LedgerHolder::makeAccount( kSender );
        message._instigatorID          = kSender;
        message._instigatorType        = sw::LedgerInstigatorType::Player;
        return message;
    }

    /** @brief `kSender` 가 `kRecipient` 에게 보내는 판정입니다. 받는 쪽의 차단이 @p peerState 입니다. */
    sw::AccountContact makeContact( sw::AccountBlockState peerState ) { return sw::AccountContact{ kSender, kRecipient, sw::AccountBlockState::NotBlocked, peerState }; }

    void grantGold(sw::MemoryServiceDatabase& database, uint64 accountID, int64 amount )
    {
        sw::test::LedgerTestUtil::grant( database, sw::test::OpenLedgerPolicy::get(), accountID, "gold", amount, "test/grant" );
    }
} // namespace

/**
 * @brief [ServiceMailTest] 보상 우편은 레코드 · 알림을 남기고, 같은 멱등 키로 다시 보내면 새 우편 없이 재생이다. 알림은 한 번만 가져간다
 */
SW_TEST_CASE( ServiceMailTest, RewardMailIsSentOnce )
{
    sw::MemoryServiceDatabase    database;
    const sw::ServiceMailMessage reward = makeReward( "reward.quest1.22", 50 );
    sw::string                   mailKey;
    bool                         bReplayed = false;
    SW_REQUIRE_TRUE( send( database, reward, mailKey, bReplayed ) == sw::LedgerResult::Ok );
    SW_EXPECT_FALSE( bReplayed );
    const int32 mailCount = database.countRecords( sw::ServiceMailStore::getMailTable() );
    SW_EXPECT_EQUAL( 1, mailCount );

    uint64 recipient = 0;
    SW_EXPECT_TRUE( sw::ServiceMailStore::parseRecipient( mailKey, recipient ) );
    SW_EXPECT_EQUAL( kRecipient, recipient );
    sw::ServiceRecord stored;
    SW_REQUIRE_TRUE( database.readRecord( sw::ServiceMailStore::getMailTable(), mailKey, stored ) == sw::ServiceStoreResult::Ok );
    sw::ServiceMailStore::Record record;
    SW_REQUIRE_TRUE( sw::ServiceMailStore::decodeRecord( stored, record ) );
    SW_EXPECT_EQUAL( reward._titleKey, record._message._titleKey );
    SW_REQUIRE_EQUAL( size_t( 1 ), record._message._listAttachment.size() );
    SW_EXPECT_EQUAL( int64( 50 ), record._message._listAttachment[0]._amount );

    sw::string again;
    SW_REQUIRE_TRUE( send( database, reward, again, bReplayed ) == sw::LedgerResult::Ok );
    SW_EXPECT_TRUE( bReplayed );
    SW_EXPECT_EQUAL( mailCount, database.countRecords( sw::ServiceMailStore::getMailTable() ) );

    sw::vector<sw::ServiceMailNotification> listNotification;
    SW_REQUIRE_TRUE( sw::ServiceMailStore::claimNotifications( database, kNow, 10, listNotification ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( size_t( 1 ), listNotification.size() );
    SW_REQUIRE_TRUE( sw::ServiceMailStore::claimNotifications( database, kNow, 10, listNotification ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( listNotification.empty() );
}

/**
 * @brief [ServiceMailTest] 우편을 읽어 고쳐 쓰면(읽음 · 수령 처리) 새 빌드가 더한 모르는 칸이 그대로 남는다
 * @details 결함: decodeRecord 가 _message · _state 만 옮기고 encodeRecord 가 빈 칸으로 새 레코드를 지어, 순차 배포 중 옛 빌드가 고쳐 쓰면 새 칸이 지워졌다.
 */
SW_TEST_CASE( ServiceMailTest, RewriteKeepsUnknownProperties )
{
    sw::MemoryServiceDatabase    database;
    sw::ServiceMailStoreRecord   newer;
    const sw::ServiceMailMessage reward = makeReward( "reward.quest2.22", 5 );
    newer._message                      = reward;
    sw::vector<uint8> fieldBytes;
    sw::ByteOrderCodec::appendUint32( fieldBytes, 7u );
    newer._unknownProperties._listValue.push_back( sw::SchemaOrphanValue::makeBinary( {}, sw::hashed_string( "_newerField" ).getHash(), 0, fieldBytes.data(),
                                                                                       static_cast<uint32>( fieldBytes.size() ), sw::kCurrentBinaryWireVersion ) );
    sw::ServiceTransaction write;
    write.put( sw::ServiceMailStore::getMailTable(), "mail/1", newer, sw::ServiceRecord::kAbsentVersion );
    SW_REQUIRE_TRUE( database.commit( write ) == sw::ServiceStoreResult::Ok );

    sw::ServiceRecord raw;
    SW_REQUIRE_TRUE( database.readRecord( sw::ServiceMailStore::getMailTable(), "mail/1", raw ) == sw::ServiceStoreResult::Ok );
    sw::ServiceMailStore::Record record;
    SW_REQUIRE_TRUE( sw::ServiceMailStore::decodeRecord( raw, record ) );
    record._state = sw::ServiceMailState::Read;
    sw::ServiceTransaction rewrite;
    rewrite.put( sw::ServiceMailStore::getMailTable(), "mail/1", sw::ServiceMailStore::encodeRecord( record ), raw._version );
    SW_REQUIRE_TRUE( database.commit( rewrite ) == sw::ServiceStoreResult::Ok );

    sw::ServiceMailStoreRecord rewritten;
    SW_REQUIRE_TRUE( sw::ServiceMailStore::getMailTable().read( database, "mail/1", rewritten ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( rewritten._state == sw::ServiceMailState::Read );
    SW_EXPECT_EQUAL( size_t( 1 ), rewritten._unknownProperties._listValue.size() );
}

/**
 * @brief [ServiceMailTest] 읽을 수 없는 알림 줄은 오류 로그와 함께 지우고 뒤 알림을 보낸다.
 * @details 결함: 깨진 줄 하나가 묶음 전체를 Invalid 로 돌려, 그 줄이 맨 앞에 남는 동안 모든 새 우편 알림이 멈췄다.
 */
SW_TEST_CASE( ServiceMailTest, UnreadableNotificationDoesNotBlockTheRest )
{
    SW_EXPECT_LOG( "ServiceMailStore.NotificationUnreadable" );
    sw::MemoryServiceDatabase database;
    sw::ServiceTransaction    broken;
    sw::ServiceStoreTestAccess::putBytes( broken, sw::ServiceMailStore::getNotificationTable(), "0", sw::vector<uint8>{ 0xFF } ); // TTL 색인 키 모양이 아니고 맨 앞에 선다
    SW_REQUIRE_TRUE( database.commit( broken ) == sw::ServiceStoreResult::Ok );
    sw::string mailKey;
    bool       bReplayed = false;
    SW_REQUIRE_TRUE( send( database, makeReward( "reward.quest2.22", 5 ), mailKey, bReplayed ) == sw::LedgerResult::Ok );

    sw::vector<sw::ServiceMailNotification> listNotification;
    SW_REQUIRE_TRUE( sw::ServiceMailStore::claimNotifications( database, kNow, 10, listNotification ) == sw::ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), listNotification.size() );
    SW_EXPECT_EQUAL( mailKey, listNotification[0]._mailKey );
    SW_EXPECT_EQUAL( kRecipient, listNotification[0]._recipientAccountID );
    SW_EXPECT_EQUAL( 0, database.countRecords( sw::ServiceMailStore::getNotificationTable() ) );
}

/**
 * @brief [ServiceMailTest] 플레이어가 보낸 첨부는 보낸 계정에서 우편 맡김으로 옮겨지고, 모자라면 아무것도 붙이지 않는다. 감사는 균형이다
 */
SW_TEST_CASE( ServiceMailTest, PlayerAttachmentsGoToEscrow )
{
    sw::MemoryServiceDatabase database;
    grantGold( database, kSender, 30 );

    sw::ServiceMailMessage gift = makePlayerMail( "gift.1", 20 );
    gift._expiryAction          = sw::ServiceMailExpiryAction::ReturnToSender;
    sw::string             mailKey;
    bool                   bReplayed = false;
    sw::ServiceTransaction sending;
    SW_REQUIRE_TRUE( sw::ServiceMailStore::stagePlayerSend( database, makeContact( sw::AccountBlockState::NotBlocked ), gift, sending, mailKey, bReplayed ) == sw::LedgerResult::Ok );
    SW_REQUIRE_TRUE( database.commit( sending ) == sw::ServiceStoreResult::Ok );

    SW_EXPECT_EQUAL( int64( 10 ), sw::test::LedgerTestUtil::readAccountBalance( database, kSender, "gold" ) );
    sw::LedgerBalance balance;
    SW_REQUIRE_TRUE( sw::LedgerStore::readBalance( database, sw::ServiceMailStore::makeEscrowHolder( mailKey ), *sw::LedgerAssetID::tryParse( "gold" ), balance ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( int64( 20 ), balance._amount );

    sw::ServiceTransaction transaction;
    SW_EXPECT_TRUE( sw::ServiceMailStore::stagePlayerSend( database, makeContact( sw::AccountBlockState::NotBlocked ), makePlayerMail( "gift.2", 20 ), transaction, mailKey, bReplayed ) ==
                    sw::LedgerResult::InsufficientFunds );
    SW_EXPECT_TRUE( transaction.isEmpty() );

    sw::LedgerAuditReport report;
    SW_REQUIRE_TRUE( sw::LedgerAuditReport::computeReport( database, report ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( report.isBalanced() );
}

/**
 * @brief [ServiceMailTest] 플레이어가 보낸 우편은 두 계정의 허용 판정이 있어야 나간다. 판정 없는 길(`stageSend`) · 막힘 · 모름 · 다른 계정의 판정은 Invalid 이고 아무것도 붙이지 않는다
 * @details 결함: 상점 선물이 차단을 보지 않고 우편을 보냈다. 새 기능이 확인을 빠뜨리면 여기서 막힌다.
 */
SW_TEST_CASE( ServiceMailTest, PlayerMailNeedsAnAllowedContact )
{
    SW_EXPECT_LOG( "ServiceMailStore.PlayerMailNeedsContact" );
    SW_EXPECT_LOG( "ServiceMailStore.PlayerMailContactMismatch" );
    sw::MemoryServiceDatabase database;
    grantGold( database, kSender, 30 );
    const sw::ServiceMailMessage mail = makePlayerMail( "gift.1", 20 );
    sw::ServiceTransaction       transaction;
    sw::string                   mailKey;
    bool                         bReplayed = false;
    SW_EXPECT_TRUE( sw::ServiceMailStore::stageSend( database, mail, transaction, mailKey, bReplayed ) == sw::LedgerResult::Invalid );
    sw::ServiceMailMessage shopGift = makeReward( "gift.2", 20 ); // 상점 선물처럼 첨부를 발행하는 우편도 플레이어가 보냈으면 같다
    shopGift._instigatorID          = kSender;
    shopGift._instigatorType        = sw::LedgerInstigatorType::Player;
    SW_EXPECT_TRUE( sw::ServiceMailStore::stageSend( database, shopGift,transaction, mailKey, bReplayed ) == sw::LedgerResult::Invalid );

    const sw::AccountContact arrListRefused[] = {
        sw::AccountContact{}, // 채우지 않은 판정
        makeContact( sw::AccountBlockState::Blocked ),
        makeContact( sw::AccountBlockState::Unknown ),
        sw::AccountContact{ kSender, kRecipient + 1, sw::AccountBlockState::NotBlocked, sw::AccountBlockState::NotBlocked },
        sw::AccountContact{ kRecipient, kSender, sw::AccountBlockState::NotBlocked, sw::AccountBlockState::NotBlocked },
    };
    for ( const sw::AccountContact& contact : arrListRefused )
    {
        SW_EXPECT_TRUE( sw::ServiceMailStore::stagePlayerSend( database, contact, mail, transaction, mailKey, bReplayed ) == sw::LedgerResult::Invalid );
    }
    SW_EXPECT_TRUE( transaction.isEmpty() );
    SW_EXPECT_TRUE( sw::ServiceMailStore::stagePlayerSend( database, makeContact( sw::AccountBlockState::NotBlocked ), mail, transaction, mailKey, bReplayed ) == sw::LedgerResult::Ok );
}

/**
 * @brief [ServiceMailTest] 멱등 키 없음 · 첨부 상한 초과 · 0 이하 첨부는 보낼 수 없는 우편이다
 */
SW_TEST_CASE( ServiceMailTest, RejectsInvalidMessages )
{
    SW_EXPECT_TRUE( sw::ServiceMailStoreTestAccess::isValidMessage( makeReward( "ok.1", 1 ) ) );
    SW_EXPECT_FALSE( sw::ServiceMailStoreTestAccess::isValidMessage( makeReward( "", 1 ) ) );
    SW_EXPECT_FALSE( sw::ServiceMailStoreTestAccess::isValidMessage( makeReward( "ok.2", 0 ) ) );
    sw::ServiceMailMessage crowded = makeReward( "ok.3", 1 );
    crowded._listAttachment.resize( static_cast<size_t>( sw::ServiceMailConstant::kMaxAttachmentCount ) + 1, sw::LedgerAssetAmount{ *sw::LedgerAssetID::tryParse( "gold" ), 1 } );
    SW_EXPECT_FALSE( sw::ServiceMailStoreTestAccess::isValidMessage( crowded ) );

    // 장비 개체는 상태 없이 발행할 수 없어 발행 우편에 못 싣고, 플레이어가 가진 것을 맡기는 우편에는 싣는다
    sw::ServiceMailMessage equipment = makeReward( "ok.4", 1 );
    equipment._listAttachment[0]     = sw::LedgerAssetAmount{ *sw::LedgerAssetID::tryParse( "item.blade_rune-0000000000000001" ), 1 };
    SW_EXPECT_FALSE( sw::ServiceMailStoreTestAccess::isValidMessage( equipment ) );
    equipment._fundingHolder = sw::LedgerHolder::makeAccount( kSender );
    SW_EXPECT_TRUE( sw::ServiceMailStoreTestAccess::isValidMessage( equipment ) );
}

/**
 * @brief [ServiceMailTest] 보낸 기록(`mail_sent`)은 보낸 시각부터 보존 기간이 지나면 TTL 규칙이 지우고, 그 전에는 같은 멱등 키를 재생으로 가린다. 시각을 읽지 못하는 기록은 남긴다
 */
SW_TEST_CASE( ServiceMailTest, SentRecordExpiresByRetentionRule )
{
    constexpr sw::Duration       kRetention = sw::Duration::fromMilliseconds( 1000000 );
    sw::MemoryServiceDatabase    database;
    const sw::ServiceMailMessage reward = makeReward( "reward.sent.ttl", 5 );
    sw::string                   mailKey;
    bool                         bReplayed = false;
    SW_REQUIRE_TRUE( send( database, reward, mailKey, bReplayed ) == sw::LedgerResult::Ok );

    sw::ServiceRecord sent;
    SW_REQUIRE_TRUE( database.readRecord( sw::ServiceMailStore::getSentTable(), "0000000000000016/reward.sent.ttl", sent ) == sw::ServiceStoreResult::Ok );
    sw::UnixMilliseconds sentTime{};
    SW_EXPECT_TRUE( sw::ServiceMailStoreTestAccess::readSentTimeMs( sent, sentTime ) );
    SW_EXPECT_EQUAL( kNow.count(), sentTime.count() );

    SW_EXPECT_LOG( "ServiceRecordUtil.DurableRecordVersionBytes" ); // 쓸기가 깨진 기록을 읽을 때 표가 남기는 손상 오류다
    sw::ServiceTransaction broken;                                  // 값이 우편 키 모양이 아닌 기록은 시각을 읽지 못해 지우지 않는다
    sw::ServiceStoreTestAccess::putBytes( broken, sw::ServiceMailStore::getSentTable(), "0000000000000016/broken", sw::vector<uint8>{ 'x' }, sw::ServiceRecord::kAbsentVersion );
    SW_REQUIRE_TRUE( database.commit( broken ) == sw::ServiceStoreResult::Ok );

    sw::ServiceTTLRule        rule = sw::ServiceMailStore::makeSentTTLRule( kRetention ); // 운영과 같은 TTL 색인 규칙
    sw::ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( sw::ServiceTTLRule::sweep( database, rule, kNow + kRetention - sw::Duration::fromMilliseconds( 1 ), 64, 64, report ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 2, database.countRecords( sw::ServiceMailStore::getSentTable() ) );
    sw::string again;
    SW_REQUIRE_TRUE( send( database, reward, again, bReplayed ) == sw::LedgerResult::Ok );
    SW_EXPECT_TRUE( bReplayed ); // 보존 기간 안이라 재생이다

    rule._cursor.clear();
    SW_REQUIRE_TRUE( sw::ServiceTTLRule::sweep( database, rule, kNow + kRetention, 64, 64, report ) == sw::ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._deletedCount );
    SW_EXPECT_EQUAL( 1, database.countRecords( sw::ServiceMailStore::getSentTable() ) ); // 깨진 기록만 남는다
    SW_EXPECT_EQUAL( 1, database.countRecords( sw::ServiceMailStore::getMailTable() ) ); // 우편은 TTL 규칙이 아니라 우편함 정리가 지운다
}

SW_TEST_FILE_END()
