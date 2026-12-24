#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Server/AdminStoreLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotency.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/Ledger.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMail.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailCampaign.h"
#include "Game/Framework/Runtime/Online/Report/Server/ServiceReportStore.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanction.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include <limits>

namespace sw
{
    namespace
    {
        /** @brief 운영자 등급(`admin_role`) 키 `<계정 16진>` 입니다. */
        struct AdminRoleKeyShape
        {
            static constexpr const utf8* kLayout = "%x";
        };
        using AdminRoleKey = ServiceKey<AdminRoleKeyShape>;

        struct AdminStoreLogicInternal
        {
            static constexpr const utf8* kGMSenderName     = "mail.sender.gm";
            static constexpr const utf8* kIdempotencyScope = "gm"; ///< GM 명령의 멱등 기록 범위. 주인은 명령을 낸 운영자 계정이다
            /// 일괄 우편 한 통이 붙이는 쓰기 상한(우편 · 보낸 기록 · 보낸 색인 · 만료 색인 · 알림, `ServiceMail::stageSend`). GM 우편은 발행이라 맡김 분개가 없다
            static constexpr int32 kMaxBulkMailWriteCount = 5;
            static constexpr int32 kAuditWriteCount       = 2; ///< 감사 기록 · 그 TTL 색인(`ServiceAuditLog::stageEntry`)
            static_assert( AdminProtocol::kMaxBulkCount * kMaxBulkMailWriteCount + kAuditWriteCount + ServiceIdempotency::kCommitWriteCount <= ServiceTransaction::kMaxWriteCount,
                           "일괄 우편의 최대 수신자 트랜잭션이 쓰기 상한을 넘는다 - kMaxBulkCount 를 줄이거나 쓰기를 나눈다" );

            static AdminServiceResult finish( AdminReply& outReply, AdminServiceResult result )
            {
                outReply._result = result._result;
                return result;
            }

            /** @brief 명령의 지문(메서드 + 요청 칸 전부의 와이어 바이트)입니다. 멱등 기록이 같은 키로 온 다른 명령을 가린다. */
            static uint64 computeRequestHash( const AdminCommand& command )
            {
                BitWriter  body;
                const bool bWritten = LayoutSerializer::write( command._request, body );
                return Hasher{}.add( command._method ).add( bWritten ).add( body.getBytes().data(), body.getBytes().size() ).finish();
            }

            /**
             * @brief 등급이 허락하지 않는 명령을 거절합니다. 거절 감사 줄(`admin.command.denied`, 대상은 운영자 `gm.<16 진>`)을 남기고 kForbidden 으로 끝낸다.
             * @details 등급 거절(모자란 등급 · 등급의 상한 · 같거나 높은 등급의 대상 · 자기 계정 대상)은 모두 이 함수로만 나가 감사를 빠뜨릴 수 없다. 감사 줄은 읽기 집합 조건 없이 바깥 연결로 커밋한다(효과가 없어 조건이 필요 없다).
             * @param pReason 감사 줄 `_after` 에 붙는 거절 갈래(`role` · `role-limit` · `target-role` · `self-role` · `self-grant`)
             */
            static AdminServiceResult rejectForRole( IServiceStoreConnection& connection, const AdminCommand& command, const utf8* pReason, AdminReply& outReply )
            {
                ServiceAuditEntry audit;
                audit._instigator = ServiceAuditLog::makeOperatorInstigator( command._adminID );
                audit._action     = "admin.command";
                audit._subject    = audit._instigator;
                StringBuilder<constant::buffer::kMax64> after;
                after.appendFormat( "method %# %# %#", static_cast<uint32>( command._method ), pReason, ServiceAuditLog::makeAccountInstigator( command._request._accountID ) );
                audit._after = after.toString();
                audit._memo  = command._request._memo;
                audit._time  = command._now;
                ServiceAuditLog::commitRejection( connection, audit );
                return finish( outReply, AdminServiceResult::fail( OnlineError::kForbidden ) );
            }

            static string formatAmount( string_view assetID, int64 amount )
            {
                StringBuilder<constant::buffer::kMax128> text; // 감사 기록 값이라 자르지 않는다
                text.appendFormat( "%#=%#", assetID, amount );
                return text.toString();
            }

            static string formatSanction( const ServiceSanctionState& state )
            {
                StringBuilder<constant::buffer::kMax256> text;
                text.appendFormat( "mute=%# suspend=%# ban=%# match=%# reason=%#", state._arrUntil[ServiceSanctionKind::ChatMute].count(), state._arrUntil[ServiceSanctionKind::Suspend].count(), state._arrUntil[ServiceSanctionKind::Ban].count(), state._arrUntil[ServiceSanctionKind::MatchBan].count(),
                                   state._reasonCode );
                return text.toString();
            }

            static ServiceMailMessage makeGMMail( const AdminCommand& command, AccountID recipient, string idempotencyKey )
            {
                const AdminRequest& request = command._request;
                ServiceMailMessage  message = ServiceMail::makeMintMessage( recipient, std::move( idempotencyKey ), command._now );
                message._listAttachment     = request._listAttachment;
                message._titleKey           = request._titleKey;
                message._body               = request._body;
                message._senderName         = kGMSenderName;
                message._bLiteralText       = SW_TRUE;
                message._instigatorID       = command._adminID;
                message._instigatorKind     = LedgerInstigatorKind::Admin;
                return message;
            }

            /**
             * @brief 대상 계정의 GM 등급이 @p instigatorRole 보다 낮은지 봅니다(관리자 위계). 같거나 높으면 거절 감사 줄과 Forbidden, 등급을 읽지 못하면 Unavailable, 낮거나 플레이어면 Ok 입니다.
             * @details 대상 등급은 시도 연결로 읽어 커밋 조건이 된다. 읽은 뒤 대상이 승격되면 다시 읽고 거절한다. 같은 등급끼리의 일은 윗 등급이나 등급 회수(SetRole) 뒤에 한다.
             */
            static AdminServiceResult validateTargetRole( IServiceStoreConnection& connection, const AdminCommand& command, AdminRole instigatorRole, AdminReply& outReply )
            {
                AdminRole targetRole    = AdminRole::None;
                uint64    targetVersion = 0;
                if ( AdminStoreLogic::readRole( connection, command._request._accountID, targetRole, targetVersion ) != ServiceStoreResult::Ok )
                    return AdminServiceResult::fail( OnlineError::kUnavailable );
                if ( targetRole != AdminRole::None && targetRole >= instigatorRole )
                    return rejectForRole( connection, command, "target-role", outReply );
                return AdminResult::Ok;
            }

