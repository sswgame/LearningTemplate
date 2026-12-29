#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Social/Server/SocialService.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IBalanceChangedListener.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IExperienceRateSource.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlinePushRelay.h"
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Social/Server/SocialCounts.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"

namespace sw
{
    SocialService::SocialService()
        : _listSocialScratch{}
        , _listGuildScratch{}
        , _listNotificationScratch{}
        , _listJoinedAccount{}
        , _pSocialLogic{ nullptr }
        , _pGuildLogic{ nullptr }
        , _pPresence{ nullptr }
        , _pExperienceRate{ nullptr }
        , _pBalanceNotification{ nullptr }
    {
    }

    void SocialService::initialize( SocialLogic* pSocialLogic, GuildLogic* pGuildLogic, AccountPresence* pPresence, MetricRegistry& metricRegistry )
    {
        _pSocialLogic = pSocialLogic;
        _pGuildLogic  = pGuildLogic;
        _pPresence    = pPresence;
        initializeCalls( metricRegistry, OnlineServerKitName::kSocial, pSocialLogic != nullptr && pGuildLogic != nullptr );
    }

    void SocialService::shutdown()
    {
        detachHost();
        _calls.clear();
        _listJoinedAccount.clear();
        _pSocialLogic         = nullptr;
        _pGuildLogic          = nullptr;
        _pPresence            = nullptr;
        _pExperienceRate      = nullptr;
        _pBalanceNotification = nullptr;
        setReady( false );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::RequestFriend> call, const OnlineCallContext& context, const SocialAccountRequest& request )
    {
        _pSocialLogic->changeLink( SocialLinkOperation::Request, context._accountID, request._otherID, context._now, call._callID );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::RequestFriendByName> call, const OnlineCallContext& context, const SocialTextRequest& request )
    {
        _pSocialLogic->requestFriendByName( context._accountID, request._text, context._now, call._callID );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::RespondFriend> call, const OnlineCallContext& context, const SocialRespondRequest& request )
    {
        const SocialLinkOperation operation = request._bAccept == SW_TRUE ? SocialLinkOperation::Accept : SocialLinkOperation::Decline;
        _pSocialLogic->changeLink( operation, context._accountID, request._otherID, context._now, call._callID );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::RemoveFriend> call, const OnlineCallContext& context, const SocialAccountRequest& request )
    {
        _pSocialLogic->changeLink( SocialLinkOperation::Remove, context._accountID, request._otherID, context._now, call._callID );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::Block> call, const OnlineCallContext& context, const SocialAccountRequest& request )
    {
        _pSocialLogic->changeLink( SocialLinkOperation::Block, context._accountID, request._otherID, context._now, call._callID );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::Unblock> call, const OnlineCallContext& context, const SocialAccountRequest& request )
    {
        _pSocialLogic->changeLink( SocialLinkOperation::Unblock, context._accountID, request._otherID, context._now, call._callID );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::ListLinks> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        _pSocialLogic->listLinks( context._accountID, call._callID );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::SetPresence> call, const OnlineCallContext& context, const SocialPresenceRequest& request )
    {
        _pSocialLogic->setPresence( context._accountID, request._status, request._text, context._now, call._callID );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::FriendPresence> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        _pSocialLogic->queryFriendPresence( context._accountID, call._callID );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildCreate> call, const OnlineCallContext& context, const SocialTextRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._text = request._text;
        submitGuild( call._callID, context, GuildOperation::Create, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildInvite> call, const OnlineCallContext& context, const SocialAccountRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._targetID = request._otherID;
        submitGuild( call._callID, context, GuildOperation::Invite, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildInviteByName> call, const OnlineCallContext& context, const SocialTextRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._text = request._text;
        submitGuild( call._callID, context, GuildOperation::Invite, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildAccept> call, const OnlineCallContext& context, const GuildIDRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._guildID = request._guildID;
        submitGuild( call._callID, context, GuildOperation::Accept, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildLeave> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        GuildRequest guildRequest;
        submitGuild( call._callID, context, GuildOperation::Leave, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildKick> call, const OnlineCallContext& context, const SocialAccountRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._targetID = request._otherID;
        submitGuild( call._callID, context, GuildOperation::Kick, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildSetRole> call, const OnlineCallContext& context, const GuildRoleRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._targetID = request._otherID;
        guildRequest._role     = request._role;
        submitGuild( call._callID, context, GuildOperation::SetRole, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildSetAnnouncement> call, const OnlineCallContext& context, const SocialTextRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._text = request._text;
        submitGuild( call._callID, context, GuildOperation::SetAnnouncement, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildGet> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        GuildRequest guildRequest;
        submitGuild( call._callID, context, GuildOperation::Get, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildDeposit> call, const OnlineCallContext& context, const GuildAssetRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._assetID     = request._assetID;
        guildRequest._amount      = request._amount;
        guildRequest._depositorID = request._depositorID; // 비어 있지 않으면 길드 로직이 Invalid 로 끝낸다
        submitGuild( call._callID, context, GuildOperation::Deposit, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildWithdraw> call, const OnlineCallContext& context, const GuildAssetRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._assetID     = request._assetID;
        guildRequest._amount      = request._amount;
        guildRequest._depositorID = request._depositorID;
        submitGuild( call._callID, context, GuildOperation::Withdraw, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildStorage> call, const OnlineCallContext& context, const GuildStoragePageRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._storageCursor   = request._cursor;
        guildRequest._storageMaxCount = request._maxCount;
        submitGuild( call._callID, context, GuildOperation::ListStorage, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildSetJoinPolicy> call, const OnlineCallContext& context, const GuildJoinPolicyRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._bOpen = request._bOpen;
        submitGuild( call._callID, context, GuildOperation::SetJoinPolicy, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildApply> call, const OnlineCallContext& context, const GuildIDRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._guildID = request._guildID;
        submitGuild( call._callID, context, GuildOperation::Apply, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildApplications> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        GuildRequest guildRequest;
        submitGuild( call._callID, context, GuildOperation::ListApplications, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildApprove> call, const OnlineCallContext& context, const SocialAccountRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._targetID = request._otherID;
        submitGuild( call._callID, context, GuildOperation::Approve, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildReject> call, const OnlineCallContext& context, const SocialAccountRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._targetID = request._otherID;
        submitGuild( call._callID, context, GuildOperation::Reject, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildGrantWithdrawal> call, const OnlineCallContext& context, const GuildWithdrawalGrantRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._targetID = request._otherID;
        guildRequest._assetID  = request._assetID;
        guildRequest._amount   = request._amount;
        submitGuild( call._callID, context, GuildOperation::GrantWithdrawal, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildRevokeWithdrawal> call, const OnlineCallContext& context, const GuildWithdrawalGrantRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._targetID = request._otherID;
        guildRequest._assetID  = request._assetID;
        submitGuild( call._callID, context, GuildOperation::RevokeWithdrawal, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildBrowse> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        GuildRequest guildRequest;
        submitGuild( call._callID, context, GuildOperation::Browse, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildActivity> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        GuildRequest guildRequest;
        submitGuild( call._callID, context, GuildOperation::ViewActivity, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildCheckIn> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        GuildRequest guildRequest;
        submitGuild( call._callID, context, GuildOperation::CheckIn, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildDonate> call, const OnlineCallContext& context, const GuildDonateRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._amount = request._amount;
        submitGuild( call._callID, context, GuildOperation::Donate, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildActivateBuff> call, const OnlineCallContext& context, const GuildNamedRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._text = request._id;
        submitGuild( call._callID, context, GuildOperation::ActivateBuff, guildRequest );
    }

    void SocialService::handleCall( OnlineServerCall<SocialMethod::GuildClaimBase> call, const OnlineCallContext& context, const GuildNamedRequest& request )
    {
        GuildRequest guildRequest;
        guildRequest._text = request._id;
        submitGuild( call._callID, context, GuildOperation::ClaimBase, guildRequest );
    }

    void SocialService::submitGuild( uint64 callID, const OnlineCallContext& context, GuildOperation operation, GuildRequest& inoutRequest )
    {
        inoutRequest._accountID = context._accountID;
        inoutRequest._now       = context._now;
        inoutRequest._operation = operation;
        if ( _pExperienceRate != nullptr )
            inoutRequest._experiencePercent = _pExperienceRate->getExperiencePercent( context._accountID );
        inoutRequest._idempotencyKey = context._idempotencyKey; // 허용 부여 · 회수의 멱등 기록 키이다
        if ( context._idempotencyKey.isValid() )                // 창고 이동 · 허용 · 몫을 돌려주는 떠나기와 내보내기의 분개 키이다. 필요한데 없으면 길드 로직이 Invalid 로 끝낸다
        {
            inoutRequest._journalKey = LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( context._accountID ), context._idempotencyKey.getHigh(),
                                                                              context._idempotencyKey.getLow() );
        }
        _pGuildLogic->submit( inoutRequest, callID );
    }

    void SocialService::onServiceTick( OnlineServiceHost& host, UnixMilliseconds now )
    {
        (void)attachHostOnce( host, { SocialBus::kLinksTopic.getName(), SocialBus::kPresenceTopic.getName() } );
        if ( _pSocialLogic == nullptr || _pGuildLogic == nullptr )
            return;
        _pSocialLogic->update( now );
        _calls.publishPendingCount();
        for ( const AccountID accountID : _listJoinedAccount )
        {
            _pSocialLogic->attachAccount( accountID );     // 관계를 읽어 둔다 — 차단 조회가 로그인 직후부터 답을 갖는다
            _pGuildLogic->attachAccount( accountID, now ); // 길드 멤버면 MemberAttached 이벤트가 길드 채널에 넣는다
        }
        _listJoinedAccount.clear();

        completeAllByMethod( *_pSocialLogic, _listSocialScratch );
        completeAllByMethod( *_pGuildLogic, _listGuildScratch );
        if ( _pBalanceNotification != nullptr )
        {
            for ( const GuildCompletion& completion : _listGuildScratch )
            {
                if ( completion._result == SocialResult::Ok )
                    _pBalanceNotification->notifyChanges( completion._listBalanceChange );
            }
        }
        sendNotifications( host );
    }

    void SocialService::fillReply( SocialResultReply& reply, SocialCompletion& completion )
    {
        reply._result = completion._result._result;
    }

    void SocialService::fillReply( SocialLinkReply& reply, SocialCompletion& completion )
    {
        reply._otherID = completion._otherID;
        reply._result  = completion._result._result;
    }

    void SocialService::fillReply( SocialLinksReply& reply, SocialCompletion& completion )
    {
        reply._listLink = std::move( completion._listLink );
    }

    void SocialService::fillReply( SocialPresenceReply& reply, SocialCompletion& completion )
    {
        reply._listPresence = std::move( completion._listPresence );
    }

    void SocialService::fillReply( SocialResultReply& reply, GuildCompletion& completion )
    {
        reply._result = completion._result._result;
    }

    void SocialService::fillReply( GuildInfoReply& reply, GuildCompletion& completion )
    {
        reply._guild  = std::move( completion._info );
        reply._result = completion._result._result;
    }

    void SocialService::fillReply( GuildStorageReply& reply, GuildCompletion& completion )
    {
        reply._listStorage = std::move( completion._listStorage );
        reply._nextCursor  = std::move( completion._storageNextCursor );
        reply._listGrant   = std::move( completion._listGrant );
        reply._result      = completion._result._result;
    }

    void SocialService::fillReply( GuildApplicationsReply& reply, GuildCompletion& completion )
    {
        reply._listApplication = std::move( completion._listApplication );
        reply._result          = completion._result._result;
    }

    void SocialService::fillReply( GuildActivityReply& reply, GuildCompletion& completion )
    {
        reply._activity = std::move( completion._activity );
        reply._result   = completion._result._result;
    }

    void SocialService::fillReply( GuildBrowseReply& reply, GuildCompletion& completion )
    {
        reply._browse = std::move( completion._browse );
        reply._result = completion._result._result;
    }

    void SocialService::onAccountJoined( OnlineServiceHost& /*host*/, AccountID accountID )
    {
        _listJoinedAccount.push_back( accountID );
    }

    void SocialService::onAccountLeft( OnlineServiceHost& host, AccountID accountID )
    {
        VectorUtil::removeValue( _listJoinedAccount, accountID ); // 다음 틱 전에 나간 계정을 다시 붙이지 않는다
        if ( _pSocialLogic == nullptr )
            return;
        _pSocialLogic->removeAccount( accountID );
        sendNotifications( host ); // 이 서버의 친구들에게 오프라인을 바로 알린다
    }

    void SocialService::onServerBusMessage( OnlineServiceHost& /*host*/, const ServerBus& bus, const ServerBusMessage& message )
    {
        if ( _pSocialLogic == nullptr || message.getOriginServerID() == bus.getServerID() )
            return; // 이 서버가 낸 메시지이다. 바꾼 시점에 이미 처리했다
        _pSocialLogic->handleBusMessage( bus, message );
    }

    void SocialService::sendNotifications( OnlineServiceHost& host )
    {
        _listNotificationScratch.clear();
        _pSocialLogic->pollNotifications( _listNotificationScratch );
        _pGuildLogic->pollNotifications( _listNotificationScratch );
        for ( const SocialNotification& notification : _listNotificationScratch )
        {
            sendPushOrRelay( host, _pPresence, notification._recipientID, SocialPushID::Notification, notification );
        }
        _listNotificationScratch.clear();
    }

    // 다른 서버에 접속한 계정에게 가는 알림이다. 받는 서버가 이 항목으로 자기 빌드의 번호와 B 를 만든다(OnlinePushRelay.h).
    const OnlinePushRelayEntry kSocialNotificationRelay{ "Social.Notification", SocialMethod::Notification{}, SocialProtocol::MessageTypes{} };
} // namespace sw
