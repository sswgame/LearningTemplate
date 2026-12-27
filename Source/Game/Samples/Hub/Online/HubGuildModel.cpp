#include "pch.h"

#include "Game/Samples/Hub/Online/HubGuildModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include <type_traits>

namespace sw
{
    HubGuildModel::HubGuildModel()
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

    void HubGuildModel::setAccountID( AccountID accountID )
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

    void HubGuildModel::refresh( OnlineSessionSubsystem& session )
    {
        using Reply = OnlineReplyDelegate<SocialMethod::GuildBrowse>;
        (void)session.get<SocialClient>().call<SocialMethod::GuildBrowse>( OnlineNoBody{}, SW_DELEGATE_METHOD( Reply, &HubGuildModel::onBrowse, this ) );
    }

    int64 HubGuildModel::getStorageAmount() const
    {
        int64 amount = 0;
        for ( const GuildStorageItem& item : _listStorage )
        {
            amount += item._amount;
        }
        return amount;
    }

    int64 HubGuildModel::getGrantRemaining() const
    {
        int64 remaining = 0;
        for ( const GuildStorageGrant& grant : _listGrant )
        {
            remaining += grant._remaining;
        }
        return remaining;
    }

    int32 HubGuildModel::countOwnedBases() const
    {
        int32 count = 0;
        for ( const GuildBaseView& base : _activity._listBase )
        {
            if ( _browse._myGuildID != 0 && base._ownerGuildID == _browse._myGuildID )
                ++count;
        }
        return count;
    }

    int32 HubGuildModel::getOfficerCount() const
    {
        return static_cast<int32>( VectorUtil::countBy<&GuildMember::_role>( _guild._listMember, GuildRole::Officer ) );
    }

    int32 HubGuildModel::countActiveBuffs() const
    {
        int32 count = 0;
        for ( const GuildBuffView& buff : _activity._listBuff )
        {
            if ( buff._activeUntil.count() != 0 )
                ++count;
        }
        return count;
    }

    bool HubGuildModel::isMyWar( const GuildBaseView& base ) const
    {
        const bool bMine = base._ownerGuildID == _browse._myGuildID || base._attackerGuildID == _browse._myGuildID;
        return base._attackerGuildID != 0 && bMine;
    }

    int32 HubGuildModel::countWars() const
    {
        int32 count = 0;
        for ( const GuildBaseView& base : _activity._listBase )
        {
            if ( isMyWar( base ) )
                ++count;
        }
        return count;
    }

    int32 HubGuildModel::countEndedWars() const
    {
        int32 count = 0;
        for ( const GuildBaseView& base : _activity._listBase )
        {
            if ( isMyWar( base ) && isWarOver( base ) )
                ++count;
        }
        return count;
    }

    int64 HubGuildModel::getWarScore() const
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

    bool HubGuildModel::isWarOver( const GuildBaseView& base )
    {
        return base._warEnds <= DeterministicRunUtil::nowUnixMilliseconds();
    }

    template <typename TReply>
    void HubGuildModel::onAction( const OnlineResult<TReply>& result )
    {
        ++_revision;
        if ( result.isOk() )
        {
            ++_doneCount;
        }
        else
        {
            ++_refusedCount;
            SW_LOG_INFO_ID( "Hub.OnlineGuildRefused", "[Hub] guild request refused (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
        }
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        if ( pSession == nullptr )
            return;
        // 누름마다 다섯 목록을 다시 읽으면 여덟 번쯤 누르면 계정 요청 창(`_requestBurstPerAccount`)이 찬다. 답이 바뀐 것을 담는 요청은 그 답만 쓴다.
        if constexpr ( std::is_same_v<TReply, GuildActivityReply> )
        {
            if ( result.isOk() )
            {
                _activity = result._reply._activity;
                return;
            }
        }
        if constexpr ( std::is_same_v<TReply, GuildStorageReply> )
        {
            if ( result.isOk() )
            {
                requestStorage( pSession->get<SocialClient>() );
                return;
            }
        }
        refresh( *pSession );
    }

    void HubGuildModel::requestStorage( SocialClient& social )
    {
        using Reply = OnlineReplyDelegate<SocialMethod::GuildStorage>;
        (void)social.call<SocialMethod::GuildStorage>( GuildStoragePageRequest{}, SW_DELEGATE_METHOD( Reply, &HubGuildModel::onStorage, this ) );
    }

    void HubGuildModel::onBrowse( const OnlineResult<GuildBrowseReply>& result )
    {
        ++_revision;
        if ( result.isOk() == false )
            return;
        _browse                                = result._reply._browse;
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        if ( _browse._myGuildID == 0 || pSession == nullptr )
        {
            _guild    = GuildInfo{};
            _activity = GuildActivityInfo{};
            _listApplication.clear();
            _listStorage.clear();
            _listGrant.clear();
            return;
        }
        using GetReply          = OnlineReplyDelegate<SocialMethod::GuildGet>;
        using ActivityReply     = OnlineReplyDelegate<SocialMethod::GuildActivity>;
        using ApplicationsReply = OnlineReplyDelegate<SocialMethod::GuildApplications>;
        SocialClient& social    = pSession->get<SocialClient>();
        (void)social.call<SocialMethod::GuildGet>( OnlineNoBody{}, SW_DELEGATE_METHOD( GetReply, &HubGuildModel::onGuild, this ) );
        (void)social.call<SocialMethod::GuildActivity>( OnlineNoBody{}, SW_DELEGATE_METHOD( ActivityReply, &HubGuildModel::onActivity, this ) );
        (void)social.call<SocialMethod::GuildApplications>( OnlineNoBody{}, SW_DELEGATE_METHOD( ApplicationsReply, &HubGuildModel::onApplications, this ) );
        requestStorage( social );
    }

    void HubGuildModel::onGuild( const OnlineResult<GuildInfoReply>& result )
    {
        ++_revision;
        if ( result.isOk() )
            _guild = result._reply._guild;
    }

    void HubGuildModel::onActivity( const OnlineResult<GuildActivityReply>& result )
    {
        ++_revision;
        if ( result.isOk() )
            _activity = result._reply._activity;
    }

    void HubGuildModel::onApplications( const OnlineResult<GuildApplicationsReply>& result )
    {
        ++_revision;
        // 임원이 아니면 NotAllowed 다 — 보일 신청이 없다
        _listApplication = result.isOk() ? result._reply._listApplication : vector<GuildApplication>{};
    }

    void HubGuildModel::onStorage( const OnlineResult<GuildStorageReply>& result )
    {
        ++_revision;
        if ( result.isOk() == false )
            return;
        _listStorage = result._reply._listStorage;
        _listGrant   = result._reply._listGrant;
    }

    // 헤더의 `extern template` 와 같은 목록이다
    template void HubGuildModel::onAction<GuildInfoReply>( const OnlineResult<GuildInfoReply>& result );
    template void HubGuildModel::onAction<SocialResultReply>( const OnlineResult<SocialResultReply>& result );
    template void HubGuildModel::onAction<GuildStorageReply>( const OnlineResult<GuildStorageReply>& result );
    template void HubGuildModel::onAction<GuildActivityReply>( const OnlineResult<GuildActivityReply>& result );
} // namespace sw