            /** @brief 자산을 지급하거나 회수합니다. 회수는 대상을 해치는 일이라 제재처럼 관리자 위계를 본다(`validateTargetRole`). 지급은 등급의 상한(`isWithinRoleLimit`)이 묶는다. */
            static AdminServiceResult stageAdjust( IServiceStoreConnection& connection, const AdminCommand& command, AdminRole instigatorRole, ServiceTransaction& inoutTransaction,
                                                   AdminReply& outReply, ServiceAuditEntry& inoutAudit )
            {
                const AdminRequest& request = command._request;
                const bool          bGrant  = request._amount > 0;
                if ( bGrant == false )
                {
                    const AdminServiceResult roleCheck = validateTargetRole( connection, command, instigatorRole, outReply );
                    if ( roleCheck != AdminResult::Ok )
                        return roleCheck;
                }
                const int64                   magnitude = bGrant ? request._amount : -request._amount;
                const LedgerHolder            account   = LedgerHolder::makeAccount( request._accountID );
                const optional<LedgerAssetID> assetID   = LedgerAssetID::tryParse( request._assetID.getText() ); // 명령 검사(`isValidCommand`)가 거른 id 다
                LedgerBalance                 before;
                if ( assetID.has_value() == false || Ledger::readBalance( connection, account, *assetID, before ) != ServiceStoreResult::Ok )
                    return AdminServiceResult::fail( OnlineError::kUnavailable );
                const bool            bRefund = bGrant == false && request._bRefund == SW_TRUE;
                LedgerTransferRequest transfer{ command._policy };
                transfer._journalKey     = LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAdminScope( command._adminID ), command._keyHigh, command._keyLow );
                transfer._reason         = bGrant ? "admin.grant" : ( bRefund ? "refund.revoke" : "admin.revoke" );
                transfer._memo           = request._memo.substr( 0, static_cast<size_t>( LedgerConstant::kMaxMemoSize ) );
                transfer._time           = command._now;
                transfer._instigatorID   = command._adminID;
                transfer._instigatorKind = LedgerInstigatorKind::Admin;
                transfer._bAllowDebt     = bRefund ? SW_TRUE : SW_FALSE; // 환불 회수만 빚을 허용한다. 이미 쓴 재화도 회수한다
                if ( bGrant )
                    transfer.addPosting( LedgerHolder::makeMint(), account, request._assetID, magnitude );
                else
                    transfer.addPosting( account, LedgerHolder::makeSink(), request._assetID, magnitude );
                LedgerTransferResult serviceResult;
                const LedgerResult   staged = Ledger::stageTransfer( connection, transfer, inoutTransaction, serviceResult );
                if ( staged != LedgerResult::Ok )
                    return Ledger::toRequestResult<AdminResult>( staged );
                int64 after = before._amount;
                for ( const LedgerTransferResult::HolderBalance& holderBalance : serviceResult._listHolderBalance )
                {
                    outReply._listBalance.push_back( holderBalance._balance );
                    after = holderBalance._balance._amount;
                }
                inoutAudit._action = transfer._reason;
                inoutAudit._before = formatAmount( request._assetID.getText(), before._amount );
                inoutAudit._after  = formatAmount( request._assetID.getText(), after );
                return AdminResult::Ok;
            }

            /** @brief 제재 요청이 저장할 끝 시각입니다. 영구 정지(`Ban`)는 0 이 아니면 `kPermanent` 입니다. */
            static UnixMilliseconds getStoredUntil( const AdminRequest& request )
            {
                const bool bBan = request._sanctionKind == ServiceSanctionKind::Ban && request._until != UnixMilliseconds{};
                return bBan ? ServiceSanctionState::kPermanent : request._until;
            }

            /**
             * @brief 제재를 붙입니다. 대상의 GM 등급이 @p instigatorRole 과 같거나 높으면 거절 감사 줄을 남기고 Forbidden 이다(관리자 위계 — Operator 가 Super 를, 같은 등급끼리 서로를 정지시키지 못한다).
             * @details 위계 판정은 `validateTargetRole` 하나가 한다(회수와 같은 규칙).
             */
            static AdminServiceResult stageSanction( IServiceStoreConnection& connection, const AdminCommand& command, AdminRole instigatorRole, ServiceTransaction& inoutTransaction,
                                                     AdminReply& outReply, ServiceAuditEntry& inoutAudit )
            {
                const AdminRequest&      request   = command._request;
                const AdminServiceResult roleCheck = validateTargetRole( connection, command, instigatorRole, outReply );
                if ( roleCheck != AdminResult::Ok )
                    return roleCheck;
                ServiceSanctionState state;
                if ( ServiceSanction::readState( connection, request._accountID, state ) != ServiceStoreResult::Ok )
                    return AdminServiceResult::fail( OnlineError::kUnavailable );
                inoutAudit._before = formatSanction( state );
                // 자기 상한보다 긴 제재는 풀거나 줄이지도 못한다(Operator 가 Super 의 장기 제재를 덮어쓰지 않는다)
                if ( instigatorRole < AdminRole::Super && state._arrUntil[request._sanctionKind] > command._now + command._roleLimit.getMaxSanction( instigatorRole, request._sanctionKind ) )
                    return rejectForRole( connection, command, "role-limit", outReply );
                // 풀렸거나 끝난 종류를 새로 거는 것은 새 제재라 이의 신청 횟수를 다시 센다. 걸린 채 늘리거나 줄이면 같은 제재다.
                if ( ServiceSanction::isActive( state, request._sanctionKind, command._now ) == false )
                    state._arrAppealCount[request._sanctionKind] = 0;
                state._arrUntil[request._sanctionKind] = getStoredUntil( request );
                if ( request._reasonCode.empty() == false )
                    state._reasonCode = request._reasonCode;
                ServiceSanction::stageWrite( inoutTransaction, request._accountID, state );
                inoutAudit._action = "admin.sanction";
                inoutAudit._after  = formatSanction( state );
                outReply._sanction = state;
                // 저장한 값으로 본다 - 영구 정지는 요청의 시각이 지났어도 영구로 남는다
                const bool bLoginKind     = request._sanctionKind == ServiceSanctionKind::Suspend || request._sanctionKind == ServiceSanctionKind::Ban;
                const bool bLocksAccount  = bLoginKind && ServiceSanction::isActive( state, request._sanctionKind, command._now );
                outReply._bRevokeSessions = bLocksAccount ? SW_TRUE : SW_FALSE;
                return AdminResult::Ok;
            }

