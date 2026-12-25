#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Mailbox/Server/MailboxStoreLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Hash/RandomMix.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Kits/Feature/Online/Mailbox/Server/MailboxKitConfig.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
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
                view._created        = ServiceMailStore::getArrivalTime( record._message );
                view._expires        = record._message._expires;
                view._state          = record._state;
                view._bLiteralText   = record._message._bLiteralText;
                view._listAttachment = record._message._listAttachment;
                view._feeDue         = record._message._feeDue;
                return view;
            }

            static bool isExpired( const ServiceMailMessage& message, UnixMilliseconds now ) { return message._expires.count() > 0 && message._expires <= now; }
            /** @brief 아직 배송 중이면 true 입니다. 받는 쪽에는 없는 우편처럼 답한다. */
            static bool isInTransit( const ServiceMailMessage& message, UnixMilliseconds now ) { return message._available > now; }

            /** @brief 우편 하나를 읽어 해독합니다. 받는 계정 확인도 포함합니다. */
            static MailboxServiceResult readMail( IServiceStoreConnection& connection, uint64 accountID, string_view mailKey, ServiceMailRecord& outRecord )
            {
                uint64 recipient = 0;
                if ( ServiceMailStore::parseRecipient( mailKey, recipient ) == false || recipient != accountID )
                    return MailboxServiceResult::fail( OnlineError::kNotFound );
                ServiceRecord            record;
                const ServiceStoreResult read = connection.readRecord( ServiceMailStore::getMailTable(), mailKey, record );
                if ( read == ServiceStoreResult::NotFound )
                    return MailboxServiceResult::fail( OnlineError::kNotFound );
                if ( read != ServiceStoreResult::Ok || ServiceMailStore::decodeRecord( record, outRecord ) == false )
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

            /** @brief 받기 커밋의 결과입니다. 커밋에서 난 `Invalid` 는 이 우편 · 캠페인을 받는 트랜잭션이 규칙 · 쓰기 상한을 넘었다는 뜻이라 다시 해도 같아 `kInvalidRequest` 다. */
            static MailboxServiceResult toCommitResult( LedgerResult committed )
            {
                return committed == LedgerResult::Invalid ? MailboxServiceResult::fail( OnlineError::kInvalidRequest ) : toResult( committed );
            }

            static void collectAccountBalances( const LedgerTransferResult& serviceResult, uint64 accountID, vector<LedgerBalance>& inoutListBalance )
            {
                const LedgerHolder account = LedgerHolder::makeAccount( accountID );
                for ( const LedgerTransferResult::HolderBalance& holderBalance : serviceResult._listHolderBalance )
                {
                    if ( holderBalance._holder != account )
                        continue;
                    LedgerBalance* const pExisting = VectorUtil::findBy<&LedgerBalance::_assetID>( inoutListBalance, holderBalance._balance._assetID );
                    if ( pExisting != nullptr )
                        *pExisting = holderBalance._balance; // 같은 자산은 마지막 잔액 하나만 둔다
                    else
                        inoutListBalance.push_back( holderBalance._balance );
                }
            }

            /** @brief 계정이 맡긴 첨부에 이전 불가 자산이 있으면 true 입니다. 발행 재원(운영 · 보상 우편)은 계정 사이 이동이 아니라 보지 않는다. */
            static bool hasNonTransferableAttachment( const ServiceMailMessage& message, const ILedgerPolicy& ledgerPolicy )
            {
                if ( message._fundingHolder._kind != LedgerHolderKind::Account )
                    return false;
                return ContainerUtil::containsIf( message._listAttachment, [&]( const LedgerAssetAmount& attachment )
                { return ledgerPolicy.isTransferable( attachment._assetID.getText() ) == false; } );
            }

            /**
             * @brief 장비를 발행하는 수령이 이미 끝난 다른 수령의 분개와 부딪혔으면 true 입니다.
             * @details 요청마다 난수가 달라 같은 우편의 두 번째 수령은 다리(개체 id)가 다르고, 원장은 재생이 아니라 `JournalKeyReused` 로 답한다. 받은 것은 앞의 개체다.
             */
            static bool isIssuedByAnotherClaim( LedgerResult result, const LedgerTransferRequest& request )
            {
                return result == LedgerResult::JournalKeyReused && request._listMintItem.empty() == false;
            }

            static MailboxServiceResult claimCampaign( IServiceStoreConnection& connection, uint64 campaignID, const MailboxClaimInput& input, const ILedgerPolicy& ledgerPolicy,
                                                       MailboxClaimReply& outReply )
            {
                const ServiceMailCampaignClaimKey claimKey{ campaignID, input._accountID };
                return ServiceCommitRunner::run<MailboxServiceResult>( connection, "Mailbox.ClaimCampaign", [&]( ServiceCommitAttempt& attempt ) -> optional<MailboxServiceResult>
                {
                    // 캠페인은 시도마다 읽고 그 버전을 커밋 조건으로 건다 — 읽기와 커밋 사이에 운영자가 끝내거나 첨부를 바꾼 캠페인으로 지급하지 않는다.
                    ServiceRecord            campaignRecord;
                    const ServiceStoreResult read = attempt.readRecord( ServiceMailCampaign::getCampaignTable(), ServiceMailCampaignKey{ campaignID }.view(), campaignRecord );
                    if ( read == ServiceStoreResult::NotFound )
                        return MailboxServiceResult::fail( OnlineError::kNotFound );
                    ServiceMailCampaign campaign;
                    if ( read != ServiceStoreResult::Ok || ServiceMailCampaign::decode( campaignRecord, campaign ) == false )
                        return MailboxServiceResult::fail( OnlineError::kUnavailable );
                    if ( campaign.isActive( input._now ) == false )
                        return MailboxResult::Expired;
                    LedgerTransferRequest request{ ledgerPolicy };
                    if ( LedgerJournalKey::tryMakeFromToken( "mail.campaign", claimKey.view(), request._journalKey ) == false )
                        return MailboxServiceResult::fail( OnlineError::kInvalidRequest );
                    request._reason         = "mail.campaign";
                    request._memo           = campaign._titleKey.substr( 0, static_cast<size_t>( LedgerConstant::kMaxMemoSize ) );
                    request._time           = input._now;
                    request._instigatorID   = input._accountID;
                    request._instigatorKind = LedgerInstigatorKind::Player;
                    if ( ServiceMailStore::addAttachmentLegs( campaign._listAttachment, LedgerHolder::makeMint(), LedgerHolder::makeAccount( input._accountID ), request ) == false )
                        return toResult( LedgerResult::Invalid );
                    if ( request.issueInstances( ledgerPolicy, input._issueSeed ) == false )
                        return toResult( LedgerResult::Invalid );
                    ServiceTransaction   transaction;
                    LedgerTransferResult serviceResult;
                    const LedgerResult   staged = LedgerStore::stageTransfer( attempt, request, transaction, serviceResult );
                    if ( isIssuedByAnotherClaim( staged, request ) )
                        return MailboxResult::AlreadyClaimed; // 분개 키가 캠페인 + 계정이다
                    if ( staged != LedgerResult::Ok )
                        return toResult( staged );
                    if ( serviceResult._bReplayed == SW_TRUE )
                        return MailboxResult::AlreadyClaimed;
                    transaction.put( ServiceMailCampaign::getClaimTable(), claimKey.view(), ServiceRecord::kAbsentVersion );
                    const LedgerResult committed = LedgerStore::commitTransfer( attempt, transaction, request, serviceResult );
                    if ( committed == LedgerResult::Conflict || isIssuedByAnotherClaim( committed, request ) )
                        return nullopt;
                    if ( committed != LedgerResult::Ok )
                        return toCommitResult( committed );
                    if ( serviceResult._bReplayed == SW_TRUE )
                        return MailboxResult::AlreadyClaimed;
                    collectAccountBalances( serviceResult, input._accountID, outReply._listBalance );
                    ++outReply._claimedCount;
                    return MailboxServiceResult{ MailboxResult::Ok };
                } );
            }

            /** @brief 모두 받기의 우편 하나입니다. 받을 수 있으면 받고 @p inoutFirstFailure 에 첫 실패를 남깁니다. */
            static void claimOne( IServiceStoreConnection& connection, const ServiceRecord& record, uint64 accountID, UnixMilliseconds now, Duration claimedRetention, uint64 issueSeed,
                                  const ILedgerPolicy& ledgerPolicy, MailboxClaimReply& inoutReply, MailboxServiceResult& inoutFirstFailure )
            {
                ServiceMailRecord mail;
                // 착불은 모두 받기로 받지 않는다. 요금을 내는 데 동의를 따로 받는다
                const bool bClaimable = ServiceMailStore::decodeRecord( record, mail ) && mail._state != ServiceMailState::Claimed && mail._message._listAttachment.empty() == false &&
                                        isExpired( mail._message, now ) == false && isInTransit( mail._message, now ) == false && mail._message._feeDue._amount == 0;
                if ( bClaimable == false )
                    return;
                MailboxClaimInput input;
                input._mailKey                           = record._key;
                input._accountID                         = accountID;
                input._now                               = now;
                input._claimedRetention                  = claimedRetention;
                input._issueSeed                         = issueSeed;
                const MailboxServiceResult result        = MailboxStoreLogic::claim( connection, input, ledgerPolicy, inoutReply );
                const bool                 bFirstFailure = result != MailboxResult::Ok && result != MailboxResult::AlreadyClaimed && inoutFirstFailure == MailboxResult::Ok;
                if ( bFirstFailure )
                    inoutFirstFailure = result; // 하나가 상한에 걸려도 나머지는 받는다. 첫 실패를 알린다
            }

            /** @brief 만료 인덱스 하나를 처리할 트랜잭션을 붙입니다. 실패하면 false 를 반환하며 그 인덱스는 다음 정리가 다시 봅니다. */
            static bool stageExpiry( IServiceStoreConnection& connection, const ServiceRecord& index, string_view mailKey, UnixMilliseconds now, ServiceTransaction& inoutTransaction,
                                     bool& outbReturned, bool& outbDiscarded, vector<LedgerBalanceChange>& outListChange )
            {
                outbReturned  = false;
                outbDiscarded = false;
                inoutTransaction.erase( ServiceMailStore::getExpiryTable(), index._key, index._version );
                ServiceRecord            record;
                const ServiceStoreResult read = connection.readRecord( ServiceMailStore::getMailTable(), mailKey, record );
                if ( ServiceStoreResultInfo::isReadAnswered( read ) == false )
                    return false;
                ServiceMailRecord mail;
                if ( read == ServiceStoreResult::NotFound || ServiceMailStore::decodeRecord( record, mail ) == false )
                    return true; // 없는 우편이므로 인덱스만 지운다
                if ( mail._state == ServiceMailState::Claimed )
                {
                    // 받은 뒤 보관 기간이 지났다. 첨부는 이미 받는 계정에 있고 수령 분개는 원장에 남으므로 우편만 지운다
                    if ( isExpired( mail._message, now ) )
                        inoutTransaction.erase( ServiceMailStore::getMailTable(), mailKey, record._version );
                    return true;
                }
                inoutTransaction.erase( ServiceMailStore::getMailTable(), mailKey, record._version );
                const bool bEscrowed = mail._message._fundingHolder._kind != LedgerHolderKind::Mint && mail._message._listAttachment.empty() == false;
                if ( bEscrowed == false )
                    return true;
                outbReturned  = mail._message._expiryAction == ServiceMailExpiryAction::ReturnToSender;
                outbDiscarded = outbReturned == false;
                if ( stageEscrowRelease( connection, mail, mailKey, outbReturned, now, inoutTransaction, outListChange ) == false )
                    return false;
                outbDiscarded = outbReturned == false; // 돌려줄 계정이 지워졌으면 소각으로 바뀐다
                return true;
            }

            /**
             * @brief 맡긴 첨부를 보낸 계정에 돌려주거나(@p inoutbReturn) 소각하는 분개를 붙입니다. 만료와 돌려보내기가 같은 분개 키를 써 한 번만 움직입니다.
             * @details 돌려줄 계정이 탈퇴로 지워졌으면 소각하고 @p inoutbReturn 을 끕니다.
             */
            [[nodiscard]] static bool stageEscrowRelease( IServiceStoreConnection& connection, const ServiceMailRecord& mail, string_view mailKey, bool& inoutbReturn, UnixMilliseconds now,
                                                          ServiceTransaction& inoutTransaction, vector<LedgerBalanceChange>& outListChange )
            {
                const LedgerHolder                  escrow = ServiceMailStore::makeEscrowHolder( mailKey );
                const LedgerHolder                  target = inoutbReturn ? mail._message._fundingHolder : LedgerHolder::makeSink();
                static const MailReturnLedgerPolicy s_returnPolicy;
                LedgerTransferRequest               request{ s_returnPolicy };
                if ( LedgerJournalKey::tryMakeFromToken( "mail.expire", escrow._escrowToken, request._journalKey ) == false )
                    return false;
                request._reason         = inoutbReturn ? "mail.return" : "mail.expire";
                request._time           = now;
                request._instigatorKind = LedgerInstigatorKind::System;
                if ( ServiceMailStore::addAttachmentLegs( mail._message._listAttachment, escrow, target, request ) == false )
                    return false;
                LedgerTransferResult serviceResult;
                LedgerResult         staged = LedgerStore::stageTransfer( connection, request, inoutTransaction, serviceResult );
                if ( staged == LedgerResult::AccountDeleted && inoutbReturn )
                {
                    // 보낸 계정이 탈퇴로 지워졌다 — 돌려줄 곳이 없으므로 버리는 만료와 같이 소각한다(같은 분개 키)
                    inoutbReturn    = false;
                    request._reason = "mail.expire";
                    for ( LedgerPosting& posting : request._listPosting )
                    {
                        posting._to = LedgerHolder::makeSink();
                    }
                    staged = LedgerStore::stageTransfer( connection, request, inoutTransaction, serviceResult );
                }
                if ( staged != LedgerResult::Ok || serviceResult._bReplayed == SW_TRUE )
                    return false;
                if ( inoutbReturn )
                    serviceResult.appendAccountChanges( outListChange );
                return true;
            }

            static constexpr int32 kRemovalPageSize = 32; ///< 탈퇴 정리가 한 번에 읽는 레코드 수

            /** @brief 지운 계정의 받은 우편 하나를 지우는 쓰기를 붙입니다. 받지 않은 맡긴 첨부는 소각합니다. 읽지 못하는 우편도 지웁니다(지운 계정의 것이다). */
            [[nodiscard]] static bool stageMailRemoval( IServiceStoreConnection& connection, const ServiceRecord& record, UnixMilliseconds now, ServiceTransaction& inoutTransaction )
            {
                inoutTransaction.erase( ServiceMailStore::getMailTable(), record._key, record._version );
                ServiceMailRecord mail;
                if ( ServiceMailStore::decodeRecord( record, mail ) == false )
                {
                    SW_LOG_WARNING_ID( "MailboxStoreLogic.ErasedMailUnreadable", "The mail '%#' of a deleted account is unreadable - it is erased without its indexes", record._key.c_str() );
                    return true;
                }
                if ( mail._message._expires.count() > 0 )
                    inoutTransaction.erase( ServiceMailStore::getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( mail._message._expires, record._key ) );
                inoutTransaction.erase( ServiceMailStore::getNotificationTable(), ServiceTTLRule::makeTTLIndexKey( ServiceMailStore::getArrivalTime( mail._message ), record._key ) ); // 알림 키는 도착 시각 + 우편 키다
                const bool bEscrowed = mail._state != ServiceMailState::Claimed && mail._message._fundingHolder._kind != LedgerHolderKind::Mint && mail._message._listAttachment.empty() == false;
                if ( bEscrowed == false )
                    return true;
                const LedgerHolder    escrow  = ServiceMailStore::makeEscrowHolder( record._key );
                LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy(); // 소각만 한다
                if ( LedgerJournalKey::tryMakeFromToken( "mail.expire", escrow._escrowToken, request._journalKey ) == false )
                    return false;
                request._reason         = "mail.expire";
                request._time           = now;
                request._instigatorKind = LedgerInstigatorKind::System;
                if ( ServiceMailStore::addAttachmentLegs( mail._message._listAttachment, escrow, LedgerHolder::makeSink(), request ) == false )
                    return false;
                LedgerTransferResult serviceResult;
                return LedgerStore::stageTransfer( connection, request, inoutTransaction, serviceResult ) == LedgerResult::Ok;
            }
        };
    } // namespace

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
                MailView& view       = outReply._listMail.emplace_back();
                view._mailKey        = MailboxCampaignMailKey{ campaign._campaignID }.str();
                view._titleKey       = campaign._titleKey;
                view._body           = campaign._body;
                view._senderName     = campaign._senderName;
                view._created        = campaign._start;
                view._expires        = campaign._end;
                view._bLiteralText   = campaign._bLiteralText;
                view._kind           = MailboxMailKind::Campaign;
                view._listAttachment = campaign._listAttachment;
            }
        }
        vector<ServiceRecord>   listRecord;
        const ServiceRecordPage page = ServiceRecordReader::readPage( connection, ServiceMailStore::getMailTable(), ServiceMailStore::makeRecipientPrefix( accountID ), request._cursor, request._maxCount,
                                                                      SortOrder::Descending, listRecord );
        if ( page.isOk() == false )
            return MailboxServiceResult::fail( OnlineError::kUnavailable );
        for ( const ServiceRecord& record : listRecord )
        {
            ServiceMailRecord mail;
            if ( ServiceMailStore::decodeRecord( record, mail ) == false )
            {
                SW_LOG_ERROR_ID( "MailboxStoreLogic.MailUnreadable", "Mail '%#' is unreadable", record._key );
                continue;
            }
            if ( MailboxStoreLogicInternal::isExpired( mail._message, now ) || MailboxStoreLogicInternal::isInTransit( mail._message, now ) )
                continue; // 곧 정리될 우편과 배송 중인 소포는 목록에 보이지 않는다
            mail._mailKey = record._key;
            outReply._listMail.push_back( MailboxStoreLogicInternal::makeView( mail ) );
        }
        outReply._nextCursor = page._nextCursor;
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
        transaction.put( ServiceMailStore::getMailTable(), mail._mailKey, ServiceMailStore::encodeRecord( mail ), mail._version );
        const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
        if ( committed == ServiceStoreResult::Conflict )
            return MailboxResult::Ok; // 그사이 받았거나 읽었으므로 읽음 표시는 덮어쓰지 않는다
        return committed == ServiceStoreResult::Ok ? MailboxServiceResult{ MailboxResult::Ok } : MailboxServiceResult::fail( OnlineError::kUnavailable );
    }

    MailboxServiceResult MailboxStoreLogic::claim( IServiceStoreConnection& connection, const MailboxClaimInput& input, const ILedgerPolicy& ledgerPolicy, MailboxClaimReply& outReply )
    {
        const string_view mailKey = input._mailKey;
        if ( input._kind == MailboxMailKind::Campaign )
        {
            uint64 campaignID = 0;
            if ( MailboxCampaignMailKey::tryParse( mailKey, campaignID ) == false )
                return MailboxServiceResult::fail( OnlineError::kNotFound );
            return MailboxStoreLogicInternal::claimCampaign( connection, campaignID, input, ledgerPolicy, outReply );
        }
        return ServiceCommitRunner::run<MailboxServiceResult>( connection, "Mailbox.Claim", [&]( ServiceCommitAttempt& attempt ) -> optional<MailboxServiceResult>
        {
            ServiceMailRecord          mail;
            const MailboxServiceResult read = MailboxStoreLogicInternal::readMail( attempt, input._accountID, mailKey, mail );
            if ( read != MailboxResult::Ok )
                return read;
            if ( MailboxStoreLogicInternal::isInTransit( mail._message, input._now ) )
                return MailboxServiceResult::fail( OnlineError::kNotFound );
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
                const LedgerHolder escrow  = ServiceMailStore::makeEscrowHolder( mailKey );
                const LedgerHolder funding = mail._message._fundingHolder._kind == LedgerHolderKind::Mint ? LedgerHolder::makeMint() : escrow;
                if ( LedgerJournalKey::tryMakeFromToken( "mail.claim", escrow._escrowToken, request._journalKey ) == false )
                    return MailboxServiceResult::fail( OnlineError::kInvalidRequest );
                request._reason         = "mail.claim";
                request._memo           = mail._message._titleKey.substr( 0, static_cast<size_t>( LedgerConstant::kMaxMemoSize ) );
                request._time           = input._now;
                request._instigatorID   = input._accountID;
                request._instigatorKind = LedgerInstigatorKind::Player;
                if ( ServiceMailStore::addAttachmentLegs( mail._message._listAttachment, funding, LedgerHolder::makeAccount( input._accountID ), request ) == false )
                    return MailboxStoreLogicInternal::toResult( LedgerResult::Invalid );
                const LedgerAssetAmount& due = mail._message._feeDue;
                if ( due._amount > 0 ) // 착불 요금은 첨부와 같은 분개로 낸다(금화를 받아 그 금화로 내도 순변화로 맞는다)
                    request.addPosting( LedgerHolder::makeAccount( input._accountID ), LedgerHolder::makeSink(), due._assetID, due._amount );
                if ( request.issueInstances( ledgerPolicy, input._issueSeed ) == false )
                    return MailboxStoreLogicInternal::toResult( LedgerResult::Invalid );
                const LedgerResult staged = LedgerStore::stageTransfer( attempt, request, transaction, serviceResult );
                if ( MailboxStoreLogicInternal::isIssuedByAnotherClaim( staged, request ) )
                    return nullopt; // 우편을 읽은 뒤 다른 요청이 받았다. 다음 시도가 받은 우편으로 답한다
                if ( staged != LedgerResult::Ok )
                {
                    const bool bFeeShort = due._amount > 0 && serviceResult._failedPostingIndex == static_cast<int32>( request._listPosting.size() ) - 1;
                    if ( staged == LedgerResult::InsufficientFunds && bFeeShort )
                        return MailboxResult::NotEnoughFunds;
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
                    transaction.erase( ServiceMailStore::getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( mail._message._expires, mailKey ) );
                transaction.put( ServiceMailStore::getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( claimedExpiry, mailKey ), ServiceRecord::kAbsentVersion );
            }
            mail._state            = ServiceMailState::Claimed;
            mail._message._expires = claimedExpiry;
            transaction.put( ServiceMailStore::getMailTable(), mail._mailKey, ServiceMailStore::encodeRecord( mail ), mail._version );
            if ( bHasAttachment )
            {
                const LedgerResult committed = LedgerStore::commitTransfer( attempt, transaction, request, serviceResult );
                if ( committed == LedgerResult::Conflict || MailboxStoreLogicInternal::isIssuedByAnotherClaim( committed, request ) )
                    return nullopt; // 그사이 읽음 표시 등으로 버전이 바뀌었거나 다른 요청이 받았다
                if ( committed != LedgerResult::Ok )
                    return MailboxStoreLogicInternal::toCommitResult( committed );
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

    MailboxServiceResult MailboxStoreLogic::claimAll( IServiceStoreConnection& connection, uint64 accountID, UnixMilliseconds now, Duration claimedRetention, uint64 issueSeed, int32 maxClaimCount,
                                                      int32 maxScanCount, const ILedgerPolicy& ledgerPolicy, MailboxClaimReply& outReply )
    {
        outReply                           = MailboxClaimReply{};
        MailboxServiceResult  firstFailure = MailboxResult::Ok;
        const string          prefix       = ServiceMailStore::makeRecipientPrefix( accountID );
        string                cursorKey;
        int32                 scannedCount = 0;
        vector<ServiceRecord> listRecord;
        for ( ;; )
        {
            listRecord.clear();
            const ServiceRecordPage page = ServiceRecordReader::readPage( connection, ServiceMailStore::getMailTable(), prefix, cursorKey, MailboxProtocol::kMaxListCount, SortOrder::Descending, listRecord );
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
                const uint64 mailSeed = issueSeed != 0 ? RandomMix::mix64( issueSeed + static_cast<uint64>( scannedCount ) ) : 0; // 우편끼리 같은 개체 id 를 내지 않는다
                MailboxStoreLogicInternal::claimOne( connection, record, accountID, now, claimedRetention, mailSeed, ledgerPolicy, outReply, firstFailure );
            }
            if ( outReply._bMoreRemaining == SW_TRUE || page.hasMore() == false )
                break;
            cursorKey = page._nextCursor; // 이 키 다음(더 오래된 것)부터
        }
        const MailboxServiceResult serviceResult = outReply._claimedCount > 0 ? MailboxServiceResult{ MailboxResult::Ok } : firstFailure;
        outReply._result                         = serviceResult._result;
        return serviceResult;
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
            transaction.erase( ServiceMailStore::getMailTable(), mail._mailKey, mail._version );
            if ( mail._message._expires.count() > 0 ) // 받은 우편도 보관 기간 만료 인덱스가 있다
                transaction.erase( ServiceMailStore::getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( mail._message._expires, mailKey ) );
            return attempt.commitAnswer( transaction, MailboxServiceResult{ MailboxResult::Ok } );
        } );
    }

    const ServiceRecordTable<MailboxParcelQuotaRecord>& MailboxStoreLogic::getParcelQuotaTable()
    {
        static const ServiceRecordTable<MailboxParcelQuotaRecord> s_table{ "mail_parcel_quota" };
        return s_table;
    }

    MailboxServiceResult MailboxStoreLogic::sendParcel( IServiceStoreConnection& connection, const MailboxParcelRequest& request, const MailboxParcelInput& input,
                                                        const ILedgerPolicy& ledgerPolicy, MailboxParcelReply& outReply )
    {
        static constexpr int64 kMillisecondsPerDay = 24ll * 60 * 60 * 1000;

        outReply                                  = MailboxParcelReply{};
        const MailboxParcelSettings&  policy      = input._policy;
        const int32                   itemCount   = static_cast<int32>( request._listAttachment.size() );
        const bool                    bCountOk    = 0 < itemCount && itemCount <= ServiceMailConstant::kMaxAttachmentCount;
        const bool                    bShapeOk    = bCountOk && request._recipientName.empty() == false;
        const bool                    bKeyOk      = input._keyHigh != 0 || input._keyLow != 0;
        const optional<LedgerAssetID> feeCurrency = LedgerAssetID::tryParse( policy._feeCurrency );
        if ( feeCurrency.has_value() == false )
            return MailboxServiceResult::fail( OnlineError::kUnavailable );
        if ( bShapeOk == false || bKeyOk == false )
            return MailboxServiceResult::fail( OnlineError::kInvalidRequest );
        for ( const LedgerAssetAmount& attachment : request._listAttachment )
        {
            if ( attachment._assetID.isValidAmount( attachment._amount ) == false )
                return MailboxServiceResult::fail( OnlineError::kInvalidRequest );
            if ( ledgerPolicy.isTransferable( attachment._assetID.getText() ) == false )
                return MailboxResult::NotTradable;
        }
        const bool             bInsured  = request._bInsured == SW_TRUE;
        const int64            fee       = policy._baseFee + policy._attachmentFee * itemCount + ( bInsured ? policy._insuranceFee : 0 );
        const bool             bDue      = request._bCashOnDelivery == SW_TRUE && fee > 0;
        const bool             bLost     = bInsured == false && input._lossRoll < policy._lossPermille;
        const UnixMilliseconds available = input._now + policy._deliveryDelay;
        const LedgerHolder     sender    = LedgerHolder::makeAccount( input._accountID );

        // 토큰에 보낸 계정이 들어가 다른 계정의 같은 멱등 키와 겹치지 않는다
        string token = "parcel.";
        ServiceKeyUtil::appendHex64( token, input._accountID );
        token.push_back( '.' );
        ServiceKeyUtil::appendHex64( token, input._keyHigh );
        ServiceKeyUtil::appendHex64( token, input._keyLow );

        bool                       bReplayed = false;
        const MailboxServiceResult result    = ServiceCommitRunner::run<MailboxServiceResult>( connection, "Mailbox.SendParcel", [&]( ServiceCommitAttempt& attempt ) -> optional<MailboxServiceResult>
        {
            bReplayed = false;
            string                   mailKey;
            const ServiceStoreResult sent = ServiceMailStore::readSent( attempt, input._accountID, token, mailKey );
            if ( sent == ServiceStoreResult::Ok )
            {
                bReplayed = true; // 이미 보냈다. 상한을 세지 않고 분실도 다시 정하지 않는다
                return MailboxServiceResult{ MailboxResult::Ok };
            }
            if ( sent != ServiceStoreResult::NotFound )
                return MailboxServiceResult::fail( OnlineError::kUnavailable );

            AccountIdentity          recipient;
            const ServiceStoreResult found = input._nameIndex.readIdentityByDisplayName( attempt, request._recipientName, recipient );
            if ( found != ServiceStoreResult::Ok && found != ServiceStoreResult::NotFound )
                return MailboxServiceResult::fail( OnlineError::kUnavailable );
            const bool bNoRecipient = recipient._accountID == kInvalidAccountID || recipient._accountID == input._accountID;
            if ( found == ServiceStoreResult::NotFound || bNoRecipient )
                return MailboxResult::UnknownRecipient;
            if ( input._pBlockList != nullptr )
            {
                AccountBlockState        blockState = AccountBlockState::Unknown;
                const ServiceStoreResult blockRead  = input._pBlockList->readBlockState( attempt, recipient._accountID, input._accountID, blockState );
                if ( blockRead != ServiceStoreResult::Ok || blockState == AccountBlockState::Unknown )
                    return MailboxServiceResult::fail( OnlineError::kUnavailable ); // 모르면 보내지 않는다
                if ( blockState == AccountBlockState::Blocked )
                    return MailboxResult::RecipientRefused;
            }

            const string             quotaKey = ServiceKeyUtil::makeHex64( input._accountID );
            const int64              day      = input._now.count() / kMillisecondsPerDay;
            MailboxParcelQuotaRecord quota;
            uint64                   quotaVersion = ServiceRecord::kAbsentVersion;
            ServiceRecord            quotaRaw;
            const ServiceStoreResult quotaRead = attempt.readRecord( getParcelQuotaTable(), quotaKey, quotaRaw );
            if ( quotaRead == ServiceStoreResult::Ok )
            {
                if ( getParcelQuotaTable().decode( quotaRaw, quota ) == false )
                    return MailboxServiceResult::fail( OnlineError::kUnavailable );
                quotaVersion = quotaRaw._version;
            }
            else if ( quotaRead != ServiceStoreResult::NotFound )
            {
                return MailboxServiceResult::fail( OnlineError::kUnavailable );
            }
            if ( quota._day != day )
            {
                quota._day   = day;
                quota._count = 0;
            }
            if ( quota._count >= policy._maxSendPerDay )
                return MailboxResult::SendLimitReached;
            ++quota._count;

            ServiceTransaction transaction;
            transaction.put( getParcelQuotaTable(), quotaKey, quota, quotaVersion );
            if ( bLost )
            {
                // 잃은 소포: 첨부와 보낸 쪽 요금을 소각하고 보낸 계정에 알림만 보낸다. 알림의 보낸 기록이 재전송을 가린다
                ServiceMailMessage lostMail   = ServiceMailStore::makeMintMessage( input._accountID, token, input._now );
                lostMail._titleKey            = MailboxProtocol::kParcelLostTitleKey;
                lostMail._available           = available;
                lostMail._expires             = available + policy._retention;
                bool               bLostSent  = false;
                const LedgerResult stagedLost = ServiceMailStore::stageSend( attempt, lostMail, transaction, mailKey, bLostSent );
                if ( stagedLost != LedgerResult::Ok || bLostSent )
                    return MailboxServiceResult::fail( OnlineError::kUnavailable );
                LedgerTransferRequest burn = LedgerTransferRequest::makeWithoutPolicy();
                if ( LedgerJournalKey::tryMakeFromToken( "mail.lost", token, burn._journalKey ) == false )
                    return MailboxServiceResult::fail( OnlineError::kInvalidRequest );
                burn._reason         = "mail.lost";
                burn._time           = input._now;
                burn._instigatorID   = input._accountID;
                burn._instigatorKind = LedgerInstigatorKind::Player;
                if ( ServiceMailStore::addAttachmentLegs( request._listAttachment, sender, LedgerHolder::makeSink(), burn ) == false )
                    return MailboxServiceResult::fail( OnlineError::kInvalidRequest );
                if ( bDue == false && fee > 0 )
                    burn.addPosting( sender, LedgerHolder::makeSink(), *feeCurrency, fee );
                LedgerTransferResult serviceResult;
                const LedgerResult   staged = LedgerStore::stageTransfer( attempt, burn, transaction, serviceResult );
                if ( staged == LedgerResult::InsufficientFunds )
                    return MailboxResult::NotEnoughFunds;
                if ( staged != LedgerResult::Ok )
                    return MailboxStoreLogicInternal::toResult( staged );
                const LedgerResult committed = LedgerStore::commitTransfer( attempt, transaction, burn, serviceResult );
                if ( committed == LedgerResult::Conflict )
                    return nullopt;
                return MailboxStoreLogicInternal::toCommitResult( committed );
            }

            AccountIdentity senderIdentity;
            if ( input._nameIndex.readIdentity( attempt, input._accountID, senderIdentity ) != ServiceStoreResult::Ok )
                return MailboxServiceResult::fail( OnlineError::kUnavailable );
            ServiceMailMessage message;
            message._listAttachment     = request._listAttachment;
            message._titleKey           = MailboxProtocol::kParcelTitleKey;
            message._senderName         = senderIdentity._displayName;
            message._idempotencyKey     = token;
            message._fundingHolder      = sender;
            message._recipientAccountID = recipient._accountID;
            message._instigatorID       = input._accountID;
            message._instigatorKind     = LedgerInstigatorKind::Player;
            message._created            = input._now;
            message._available          = available;
            message._expires            = available + policy._retention;
            message._expiryAction       = ServiceMailExpiryAction::ReturnToSender;
            vector<LedgerPosting> listFee;
            if ( bDue )
                message._feeDue = LedgerAssetAmount{ *feeCurrency, fee };
            else if ( fee > 0 )
                listFee.push_back( LedgerPosting{ sender, LedgerHolder::makeSink(), *feeCurrency, fee } );

            bool               bMailExists = false;
            const LedgerResult staged      = ServiceMailStore::stageSend( attempt, message, transaction, mailKey, bMailExists, listFee );
            if ( staged == LedgerResult::InsufficientFunds )
                return MailboxResult::NotEnoughFunds;
            if ( staged != LedgerResult::Ok )
                return MailboxStoreLogicInternal::toResult( staged );
            if ( bMailExists )
                return MailboxServiceResult::fail( OnlineError::kUnavailable ); // 보낸 계정의 기록 없이 받는 쪽 기록만 있을 수 없다(한 트랜잭션)
            ServiceMailStore::stageSentMarker( input._accountID, token, mailKey, input._now, transaction );
            return attempt.commitAnswer( transaction, MailboxServiceResult{ MailboxResult::Ok } );
        } );
        outReply._result                     = result._result;
        if ( result != MailboxResult::Ok )
            return result;

        outReply._fee     = LedgerAssetAmount{ *feeCurrency, fee };
        outReply._arrival = bReplayed ? UnixMilliseconds{} : available;
        vector<LedgerAssetID> listAsset{ *feeCurrency };
        for ( const LedgerAssetAmount& attachment : request._listAttachment )
        {
            if ( VectorUtil::contains( listAsset, attachment._assetID ) == false )
                listAsset.push_back( attachment._assetID );
        }
        for ( const LedgerAssetID& assetID : listAsset )
        {
            LedgerBalance balance;
            if ( LedgerStore::readBalance( connection, sender, assetID, balance ) == ServiceStoreResult::Ok )
                outReply._listBalance.push_back( balance ); // 못 읽으면 싣지 않는다. 클라이언트는 다음 조회에서 본다
        }
        return result;
    }

    MailboxServiceResult MailboxStoreLogic::returnParcel( IServiceStoreConnection& connection, uint64 accountID, string_view mailKey, UnixMilliseconds now,
                                                          vector<LedgerBalanceChange>& outListChange )
    {
        outListChange.clear();
        vector<LedgerBalanceChange> listChange;
        const MailboxServiceResult  result = ServiceCommitRunner::run<MailboxServiceResult>( connection, "Mailbox.ReturnParcel", [&]( ServiceCommitAttempt& attempt ) -> optional<MailboxServiceResult>
        {
            listChange.clear();
            ServiceMailRecord          mail;
            const MailboxServiceResult read = MailboxStoreLogicInternal::readMail( attempt, accountID, mailKey, mail );
            if ( read != MailboxResult::Ok )
                return read;
            if ( MailboxStoreLogicInternal::isInTransit( mail._message, now ) )
                return MailboxServiceResult::fail( OnlineError::kNotFound );
            const bool bPlayerParcel = mail._message._fundingHolder._kind == LedgerHolderKind::Account && mail._message._listAttachment.empty() == false;
            if ( mail._state == ServiceMailState::Claimed || bPlayerParcel == false )
                return MailboxResult::ReturnRefused;
            if ( MailboxStoreLogicInternal::isExpired( mail._message, now ) )
                return MailboxResult::Expired; // 만료 정리가 돌려준다

            ServiceTransaction transaction;
            transaction.erase( ServiceMailStore::getMailTable(), mail._mailKey, mail._version );
            if ( mail._message._expires.count() > 0 )
                transaction.erase( ServiceMailStore::getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( mail._message._expires, mailKey ) );
            transaction.erase( ServiceMailStore::getNotificationTable(), ServiceTTLRule::makeTTLIndexKey( ServiceMailStore::getArrivalTime( mail._message ), mailKey ) );
            bool bReturn = true;
            if ( MailboxStoreLogicInternal::stageEscrowRelease( attempt, mail, mailKey, bReturn, now, transaction, listChange ) == false )
                return MailboxServiceResult::fail( OnlineError::kUnavailable );
            return attempt.commitAnswer( transaction, MailboxServiceResult{ MailboxResult::Ok } );
        } );
        if ( result == MailboxResult::Ok )
            outListChange = std::move( listChange );
        return result;
    }

    ServiceStoreResult MailboxStoreLogic::deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now )
    {
        using Internal      = MailboxStoreLogicInternal;
        const string prefix = ServiceMailStore::makeRecipientPrefix( accountID );
        while ( true )
        {
            vector<ServiceRecord>    listMail;
            const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, ServiceMailStore::getMailTable(), prefix, "", Internal::kRemovalPageSize, SortOrder::Ascending, listMail )._result;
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
        const ServiceStoreResult sent = ServiceCommitRunner::erasePrefix( connection, ServiceMailStore::getSentTable(), prefix );
        if ( sent != ServiceStoreResult::Ok )
            return sent;
        ServiceTransaction quota;
        quota.erase( getParcelQuotaTable(), ServiceKeyUtil::makeHex64( accountID ) );
        const ServiceStoreResult quotaErased = ServiceCommitRunner::commitOnce( connection, quota );
        if ( quotaErased != ServiceStoreResult::Ok )
            return quotaErased;
        vector<ServiceMailCampaign> listCampaign;
        const ServiceStoreResult    read = ServiceMailCampaign::listCampaigns( connection, listCampaign );
        if ( read != ServiceStoreResult::Ok )
            return read;
        ServiceTransaction claims;
        for ( const ServiceMailCampaign& campaign : listCampaign )
        {
            claims.erase( ServiceMailCampaign::getClaimTable(), ServiceMailCampaignClaimKey{ campaign._campaignID, accountID }.view() );
            const ServiceStoreResult committed = ServiceCommitRunner::commitWhenFull( connection, claims );
            if ( committed != ServiceStoreResult::Ok )
                return committed;
        }
        return ServiceCommitRunner::commitRemaining( connection, claims );
    }

    void MailboxStoreLogic::sweepExpired( IServiceStoreConnection& connection, UnixMilliseconds now, int32 maxCount, MailboxSweepStats& outStats )
    {
        outStats = MailboxSweepStats{};
        // 정리하지 못한 줄(깨진 키 · 실패)은 인덱스에 남는다. 앞 maxCount 개만 읽으면 그런 줄이 쌓인 머리가 뒤의 만료를 영영 막고, 가득 찬 쪽이라 `_bMore` 로 매 틱 다시 돌았다.
        // 그래서 쪽을 넘기며 정리한 수만 세고, maxCount 개를 정리한 뒤에도 정리할 줄이 남았을 때만 `_bMore` 다.
        int32                    sweptCount = 0;
        const ServiceStoreResult visited    = ServiceRecordReader::visitAll( connection, ServiceMailStore::getExpiryTable(), "", maxCount, [&]( const ServiceRecord& index ) -> bool
        {
            UnixMilliseconds expires{};
            string_view      mailKey;
            if ( ServiceTTLRule::parseTTLIndexKey( index._key, expires, mailKey ) == false )
            {
                ++outStats._failedCount;
                return true;
            }
            if ( expires > now )
                return false; // 인덱스가 시각 순서이므로 나머지는 아직 정리할 때가 아니다
            if ( sweptCount >= maxCount )
            {
                outStats._bMore = SW_TRUE; // 상한을 채운 뒤에도 정리할 줄이 남아 있을 때만 켠다
                return false;
            }
            ServiceTransaction          transaction;
            bool                        bReturned  = false;
            bool                        bDiscarded = false;
            vector<LedgerBalanceChange> listChange;
            if ( MailboxStoreLogicInternal::stageExpiry( connection, index, mailKey, now, transaction, bReturned, bDiscarded, listChange ) == false ||
                 ServiceCommitRunner::commitOnce( connection, transaction ) != ServiceStoreResult::Ok )
            {
                ++outStats._failedCount;
                return true;
            }
            for ( LedgerBalanceChange& change : listChange )
            {
                outStats._listChange.push_back( std::move( change ) );
            }
            if ( bReturned )
                ++outStats._returnedCount;
            else if ( bDiscarded )
                ++outStats._discardedCount;
            else
                ++outStats._removedCount;
            ++sweptCount;
            return true;
        } );
        if ( visited != ServiceStoreResult::Ok )
            ++outStats._failedCount;
    }
} // namespace sw
