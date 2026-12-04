#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Mailbox/Server/MailboxStoreLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Ledger/Server/Ledger.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMail.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 만료된 우편의 첨부를 보낸 계정에 돌려줄 때 쓰는 정책입니다. 상한을 보지 않는다(보낸 쪽이 가득 차도 맡긴 재화가 사라지면 안 된다).
         * @details 원장은 계정으로 들어오는 이동에 정책을 요구한다. 상한을 건너뛰는 것은 이 돌려주기 하나라 null 대신 이 정책으로 드러낸다(이전 가능 여부는 원장이 묻지 않는다).
         */
        class MailReturnLedgerPolicy final : public ILedgerPolicy
        {
        public:
            int64 getBalanceCap( string_view /*assetID*/ ) const override { return 0; }
            bool  isTransferable( string_view /*assetID*/ ) const override { return true; }
        };

        struct MailboxStoreLogicInternal
        {
            static MailView makeView( const ServiceMailRecord& record )
            {
                MailView view;
                view._mailKey        = record._mailKey;
                view._titleKey       = record._message._titleKey;
                view._body           = record._message._body;
                view._senderName     = record._message._senderName;
                view._created        = record._message._created;
                view._expires        = record._message._expires;
                view._state          = record._state;
                view._bLiteralText   = record._message._bLiteralText;
                view._listAttachment = record._message._listAttachment;
                return view;
            }

            static bool isExpired( const ServiceMailMessage& message, UnixMilliseconds now ) { return message._expires.count() > 0 && message._expires <= now; }

            static string makeAccountPrefix( uint64 accountID )
            {
                string prefix = ServiceKeyUtil::makeHex64( accountID );
                prefix.push_back( '/' );
                return prefix;
            }

            /** @brief 우편 하나를 읽어 해독합니다. 받는 계정 확인도 포함합니다. */
            static MailboxServiceResult readMail( IServiceStoreConnection& connection, uint64 accountID, string_view mailKey, ServiceMailRecord& outRecord )
            {
                uint64 recipient = 0;
                if ( ServiceMail::parseRecipient( mailKey, recipient ) == false || recipient != accountID )
                    return MailboxServiceResult::fail( OnlineError::kNotFound );
                ServiceRecord            record;
                const ServiceStoreResult read = connection.readRecord( ServiceMail::getMailTable(), mailKey, record );
                if ( read == ServiceStoreResult::NotFound )
                    return MailboxServiceResult::fail( OnlineError::kNotFound );
                if ( read != ServiceStoreResult::Ok || ServiceMail::decodeRecord( record, outRecord ) == false )
                    return MailboxServiceResult::fail( OnlineError::kUnavailable );
                outRecord._mailKey = string( mailKey );
                outRecord._version = record._version;
                return MailboxResult::Ok;
            }

            static MailboxServiceResult toResult( LedgerResult result )
            {
                // 줄 순서는 `LedgerResult` 열거자 순서다. 열거자를 더하면 항목 수가 어긋나 컴파일이 멈춘다.
                static constexpr auto kArrResult = makeKeyedEnumTable<LedgerResult, MailboxServiceResult>( {
                    {               LedgerResult::Ok,                                          MailboxResult::Ok},
                    // Ok
                    {LedgerResult::InsufficientFunds,    MailboxServiceResult::fail( OnlineError::kUnavailable )},
                    // InsufficientFunds
                    {      LedgerResult::CapExceeded,    MailboxServiceResult::fail( OnlineError::kCapExceeded )},
                    // CapExceeded
                    { LedgerResult::JournalKeyReused,    MailboxServiceResult::fail( OnlineError::kUnavailable )},
                    // JournalKeyReused
                    {         LedgerResult::Conflict,           MailboxServiceResult::fail( OnlineError::kBusy )},
                    // Conflict
                    {          LedgerResult::Invalid,    MailboxServiceResult::fail( OnlineError::kUnavailable )},
                    // Invalid
                    {      LedgerResult::Unavailable,    MailboxServiceResult::fail( OnlineError::kUnavailable )},
                    // Unavailable
                    {   LedgerResult::AccountDeleted, MailboxServiceResult::fail( OnlineError::kInvalidRequest )},
                } ); // AccountDeleted: 탈퇴한 계정에는 다시 해도 갈 수 없다
                return kArrResult[result];
            }

            static void collectAccountBalances( const LedgerTransferResult& serviceResult, uint64 accountID, vector<LedgerBalance>& inoutListBalance )
            {
                const LedgerHolder account = LedgerHolder::makeAccount( accountID );
                for ( const LedgerTransferResult::HolderBalance& holderBalance : serviceResult._listHolderBalance )
                {
                    if ( holderBalance._holder != account )
                        continue;
                    bool bReplaced = false;
                    for ( LedgerBalance& existing : inoutListBalance )
                    {
                        if ( existing._assetID == holderBalance._balance._assetID )
                        {
                            existing  = holderBalance._balance;
                            bReplaced = true;
                        }
                    }
                    if ( bReplaced == false )
                        inoutListBalance.push_back( holderBalance._balance );
                }
            }

            /** @brief 계정이 맡긴 첨부에 이전 불가 자산이 있으면 true 입니다. 발행 재원(운영 · 보상 우편)은 계정 사이 이동이 아니라 보지 않는다. */
            static bool hasNonTransferableAttachment( const ServiceMailMessage& message, const ILedgerPolicy& ledgerPolicy )
            {
                if ( message._fundingHolder._kind != LedgerHolderKind::Account )
                    return false;
                return VectorUtil::containsIf( message._listAttachment, [&]( const ServiceMailAttachment& attachment )
                { return ledgerPolicy.isTransferable( attachment._assetID.getText() ) == false; } );
            }

            static MailboxServiceResult claimCampaign( IServiceStoreConnection& connection, uint64 campaignID, const MailboxClaimInput& input, const ILedgerPolicy& ledgerPolicy,
                                                       MailboxClaimReply& outReply )
            {
                const ServiceMailCampaignClaimKey claimKey{ campaignID, input._accountID };
                return ServiceCommitRunner::run<MailboxServiceResult>( connection, "Mailbox.ClaimCampaign", [&]( ServiceCommitAttempt& attempt ) -> optional<MailboxServiceResult>
                {
                    // 캠페인은 시도마다 읽고 그 버전을 커밋 조건으로 건다 — 읽기와 커밋 사이에 운영자가 끝내거나 첨부를 바꾼 캠페인으로 지급하지 않는다.
                    ServiceRecord            campaignRecord;
                    const ServiceStoreResult read = attempt.readRecord( ServiceMailCampaign::getCampaignTable(), ServiceKeyUtil::makeHex64( campaignID ), campaignRecord );
                    if ( read == ServiceStoreResult::NotFound )
                        return MailboxServiceResult::fail( OnlineError::kNotFound );
                    ServiceMailCampaign campaign;
                    if ( read != ServiceStoreResult::Ok || ServiceMailCampaign::decode( campaignRecord, campaign ) == false )
                        return MailboxServiceResult::fail( OnlineError::kUnavailable );
                    if ( campaign.isActive( input._now ) == false )
                        return MailboxResult::Expired;
                    LedgerTransferRequest request{ ledgerPolicy };
                    if ( LedgerJournalKey::makeFromToken( "mail.campaign", claimKey.view(), request._journalKey ) == false )
                        return MailboxServiceResult::fail( OnlineError::kInvalidRequest );
                    request._reason         = "mail.campaign";
                    request._memo           = campaign._titleKey.substr( 0, static_cast<size_t>( LedgerConstant::kMaxMemoSize ) );
                    request._time           = input._now;
                    request._instigatorID   = input._accountID;
                    request._instigatorKind = LedgerInstigatorKind::Player;
                    if ( ServiceMail::addAttachmentLegs( campaign._listAttachment, LedgerHolder::makeMint(), LedgerHolder::makeAccount( input._accountID ), request ) == false )
                        return toResult( LedgerResult::Invalid );
                    ServiceTransaction   transaction;
                    LedgerTransferResult serviceResult;
                    const LedgerResult   staged = Ledger::stageTransfer( attempt, request, transaction, serviceResult );
                    if ( staged != LedgerResult::Ok )
                        return toResult( staged );
                    if ( serviceResult._bReplayed == SW_TRUE )
                        return MailboxResult::AlreadyClaimed;
                    transaction.put( ServiceMailCampaign::getClaimTable(), claimKey.view(), ServiceRecord::kAbsentVersion );
                    const LedgerResult committed = Ledger::commitTransfer( attempt, transaction, request, serviceResult );
                    if ( committed == LedgerResult::Conflict )
                        return nullopt;
                    if ( committed != LedgerResult::Ok )
                        return toResult( committed );
                    if ( serviceResult._bReplayed == SW_TRUE )
                        return MailboxResult::AlreadyClaimed;
                    collectAccountBalances( serviceResult, input._accountID, outReply._listBalance );
                    ++outReply._claimedCount;
                    return MailboxServiceResult{ MailboxResult::Ok };
                } );
            }

            /** @brief 이동으로 바뀐 계정 보유자의 잔액을 모읍니다. */
            static void collectAccountChanges( const LedgerTransferResult& serviceResult, vector<MailboxBalanceChange>& outListChange )
            {
                for ( const LedgerTransferResult::HolderBalance& holderBalance : serviceResult._listHolderBalance )
                {
                    if ( holderBalance._holder._kind == LedgerHolderKind::Account )
                        outListChange.push_back( MailboxBalanceChange{ holderBalance._holder._accountID, holderBalance._balance } );
                }
            }

            /** @brief 만료 인덱스 하나를 처리할 트랜잭션을 붙입니다. 실패하면 false 를 반환하며 그 인덱스는 다음 정리가 다시 봅니다. */
            static bool stageExpiry( IServiceStoreConnection& connection, const ServiceRecord& index, string_view mailKey, UnixMilliseconds now, ServiceTransaction& inoutTransaction,
                                     bool& outbReturned, bool& outbDiscarded, vector<MailboxBalanceChange>& outListChange )
            {
                outbReturned  = false;
                outbDiscarded = false;
                inoutTransaction.erase( ServiceMail::getExpiryTable(), index._key, index._version );
                ServiceRecord            record;
                const ServiceStoreResult read = connection.readRecord( ServiceMail::getMailTable(), mailKey, record );
                if ( read != ServiceStoreResult::Ok && read != ServiceStoreResult::NotFound )
                    return false;
                ServiceMailRecord mail;
                if ( read == ServiceStoreResult::NotFound || ServiceMail::decodeRecord( record, mail ) == false )
                    return true; // 없는 우편이므로 인덱스만 지운다
                if ( mail._state == ServiceMailState::Claimed )
                {
                    // 받은 뒤 보관 기간이 지났다. 첨부는 이미 받는 계정에 있고 수령 분개는 원장에 남으므로 우편만 지운다
                    if ( isExpired( mail._message, now ) )
                        inoutTransaction.erase( ServiceMail::getMailTable(), mailKey, record._version );
                    return true;
                }
                inoutTransaction.erase( ServiceMail::getMailTable(), mailKey, record._version );
                const bool bEscrowed = mail._message._fundingHolder._kind != LedgerHolderKind::Mint && mail._message._listAttachment.empty() == false;
                if ( bEscrowed == false )
                    return true;
                const LedgerHolder escrow                  = ServiceMail::makeEscrowHolder( mailKey );
                outbReturned                               = mail._message._expiryAction == ServiceMailExpiryAction::ReturnToSender;
                outbDiscarded                              = outbReturned == false;
                const LedgerHolder                  target = outbReturned ? mail._message._fundingHolder : LedgerHolder::makeSink();
                static const MailReturnLedgerPolicy s_returnPolicy;
                LedgerTransferRequest               request{ s_returnPolicy };
                if ( LedgerJournalKey::makeFromToken( "mail.expire", escrow._escrowToken, request._journalKey ) == false )
                    return false;
                request._reason         = outbReturned ? "mail.return" : "mail.expire";
                request._time           = now;
                request._instigatorKind = LedgerInstigatorKind::System;
                if ( ServiceMail::addAttachmentLegs( mail._message._listAttachment, escrow, target, request ) == false )
                    return false;
                LedgerTransferResult serviceResult;
                LedgerResult         staged = Ledger::stageTransfer( connection, request, inoutTransaction, serviceResult );
                if ( staged == LedgerResult::AccountDeleted && outbReturned )
                {
                    // 보낸 계정이 탈퇴로 지워졌다 — 돌려줄 곳이 없으므로 버리는 만료와 같이 소각한다(같은 분개 키)
                    outbReturned    = false;
                    outbDiscarded   = true;
                    request._reason = "mail.expire";
                    for ( LedgerPosting& posting : request._listPosting )
                    {
                        posting._to = LedgerHolder::makeSink();
                    }
                    staged = Ledger::stageTransfer( connection, request, inoutTransaction, serviceResult );
                }
                if ( staged != LedgerResult::Ok || serviceResult._bReplayed == SW_TRUE )
                    return false;
                if ( outbReturned )
                    collectAccountChanges( serviceResult, outListChange );
                return true;
            }

            static constexpr int32 kRemovalPageSize = 32; ///< 탈퇴 정리가 한 번에 읽는 레코드 수

            /** @brief 지운 계정의 받은 우편 하나를 지우는 쓰기를 붙입니다. 받지 않은 맡긴 첨부는 소각합니다. 읽지 못하는 우편도 지웁니다(지운 계정의 것이다). */
            [[nodiscard]] static bool stageMailRemoval( IServiceStoreConnection& connection, const ServiceRecord& record, UnixMilliseconds now, ServiceTransaction& inoutTransaction )
            {
                inoutTransaction.erase( ServiceMail::getMailTable(), record._key, record._version );
                ServiceMailRecord mail;
                if ( ServiceMail::decodeRecord( record, mail ) == false )
                {
                    SW_LOG_WARNING_ID( "MailboxStoreLogic.ErasedMailUnreadable", "The mail '%#' of a deleted account is unreadable - it is erased without its indexes", record._key.c_str() );
                    return true;
                }
                if ( mail._message._expires.count() > 0 )
                    inoutTransaction.erase( ServiceMail::getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( mail._message._expires, record._key ) );
                inoutTransaction.erase( ServiceMail::getNotificationTable(), ServiceTTLRule::makeTTLIndexKey( mail._message._created, record._key ) ); // 알림 키는 만든 시각 + 우편 키다
                const bool bEscrowed = mail._state != ServiceMailState::Claimed && mail._message._fundingHolder._kind != LedgerHolderKind::Mint && mail._message._listAttachment.empty() == false;
                if ( bEscrowed == false )
                    return true;
                const LedgerHolder    escrow  = ServiceMail::makeEscrowHolder( record._key );
                LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy(); // 소각만 한다
                if ( LedgerJournalKey::makeFromToken( "mail.expire", escrow._escrowToken, request._journalKey ) == false )
                    return false;
                request._reason         = "mail.expire";
                request._time           = now;
                request._instigatorKind = LedgerInstigatorKind::System;
                if ( ServiceMail::addAttachmentLegs( mail._message._listAttachment, escrow, LedgerHolder::makeSink(), request ) == false )
                    return false;
                LedgerTransferResult serviceResult;
                return Ledger::stageTransfer( connection, request, inoutTransaction, serviceResult ) == LedgerResult::Ok;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    MailboxServiceResult MailboxStoreLogic::listMail( IServiceStoreConnection& connection, uint64 accountID, UnixMilliseconds now, const vector<ServiceMailCampaign>& listActiveCampaign,
                                                      const MailboxListRequest& request, MailboxListReply& outReply )
    {
        outReply = MailboxListReply{};
        if ( request._cursor.empty() )
        {
            for ( const ServiceMailCampaign& campaign : listActiveCampaign )
            {
                if ( campaign.isActive( now ) == false )
                    continue;
                ServiceRecord            claimRecord;
                const ServiceStoreResult claimed =
                    connection.readRecord( ServiceMailCampaign::getClaimTable(), ServiceMailCampaignClaimKey{ campaign._campaignID, accountID }.view(), claimRecord );
                if ( claimed == ServiceStoreResult::Ok )
                    continue;
                if ( claimed != ServiceStoreResult::NotFound )
                    return MailboxServiceResult::fail( OnlineError::kUnavailable );
                MailView&                                view = outReply._listMail.emplace_back();
                StringBuilder<constant::buffer::kMax128> mailKey;
                mailKey.appendFormat( "%#%#", MailboxProtocol::kCampaignPrefix, ServiceKeyUtil::makeHex64( campaign._campaignID ) );
                view._mailKey        = string( mailKey.view() );
                view._titleKey       = campaign._titleKey;
                view._body           = campaign._body;
                view._senderName     = campaign._senderName;
                view._created        = campaign._start;
                view._expires        = campaign._end;
                view._bLiteralText   = campaign._bLiteralText;
                view._bCampaign      = SW_TRUE;
                view._listAttachment = campaign._listAttachment;
            }
        }
        vector<ServiceRecord>    listRecord;
        const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, ServiceMail::getMailTable(), MailboxStoreLogicInternal::makeAccountPrefix( accountID ), request._cursor,
                                                                         request._maxCount, SortOrder::Descending, listRecord )
                                              ._result;
        if ( listed != ServiceStoreResult::Ok )
            return MailboxServiceResult::fail( OnlineError::kUnavailable );
        for ( const ServiceRecord& record : listRecord )
        {
            ServiceMailRecord mail;
            if ( ServiceMail::decodeRecord( record, mail ) == false )
            {
                SW_LOG_ERROR_ID( "MailboxStoreLogic.MailUnreadable", "Mail '%#' is unreadable", record._key );
                continue;
            }
            if ( MailboxStoreLogicInternal::isExpired( mail._message, now ) )
                continue; // 곧 정리될 우편이므로 목록에는 보이지 않는다
            mail._mailKey = record._key;
            outReply._listMail.push_back( MailboxStoreLogicInternal::makeView( mail ) );
        }
        if ( static_cast<int32>( listRecord.size() ) == request._maxCount )
            outReply._nextCursor = listRecord.back()._key;
        return MailboxResult::Ok;
    }

    MailboxServiceResult MailboxStoreLogic::markRead( IServiceStoreConnection& connection, uint64 accountID, string_view mailKey )
    {
        ServiceMailRecord          mail;
        const MailboxServiceResult read = MailboxStoreLogicInternal::readMail( connection, accountID, mailKey, mail );
        if ( read != MailboxResult::Ok || mail._state != ServiceMailState::Unread )
            return read;
        mail._state = ServiceMailState::Read;
        ServiceTransaction transaction;
        transaction.put( ServiceMail::getMailTable(), mail._mailKey, ServiceMail::encodeRecord( mail ), mail._version );
        const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
        if ( committed == ServiceStoreResult::Conflict )
            return MailboxResult::Ok; // 그사이 받았거나 읽었으므로 읽음 표시는 덮어쓰지 않는다
        return committed == ServiceStoreResult::Ok ? MailboxServiceResult{ MailboxResult::Ok } : MailboxServiceResult::fail( OnlineError::kUnavailable );
    }

    MailboxServiceResult MailboxStoreLogic::claim( IServiceStoreConnection& connection, const MailboxClaimInput& input, const ILedgerPolicy& ledgerPolicy, MailboxClaimReply& outReply )
    {
        const string_view mailKey = input._mailKey;
        if ( StringUtil::startsWith( mailKey, MailboxProtocol::kCampaignPrefix ) )
        {
            uint64 campaignID = 0;
            if ( ServiceKeyUtil::parseHex64( mailKey.substr( string_view( MailboxProtocol::kCampaignPrefix ).size() ), campaignID ) == false )
                return MailboxServiceResult::fail( OnlineError::kNotFound );
            return MailboxStoreLogicInternal::claimCampaign( connection, campaignID, input, ledgerPolicy, outReply );
        }
        return ServiceCommitRunner::run<MailboxServiceResult>( connection, "Mailbox.Claim", [&]( ServiceCommitAttempt& attempt ) -> optional<MailboxServiceResult>
        {
            ServiceMailRecord          mail;
            const MailboxServiceResult read = MailboxStoreLogicInternal::readMail( attempt, input._accountID, mailKey, mail );
            if ( read != MailboxResult::Ok )
                return read;
            if ( mail._state == ServiceMailState::Claimed )
                return MailboxResult::AlreadyClaimed;
            if ( MailboxStoreLogicInternal::isExpired( mail._message, input._now ) )
                return MailboxResult::Expired;
            if ( input._claimedRetention <= Duration::zero() )
                return MailboxServiceResult::fail( OnlineError::kInvalidRequest ); // 받은 우편의 보관 기간은 설정 필수 값이다
            // 다른 계정이 맡긴 유료 재화는 받지 못한다(사용자 결정 2026-11-12). 맡긴 것은 그대로 두고 만료가 보낸 계정에 돌려준다
            if ( MailboxStoreLogicInternal::hasNonTransferableAttachment( mail._message, ledgerPolicy ) )
                return MailboxServiceResult::fail( OnlineError::kInvalidRequest );

            ServiceTransaction    transaction;
            LedgerTransferRequest request{ ledgerPolicy };
            LedgerTransferResult  serviceResult;
            const bool            bHasAttachment = mail._message._listAttachment.empty() == false;
            if ( bHasAttachment )
            {
                const LedgerHolder escrow  = ServiceMail::makeEscrowHolder( mailKey );
                const LedgerHolder funding = mail._message._fundingHolder._kind == LedgerHolderKind::Mint ? LedgerHolder::makeMint() : escrow;
                if ( LedgerJournalKey::makeFromToken( "mail.claim", escrow._escrowToken, request._journalKey ) == false )
                    return MailboxServiceResult::fail( OnlineError::kInvalidRequest );
                request._reason         = "mail.claim";
                request._memo           = mail._message._titleKey.substr( 0, static_cast<size_t>( LedgerConstant::kMaxMemoSize ) );
                request._time           = input._now;
                request._instigatorID   = input._accountID;
                request._instigatorKind = LedgerInstigatorKind::Player;
                if ( ServiceMail::addAttachmentLegs( mail._message._listAttachment, funding, LedgerHolder::makeAccount( input._accountID ), request ) == false )
                    return MailboxStoreLogicInternal::toResult( LedgerResult::Invalid );
                const LedgerResult staged = Ledger::stageTransfer( attempt, request, transaction, serviceResult );
                if ( staged != LedgerResult::Ok )
                {
                    if ( staged == LedgerResult::InsufficientFunds )
                        SW_LOG_ERROR_ID( "MailboxStoreLogic.MailEscrowHoldsLess", "Mail '%#' escrow holds less than its attachments", mailKey );
                    return MailboxStoreLogicInternal::toResult( staged );
                }
                if ( serviceResult._bReplayed == SW_TRUE )
                    return MailboxResult::AlreadyClaimed; // 분개와 상태는 한 트랜잭션이라 여기에 올 수 없다. 방어 코드이다
            }
            // 만료를 "받은 뒤 보관 기간" 으로 다시 건다. 만료 정리가 그때 받은 우편을 지우고, 목록은 그때부터 보이지 않는다
            const UnixMilliseconds claimedExpiry = input._now + input._claimedRetention;
            if ( mail._message._expires != claimedExpiry )
            {
                if ( mail._message._expires.count() > 0 )
                    transaction.erase( ServiceMail::getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( mail._message._expires, mailKey ) );
                transaction.put( ServiceMail::getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( claimedExpiry, mailKey ), ServiceRecord::kAbsentVersion );
            }
            mail._state            = ServiceMailState::Claimed;
            mail._message._expires = claimedExpiry;
            transaction.put( ServiceMail::getMailTable(), mail._mailKey, ServiceMail::encodeRecord( mail ), mail._version );
            if ( bHasAttachment )
            {
                const LedgerResult committed = Ledger::commitTransfer( attempt, transaction, request, serviceResult );
                if ( committed == LedgerResult::Conflict )
                    return nullopt; // 그사이 읽음 표시 등으로 버전이 바뀌었다
                if ( committed == LedgerResult::Invalid )
                    return MailboxServiceResult::fail( OnlineError::kInvalidRequest );
                if ( committed != LedgerResult::Ok )
                    return MailboxStoreLogicInternal::toResult( committed );
                MailboxStoreLogicInternal::collectAccountBalances( serviceResult, input._accountID, outReply._listBalance );
                outReply._claimedCount += serviceResult._bReplayed == SW_FALSE ? 1 : 0; // 응답만 잃었거나 다른 기기가 먼저 받았으면 원장은 이미 한 번 움직였다
                return MailboxServiceResult{ MailboxResult::Ok };
            }
            const ServiceStoreResult committed = attempt.commit( transaction );
            if ( committed == ServiceStoreResult::Conflict )
                return nullopt; // 그사이 읽음 표시 등으로 버전이 바뀌었다
            if ( committed != ServiceStoreResult::Ok )
                return MailboxServiceResult::fail( committed == ServiceStoreResult::Invalid ? OnlineError::kInvalidRequest : OnlineError::kUnavailable );
            ++outReply._claimedCount;
            return MailboxServiceResult{ MailboxResult::Ok };
        } );
    }

    MailboxServiceResult MailboxStoreLogic::claimAll( IServiceStoreConnection& connection, uint64 accountID, UnixMilliseconds now, Duration claimedRetention, int32 maxClaimCount, int32 maxScanCount,
                                                      const ILedgerPolicy& ledgerPolicy, MailboxClaimReply& outReply )
    {
        outReply                           = MailboxClaimReply{};
        MailboxServiceResult  firstFailure = MailboxResult::Ok;
        const string          prefix       = MailboxStoreLogicInternal::makeAccountPrefix( accountID );
        string                cursorKey;
        int32                 scannedCount = 0;
        vector<ServiceRecord> listRecord;
        for ( ;; )
        {
            listRecord.clear();
            const ServiceRecordPage page = ServiceRecordReader::readPage( connection, ServiceMail::getMailTable(), prefix, cursorKey, MailboxProtocol::kMaxListCount, SortOrder::Descending, listRecord );
            if ( page.isOk() == false )
                return outReply._claimedCount > 0 ? MailboxServiceResult{ MailboxResult::Ok } : MailboxServiceResult::fail( OnlineError::kUnavailable ); // 이미 받은 것은 커밋됐다
            for ( const ServiceRecord& record : listRecord )
            {
                if ( outReply._claimedCount >= maxClaimCount || scannedCount >= maxScanCount )
                {
                    outReply._bMoreRemaining = SW_TRUE;
                    break;
                }
                ++scannedCount;
                claimOne( connection, record, accountID, now, claimedRetention, ledgerPolicy, outReply, firstFailure );
            }
            if ( outReply._bMoreRemaining == SW_TRUE || page.hasMore() == false )
                break;
            cursorKey = page._nextCursor; // 이 키 다음(더 오래된 것)부터
        }
        const MailboxServiceResult serviceResult = outReply._claimedCount > 0 ? MailboxServiceResult{ MailboxResult::Ok } : firstFailure;
        outReply._result                         = serviceResult._result;
        return serviceResult;
    }

    void MailboxStoreLogic::claimOne( IServiceStoreConnection& connection, const ServiceRecord& record, uint64 accountID, UnixMilliseconds now, Duration claimedRetention,
                                      const ILedgerPolicy& ledgerPolicy, MailboxClaimReply& inoutReply, MailboxServiceResult& inoutFirstFailure )
    {
        ServiceMailRecord mail;
        const bool        bClaimable = ServiceMail::decodeRecord( record, mail ) && mail._state != ServiceMailState::Claimed && mail._message._listAttachment.empty() == false &&
                                MailboxStoreLogicInternal::isExpired( mail._message, now ) == false;
        if ( bClaimable == false )
            return;
        MailboxClaimInput input;
        input._mailKey                           = record._key;
        input._accountID                         = accountID;
        input._now                               = now;
        input._claimedRetention                  = claimedRetention;
        const MailboxServiceResult result        = claim( connection, input, ledgerPolicy, inoutReply );
        const bool                 bFirstFailure = result != MailboxResult::Ok && result != MailboxResult::AlreadyClaimed && inoutFirstFailure == MailboxResult::Ok;
        if ( bFirstFailure )
            inoutFirstFailure = result; // 하나가 상한에 걸려도 나머지는 받는다. 첫 실패를 알린다
    }

    MailboxServiceResult MailboxStoreLogic::deleteMail( IServiceStoreConnection& connection, uint64 accountID, string_view mailKey )
    {
        return ServiceCommitRunner::run<MailboxServiceResult>( connection, "Mailbox.Delete", [&]( ServiceCommitAttempt& attempt ) -> optional<MailboxServiceResult>
        {
            ServiceMailRecord          mail;
            const MailboxServiceResult read = MailboxStoreLogicInternal::readMail( attempt, accountID, mailKey, mail );
            if ( read != MailboxResult::Ok )
                return read;
            if ( mail._state != ServiceMailState::Claimed && mail._message._listAttachment.empty() == false )
                return MailboxServiceResult{ MailboxResult::HasAttachments };
            ServiceTransaction transaction;
            transaction.erase( ServiceMail::getMailTable(), mail._mailKey, mail._version );
            if ( mail._message._expires.count() > 0 ) // 받은 우편도 보관 기간 만료 인덱스가 있다
                transaction.erase( ServiceMail::getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( mail._message._expires, mailKey ) );
            const ServiceStoreResult committed = attempt.commit( transaction );
            if ( committed == ServiceStoreResult::Conflict )
                return nullopt;
            return committed == ServiceStoreResult::Ok ? MailboxServiceResult{ MailboxResult::Ok } : MailboxServiceResult::fail( OnlineError::kUnavailable );
        } );
    }

    ServiceStoreResult MailboxStoreLogic::deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now )
    {
        using Internal = MailboxStoreLogicInternal;
        StringBuilder<constant::buffer::kMax128> prefixBuilder;
        prefixBuilder.appendFormat( "%#/", ServiceKeyUtil::makeHex64( accountID ) );
        const string prefix( prefixBuilder.view() );
        while ( true )
        {
            vector<ServiceRecord>    listMail;
            const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, ServiceMail::getMailTable(), prefix, "", Internal::kRemovalPageSize, SortOrder::Ascending, listMail )._result;
            if ( listed != ServiceStoreResult::Ok )
                return listed;
            if ( listMail.empty() )
                break;
            for ( const ServiceRecord& record : listMail )
            {
                ServiceTransaction transaction;
                if ( Internal::stageMailRemoval( connection, record, now, transaction ) == false )
                    return ServiceStoreResult::Conflict; // 맡김 이동을 짜지 못했다 — 다음 회차가 다시 읽는다
                const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
                if ( committed != ServiceStoreResult::Ok )
                    return committed;
            }
        }
        const ServiceStoreResult sent = ServiceCommitRunner::erasePrefix( connection, ServiceMail::getSentTable(), prefix );
        if ( sent != ServiceStoreResult::Ok )
            return sent;
        vector<ServiceMailCampaign> listCampaign;
        const ServiceStoreResult    read = ServiceMailCampaign::listCampaigns( connection, listCampaign );
        if ( read != ServiceStoreResult::Ok )
            return read;
        ServiceTransaction claims;
        for ( const ServiceMailCampaign& campaign : listCampaign )
        {
            claims.erase( ServiceMailCampaign::getClaimTable(), ServiceMailCampaignClaimKey{ campaign._campaignID, accountID }.view() );
            if ( claims.getWrites().size() < static_cast<size_t>( ServiceTransaction::kMaxWriteCount ) )
                continue;
            const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, claims );
            if ( committed != ServiceStoreResult::Ok )
                return committed;
            claims = ServiceTransaction{};
        }
        return claims.getWrites().empty() ? ServiceStoreResult::Ok : ServiceCommitRunner::commitOnce( connection, claims );
    }

    void MailboxStoreLogic::sweepExpired( IServiceStoreConnection& connection, UnixMilliseconds now, int32 maxCount, MailboxSweepStats& outStats )
    {
        outStats = MailboxSweepStats{};
        vector<ServiceRecord> listIndex;
        if ( ServiceRecordReader::readPage( connection, ServiceMail::getExpiryTable(), "", "", maxCount, SortOrder::Ascending, listIndex )._result != ServiceStoreResult::Ok )
        {
            ++outStats._failedCount;
            return;
        }
        const size_t width = static_cast<size_t>( ServiceKeyUtil::kHexWidth );
        for ( const ServiceRecord& index : listIndex )
        {
            uint64 expiresMs = 0;
            if ( index._key.size() <= width + 1 || ServiceKeyUtil::parseHex64( string_view( index._key ).substr( 0, width ), expiresMs ) == false )
            {
                ++outStats._failedCount;
                continue;
            }
            if ( UnixMilliseconds{ static_cast<int64>( expiresMs ) } > now )
                return; // 인덱스가 시각 순서이므로 나머지는 아직 정리할 때가 아니다
            const string_view            mailKey = string_view( index._key ).substr( width + 1 );
            ServiceTransaction           transaction;
            bool                         bReturned  = false;
            bool                         bDiscarded = false;
            vector<MailboxBalanceChange> listChange;
            if ( MailboxStoreLogicInternal::stageExpiry( connection, index, mailKey, now, transaction, bReturned, bDiscarded, listChange ) == false ||
                 ServiceCommitRunner::commitOnce( connection, transaction ) != ServiceStoreResult::Ok )
            {
                ++outStats._failedCount;
                continue;
            }
            for ( MailboxBalanceChange& change : listChange )
            {
                outStats._listChange.push_back( std::move( change ) );
            }
            if ( bReturned )
                ++outStats._returnedCount;
            else if ( bDiscarded )
                ++outStats._discardedCount;
            else
                ++outStats._removedCount;
        }
        outStats._bMore = static_cast<int32>( listIndex.size() ) == maxCount ? SW_TRUE : SW_FALSE;
    }
} // namespace sw