            static bool isScoped( const AdminCommand& command )
            {
                return command._method == AdminMethod::SetSanction::kID && command._request._sanctionScope.empty() == false;
            }

            /** @brief 범위 제재(서버 · 채널 · 대화방)를 붙입니다. 위계와 상한 규칙은 전체 제재(`stageSanction`)와 같습니다. */
            static AdminServiceResult stageScopedSanction( IServiceStoreConnection& connection, const AdminCommand& command, AdminRole instigatorRole, ServiceTransaction& inoutTransaction,
                                                           AdminReply& outReply, ServiceAuditEntry& inoutAudit )
            {
                const AdminRequest&      request   = command._request;
                const AdminServiceResult roleCheck = validateTargetRole( connection, command, instigatorRole, outReply );
                if ( roleCheck != AdminResult::Ok )
                    return roleCheck;
                ServiceSanctionState state;
                if ( ServiceSanction::readState( connection, request._accountID, state ) != ServiceStoreResult::Ok )
                    return AdminServiceResult::fail( OnlineError::kUnavailable );
                inoutAudit._before             = formatScoped( state, request );
                const UnixMilliseconds current = ServiceSanction::getScopedUntil( state, request._scopedKind, request._sanctionScope, {}, command._now );
                if ( instigatorRole < AdminRole::Super && current > command._now + command._roleLimit.getMaxScopedSanction( instigatorRole, request._scopedKind ) )
                    return rejectForRole( connection, command, "role-limit", outReply );
                if ( ServiceSanction::setScoped( state, request._scopedKind, request._sanctionScope, request._until, command._now ) == false )
                    return AdminServiceResult::fail( OnlineError::kCapExceeded );
                if ( request._reasonCode.empty() == false )
                    state._reasonCode = request._reasonCode;
                ServiceSanction::stageWrite( inoutTransaction, request._accountID, state );
                inoutAudit._action = "admin.sanction.scoped";
                inoutAudit._after  = formatScoped( state, request );
                outReply._sanction = state;
                // 서버 범위 입장 금지는 로그인을 막으므로 지금 세션도 끊는다
                const bool bServerBan     = request._scopedKind == ServiceScopedSanctionKind::EntryBan && request._sanctionScope.compare( 0, 7, "server." ) == 0;
                outReply._bRevokeSessions = bServerBan && request._until > command._now ? SW_TRUE : SW_FALSE;
                return AdminResult::Ok;
            }

            static string formatScoped( const ServiceSanctionState& state, const AdminRequest& request )
            {
                StringBuilder<constant::buffer::kMax256> text;
                const UnixMilliseconds                   until = ServiceSanction::getScopedUntil( state, request._scopedKind, request._sanctionScope, {}, UnixMilliseconds{} );
                text.appendFormat( "scope=%# kind=%# until=%#", request._sanctionScope, static_cast<uint32>( request._scopedKind ), until.count() );
                return text.toString();
            }

            static AdminServiceResult stageSetChannelOperator( IServiceStoreConnection& connection, const AdminCommand& command, ServiceTransaction& inoutTransaction, ServiceAuditEntry& inoutAudit )
            {
                const AdminRequest&          request = command._request;
                ServiceChannelOperatorRecord record;
                uint64                       version = 0;
                if ( ServiceSanction::readOperator( connection, request._accountID, record, version ) != ServiceStoreResult::Ok )
                    return AdminServiceResult::fail( OnlineError::kUnavailable );
                const bool bHas = VectorUtil::contains( record._listChannel, request._channelNumber );
                if ( request._bAssign == SW_TRUE && bHas == false )
                {
                    if ( static_cast<int32>( record._listChannel.size() ) >= ServiceChannelOperatorRecord::kMaxChannelCount )
                        return AdminServiceResult::fail( OnlineError::kCapExceeded );
                    record._listChannel.push_back( request._channelNumber );
                }
                else if ( request._bAssign == SW_FALSE )
                {
                    VectorUtil::removeValue( record._listChannel, request._channelNumber );
                }
                ServiceSanction::stageOperator( inoutTransaction, request._accountID, record, version );
                inoutAudit._action = "admin.channel.operator";
                StringBuilder<constant::buffer::kMax64> after;
                after.appendFormat( "channel=%# assign=%#", request._channelNumber, static_cast<uint32>( request._bAssign ) );
                inoutAudit._after = after.toString();
                return AdminResult::Ok;
            }

            static AdminServiceResult stageBulkMail( IServiceStoreConnection& connection, const AdminCommand& command, ServiceTransaction& inoutTransaction, AdminReply& outReply,
                                                     ServiceAuditEntry& inoutAudit )
            {
                const AdminRequest& request = command._request;
                for ( const AccountID recipient : request._listAccountID )
                {
                    // 받는 계정마다 배치 키를 둔다. 중간에 끊긴 뒤 다시 돌리면 이미 보낸 계정은 건너뛴다.
                    StringBuilder<constant::buffer::kMax64> keyBuilder;
                    keyBuilder.appendFormat( "bulk.%#.%#", ServiceKeyUtil::makeHex64( request._batchID ), ServiceKeyUtil::makeHex64( recipient ) );
                    string             key = keyBuilder.toString();
                    string             mailKey;
                    bool               bReplayed = false;
                    const LedgerResult staged    = ServiceMail::stageSend( connection, makeGMMail( command, recipient, std::move( key ) ), inoutTransaction, mailKey, bReplayed );
                    if ( staged != LedgerResult::Ok )
                        return Ledger::toRequestResult<AdminResult>( staged );
                    outReply._processedCount += bReplayed ? 0 : 1;
                }
                inoutAudit._action = "admin.bulk_mail";
                StringBuilder<constant::buffer::kMax32> subject;
                subject.appendFormat( "batch.%#", ServiceKeyUtil::makeHex64( request._batchID ) );
                inoutAudit._subject = subject.toString();
                inoutAudit._after   = formatAmount( "sent", outReply._processedCount );
                return AdminResult::Ok;
            }

