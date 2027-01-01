/**
 * @file SocialCounts.h
 * @brief 관계 바꾸기 규칙입니다. (나에서 상대로, 상대에서 나로) 상태와 양쪽 개수를 받아 새 상태, 개수 변화, 결과, 알림을 정합니다. 저장소는 모르며 테스트가 테이블로 확인합니다.
 * @details - 서로 신청하면 바로 친구가 된다. 뒤에 신청한 쪽이 자동으로 수락하는 셈이다.
 *          - 나를 막은 사람에게 신청하면 아무것도 쓰지 않고 Ok 를 반환한다. 막힌 사실을 알리지 않기 위해서이며 Steam 과 Nakama 도 같다. 내가 막은 사람에게 신청하면 YouBlocked 이다.
 *          - 막으면 두 줄(친구와 신청)을 지운다. 상대가 나를 이미 막았으면 그 줄은 둔다. 서로 막은 상태가 된다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialTypes.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 관계 바꾸기 종류입니다. */
    ENUM()
    enum class SocialLinkOperation : uint8
    {
        Request = 0,
        Accept,
        Decline,
        Remove,
        Block,
        Unblock,
    };

    /**
     * @brief 한 계정이 가질 수 있는 관계 수의 운영 상한입니다(서버 설정 `SocialKitConfig::_links` — 값이 없으면 기동 오류).
     * @details 네 값의 합은 목록 응답의 와이어 상한(`SocialLimit::kMaxLinkPage`) 이하여야 합니다(`isWithinWireLimits` — 넘으면 친구 키트가 서지 않는다).
     */
    REFLECT()
    struct SocialLinkSettings
    {
        REFLECT_BODY();
        /** @brief 친구 수 상한입니다. 접속 상태 응답의 와이어 상한을 넘지 못합니다. */
        PROPERTY( Required, Min = 1, Max = SocialLimit::kMaxFriend )
        int32 _maxFriend{ 0 };
        /** @brief 받은 신청 수 상한입니다. */
        PROPERTY( Required, Min = 1, Max = SocialLimit::kMaxLinkPage )
        int32 _maxIncoming{ 0 };
        /** @brief 보낸 신청 수 상한입니다. */
        PROPERTY( Required, Min = 1, Max = SocialLimit::kMaxLinkPage )
        int32 _maxOutgoing{ 0 };
        /** @brief 막은 계정 수 상한입니다. */
        PROPERTY( Required, Min = 1, Max = SocialLimit::kMaxLinkPage )
        int32 _maxBlocked{ 0 };

        /** @brief 한 계정의 관계 줄 전부가 목록 응답 하나(`SocialLimit::kMaxLinkPage`)에 담기는지입니다. 64 비트로 더해 넘침이 없다. */
        bool isWithinWireLimits() const
        {
            return int64{ _maxFriend } + int64{ _maxIncoming } + int64{ _maxOutgoing } + int64{ _maxBlocked } <= int64{ SocialLimit::kMaxLinkPage };
        }
    };

    struct SocialLinkDecision;

    /**
     * @brief 한 사람의 관계 개수입니다. 그대로 `social_count` 레코드이고(`SocialLogic::getCountTable`), 규칙의 개수 변화(`SocialLinkDecision`)도 이 형식입니다.
     * @details 변화는 음수일 수 있다. `Min = 0` 은 저장소에 쓰고 읽을 때만 본다(변화는 저장하지 않는다).
     */
    REFLECT()
    struct SW_KIT_SERVER_API SocialCounts
    {
        REFLECT_BODY();
        PROPERTY( Min = 0 )
        int32 _friendCount{ 0 };
        PROPERTY( Min = 0 )
        int32 _outgoingCount{ 0 };
        PROPERTY( Min = 0 )
        int32 _incomingCount{ 0 };
        PROPERTY( Min = 0 )
        int32 _blockedCount{ 0 };

        /// 이 빌드가 모르는 칸이다. 읽은 개수를 고쳐 쓸 때 새 빌드가 더한 칸을 그대로 싣는다(`ServiceRecordUtil`).
        ServiceRecordUnknownFields _unknownProperties{};

        bool isZero() const { return _friendCount == 0 && _incomingCount == 0 && _outgoingCount == 0 && _blockedCount == 0; }

        /** @brief 관계 바꾸기 규칙입니다(순수 함수). */
        static SocialLinkDecision decide( const SocialLinkSettings& policy, SocialLinkOperation operation, SocialLinkState selfState, SocialLinkState otherState,
                                          const SocialCounts& selfCounts, const SocialCounts& otherCounts );
        /** @brief 관계 줄의 상태를 차단 판정(`AccountContact`)의 한 방향 답으로 바꿉니다. */
        static constexpr AccountBlockState toBlockState( SocialLinkState state ) { return state == SocialLinkState::Blocked ? AccountBlockState::Blocked : AccountBlockState::NotBlocked; }
    };

    /** @brief 규칙의 결정입니다. `_newOtherState` 는 "상대에서 나로" 가는 줄의 새 상태이며 None 이면 줄을 지웁니다. */
    struct SocialLinkDecision
    {
        SocialCounts        _selfDelta{};
        SocialCounts        _otherDelta{};
        SocialLinkState     _newSelfState{ SocialLinkState::None };
        SocialLinkState     _newOtherState{ SocialLinkState::None };
        SocialServiceResult _result{ SocialResult::Ok };
        uint8               _bWrite{ SW_FALSE }; ///< true 이면 쓴다. 아무것도 쓰지 않는 Ok 는 나를 막은 사람에게 신청했거나 이미 막은 경우이다
        uint8               _bNotifyOtherRequested{ SW_FALSE };
        uint8               _bNotifyBothAdded{ SW_FALSE };
        uint8               _bNotifyOtherRemoved{ SW_FALSE };
    };
} // namespace sw
