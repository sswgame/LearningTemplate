// FriendListTest — 친구 목록 모델: 관계 응답이 친구 줄 · 받은 신청 수를 만들고, 접속 상태 응답이 접속 중인 친구를 앞으로(같은 쪽은 계정 순) 모으며
// 접속 상태 알림이 다시 정렬한다. 오류 응답은 낡은 목록을 지우고 Failed 다. 클라이언트 없이 응답 길로 값을 넣는다(nogpu).
#include "pch.h"

#include "Core/Memory/WeakRef.h"

#include "Game/Framework/Kits/Feature/Online/Social/Runtime/FriendList.h"
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialTypes.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestFriendList )

using namespace sw;

namespace
{
    /** @struct FriendListTestAccess @brief `FriendList` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FriendListTestAccess
    {
        static constexpr const utf8* kOnLinksReply      = "onLinksReply";
        static constexpr const utf8* kApplyLinks        = "applyLinks";
        static constexpr const utf8* kOnPresenceReply   = "onPresenceReply";
        static constexpr const utf8* kApplyNotification = "applyNotification";
        static constexpr const utf8* kOnFriendRequested = "onFriendRequested";

        static void onLinksReply( FriendList& self, const OnlineResult<SocialLinksReply>& reply ) { test::ReflectedMethod<void( const OnlineResult<SocialLinksReply>& )>::call( self, kOnLinksReply, reply ); }
        static void applyLinks( FriendList& self, const SocialLinksReply& reply ) { test::ReflectedMethod<void( const SocialLinksReply& )>::call( self, kApplyLinks, reply ); }
        static void onPresenceReply( FriendList& self, const OnlineResult<SocialPresenceReply>& reply ) { test::ReflectedMethod<void( const OnlineResult<SocialPresenceReply>& )>::call( self, kOnPresenceReply, reply ); }
        static void applyNotification( FriendList& self, const SocialNotification& notification ) { test::ReflectedMethod<void( const SocialNotification& )>::call( self, kApplyNotification, notification ); }
        static void onFriendRequested( FriendList& self, const OnlineResult<SocialLinkReply>& reply ) { test::ReflectedMethod<void( const OnlineResult<SocialLinkReply>& )>::call( self, kOnFriendRequested, reply ); }
    };

    struct FriendListTestUtil
    {
        static SocialLink makeLink( AccountID otherID, SocialLinkState state )
        {
            SocialLink link;
            link._otherID = otherID;
            link._state   = state;
            return link;
        }

        static SocialPresence makePresence( AccountID accountID, SocialPresenceStatus status )
        {
            SocialPresence presence;
            presence._accountID = accountID;
            presence._status    = status;
            return presence;
        }
    };
    using Util = FriendListTestUtil;
} // namespace

/** @brief [FriendListTest] 관계 응답은 친구 줄과 받은 신청 수를 만들고, 접속 상태 응답 뒤 접속 중인 친구가 앞(같은 쪽은 계정 순)이며 Loaded 다 */
SW_TEST_CASE( FriendListTest, LinksThenPresenceSortsOnlineFirst )
{
    FriendList       model;
    SocialLinksReply links;
    links._listLink = { Util::makeLink( 30, SocialLinkState::Friend ), Util::makeLink( 10, SocialLinkState::Friend ), Util::makeLink( 20, SocialLinkState::Incoming ),
                        Util::makeLink( 40, SocialLinkState::Friend ), Util::makeLink( 50, SocialLinkState::Blocked ) };
    FriendListTestAccess::applyLinks( model, links );
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getEntries().size() );
    SW_EXPECT_EQUAL( 1u, model.getPendingRequestCount() );
    SW_EXPECT_TRUE( model.getState() == AsyncLoadState::Idle ); // 접속 상태가 와야 Loaded

    OnlineResult<SocialPresenceReply> presence;
    presence._reply._listPresence = { Util::makePresence( 40, SocialPresenceStatus::Online ), Util::makePresence( 10, SocialPresenceStatus::InGame ) };
    const uint64 revisionBefore   = model.getRevision();
    FriendListTestAccess::onPresenceReply( model, presence );
    SW_EXPECT_TRUE( model.getState() == AsyncLoadState::Ready );
    SW_EXPECT_TRUE( model.getRevision() > revisionBefore );
    const vector<SocialPresence>& listEntry = model.getEntries();
    SW_EXPECT_EQUAL( AccountID( 10 ), listEntry[0]._accountID );
    SW_EXPECT_EQUAL( AccountID( 40 ), listEntry[1]._accountID );
    SW_EXPECT_EQUAL( AccountID( 30 ), listEntry[2]._accountID ); // 접속하지 않은 친구는 뒤

    SocialNotification offlineNotification;
    offlineNotification._type     = SocialNotificationType::PresenceChanged;
    offlineNotification._presence = Util::makePresence( 10, SocialPresenceStatus::Offline );
    FriendListTestAccess::applyNotification( model, offlineNotification );
    SW_EXPECT_EQUAL( AccountID( 40 ), model.getEntries()[0]._accountID );
    SW_EXPECT_EQUAL( AccountID( 10 ), model.getEntries()[1]._accountID );
}