            static AdminServiceResult stageSetRole( IServiceStoreConnection& connection, const AdminCommand& command, ServiceTransaction& inoutTransaction, ServiceAuditEntry& inoutAudit )
            {
                const AdminRequest& request = command._request; // 자기 등급 바꾸기는 `execute` 가 감사 줄과 함께 막았다(`findSelfTargetRefusal`)
                AdminRole           current = AdminRole::None;
                uint64              version = 0;
                if ( AdminStoreLogic::readRole( connection, request._accountID, current, version ) != ServiceStoreResult::Ok )
                    return AdminServiceResult::fail( OnlineError::kUnavailable );
                const AdminRoleKey key{ request._accountID };
                if ( request._role == AdminRole::None )
                {
                    if ( version != 0 )
                        inoutTransaction.erase( AdminStoreLogic::getRoleTable(), key.view(), version );
                }
                else
                {
                    inoutTransaction.put( AdminStoreLogic::getRoleTable(), key.view(), AdminRoleRecord{ request._role, {} }, version );
                }
                inoutAudit._action = "admin.role";
                inoutAudit._before = toString( current );
                inoutAudit._after  = toString( request._role );
                return AdminResult::Ok;
            }

            /** @brief 상태를 바꾸는 명령 하나의 효과를 @p inoutTransaction 에 붙입니다. 감사 기록도 포함합니다. */
            static AdminServiceResult stageResolveReport( IServiceStoreConnection& connection, const AdminCommand& command, ServiceTransaction& inoutTransaction, AdminReply& outReply,
                                                          ServiceAuditEntry& inoutAudit )
            {
                const AdminRequest&      request = command._request;
                ServiceReport            report;
                const ServiceStoreResult staged = ServiceReportStore::stageResolve( connection, request._reportKey, request._reportStatus, command._adminID, request._memo,
                                                                                    command._now, inoutTransaction, report );
                if ( staged == ServiceStoreResult::NotFound )
                    return AdminServiceResult::fail( OnlineError::kNotFound );
                if ( staged == ServiceStoreResult::Invalid )
                    return AdminServiceResult::fail( OnlineError::kInvalidRequest );
                if ( staged != ServiceStoreResult::Ok )
                    return AdminServiceResult::fail( OnlineError::kUnavailable );
                inoutAudit._action  = "admin.report";
                inoutAudit._subject = ServiceAuditLog::makeAccountInstigator( report._targetID );
                inoutAudit._before  = request._reportKey;
                inoutAudit._after   = report._reportKey;
                outReply._listReport.push_back( std::move( report ) );
                return AdminResult::Ok;
            }

            /** @brief @p role 이 거는 제재가 등급의 최대 길이 안이면 true 입니다. 풀기(지난 시각 · 0)는 늘 된다. 저장할 값으로 본다(영구 정지는 요청 시각이 지났어도 영구다). */
            static bool isSanctionWithinLimit( const AdminCommand& command, AdminRole role )
            {
                const bool             bScoped = isScoped( command );
                const UnixMilliseconds until   = bScoped ? command._request._until : getStoredUntil( command._request );
                if ( role >= AdminRole::Super || until <= command._now )
                    return true;
                const Duration maxLength = bScoped ? command._roleLimit.getMaxScopedSanction( role, command._request._scopedKind )
                                                   : command._roleLimit.getMaxSanction( role, command._request._sanctionKind );
                return until <= command._now + maxLength; // 상한이 없으면(0) 어떤 기한도 넘는다 — 설정이 빠진 조립은 기한 있는 제재를 걸지 못한다
            }

            /**
             * @brief 명령이 자산 하나에 새로 만들어 내는 양이 @p role 의 지급 상한 안이면 true 입니다. 회수는 양을 만들지 않아 보지 않는다.
             * @details 우편(SendMail · BulkMail · CreateCampaign)은 같은 자산의 첨부를 더해 본다. 첨부 여럿으로 나눠 상한을 넘지 못하게 한다. 일괄 우편 · 캠페인의 상한은 받는 사람 하나의 몫이다.
             *          합은 상한을 넘기 전에 멈추므로 넘치지 않는다.
             */
            static bool isGrantWithinLimit( const AdminCommand& command, AdminRole role )
            {
                const AdminRequest& request  = command._request;
                const int64         maxGrant = command._roleLimit.getMaxGrant( role );
                switch ( command._method )
                {
                    case AdminMethod::AdjustAsset::kID:
                        return request._amount <= maxGrant;
                    case AdminMethod::SendMail::kID:
                    case AdminMethod::BulkMail::kID:
                    case AdminMethod::CreateCampaign::kID:
                        break;
                    default:
                        return true;
                }
                for ( const LedgerAssetAmount& attachment : request._listAttachment )
                {
                    int64 total = 0;
                    for ( const LedgerAssetAmount& sameAsset : request._listAttachment )
                    {
                        if ( sameAsset._assetID != attachment._assetID || sameAsset._amount <= 0 )
                            continue;
                        if ( sameAsset._amount > maxGrant - total )
                            return false;
                        total += sameAsset._amount;
                    }
                }
                return true;
            }

            /** @brief 명령이 @p role 의 상한(제재 길이 · 지급 양) 안이면 true 입니다. */
            static bool isWithinRoleLimit( const AdminCommand& command, AdminRole role )
            {
                const bool bSanctionOk = command._method != AdminMethod::SetSanction::kID || isSanctionWithinLimit( command, role );
                return bSanctionOk && isGrantWithinLimit( command, role );
            }

