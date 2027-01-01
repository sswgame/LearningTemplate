/**
 * @file IAccountBlockList.h
 * @brief 서버의 계정 차단 목록 포트와 차단 판정의 정본입니다(`IAccountDirectory` 와 같은 계정 포트 묶음).
 * @details 한 계정이 다른 계정을 지목하는 기능(선물 · 소포 · 초대 · 거래 · 귓속말)은 모두 여기 둘로만 차단을 봅니다.
 *          - 쓰기 · 보내기: `IAccountBlockList::readContact`. 저장소에서 두 방향을 함께 읽어 `AccountContact` 하나로 답한다. 어느 쪽이 막았든 막힌다.
 *          - 실시간 배달 · 기록 읽기: `IAccountBlockList::getReceiveState`. 받는 계정이 붙은 서버의 메모리에서 답한다.
 *          목록을 직접 묻는 가상 함수는 비공개라 한 방향만 보거나 목록이 없는 조립을 빠뜨린 확인을 따로 짤 수 없다.
 *          답의 규칙: 내가 막은 것은 알려도 되고, 상대가 나를 막은 것은 그 기능의 일반 거절(또는 성공처럼 보이는 답)로 숨긴다. 모르면 `OnlineError::kUnavailable` 이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServerKitName.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class IServiceStoreConnection;

    /** @brief 한 방향 차단(주인이 상대를 막았는지)의 답입니다. "모름" 을 막지 않음으로 접지 않으려고 셋으로 둔다. */
    ENUM()
    enum class AccountBlockState : uint8
    {
        NotBlocked = 0,
        Blocked,
        Unknown, ///< 막은 쪽의 관계를 아직 읽지 않았거나(로그인 직후 · 이 서버에 없다) 저장소에서 읽지 못했다. 실시간 전달은 막힌 것처럼, 기록 읽기 · 쓰기는 다시 묻게 한다
    };

    /** @brief 두 계정 사이의 접촉 판정입니다. 값을 채우지 않은 판정은 모름이라 허용으로 읽히지 않는다. */
    ENUM()
    enum class AccountContactState : uint8
    {
        Unknown = 0,   ///< 차단을 읽지 못했다. 보내지 않고 `OnlineError::kUnavailable` 로 답한다
        Allowed,       ///< 어느 쪽도 막지 않았다
        BlockedBySelf, ///< 요청한 계정이 상대를 막았다
        BlockedByPeer, ///< 상대가 요청한 계정을 막았다. 답으로 드러내지 않는다
    };

    /**
     * @class AccountContact
     * @brief 계정 @p fromID 가 계정 @p toID 에게 닿아도 되는지의 판정입니다. 플레이어 우편(`ServiceMailStore::stagePlayerSend`)은 이 값을 받아야만 보낼 수 있습니다.
     */
    class AccountContact
    {
    public:
        AccountContact()
            : _fromID{ kInvalidAccountID }
            , _toID{ kInvalidAccountID }
            , _state{ AccountContactState::Unknown }
        {
        }

        /** @param selfState @p fromID 가 @p toID 를 막았는지입니다. @param peerState @p toID 가 @p fromID 를 막았는지입니다. */
        AccountContact( AccountID fromID, AccountID toID, AccountBlockState selfState, AccountBlockState peerState )
            : _fromID{ fromID }
            , _toID{ toID }
            , _state{ decide( selfState, peerState ) }
        {
        }

        /** @brief 두 방향의 차단에서 판정을 냅니다(순수 함수). 확인된 차단이 모름보다 먼저다 — 한쪽이 막은 것을 알면 다른 쪽을 몰라도 막힌다. */
        static constexpr AccountContactState decide( AccountBlockState selfState, AccountBlockState peerState )
        {
            if ( selfState == AccountBlockState::Blocked )
                return AccountContactState::BlockedBySelf;
            if ( peerState == AccountBlockState::Blocked )
                return AccountContactState::BlockedByPeer;
            const bool bUnknown = selfState == AccountBlockState::Unknown || peerState == AccountBlockState::Unknown;
            return bUnknown ? AccountContactState::Unknown : AccountContactState::Allowed;
        }

        AccountID           getFromID() const { return _fromID; }
        AccountID           getToID() const { return _toID; }
        AccountContactState getState() const { return _state; }
        bool                isAllowed() const { return _state == AccountContactState::Allowed; }
        bool                isUnknown() const { return _state == AccountContactState::Unknown; }

    private:
        AccountID           _fromID;
        AccountID           _toID;
        AccountContactState _state;
    };

    // 계정끼리의 차단 목록을 묻는 포트 — 친구 키트(Game_Server_Social)가 구현하고, 채팅처럼 차단을 지켜야 하는 키트가 서버 조립에서 받는다(키트끼리는 include 하지 못한다).
    /**
     * @class IAccountBlockList
     * @brief 차단 목록입니다. 묻는 쪽은 정적 함수 둘만 쓰며, 친구 키트가 없는 조립(@p pBlockList 가 null)은 그 안에서 "차단 없음" 으로 답합니다.
     */
    class IAccountBlockList
    {
        // 순수 인터페이스라 내보내지 않는다. 인라인 생성자와 소멸자를 GameFramework.dll 이 내보내지 않으므로 dllimport 로 해석되면 키트 링크가 깨진다.
    public:
        static constexpr const utf8* kProviderKit = OnlineServerKitName::kSocial; ///< 이 인터페이스를 내는 키트다. 받는 키트의 의존 이름이 여기서 나온다(`OnlineServerKit`)

        IAccountBlockList()          = default;
        virtual ~IAccountBlockList() = default;

        IAccountBlockList( const IAccountBlockList& )            = delete;
        IAccountBlockList& operator=( const IAccountBlockList& ) = delete;

        /**
         * @brief @p fromID 가 @p toID 에게 닿아도 되는지 저장소에서 두 방향 모두 읽습니다. 저장소 스레드에서 부르며 두 계정이 어느 서버에 접속했든 답한다.
         * @details 쓰는 일의 시도 연결(`ServiceCommitAttempt`)로 부르면 읽은 줄이 그 커밋의 조건이 된다 — 읽은 뒤 막아도 그 커밋이 들어가지 않는다.
         */
        [[nodiscard]] static AccountContact readContact( IServiceStoreConnection& connection, const IAccountBlockList* pBlockList, AccountID fromID, AccountID toID )
        {
            if ( pBlockList == nullptr )
                return AccountContact{ fromID, toID, AccountBlockState::NotBlocked, AccountBlockState::NotBlocked };
            return pBlockList->readStoredContact( connection, fromID, toID );
        }

        /**
         * @brief 이 서버에 접속한 @p receiverID 가 @p senderID 의 것을 받지 않기로 했는지 메모리에서 답합니다. 서비스 스레드에서 부르며 저장소를 읽지 않는다(채널 말 한 번에 멤버 수만큼 불린다).
         * @details 보낸 계정이 없거나(시스템 알림) 자기 것이면 NotBlocked 다. @p receiverID 의 관계를 이 서버가 아직 읽지 않았으면 Unknown 이다.
         */
        [[nodiscard]] static AccountBlockState getReceiveState( const IAccountBlockList* pBlockList, AccountID receiverID, AccountID senderID )
        {
            const bool bNoSender = senderID == kInvalidAccountID || senderID == receiverID;
            if ( pBlockList == nullptr || bNoSender )
                return AccountBlockState::NotBlocked;
            return pBlockList->getLocalBlockState( receiverID, senderID );
        }

    private:
        /** @brief @p ownerID 가 @p otherID 를 막았는지 메모리에서 답합니다. @p ownerID 의 관계를 이 서버가 아직 읽지 않았으면 Unknown 입니다. */
        virtual AccountBlockState getLocalBlockState( AccountID ownerID, AccountID otherID ) const = 0;
        /** @brief 두 방향의 차단을 저장소에서 읽습니다. 읽지 못한 방향은 Unknown 으로 넣는다(막음을 없는 것으로 읽지 않는다). */
        virtual AccountContact readStoredContact( IServiceStoreConnection& connection, AccountID fromID, AccountID toID ) const = 0;
    };
} // namespace sw