/** @brief [FriendListTest] 목록을 다시 받아도 남은 친구의 접속 상태는 다음 접속 상태 답까지 이어지고, 그 답에 없는 친구는 접속 끊김이 된다 */
SW_TEST_CASE( FriendListTest, RefreshKeepsThePresenceUntilItsReply )
{
    FriendList       model;
    SocialLinksReply links;
    links._listLink = { Util::makeLink( 10, SocialLinkState::Friend ) };
    FriendListTestAccess::applyLinks( model, links );
    OnlineResult<SocialPresenceReply> presence;
    presence._reply._listPresence = { Util::makePresence( 10, SocialPresenceStatus::InGame ) };
    FriendListTestAccess::onPresenceReply( model, presence );

    links._listLink.push_back( Util::makeLink( 20, SocialLinkState::Friend ) );
    FriendListTestAccess::applyLinks( model, links );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getEntries().size() );
    SW_EXPECT_TRUE( model.getEntries()[0]._status == SocialPresenceStatus::InGame );
    SW_EXPECT_TRUE( model.getEntries()[1]._status == SocialPresenceStatus::Offline );

    FriendListTestAccess::onPresenceReply( model, OnlineResult<SocialPresenceReply>{} );
    SW_EXPECT_TRUE( model.getEntries()[0]._status == SocialPresenceStatus::Offline );
}

/** @brief [FriendListTest] 오류 응답은 낡은 목록과 받은 신청 수를 지우고 Failed 다(낡은 것을 새것처럼 보이지 않는다) */
SW_TEST_CASE( FriendListTest, ErrorReplyClearsTheList )
{
    FriendList       model;
    SocialLinksReply links;
    links._listLink = { Util::makeLink( 10, SocialLinkState::Friend ), Util::makeLink( 20, SocialLinkState::Incoming ) };
    FriendListTestAccess::applyLinks( model, links );

    OnlineResult<SocialPresenceReply> failed;
    failed._errorCode = OnlineError::kUnavailable;
    FriendListTestAccess::onPresenceReply( model, failed );
    SW_EXPECT_TRUE( model.getState() == AsyncLoadState::Failed );
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, model.getErrorCode() );
    SW_EXPECT_TRUE( model.getEntries().empty() );
    SW_EXPECT_EQUAL( 0u, model.getPendingRequestCount() );
}

/**
 * @brief [FriendListTest] 클라이언트 없이 관계 응답이 오면(응답이 오는 사이 뗐다) 접속 상태를 묻지 못하고 Failed 다
 * @details 예전에는 빈 클라이언트 포인터로 접속 상태를 물어 죽었다. 클라이언트가 없으면 묻기(`refresh`)도 Failed 로 끝난다.
 */
SW_TEST_CASE( FriendListTest, ReplyWithoutAClientFails )
{
    FriendList                     model;
    OnlineResult<SocialLinksReply> links;
    links._reply._listLink = { Util::makeLink( 10, SocialLinkState::Friend ) };
    FriendListTestAccess::onLinksReply( model, links );
    SW_EXPECT_TRUE( model.getState() == AsyncLoadState::Failed );
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, model.getErrorCode() );

    FriendList idle;
    SW_EXPECT_FALSE( idle.refresh() );
    SW_EXPECT_TRUE( idle.getState() == AsyncLoadState::Failed );
}

/** @brief [FriendListTest] 친구 신청의 거절(업무 결과 · 통신 오류)만 거절로 세고, 클라이언트가 없으면 신청 · 수락을 보내지 않는다 */
SW_TEST_CASE( FriendListTest, CountsOnlyRefusedRequests )
{
    FriendList model;
    SW_EXPECT_FALSE( model.requestFriend( "someone" ) );
    SW_EXPECT_FALSE( model.acceptAllRequests() );

    OnlineResult<SocialLinkReply> reply;
    FriendListTestAccess::onFriendRequested( model, reply );
    SW_EXPECT_EQUAL( 0, model.getRefusedCount() );
    reply._reply._result = SocialResult::YouBlocked;
    FriendListTestAccess::onFriendRequested( model, reply );
    reply._errorCode = OnlineError::kUnavailable;
    FriendListTestAccess::onFriendRequested( model, reply );
    SW_EXPECT_EQUAL( 2, model.getRefusedCount() );
}

/** @brief [FriendListTest] 화면이 든 약한 참조는 모델이 사라지면 빈다 — 화면(엔진 UI 소유)이 게임 쪽 모델보다 오래 살아도 사라진 모델을 부르지 않는다 */
SW_TEST_CASE( FriendListTest, ScreenReferenceEmptiesWhenTheModelIsDestroyed )
{
    WeakRef<FriendList> reference;
    {
        FriendList model;
        reference = WeakRef<FriendList>{ model };
        SW_EXPECT_TRUE( reference.get() == &model );
    }
    SW_EXPECT_NULL( reference.get() );
}

SW_TEST_FILE_END()