            /**
             * @brief 운영자가 자기 계정을 대상으로 낸 명령 가운데 막는 것의 거절 갈래입니다. 막지 않으면 nullptr 입니다.
             * @details `self-role`: 자기 등급은 바꾸지 못한다. SetRole 은 Super 만 내므로 명령을 낸 Super 가 늘 남아 마지막 Super 를 강등할 길이 없다(Google Workspace 최고 관리자와 같은 규칙).
             *          두 Super 가 서로를 함께 강등하면 시도마다 다시 읽는 내 등급이 커밋 조건이라 뒤 커밋이 충돌하고, 다시 읽은 등급으로 `role` 거절된다.
             *          `self-grant`: 지급 · 첨부 있는 우편 · 일괄 우편으로 자기 계정에 재화를 만들지 못한다(직무 분리). 자기 회수 · 자기 제재는 `validateTargetRole` 이 같은 등급으로 막는다.
             *          캠페인은 대상을 고르지 않고 모든 계정에 가서 막지 않는다. 받는 계정 하나의 몫이 등급의 지급 상한에 묶이고 Super 만 낸다.
             */
            static const utf8* findSelfTargetRefusal( const AdminCommand& command )
            {
                const AdminRequest& request   = command._request;
                const bool          bHasGrant = ContainerUtil::containsIf( request._listAttachment, []( const LedgerAssetAmount& attachment )
                         { return attachment._amount > 0; } );
                switch ( command._method )
                {
                    case AdminMethod::SetRole::kID:
                        return request._accountID == command._adminID ? "self-role" : nullptr;
                    case AdminMethod::AdjustAsset::kID:
                        return request._amount > 0 && request._accountID == command._adminID ? "self-grant" : nullptr;
                    case AdminMethod::SendMail::kID:
                        return bHasGrant && request._accountID == command._adminID ? "self-grant" : nullptr;
                    case AdminMethod::BulkMail::kID:
                        return bHasGrant && VectorUtil::contains( request._listAccountID, command._adminID ) ? "self-grant" : nullptr;
                    default:
                        return nullptr;
                }
            }

            /** @brief 대상 계정 @p accountID 가 있는지 계정 키트의 이름 색인으로 봅니다. 색인이 없으면 확인할 수 없어 Unavailable 이다(오타 계정에 재화가 Ok 로 들어가지 않게). */
            static AdminServiceResult validateTargetExists( IServiceStoreConnection& connection, const AdminCommand& command, AccountID accountID )
            {
                if ( command._pNameIndex == nullptr )
                    return AdminServiceResult::fail( OnlineError::kUnavailable );
                AccountIdentity          identity;
                const ServiceStoreResult found = command._pNameIndex->readIdentity( connection, accountID, identity );
                if ( found == ServiceStoreResult::NotFound )
                    return AdminResult::UnknownAccount;
                return found == ServiceStoreResult::Ok ? AdminServiceResult{ AdminResult::Ok } : AdminServiceResult::fail( OnlineError::kUnavailable );
            }

            /** @brief 계정 하나를 대상으로 바꾸는 명령이면 그 계정, 일괄 우편이면 받는 계정 모두가 있는지 봅니다. */
            static AdminServiceResult validateTargets( IServiceStoreConnection& connection, const AdminCommand& command )
            {
                switch ( command._method )
                {
                    case AdminMethod::AdjustAsset::kID:
                    case AdminMethod::SetSanction::kID:
                    case AdminMethod::SendMail::kID:
                    case AdminMethod::SetRole::kID:
                    case AdminMethod::SetChannelOperator::kID:
                    {
                        return validateTargetExists( connection, command, command._request._accountID );
                    }
                    case AdminMethod::BulkMail::kID:
                    {
                        for ( const AccountID recipient : command._request._listAccountID )
                        {
                            const AdminServiceResult checked = validateTargetExists( connection, command, recipient );
                            if ( checked != AdminResult::Ok )
                                return checked;
                        }
                        return AdminResult::Ok;
                    }
                    default:
                    {
                        return AdminResult::Ok;
                    }
                }
            }

            static AdminServiceResult stageEffect( IServiceStoreConnection& connection, const AdminCommand& command, AdminRole instigatorRole, ServiceTransaction& inoutTransaction,
                                                   AdminReply& outReply )
            {
                const AdminRequest&      request = command._request;
                const AdminServiceResult checked = validateTargets( connection, command );
                if ( checked != AdminResult::Ok )
                    return checked;
                ServiceAuditEntry audit;
                audit._instigator         = ServiceAuditLog::makeOperatorInstigator( command._adminID );
                audit._subject            = ServiceAuditLog::makeAccountInstigator( request._accountID );
                audit._memo               = request._memo;
                audit._time               = command._now;
                AdminServiceResult staged = AdminServiceResult::fail( OnlineError::kInvalidRequest );
                switch ( command._method )
                {
                    case AdminMethod::AdjustAsset::kID:
                    {
                        staged = stageAdjust( connection, command, instigatorRole, inoutTransaction, outReply, audit );
                        break;
                    }
                    case AdminMethod::SetSanction::kID:
                    {
                        staged = isScoped( command ) ? stageScopedSanction( connection, command, instigatorRole, inoutTransaction, outReply, audit )
                                                     : stageSanction( connection, command, instigatorRole, inoutTransaction, outReply, audit );
                        break;
                    }
                    case AdminMethod::SetChannelOperator::kID:
                    {
                        staged = stageSetChannelOperator( connection, command, inoutTransaction, audit );
                        break;
                    }
                    case AdminMethod::SendMail::kID:
                    {
                        string                                  mailKey;
                        bool                                    bReplayed = false;
                        StringBuilder<constant::buffer::kMax64> keyBuilder;
                        keyBuilder.appendFormat( "gm.%#.%#", ServiceKeyUtil::makeHex64( command._adminID ), ServiceKeyUtil::makeHex64( command._keyLow ) );
                        string             key  = keyBuilder.toString();
                        const LedgerResult sent = ServiceMail::stageSend( connection, makeGMMail( command, request._accountID, std::move( key ) ), inoutTransaction, mailKey, bReplayed );
                        staged                  = Ledger::toRequestResult<AdminResult>( sent );
                        // 우편 키는 멱등 키의 낮은 절반만 쓴다(저장 키 형식). 같은 키의 재전송은 위 멱등 기록이 이미 답했으므로 여기서 보낸 기록이 있으면 높은 절반만 다른 다른 명령이다 — 조용히 합치지 않고 거절한다
                        if ( sent == LedgerResult::Ok && bReplayed )
                            staged = AdminServiceResult::fail( OnlineError::kInvalidRequest );
                        audit._action = "admin.mail";
                        audit._after  = mailKey;
                        break;
                    }
                    case AdminMethod::BulkMail::kID:
                    {
                        staged = stageBulkMail( connection, command, inoutTransaction, outReply, audit );
                        break;
                    }
                    case AdminMethod::CreateCampaign::kID:
                    {
                        ServiceMailCampaign campaign;
                        campaign._campaignID     = request._batchID;
                        campaign._listAttachment = request._listAttachment;
                        campaign._titleKey       = request._titleKey;
                        campaign._body           = request._body;
                        campaign._senderName     = kGMSenderName;
                        campaign._bLiteralText   = SW_TRUE;
                        campaign._start          = request._start;
                        campaign._end            = request._end;
                        campaign._instigatorID   = command._adminID;
                        staged                   = ServiceMailCampaign::stageCreate( campaign, inoutTransaction ) ? AdminResult::Ok : AdminServiceResult::fail( OnlineError::kInvalidRequest );
                        audit._action            = "admin.campaign";
                        StringBuilder<constant::buffer::kMax32> subject;
                        subject.appendFormat( "campaign.%#", ServiceKeyUtil::makeHex64( request._batchID ) );
                        audit._subject = subject.toString();
                        break;
                    }
                    case AdminMethod::SetRole::kID:
                    {
                        staged = stageSetRole( connection, command, inoutTransaction, audit );
                        break;
                    }
                    case AdminMethod::ResolveReport::kID:
                    {
                        staged = stageResolveReport( connection, command, inoutTransaction, outReply, audit );
                        break;
                    }
                    default:
                    {
                        break;
                    }
                }
                if ( staged != AdminResult::Ok )
                    return staged;
                ServiceAuditLog::stageEntry( inoutTransaction, audit, command._keyHigh, command._keyLow );
                return AdminResult::Ok;
            }

