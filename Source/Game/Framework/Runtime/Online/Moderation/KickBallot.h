/**
 * @file KickBallot.h
 * @brief 방(로비 · 게임 세션)에서 내보내는 규칙입니다. 사유, 투표 추방의 표, 과반 판정, 재입장 차단 목록을 둡니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 방에서 내보낸 사유입니다. 와이어 값이고 화면 문구는 클라이언트가 정합니다(사용자 글을 받지 않아 검열할 것이 없다). */
    ENUM()
    enum class KickReason : uint8
    {
        None = 0, ///< 내보내진 것이 아니다(스스로 떠났거나 방이 사라졌다)
        Abuse,
        Cheating,
        Idle,
        Other,
        Count
    };

    /** @brief 투표 추방의 한 표입니다. 한 사람은 표 하나를 가지며 다시 던지면 옮깁니다. */
    REFLECT()
    struct KickVote
    {
        REFLECT_BODY();
        PROPERTY()
        AccountID _voterID{ kInvalidAccountID };
        PROPERTY()
        AccountID _targetID{ kInvalidAccountID };
    };
} // namespace sw

namespace sw
{
    /** @brief 방 하나가 드는 투표 추방의 표와 재입장 차단 목록입니다. 최소 표 수와 차단 목록 크기는 방의 설정 데이터가 정합니다. */
    REFLECT()
    struct SW_GAME_API KickBallot
    {
        REFLECT_BODY();
        static constexpr int32 kMaxVoteCount = 32; ///< 한 방의 투표권자 상한(표는 한 사람에 하나)
        static constexpr int32 kMaxBanCount  = 64; ///< 설정이 줄 수 있는 차단 목록 상한(와이어 · 저장 칸의 크기)
        static constexpr int32 kMinVoteFloor = 2;  ///< 설정의 최소 표 수가 내려갈 수 없는 값. 한 사람이 혼자 내보내지 못한다

        /** @brief 진행 중인 표입니다. */
        PROPERTY( MaxCount = kMaxVoteCount )
        vector<KickVote> _listVote{};
        /** @brief 다시 들어올 수 없는 계정입니다. 서버만 아는 칸이라 클라이언트에게 보내기 전에 비운다. */
        PROPERTY( MaxCount = kMaxBanCount )
        vector<AccountID> _listBannedID{};

        /**
         * @brief @p voterID 의 표를 @p targetID 에게 둡니다. 표가 @p eligibleCount(대상을 뺀 투표권자 수)의 과반이고 @p minVoteCount 이상이면 true 입니다.
         * @details 누가 투표할 수 있고 누가 대상이 될 수 있는지는 호출하는 쪽이 본다.
         */
        [[nodiscard]] bool cast( AccountID voterID, AccountID targetID, int32 eligibleCount, int32 minVoteCount );
        /** @brief @p accountID 가 던진 표와 그를 겨눈 표를 지웁니다(방을 떠날 때). */
        void removeVote( AccountID accountID );
        /** @brief 차단 목록에 적습니다. 이미 있으면 그대로이고, @p maxCount 에 차면 가장 오래된 것부터 지웁니다. */
        void ban( AccountID accountID, int32 maxCount );
        bool isBanned( AccountID accountID ) const;
    };
} // namespace sw
