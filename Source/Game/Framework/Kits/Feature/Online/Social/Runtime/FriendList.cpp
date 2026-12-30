#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Social/Runtime/FriendList.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief 접속 중인 친구를 앞에, 같은 쪽끼리는 계정 번호 순으로 둡니다. */
        struct EntryOrder
        {
            bool operator()( const SocialPresence& left, const SocialPresence& right ) const
            {
                const bool bLeftOnline  = left._status != SocialPresenceStatus::Offline;
                const bool bRightOnline = right._status != SocialPresenceStatus::Offline;
                if ( bLeftOnline != bRightOnline )
                    return bLeftOnline;
                return left._accountID < right._accountID;
            }
        };
    } // namespace

    FriendList::FriendList()
        : _listEntry{}
        , _listPolled{}
        , _pClient{ nullptr }
        , _status{}
        , _pendingRequestCount{ 0 }
        , _accountRevision{ 0 }
        , _refusedCount{ 0 }
        , _bStale{ SW_FALSE }
    {
    }

    void FriendList::fail( uint16 errorCode )
    {
        _listEntry.clear(); // 낡은 목록을 새것처럼 남기지 않는다
        _pendingRequestCount = 0;
        _status.fail( errorCode );
    }

    bool FriendList::refresh()
    {
        if ( _status.isPending() )
            return false;
        if ( _pClient == nullptr )
        {
            fail( OnlineError::kUnavailable );
            return false;
        }
        _status.begin();
        _bStale = SW_FALSE;
        // 준비되지 않은 클라이언트는 이 호출 안에서 바로 onLinksReply(오류)로 끝난다.
        (void)_pClient->call<SocialListLinksMethod>( SW_DELEGATE_METHOD( OnlineReplyDelegate<SocialLinksReply>, &FriendList::onLinksReply, this ) );
        return _status._state != AsyncLoadState::Failed;
    }

    void FriendList::onLinksReply( const OnlineResult<SocialLinksReply>& reply )
    {
        if ( reply._errorCode != OnlineError::kOk )
        {
            fail( reply._errorCode );
            return;
        }
        applyLinks( reply._reply );
        // 응답이 오는 사이 클라이언트를 뗐으면(`initialize( nullptr )`) 접속 상태를 물을 곳이 없다 — 예전에는 빈 포인터로 불러 죽었다.
        if ( _pClient == nullptr )
        {
            fail( OnlineError::kUnavailable );
            return;
        }
        // 접속 상태는 서버가 관계를 읽은 뒤에야 답할 수 있어 관계 목록 다음에 묻는다.
        (void)_pClient->call<SocialFriendPresenceMethod>( SW_DELEGATE_METHOD( OnlineReplyDelegate<SocialPresenceReply>, &FriendList::onPresenceReply, this ) );
    }

    void FriendList::applyLinks( const SocialLinksReply& reply )
    {
        // 남은 친구는 앞서 받은 접속 상태를 이어 간다 — 비우면 접속 상태 답이 올 때까지 모두 접속 끊김으로 보인다.
        vector<SocialPresence> listEntry;
        _pendingRequestCount = 0;
        for ( const SocialLink& link : reply._listLink )
        {
            if ( link._state == SocialLinkState::Friend )
            {
                const SocialPresence* const pKnown = VectorUtil::findBy<&SocialPresence::_accountID>( _listEntry, link._otherID );
                SocialPresence              entry  = pKnown != nullptr ? *pKnown : SocialPresence{};
                entry._accountID                   = link._otherID;
                listEntry.push_back( std::move( entry ) );
            }
            else if ( link._state == SocialLinkState::Incoming )
            {
                ++_pendingRequestCount;
            }
        }
        _listEntry = std::move( listEntry );
    }

    void FriendList::onPresenceReply( const OnlineResult<SocialPresenceReply>& reply )
    {
        if ( reply._errorCode != OnlineError::kOk )
        {
            fail( reply._errorCode );
            return;
        }
        for ( SocialPresence& entry : _listEntry ) // 답에 없는 친구는 접속하지 않았다
        {
            entry._status = SocialPresenceStatus::Offline;
            entry._activity.clear();
        }
        for ( const SocialPresence& presence : reply._reply._listPresence )
        {
            (void)applyPresence( presence );
        }
        sortEntries();
        _status.finish();
        SW_LOG_INFO_ID( "FriendList.Listed", "friend list: %# friends, %# pending requests", static_cast<uint32>( _listEntry.size() ), _pendingRequestCount );
    }

    bool FriendList::requestFriend( string_view displayName )
    {
        if ( _pClient == nullptr )
            return false;
        SocialTextRequest request;
        request._text = string( displayName );
        (void)_pClient->call<SocialRequestFriendByNameMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<SocialLinkReply>, &FriendList::onFriendRequested, this ), NetIdempotencyKey::create() );
        return true;
    }

    void FriendList::onFriendRequested( const OnlineResult<SocialLinkReply>& reply )
    {
        if ( reply.isOk() )
        {
            SW_LOG_INFO_ID( "FriendList.Requested", "friend request sent" );
            return;
        }
        ++_refusedCount;
        SW_LOG_INFO_ID( "FriendList.Refused", "friend request refused (error %#, result %#)", reply._errorCode, static_cast<int32>( reply._reply._result ) );
    }

    bool FriendList::acceptAllRequests()
    {
        if ( _pClient == nullptr )
            return false;
        (void)_pClient->call<SocialListLinksMethod>( SW_DELEGATE_METHOD( OnlineReplyDelegate<SocialLinksReply>, &FriendList::onLinksToAccept, this ) );
        return true;
    }

    void FriendList::onLinksToAccept( const OnlineResult<SocialLinksReply>& reply )
    {
        if ( reply.isOk() == false || _pClient == nullptr )
            return;
        for ( const SocialLink& link : reply._reply._listLink )
        {
            if ( link._state != SocialLinkState::Incoming )
                continue;
            SocialRespondRequest request;
            request._otherID = link._otherID;
            request._bAccept = SW_TRUE;
            (void)_pClient->call<SocialRespondFriendMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<SocialLinkReply>, &FriendList::onRequestAccepted, this ), NetIdempotencyKey::create() );
        }
    }

    void FriendList::onRequestAccepted( const OnlineResult<SocialLinkReply>& reply )
    {
        if ( reply.isOk() )
            SW_LOG_INFO_ID( "FriendList.Accepted", "friend request accepted" );
        else
            SW_LOG_WARNING_ID( "FriendList.AcceptFailed", "accepting a friend failed (error %#, result %#)", reply._errorCode, static_cast<int32>( reply._reply._result ) );
    }

    void FriendList::applyNotification( const SocialNotification& notification )
    {
        switch ( notification._type )
        {
            case SocialNotificationType::PresenceChanged:
            {
                if ( applyPresence( notification._presence ) )
                {
                    sortEntries();
                    _status.touch();
                }
                break;
            }
            case SocialNotificationType::FriendRequested:
            case SocialNotificationType::FriendAdded:
            case SocialNotificationType::FriendRemoved:
            {
                _bStale = SW_TRUE;
                break;
            }
            default:
            {
                break; // 길드 알림은 친구 목록과 상관없다
            }
        }
    }

    bool FriendList::initialize( SocialClient* pClient )
    {
        _consumerToken.release();
        _pClient = nullptr;
        if ( pClient != nullptr && pClient->makeNotificationPoller().claim( _consumerToken ) == false )
            return false;
        _pClient         = pClient;
        _accountRevision = pClient != nullptr ? pClient->getAccountRevision() : 0;
        return true;
    }

    void FriendList::update()
    {
        if ( _pClient == nullptr )
            return;
        if ( _accountRevision != _pClient->getAccountRevision() ) // 앞 계정의 친구 · 신청 수를 비우고 아직 받지 않은 상태로 돌아간다
        {
            _accountRevision = _pClient->getAccountRevision();
            _listEntry.clear();
            _pendingRequestCount = 0;
            _bStale              = SW_FALSE;
            _status._state       = AsyncLoadState::Idle;
            _status._errorCode   = OnlineError::kOk;
            _status.touch();
        }
        _listPolled.clear();
        _pClient->makeNotificationPoller().takeAll( _consumerToken, _listPolled );
        for ( const SocialNotification& notification : _listPolled )
        {
            applyNotification( notification );
        }
        // 아직 한 번도 받지 않았거나 받는 중이면 다시 묻지 않는다 — 처음 받는 목록이 이미 최신이다.
        if ( _bStale && _status.isCompleted() )
            (void)refresh();
    }

    bool FriendList::applyPresence( const SocialPresence& presence )
    {
        SocialPresence* const pEntry = VectorUtil::findBy<&SocialPresence::_accountID>( _listEntry, presence._accountID );
        if ( pEntry == nullptr )
            return false;
        *pEntry = presence;
        return true;
    }

    void FriendList::sortEntries()
    {
        VectorUtil::sort( _listEntry, EntryOrder{} );
    }
} // namespace sw