            static bool isWellFormed( const AdminCommand& command )
            {
                const AdminRequest& request = command._request;
                if ( AdminProtocol::Table::needsIdempotencyKey( command._method ) == false )
                    return true;
                const bool bKeyOk = ( command._keyHigh | command._keyLow ) != 0;
                if ( bKeyOk == false || AdminProtocol::isMemoValid( request._memo ) == false )
                    return false;
                const bool bHasAccount = request._accountID != kInvalidAccountID;
                switch ( command._method )
                {
                    case AdminMethod::AdjustAsset::kID:
                    {
                        return bHasAccount && request._amount != 0 && request._amount != std::numeric_limits<int64>::min() && LedgerAssetID::isValid( request._assetID.getText() ); // 최솟값은 부호를 뒤집지 못한다
                    }
                    case AdminMethod::SetSanction::kID:
                    {
                        if ( bHasAccount == false || request._until.count() < 0 )
                            return false;
                        if ( request._sanctionScope.empty() )
                            return true;
                        // 입장 금지는 들어가는 곳(서버 · 채널)에만 건다. 대화방 범위는 채팅 금지뿐이다
                        const bool bPlace = request._sanctionScope.compare( 0, 7, "server." ) == 0 || request._sanctionScope.compare( 0, 8, "channel." ) == 0;
                        const bool bKind  = request._scopedKind == ServiceScopedSanctionKind::ChatMute || ( request._scopedKind == ServiceScopedSanctionKind::EntryBan && bPlace );
                        return ServiceSanction::isValidScope( request._sanctionScope ) && bKind;
                    }
                    case AdminMethod::SetChannelOperator::kID:
                    {
                        return bHasAccount && request._channelNumber != 0;
                    }
                    case AdminMethod::SendMail::kID:
                    {
                        return bHasAccount;
                    }
                    case AdminMethod::BulkMail::kID:
                    {
                        return request._listAccountID.empty() == false && static_cast<int32>( request._listAccountID.size() ) <= AdminProtocol::kMaxBulkCount &&
                               request._batchID != 0;
                    }
                    case AdminMethod::SetRole::kID:
                    {
                        return bHasAccount;
                    }
                    case AdminMethod::ResolveReport::kID:
                    {
                        return request._reportKey.empty() == false && request._reportStatus != ServiceReportStatus::Open;
                    }
                    case AdminMethod::SetMaintenance::kID:
                    case AdminMethod::ClearMaintenance::kID:
                    {
                        return request._scope.empty() == false;
                    }
                    case AdminMethod::PostAnnouncement::kID:
                    case AdminMethod::RemoveAnnouncement::kID:
                    {
                        return request._announcementID != 0;
                    }
                    case AdminMethod::SetLiveEvent::kID:
                    {
                        return request._eventJSON.empty() == false;
                    }
                    case AdminMethod::RemoveLiveEvent::kID:
                    {
                        return request._eventID.empty() == false;
                    }
                    default:
                    {
                        return true;
                    }
                }
            }

            /**
             * @brief 계정 하나를 조회합니다. 계정 id 가 없으면 표시 이름으로 계정 키트의 이름 색인에서 찾으므로 접속하지 않은 계정도 찾습니다.
             * @details 찾은 계정 id 와 공개 신원은 `_identity` 에 담는다. 접속 여부는 서비스가 이 프로세스의 디렉터리로 채운다.
             */
            static AdminServiceResult lookup( IServiceStoreConnection& connection, const AdminCommand& command, AdminReply& outReply )
            {
                const AdminRequest& request   = command._request;
                AccountID           accountID = request._accountID; // 이름으로 찾으면 찾은 id 로 바뀐다(요청 전체를 복사하지 않는다)
                if ( accountID == kInvalidAccountID )
                {
                    if ( request._displayName.empty() || command._pNameIndex == nullptr )
                        return AdminResult::UnknownAccount;
                    const ServiceStoreResult found = command._pNameIndex->readIdentityByDisplayName( connection, request._displayName, outReply._identity );
                    if ( found == ServiceStoreResult::NotFound )
                        return AdminResult::UnknownAccount;
                    if ( found != ServiceStoreResult::Ok )
                        return AdminServiceResult::fail( OnlineError::kUnavailable );
                    accountID = outReply._identity._accountID;
                }
                else if ( command._pNameIndex != nullptr )
                {
                    const ServiceStoreResult found = command._pNameIndex->readIdentity( connection, accountID, outReply._identity );
                    if ( found == ServiceStoreResult::NotFound )
                        return AdminResult::UnknownAccount;
                    if ( found != ServiceStoreResult::Ok )
                        return AdminServiceResult::fail( OnlineError::kUnavailable );
                }
                outReply._identity._accountID = accountID;
                const LedgerHolder account    = LedgerHolder::makeAccount( accountID );
                if ( Ledger::listBalances( connection, account, outReply._listBalance ) != ServiceStoreResult::Ok )
                    return AdminServiceResult::fail( OnlineError::kUnavailable );
                if ( ServiceSanction::readState( connection, accountID, outReply._sanction ) != ServiceStoreResult::Ok )
                    return AdminServiceResult::fail( OnlineError::kUnavailable );
                uint64 roleVersion = 0;
                if ( AdminStoreLogic::readRole( connection, accountID, outReply._targetRole, roleVersion ) != ServiceStoreResult::Ok )
                    return AdminServiceResult::fail( OnlineError::kUnavailable );
                vector<LedgerJournalEntry> listEntry;
                string                     ignoredCursor;
                if ( Ledger::listHistory( connection, account, "", AdminProtocol::kMaxLookupCount, listEntry, ignoredCursor ) != ServiceStoreResult::Ok )
                    return AdminServiceResult::fail( OnlineError::kUnavailable );
                for ( const LedgerJournalEntry& entry : listEntry )
                {
                    AdminJournalLine& line = outReply._listJournal.emplace_back();
                    line._reason           = entry._reason;
                    line._memo             = entry._memo;
                    line._time             = entry._time;
                    line._instigatorID     = entry._instigatorID;
                    line._instigatorKind   = entry._instigatorKind;
                    entry.collectChanges( account, line._listChange );
                }
                StringBuilder<constant::buffer::kMax32> subject;
                subject.appendFormat( "%#/", ServiceAuditLog::makeAccountInstigator( accountID ) );
                const ServiceStoreResult listed = ServiceAuditLog::listEntries( connection, subject.view(), "", AdminProtocol::kMaxLookupCount, outReply._listAudit, ignoredCursor );
                return listed == ServiceStoreResult::Ok ? AdminResult::Ok : AdminServiceResult::fail( OnlineError::kUnavailable );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    ServiceStoreResult AdminStoreLogic::deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds /*now*/ )
    {
        ServiceTransaction transaction;
        transaction.erase( getRoleTable(), AdminRoleKey{ accountID }.view() );
        transaction.erase( ServiceSanction::getOperatorTable(), AdminRoleKey{ accountID }.view() ); // 키 모양이 같다(`<계정 16진>`)
        const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
        if ( committed != ServiceStoreResult::Ok )
            return committed;
        // 운영자가 낸 명령의 멱등 기록은 키에 그 계정이 든다. 감사 기록(지급의 증거)은 감사 보존이 따로 지운다
        return ServiceIdempotency::deleteAccount( connection, accountID );
    }

