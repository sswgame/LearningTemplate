#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Social/Runtime/JoinedGuild.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    JoinedGuild::JoinedGuild()
        : _browse{}
        , _guild{}
        , _activity{}
        , _listApplication{}
        , _listStorage{}
        , _listGrant{}
        , _accountID{ kInvalidAccountID }
        , _revision{ 0 }
        , _doneCount{ 0 }
        , _refusedCount{ 0 }
    {
    }

    void JoinedGuild::setAccountID( AccountID accountID )
    {
        if ( accountID == _accountID )
            return;
        _accountID = accountID;
        _browse    = GuildBrowseInfo{};
        _guild     = GuildInfo{};
        _activity  = GuildActivityInfo{};
        _listApplication.clear();
        _listStorage.clear();
        _listGrant.clear();
        ++_revision;
    }

    void JoinedGuild::refresh( OnlineSessionSubsystem& session )
    {
        using Reply = OnlineReplyDelegate<GuildBrowseReply>;
        (void)session.get<SocialClient>().call<SocialGuildBrowseMethod>( OnlineNoBody{}, SW_DELEGATE_METHOD( Reply, &JoinedGuild::onBrowse, this ) );
    }

    int64 JoinedGuild::getStorageAmount() const
    {
        int64 amount = 0;
        for ( const GuildStorageItem& item : _listStorage )
        {
            amount += item._amount;
        }
        return amount;
    }

    int64 JoinedGuild::getGrantRemaining() const
    {
        int64 remaining = 0;
        for ( const GuildStorageGrant& grant : _listGrant )
        {
            remaining += grant._remaining;
        }
        return remaining;
    }

    int32 JoinedGuild::countOwnedBases() const
    {
        int32 count = 0;
        for ( const GuildBaseView& base : _activity._listBase )
        {
            if ( _browse._myGuildID != 0 && base._ownerGuildID == _browse._myGuildID )
                ++count;
        }
        return count;
    }

    int32 JoinedGuild::getOfficerCount() const
    {
        return VectorUtil::countBy<&GuildMember::_role>( _guild._listMember, GuildRole::Officer );
    }

    int32 JoinedGuild::countActiveBuffs() const
    {
        int32 count = 0;
        for ( const GuildBuffView& buff : _activity._listBuff )
        {
            if ( buff._activeUntil.count() != 0 )
                ++count;
        }
        return count;
    }

    bool JoinedGuild::isMyWar( const GuildBaseView& base ) const
    {
        const bool bMine = base._ownerGuildID == _browse._myGuildID || base._attackerGuildID == _browse._myGuildID;
        return base._attackerGuildID != 0 && bMine;
    }

    int32 JoinedGuild::countWars() const
    {
        int32 count = 0;
        for ( const GuildBaseView& base : _activity._listBase )
        {
            if ( isMyWar( base ) )
                ++count;
        }
        return count;
    }

    int32 JoinedGuild::countEndedWars() const
    {
        int32 count = 0;
        for ( const GuildBaseView& base : _activity._listBase )
        {
            if ( isMyWar( base ) && isWarOver( base ) )
                ++count;
        }
        return count;
    }

    int64 JoinedGuild::getWarScore() const
    {
        int64 score = 0;
        for ( const GuildBaseView& base : _activity._listBase )
        {
            if ( base._attackerGuildID == 0 )
                continue;
            if ( base._attackerGuildID == _browse._myGuildID )
                score += base._attackerScore;
            else if ( base._ownerGuildID == _browse._myGuildID )
                score += base._ownerScore;
        }
        return score;
    }

    bool JoinedGuild::isWarOver( const GuildBaseView& base )
    {
        return base._warEnds <= DeterministicRunUtil::nowUnixMilliseconds();
    }

    void JoinedGuild::recordAction( bool bOk, uint16 errorCode, SocialResult result )
    {
        ++_revision;
        if ( bOk )
        {
            ++_doneCount;
            return;
        }
        ++_refusedCount;
        SW_LOG_INFO_ID( "JoinedGuild.Refused", "guild request refused (error %#, result %#)", errorCode, static_cast<int32>( result ) );
    }

    void JoinedGuild::refreshAfterAction()
    {
        if ( OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>() )
            refresh( *pSession );
    }

    void JoinedGuild::onAction( const OnlineResult<GuildInfoReply>& result )
    {
        recordAction( result.isOk(), result._errorCode, result._reply._result );
        refreshAfterAction();
    }

    void JoinedGuild::onAction( const OnlineResult<SocialResultReply>& result )
    {
        recordAction( result.isOk(), result._errorCode, result._reply._result );
        refreshAfterAction();
    }

    // 누름마다 다섯 목록을 다시 읽으면 여덟 번쯤 누르면 계정 요청 창(`_requestBurstPerAccount`)이 찬다. 아래 둘은 답이 바뀐 것만 맞춘다.
    void JoinedGuild::onAction( const OnlineResult<GuildActivityReply>& result )
    {
        recordAction( result.isOk(), result._errorCode, result._reply._result );
        if ( result.isOk() )
            _activity = result._reply._activity;
        else
            refreshAfterAction();
    }

    void JoinedGuild::onAction( const OnlineResult<GuildStorageReply>& result )
    {
        recordAction( result.isOk(), result._errorCode, result._reply._result );
        OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
        if ( pSession == nullptr )
            return;
        if ( result.isOk() )
            requestStorage( pSession->get<SocialClient>() );
        else
            refresh( *pSession );
    }

    void JoinedGuild::requestStorage( SocialClient& social )
    {
        using Reply = OnlineReplyDelegate<GuildStorageReply>;
        (void)social.call<SocialGuildStorageMethod>( GuildStoragePageRequest{}, SW_DELEGATE_METHOD( Reply, &JoinedGuild::onStorage, this ) );
    }

    void JoinedGuild::onBrowse( const OnlineResult<GuildBrowseReply>& result )
    {
        ++_revision;
        if ( result.isOk() == false )
            return;
        _browse                                = result._reply._browse;
        OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
        if ( _browse._myGuildID == 0 || pSession == nullptr )
        {
            _guild    = GuildInfo{};
            _activity = GuildActivityInfo{};
            _listApplication.clear();
            _listStorage.clear();
            _listGrant.clear();
            return;
        }
        using GetReply          = OnlineReplyDelegate<GuildInfoReply>;
        using ActivityReply     = OnlineReplyDelegate<GuildActivityReply>;
        using ApplicationsReply = OnlineReplyDelegate<GuildApplicationsReply>;
        SocialClient& social    = pSession->get<SocialClient>();
        (void)social.call<SocialGuildGetMethod>( OnlineNoBody{}, SW_DELEGATE_METHOD( GetReply, &JoinedGuild::onGuild, this ) );
        (void)social.call<SocialGuildActivityMethod>( OnlineNoBody{}, SW_DELEGATE_METHOD( ActivityReply, &JoinedGuild::onActivity, this ) );
        (void)social.call<SocialGuildApplicationsMethod>( OnlineNoBody{}, SW_DELEGATE_METHOD( ApplicationsReply, &JoinedGuild::onApplications, this ) );
        requestStorage( social );
    }

    void JoinedGuild::onGuild( const OnlineResult<GuildInfoReply>& result )
    {
        ++_revision;
        if ( result.isOk() )
            _guild = result._reply._guild;
    }

    void JoinedGuild::onActivity( const OnlineResult<GuildActivityReply>& result )
    {
        ++_revision;
        if ( result.isOk() )
            _activity = result._reply._activity;
    }

    void JoinedGuild::onApplications( const OnlineResult<GuildApplicationsReply>& result )
    {
        ++_revision;
        // 임원이 아니면 NotAllowed 다 — 보일 신청이 없다
        _listApplication = result.isOk() ? result._reply._listApplication : vector<GuildApplication>{};
    }

    void JoinedGuild::onStorage( const OnlineResult<GuildStorageReply>& result )
    {
        ++_revision;
        if ( result.isOk() == false )
            return;
        _listStorage = result._reply._listStorage;
        _listGrant   = result._reply._listGrant;
    }
} // namespace sw
