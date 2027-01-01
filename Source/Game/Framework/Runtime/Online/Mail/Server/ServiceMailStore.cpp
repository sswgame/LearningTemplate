#include "pch.h"

#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailStore.h"

#include "Core/Hash/Hash.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    namespace
    {
        /** @brief 우편(`mail_item`) 키 `<받는 계정 16진>/<만든 시각 16진>.<멱등 키 해시 16진>` 입니다. `readSentTimeMs` 가 이 모양에서 시각을 읽는다. */
        constexpr utf8 kServiceMailItemKeyLayout[] = "%x/%t.%x";
        /** @brief 보낸 기록(`mail_sent`) 키 `<받는 계정 16진>/<멱등 키>` 입니다. */
        constexpr utf8 kServiceMailSentKeyLayout[] = "%x/%s";
        using ServiceMailItemKey                   = ServiceKey<kServiceMailItemKeyLayout>;
        using ServiceMailSentKey                   = ServiceKey<kServiceMailSentKeyLayout>;

        string makeMailToken( string_view mailKey )
        {
            string token{ mailKey };
            for ( utf8& ch : token )
            {
                if ( ch == '/' )
                    ch = '.';
            }
            return token;
        }
    } // namespace

    const ServiceRecordTable<ServiceMailStoreRecord>& ServiceMailStore::getMailTable()
    {
        static const ServiceRecordTable<ServiceMailStoreRecord> s_table{ "mail_item" };
        return s_table;
    }

    const ServiceRecordTable<ServiceMailSentRecord>& ServiceMailStore::getSentTable()
    {
        static const ServiceRecordTable<ServiceMailSentRecord> s_table{ "mail_sent" };
        return s_table;
    }

    bool ServiceMailStore::readSentTimeMs( const ServiceRecord& record, UnixMilliseconds& outTime )
    {
        ServiceMailSentRecord sent;
        if ( getSentTable().decode( record, sent ) == false )
            return false;
        uint64           recipientID = 0;
        UnixMilliseconds created{};
        uint64           keyHash = 0;
        if ( ServiceMailItemKey::tryParse( sent._mailKey, recipientID, created, keyHash ) == false )
            return false;
        outTime = created;
        return true;
    }

    const ServiceIndexTable& ServiceMailStore::getSentExpiryTable()
    {
        static const ServiceIndexTable s_table{ "mail_sent_expiry" };
        return s_table;
    }

    ServiceTTLRule ServiceMailStore::makeSentTTLRule( Duration expireAfter )
    {
        ServiceTTLRule rule;
        rule._table           = getSentTable();
        rule._ttlIndexTable   = getSentExpiryTable();
        rule._expireAfter     = expireAfter;
        rule._pfnReadTime     = &readSentTimeMs;
        rule._pBackfillSource = ServiceTTLRule::makeRecordBackfillSource<&readSentTimeMs>();
        rule._backfillVersion = 0;
        return rule;
    }

    const ServiceIndexTable& ServiceMailStore::getExpiryTable()
    {
        static const ServiceIndexTable s_table{ "mail_expiry" };
        return s_table;
    }

    bool ServiceMailStore::isValidMessage( const ServiceMailMessage& message )
    {
        const bool bExpiryOk    = message._expires.count() == 0 || message._expires > message._created;
        const bool bFundingOk   = message._fundingHolder.isValid() && message._fundingHolder._type != LedgerHolderType::Sink;
        const bool bReturnOk    = message._expiryAction != ServiceMailExpiryAction::ReturnToSender || message._fundingHolder._type == LedgerHolderType::Account;
        const bool bRecipientOk = message._recipientAccountID != 0 && message._fundingHolder != LedgerHolder::makeAccount( message._recipientAccountID );
        const bool bArrivalOk   = message._available.count() == 0 || ( message._available >= message._created && ( message._expires.count() == 0 || message._expires > message._available ) );
        // 착불은 다른 계정이 맡긴 첨부에만 있다. 수량이 있으면 자산이 있어야 한다
        const LedgerAssetAmount& due       = message._feeDue;
        const bool               bNoDue    = due._amount == 0 && due._assetID.isEmpty();
        const bool               bDueValid = due._assetID.isValidAmount( due._amount ) && message._fundingHolder._type == LedgerHolderType::Account && message._listAttachment.empty() == false;
        const bool               bDueOk    = bNoDue || bDueValid;

        const bool bInvalidMail = bExpiryOk == false || bFundingOk == false || bReturnOk == false || bRecipientOk == false || bArrivalOk == false || bDueOk == false;
        if ( bInvalidMail || LedgerHolder::isValidEscrowToken( message._idempotencyKey ) == false )
            return false;
        return isValidContent( message._titleKey, message._body, message._senderName, message._listAttachment, message._fundingHolder );
    }

    bool ServiceMailStore::isValidContent( string_view titleKey, string_view body, string_view senderName, const vector<LedgerAssetAmount>& listAttachment,
                                           const LedgerHolder& fundingHolder )
    {
        const bool bTextOk = titleKey.size() <= static_cast<size_t>( ServiceMailConstant::kMaxTitleSize ) && body.size() <= static_cast<size_t>( ServiceMailConstant::kMaxBodySize ) &&
                             senderName.size() <= static_cast<size_t>( ServiceMailConstant::kMaxSenderNameSize );
        if ( bTextOk == false || static_cast<int32>( listAttachment.size() ) > ServiceMailConstant::kMaxAttachmentCount )
            return false;
        for ( const LedgerAssetAmount& attachment : listAttachment )
        {
            if ( attachment._assetID.isValidAmount( attachment._amount ) == false )
                return false;
            const bool bMintInstance = fundingHolder._type == LedgerHolderType::Mint && attachment._assetID.getType() == LedgerAssetType::ItemInstance;
            if ( bMintInstance )
                return false;
        }
        return true;
    }

    bool ServiceMailStore::addAttachmentLegs( const vector<LedgerAssetAmount>& listAttachment, const LedgerHolder& from, const LedgerHolder& to, LedgerTransferRequest& inoutRequest )
    {
        // 첨부를 먼저 모두 검사한다 — 빈 자산 id 가 있으면 다리를 하나도 붙이지 않는다
        for ( const LedgerAssetAmount& attachment : listAttachment )
        {
            if ( attachment._assetID.isEmpty() )
            {
                SW_LOG_ERROR_ID( "ServiceMailStore.AttachmentAssetInvalid", "A mail attachment has an empty asset id - the mail is not moved" );
                return false;
            }
        }
        for ( const LedgerAssetAmount& attachment : listAttachment )
        {
            inoutRequest.addPosting( from, to, attachment._assetID, attachment._amount );
        }
        return true;
    }

    LedgerResult ServiceMailStore::stageSend( IServiceStoreConnection& connection, const ServiceMailMessage& message, ServiceTransaction& inoutTransaction, string& outMailKey,
                                              bool& outbReplayed )
    {
        const bool bFromPlayer = message._instigatorType == LedgerInstigatorType::Player || message._fundingHolder._type == LedgerHolderType::Account;
        if ( bFromPlayer )
        {
            SW_LOG_ERROR_ID( "ServiceMailStore.PlayerMailNeedsContact", "플레이어가 보낸 우편 '%#' 이 차단 판정 없이 왔다 - 보내지 않는다(stagePlayerSend 를 쓴다)", message._idempotencyKey.c_str() );
            return LedgerResult::Invalid;
        }
        return stageMail( connection, message, inoutTransaction, outMailKey, outbReplayed, {} );
    }

    LedgerResult ServiceMailStore::stagePlayerSend( IServiceStoreConnection& connection, const AccountContact& contact, const ServiceMailMessage& message, ServiceTransaction& inoutTransaction,
                                                    string& outMailKey, bool& outbReplayed, const vector<LedgerPosting>& listFeePosting )
    {
        const bool bSamePair = message._instigatorID == contact.getFromID() && message._recipientAccountID == contact.getToID();
        const bool bCanSend  = contact.isAllowed() && bSamePair && message._instigatorType == LedgerInstigatorType::Player;
        if ( bCanSend == false )
        {
            SW_LOG_ERROR_ID( "ServiceMailStore.PlayerMailContactMismatch", "플레이어 우편 '%#' 의 차단 판정이 허용이 아니거나 다른 계정의 것이다 - 보내지 않는다", message._idempotencyKey.c_str() );
            return LedgerResult::Invalid;
        }
        return stageMail( connection, message, inoutTransaction, outMailKey, outbReplayed, listFeePosting );
    }

    LedgerResult ServiceMailStore::stageMail( IServiceStoreConnection& connection, const ServiceMailMessage& message, ServiceTransaction& inoutTransaction, string& outMailKey,
                                              bool& outbReplayed, const vector<LedgerPosting>& listFeePosting )
    {
        outMailKey.clear();
        outbReplayed = false;
        if ( isValidMessage( message ) == false )
            return LedgerResult::Invalid;

        const ServiceStoreResult sentRead = readSent( connection, message._recipientAccountID, message._idempotencyKey, outMailKey );
        if ( sentRead == ServiceStoreResult::Ok )
        {
            outbReplayed = true;
            return LedgerResult::Ok;
        }
        if ( sentRead != ServiceStoreResult::NotFound )
            return LedgerResult::Unavailable;

        const ServiceMailItemKey mailItemKey{ message._recipientAccountID, message._created,
                                              static_cast<uint64>( Hash::compute( message._idempotencyKey.data(), message._idempotencyKey.size(), TextCase::Exact ) ) };
        const string&            mailKey = mailItemKey.str();
        ServiceTransaction       pending;
        const bool               bEscrow = message._fundingHolder._type != LedgerHolderType::Mint && message._listAttachment.empty() == false;
        if ( bEscrow == false && listFeePosting.empty() == false )
            return LedgerResult::Invalid;
        if ( bEscrow )
        {
            LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy(); // 첨부는 맡김으로만 간다
            if ( LedgerJournalKey::tryMakeFromToken( "mail.send", makeMailToken( mailKey ), request._journalKey ) == false )
                return LedgerResult::Invalid;
            request._reason           = "mail.send";
            request._time             = message._created;
            request._instigatorID     = message._instigatorID;
            request._instigatorType   = message._instigatorType;
            const LedgerHolder escrow = makeEscrowHolder( mailKey );
            if ( addAttachmentLegs( message._listAttachment, message._fundingHolder, escrow, request ) == false )
                return LedgerResult::Invalid;
            for ( const LedgerPosting& fee : listFeePosting )
            {
                request.addPosting( fee._from, fee._to, fee._assetID, fee._amount );
            }
            LedgerTransferResult result;
            const LedgerResult   staged = LedgerStore::stageTransfer( connection, request, pending, result );
            if ( staged != LedgerResult::Ok )
                return staged;
            if ( result._bReplayed == SW_TRUE )
            {
                SW_LOG_ERROR_ID( "ServiceMailStore.MailSendJournalBut", "Mail '%#' has a send journal but no sent record", mailKey.c_str() );
                return LedgerResult::Unavailable;
            }
        }

        ServiceMailStoreRecord stored; // 새 우편이라 모르는 칸이 없다 — `encodeRecord` 를 거치며 본문 · 첨부를 한 번 더 복사하지 않는다
        stored._message = message;
        stored._state   = ServiceMailState::Unread;
        pending.put( getMailTable(), mailKey, stored, ServiceRecord::kAbsentVersion );
        stageSentMarker( message._recipientAccountID, message._idempotencyKey, mailKey, message._created, pending );
        if ( message._expires.count() > 0 )
            pending.put( getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( message._expires, mailKey ), ServiceRecord::kAbsentVersion );
        pending.put( getNotificationTable(), ServiceTTLRule::makeTTLIndexKey( getArrivalTime( message ), mailKey ), // 키 모양(시각 16 진 + 우편 키)이 TTL 색인과 같다
                     ServiceMailNotificationRecord{ message._titleKey, {} }, ServiceRecord::kAbsentVersion );

        const size_t totalWriteCount = inoutTransaction.getWrites().size() + pending.getWrites().size();
        if ( totalWriteCount > static_cast<size_t>( ServiceTransaction::kMaxWriteCount ) )
            return LedgerResult::Invalid;
        inoutTransaction.append( std::move( pending ) );
        outMailKey = mailKey;
        return LedgerResult::Ok;
    }

    ServiceStoreResult ServiceMailStore::readSent( IServiceStoreConnection& connection, uint64 accountID, string_view idempotencyKey, string& outMailKey )
    {
        const ServiceMailSentKey sentKey{ accountID, idempotencyKey };
        ServiceMailSentRecord    sentRecord;
        const ServiceStoreResult read = getSentTable().read( connection, sentKey.view(), sentRecord );
        if ( read == ServiceStoreResult::Ok )
            outMailKey = std::move( sentRecord._mailKey );
        return read;
    }

    void ServiceMailStore::stageSentMarker( uint64 accountID, string_view idempotencyKey, const string& mailKey, UnixMilliseconds created, ServiceTransaction& inoutTransaction )
    {
        const ServiceMailSentKey sentKey{ accountID, idempotencyKey };
        inoutTransaction.put( getSentTable(), sentKey.view(), ServiceMailSentRecord{ mailKey, {} }, ServiceRecord::kAbsentVersion );
        inoutTransaction.put( getSentExpiryTable(), ServiceTTLRule::makeTTLIndexKey( created, sentKey.view() ), ServiceRecord::kAnyVersion );
    }

    const ServiceRecordTable<ServiceMailNotificationRecord>& ServiceMailStore::getNotificationTable()
    {
        static const ServiceRecordTable<ServiceMailNotificationRecord> s_table{ "mail_notice" };
        return s_table;
    }

    ServiceStoreResult ServiceMailStore::claimNotifications( IServiceStoreConnection& connection, UnixMilliseconds now, int32 maxCount, vector<ServiceMailNotification>& outListNotification )
    {
        outListNotification.clear();
        const int32              batchCount = maxCount < ServiceTransaction::kMaxWriteCount ? maxCount : ServiceTransaction::kMaxWriteCount;
        vector<ServiceRecord>    listRecord;
        const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, getNotificationTable(), string_view{}, string_view{}, batchCount, SortOrder::Ascending, listRecord )._result;
        if ( listed != ServiceStoreResult::Ok || listRecord.empty() )
            return listed;
        ServiceTransaction              transaction;
        vector<ServiceMailNotification> listNotification;
        for ( const ServiceRecord& record : listRecord )
        {
            UnixMilliseconds              arrival{};
            string_view                   mailKey;
            uint64                        recipientAccountID = 0;
            ServiceMailNotificationRecord stored;
            const bool                    bKeyOk = ServiceTTLRule::parseTTLIndexKey( record._key, arrival, mailKey );
            if ( bKeyOk && arrival > now )
                break; // 키가 도착 시각 순이라 뒤는 모두 배송 중이다
            transaction.erase( getNotificationTable(), record._key, record._version );
            const bool bReadable = bKeyOk && parseRecipient( mailKey, recipientAccountID ) && getNotificationTable().decode( record, stored );
            if ( bReadable == false )
            {
                // 알림은 푸시 힌트일 뿐이고 우편은 우편함에 남는다. 남기면 앞자리를 막아 뒤 알림이 모두 멈추므로 지우기만 한다
                SW_LOG_ERROR_ID( "ServiceMailStore.NotificationUnreadable", "The mail notification '%#' cannot be read - it is dropped without a push", record._key.c_str() );
                continue;
            }
            ServiceMailNotification& notification = listNotification.emplace_back();
            notification._mailKey                 = string( mailKey );
            notification._titleKey                = std::move( stored._titleKey );
            notification._recipientAccountID      = recipientAccountID;
        }
        if ( transaction.getWrites().empty() )
            return ServiceStoreResult::Ok;
        const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
        if ( committed == ServiceStoreResult::Ok )
            outListNotification = std::move( listNotification );
        return committed;
    }

    ServiceMailExpiryAction ServiceMailStore::getDefaultExpiryAction( const LedgerHolder& fundingHolder )
    {
        return fundingHolder._type == LedgerHolderType::Account ? ServiceMailExpiryAction::ReturnToSender : ServiceMailExpiryAction::Discard;
    }

    ServiceMailMessage ServiceMailStore::makeMintMessage( uint64 recipientAccountID, string idempotencyKey, UnixMilliseconds now )
    {
        ServiceMailMessage message;
        message._idempotencyKey     = std::move( idempotencyKey );
        message._fundingHolder      = LedgerHolder::makeMint();
        message._recipientAccountID = recipientAccountID;
        message._created            = now;
        message._expires            = now + ServiceMailConstant::kDefaultRetention;
        message._expiryAction       = getDefaultExpiryAction( message._fundingHolder );
        return message;
    }

    LedgerHolder ServiceMailStore::makeEscrowHolder( string_view mailKey )
    {
        return LedgerHolder::makeEscrow( "mail", makeMailToken( mailKey ) );
    }

    bool ServiceMailStore::parseRecipient( string_view mailKey, uint64& outAccountID )
    {
        UnixMilliseconds created{};
        uint64           keyHash = 0;
        return ServiceMailItemKey::tryParse( mailKey, outAccountID, created, keyHash );
    }

    string ServiceMailStore::makeRecipientPrefix( uint64 accountID )
    {
        return ServiceMailItemKey::makePrefix( accountID );
    }

    ServiceMailStoreRecord ServiceMailStore::encodeRecord( const Record& record )
    {
        ServiceMailStoreRecord stored;
        stored._message           = record._message;
        stored._state             = record._state;
        stored._unknownProperties = record._unknownProperties;
        return stored;
    }

    bool ServiceMailStore::decodeRecord( const ServiceRecord& raw, Record& outRecord )
    {
        ServiceMailStoreRecord stored;
        if ( getMailTable().decode( raw, stored ) == false )
            return false;
        const ServiceMailMessage& message  = stored._message;
        const bool                bStateOk = stored._state != ServiceMailState::Count && message._expiryAction != ServiceMailExpiryAction::Count &&
                                             message._instigatorType != LedgerInstigatorType::Count && message._fundingHolder.isValid();
        if ( bStateOk == false )
            return false; // 누구도 가질 수 없는 값 · 규칙 밖 보유자다
        outRecord._message           = std::move( stored._message );
        outRecord._state             = stored._state;
        outRecord._unknownProperties = std::move( stored._unknownProperties );
        return true;
    }
} // namespace sw
