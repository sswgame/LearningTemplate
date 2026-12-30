/**
 * @file FriendList.h
 * @brief 친구 목록 화면이 읽는 친구 목록 상태입니다. `SocialListLinksMethod` 와 `FriendPresence` 의 응답과 접속 상태 알림을 받아 친구 줄(계정, 접속 상태, 활동)과 받은 신청 수를 보관합니다.
 * @details 화면(`FriendListScreen`)은 요청을 직접 보내지 않고 이 객체를 읽는다. 목록은 두 요청(관계 목록 → 접속 상태)이 모두 끝나야 `Loaded` 이고, 어느 쪽이든 실패하면 `Failed` 로 끝나며 이전 목록을 남기지 않는다.
 *          `update` 가 클라이언트의 알림을 꺼내 쓴다 — 접속 상태 변화는 줄에 바로 반영하고, 친구가 늘거나 줄거나 신청이 오면 목록을 다시 묻는다(이미 한 번 받은 뒤에만).
 *          알림 버퍼를 꺼내는 쪽이 하나여야 하므로 한 클라이언트에 모델 하나만 붙을 수 있다(`initialize` 가 false). 접속 상태가 `Offline` 이 아닌 친구가 앞에 오고 같은 쪽끼리는 계정 번호 순이다.
 *          이 객체는 클라이언트와 함께(또는 먼저 요청이 끝난 뒤) 소멸해야 한다. 목록이 바뀔 때마다 `getRevision` 이 올라가 화면이 다시 그릴지 판단한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/WeakRef.h"

#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialClient.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLoadStatus.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class FriendList
     * @brief 친구 목록 한 벌과 그 상태입니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API FriendList
    {
    public:
        REFLECT_BODY( DevReflect );
        FriendList();
        FriendList( const FriendList& )            = delete; // 응답 델리게이트가 this 를 가리킨다
        FriendList& operator=( const FriendList& ) = delete;

        /**
         * @brief 클라이언트를 빌려 쓰고 그 알림 버퍼를 꺼낼 권한을 받습니다(`SocialClient` 가 서비스 클라이언트에 등록 · 초기화된 것).
         * @details 이미 다른 모델이 이 클라이언트의 버퍼를 꺼내고 있으면 false 이고 클라이언트를 붙이지 않습니다(두 모델이 알림을 서로 가져가는 것을 막는다). nullptr 이면 떼어냅니다.
         */
        [[nodiscard]] bool initialize( SocialClient* pClient );
        /** @brief 목록을 묻습니다. 이미 묻는 중이면 보내지 않고 false 입니다(응답이 겹쳐 낡은 것이 새것을 덮지 않게 한다). 클라이언트가 없으면 `Failed` 로 끝나고 false 입니다. */
        [[nodiscard]] bool refresh();
        /** @brief 표시 이름 @p displayName 에게 친구를 신청합니다. 이름은 서버가 찾는다 — 없으면 거절로 센다(`getRefusedCount`). 클라이언트가 없으면 보내지 않고 false 입니다. */
        [[nodiscard]] bool requestFriend( string_view displayName );
        /** @brief 받은 친구 신청을 모두 받습니다. 관계 목록을 새로 받아 거기 있는 신청에 답합니다. 클라이언트가 없으면 보내지 않고 false 입니다. */
        [[nodiscard]] bool acceptAllRequests();
        /** @brief 클라이언트의 알림을 꺼내 반영합니다. 화면이 틱마다 부릅니다. */
        void update();

        AsyncLoadState getState() const { return _status._state; }
        uint16         getErrorCode() const { return _status._errorCode; }
        uint64         getRevision() const { return _status._revision; }
        /** @brief 화면이 이 모델을 약하게 빌리는 출처입니다(`WeakRef`) — 모델이 화면보다 먼저 사라져도 화면이 사라진 모델을 부르지 않는다. */
        Subscription::Target<>& getSubscriptionTarget() { return _subscriptionTarget; }
        uint32                  getPendingRequestCount() const { return _pendingRequestCount; }
        /** @brief 서버가 거절한 친구 신청 수입니다. */
        int32 getRefusedCount() const { return _refusedCount; }
        /** @brief 친구 줄입니다. 줄 하나는 그 친구의 접속 상태(`SocialPresence`)이고, 접속 상태를 받기 전에는 `Offline` 이다. */
        const vector<SocialPresence>& getEntries() const { return _listEntry; }

    private:
        void fail( uint16 errorCode );
        /** @brief 친구 줄 가운데 @p presence 의 계정을 그 값으로 덮습니다. 친구가 아니면 false 입니다. */
        bool applyPresence( const SocialPresence& presence );
        void sortEntries();
        /** @brief `acceptAllRequests` 가 청한 관계 목록입니다. 받은 신청마다 받겠다고 답합니다. */
        void onLinksToAccept( const OnlineResult<SocialLinksReply>& reply );
        void onRequestAccepted( const OnlineResult<SocialLinkReply>& reply );
        // 클라이언트의 응답과 알림이 들어오는 길입니다. 테스트도 같은 길로 값을 넣습니다.
        FUNCTION( TestCallable )
        void onLinksReply( const OnlineResult<SocialLinksReply>& reply );
        /** @brief 관계 목록 응답에서 친구 줄(접속 상태는 아직 `Offline`)과 받은 신청 수를 만듭니다. 상태는 바꾸지 않는다 — 접속 상태 응답이 와야 `Loaded` 다. */
        FUNCTION( TestCallable )
        void applyLinks( const SocialLinksReply& reply );
        FUNCTION( TestCallable )
        void onPresenceReply( const OnlineResult<SocialPresenceReply>& reply );
        FUNCTION( TestCallable )
        void applyNotification( const SocialNotification& notification );
        FUNCTION( TestCallable )
        void onFriendRequested( const OnlineResult<SocialLinkReply>& reply );

    private:
        vector<SocialPresence>     _listEntry;
        vector<SocialNotification> _listPolled;
        ConsumerToken              _consumerToken;
        SocialClient*              _pClient;
        OnlineLoadStatus           _status;
        uint32                     _pendingRequestCount;
        uint32                     _accountRevision;    ///< 마지막으로 본 `SocialClient::getAccountRevision`
        int32                      _refusedCount;       ///< 거절된 친구 신청 수
        uint8                      _bStale : 1;         ///< 목록을 다시 물어야 한다(친구가 바뀌었다는 알림을 받았다)
        Subscription::Target<>     _subscriptionTarget; ///< 맨 끝 멤버 — 먼저 닫혀, 다른 멤버가 사라지는 동안 화면이 모델을 돌려받지 않는다
    };
} // namespace sw