    const ServiceRecordTable<AdminRoleRecord>& AdminStoreLogic::getRoleTable()
    {
        static const ServiceRecordTable<AdminRoleRecord> s_table{ "admin_role" };
        return s_table;
    }

    namespace
    {
        /** @brief 운영자 등급 가드입니다. 등급이 모자라면 NotFound(허락할 근거가 없다)입니다. */
        class AdminRoleGuard final : public IServiceWriteGuard
        {
        public:
            AdminRoleGuard( AccountID adminID, AdminRole required )
                : _adminID{ adminID }
                , _required{ required }
            {
            }

            ServiceStoreResult validateAllowed( IServiceStoreConnection& connection ) const override
            {
                AdminRole                role    = AdminRole::None;
                uint64                   version = 0;
                const ServiceStoreResult read    = AdminStoreLogic::readRole( connection, _adminID, role, version );
                if ( read != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;
                const bool bAllowed = AdminProtocol::isRoleAllowed( role, _required );
                return bAllowed ? ServiceStoreResult::Ok : ServiceStoreResult::NotFound;
            }

        private:
            AccountID _adminID;
            AdminRole _required;
        };
    } // namespace

    shared_ptr<const IServiceWriteGuard> AdminStoreLogic::makeRoleGuard( AccountID adminID, AdminRole required )
    {
        return make_shared<const AdminRoleGuard>( adminID, required );
    }

    ServiceStoreResult AdminStoreLogic::readRole( IServiceStoreConnection& connection, AccountID accountID, AdminRole& outRole, uint64& outVersion )
    {
        outRole    = AdminRole::None;
        outVersion = 0;
        AdminRoleRecord          record;
        const ServiceStoreResult read = getRoleTable().read( connection, AdminRoleKey{ accountID }.view(), record, &outVersion );
        if ( read == ServiceStoreResult::NotFound )
            return ServiceStoreResult::Ok;
        if ( read != ServiceStoreResult::Ok )
            return read; // 깨진 등급은 없음(None)이 아니라 실패다 — 부르는 쪽은 Unavailable 로 거절한다
        if ( record._role == AdminRole::Count )
            return ServiceStoreResult::Corrupt; // 누구도 가질 수 없는 등급이다
        outRole = record._role;
        return ServiceStoreResult::Ok;
    }

    AdminServiceResult AdminStoreLogic::execute( IServiceStoreConnection& connection, const AdminCommand& command, AdminReply& outReply )
    {
        outReply          = AdminReply{};
        AdminRole role    = AdminRole::None;
        uint64    version = 0;
        if ( readRole( connection, command._adminID, role, version ) != ServiceStoreResult::Ok )
            return AdminStoreLogicInternal::finish( outReply, AdminServiceResult::fail( OnlineError::kUnavailable ) );
        AdminRole required = AdminProtocol::getRequiredRole( command._method, command._request._sanctionKind, command._roleLimit._sanctionRole );
        if ( AdminStoreLogicInternal::isScoped( command ) )
            required = command._request._scopedKind < ServiceScopedSanctionKind::Count ? command._roleLimit._scopedRole[command._request._scopedKind] : AdminRole::Super;
        if ( AdminProtocol::isRoleAllowed( role, required ) == false )
            return AdminStoreLogicInternal::rejectForRole( connection, command, "role", outReply );
        if ( AdminStoreLogicInternal::isWellFormed( command ) == false )
            return AdminStoreLogicInternal::finish( outReply, AdminServiceResult::fail( OnlineError::kInvalidRequest ) );
        const utf8* const pSelfRefusal = AdminStoreLogicInternal::findSelfTargetRefusal( command ); // 저장소를 읽지 않는 판정이라 시도 밖에서 한 번 본다
        if ( pSelfRefusal != nullptr )
            return AdminStoreLogicInternal::rejectForRole( connection, command, pSelfRefusal, outReply );
        if ( AdminMethod::isForwardedMethod( command._method ) )
            return AdminStoreLogicInternal::finish( outReply, AdminResult::Ok ); // 등급과 형식만 확인했다. 효과와 감사 기록은 서비스가 넘긴 키트(서버 디렉터리, 라이브 운영)가 쓴다
        if ( command._method == AdminMethod::LookupAccount::kID )
            return AdminStoreLogicInternal::finish( outReply, AdminStoreLogicInternal::lookup( connection, command, outReply ) );
        if ( command._method == AdminMethod::ListAudit::kID )
        {
            const ServiceStoreResult listed = ServiceAuditLog::listEntries( connection, command._request._subject, command._request._cursor, command._request._maxCount,
                                                                            outReply._listAudit, outReply._nextCursor );
            return AdminStoreLogicInternal::finish( outReply, listed == ServiceStoreResult::Ok ? AdminResult::Ok : AdminServiceResult::fail( OnlineError::kUnavailable ) );
        }
        if ( command._method == AdminMethod::ListReports::kID )
        {
            const bool               bOpen    = command._request._reportStatus == ServiceReportStatus::Open;
            const int32              maxCount = MathUtil::min( command._request._maxCount, AdminProtocol::kMaxReportListCount );
            const ServiceStoreResult listed   = ServiceReportStore::listReports( connection, bOpen, command._request._cursor, maxCount, outReply._listReport, outReply._nextCursor );
            return AdminStoreLogicInternal::finish( outReply, listed == ServiceStoreResult::Ok ? AdminResult::Ok : AdminServiceResult::fail( OnlineError::kUnavailable ) );
        }

        const ServiceIdempotentRequest idempotent{
            command._adminID, AdminStoreLogicInternal::kIdempotencyScope, NetIdempotencyKey{ command._keyHigh, command._keyLow },
            AdminStoreLogicInternal::computeRequestHash( command )
        };
        return AdminStoreLogicInternal::finish( outReply, ServiceCommitRunner::run<AdminServiceResult>( connection, "Admin.Command", [&]( ServiceCommitAttempt& attempt ) -> optional<AdminServiceResult>
        {
            // 시도마다 운영자 등급부터 다시 읽어 커밋 조건으로 건다 — 읽기와 커밋 사이에 강등된 운영자의 명령이 들어가지 않는다(읽은 대상 상태 · 등급도 같이 조건이 된다).
            AdminRole attemptRole    = AdminRole::None;
            uint64    attemptVersion = 0;
            if ( readRole( attempt, command._adminID, attemptRole, attemptVersion ) != ServiceStoreResult::Ok )
                return AdminStoreLogicInternal::finish( outReply, AdminServiceResult::fail( OnlineError::kUnavailable ) );
            if ( AdminProtocol::isRoleAllowed( attemptRole, required ) == false )
                return AdminStoreLogicInternal::rejectForRole( attempt, command, "role", outReply );
            // 등급의 상한(제재 길이 · 지급 양)도 이 시도의 등급으로 본다. 시도 밖의 등급으로 보면 그사이 강등된 Super 의 큰 지급이 Operator 로 들어간다.
            if ( AdminStoreLogicInternal::isWithinRoleLimit( command, attemptRole ) == false )
                return AdminStoreLogicInternal::rejectForRole( attempt, command, "role-limit", outReply );
            vector<uint8>            listStoredReply;
            const ServiceStoreResult found = ServiceIdempotency::findReply( attempt, idempotent, listStoredReply );
            if ( found == ServiceStoreResult::Invalid )
                return AdminStoreLogicInternal::finish( outReply, AdminServiceResult::fail( OnlineError::kInvalidRequest ) ); // 같은 키로 다른 명령을 보냈다
            if ( found == ServiceStoreResult::Ok )
            {
                // 지난 결과이다. 멱등 기록에는 결과 한 바이트만 있고 세션 끊기 표시는 실리지 않으므로 재시도가 두 번 끊지 않는다.
                outReply._bReplayed  = SW_TRUE;
                const bool bStoredOk = listStoredReply.size() == 1 && listStoredReply[0] < static_cast<uint8>( AdminResult::Count );
                return AdminStoreLogicInternal::finish( outReply, bStoredOk ? AdminServiceResult{ static_cast<AdminResult>( listStoredReply[0] ) } : AdminServiceResult{ AdminResult::Ok } );
            }
            if ( found != ServiceStoreResult::NotFound )
                return AdminStoreLogicInternal::finish( outReply, AdminServiceResult::fail( OnlineError::kUnavailable ) );

            AdminReply               attemptReply;
            ServiceTransaction       transaction;
            const AdminServiceResult staged = AdminStoreLogicInternal::stageEffect( attempt, command, attemptRole, transaction, attemptReply );
            if ( staged != AdminResult::Ok )
            {
                outReply = std::move( attemptReply );
                return AdminStoreLogicInternal::finish( outReply, staged );
            }
            const ServiceStoreResult committed =
                ServiceIdempotency::commit( attempt, transaction, idempotent, command._now, vector<uint8>{ static_cast<uint8>( AdminResult::Ok ) } );
            if ( committed == ServiceStoreResult::Conflict )
                return nullopt; // 다음 시도의 멱등 기록 확인이 "이미 됐다" 를 가려 준다
            if ( committed != ServiceStoreResult::Ok )
                return AdminServiceResult::fail( committed == ServiceStoreResult::Invalid ? OnlineError::kInvalidRequest : OnlineError::kUnavailable );
            outReply = std::move( attemptReply );
            return AdminServiceResult{ AdminResult::Ok };
        } ) );
    }

    AdminServiceResult AdminStoreLogic::seedRole( IServiceStoreConnection& connection, AccountID accountID, AdminRole role, UnixMilliseconds now )
    {
        AdminRole current = AdminRole::None;
        uint64    version = 0;
        if ( readRole( connection, accountID, current, version ) != ServiceStoreResult::Ok )
            return AdminServiceResult::fail( OnlineError::kUnavailable );
        if ( version != 0 )
            return AdminResult::Ok; // 이미 있으므로 설정 파일이 운영 중에 바뀐 등급을 덮어쓰지 않는다
        ServiceTransaction transaction;
        transaction.put( getRoleTable(), AdminRoleKey{ accountID }.view(), AdminRoleRecord{ role, {} }, ServiceRecord::kAbsentVersion );
        ServiceAuditEntry audit;
        audit._instigator = "system.bootstrap";
        audit._action     = "admin.role";
        audit._subject    = ServiceAuditLog::makeAccountInstigator( accountID );
        audit._after      = toString( role );
        audit._time       = now;
        ServiceAuditLog::stageEntry( transaction, audit, accountID, static_cast<uint64>( now.count() ) );
        const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
        return committed == ServiceStoreResult::Ok || committed == ServiceStoreResult::Conflict ? AdminResult::Ok : AdminServiceResult::fail( OnlineError::kUnavailable );
    }
} // namespace sw
