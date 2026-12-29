/**
 * @file LeaderboardClient.h
 * @brief 순위표 키트의 클라이언트입니다. 요청은 `call<LeaderboardGetTopMethod>( request, onReply )` 이고, 이 클래스는 업적 달성 알림을 쌓아 둡니다.
 * @details - 요청 · 응답 규칙은 `OnlineProtocolClient` 에 있다. 응답 타입은 메서드마다 따로이다(`LeaderboardProtocol::Table`). 업무 결과는 `_reply._result`(도메인 값만)에, 전송 오류와 공통 범주는 `_errorCode` 에 있다.
 *          - 점수 제출은 서버가 `_bClientSubmit` 이 켜진 보드만 받으며 아니면 NotAllowed 이다. 보통 점수는 서버 게임 로직이 낸다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardProtocol.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

namespace sw
{
    /**
     * @class LeaderboardClient
     * @brief 연결 하나의 순위표 클라이언트입니다.
     */
    class SW_KIT_API LeaderboardClient final : public OnlineProtocolClient<LeaderboardClient, LeaderboardProtocol>
    {
    public:
        LeaderboardClient();

        /** @brief 쌓인 업적 달성 알림을 꺼내는 창구입니다. 표는 클라이언트마다 한 곳만 받을 수 있습니다. */
        NotificationPoller<UnlockedAchievement> makeUnlockPoller() { return NotificationPoller<UnlockedAchievement>{ _unlockBuffer }; }

        // OnlineProtocolClient 의 훅
        void onPush( NetMessageKey<LeaderboardAchievementPush>, const UnlockedAchievement& body ) { _unlockBuffer.push( body ); }
        // OnlineClientService
        void onClientAccountChanged( OnlineServiceClient& /*client*/ ) override { _unlockBuffer.clear(); }

    private:
        NotificationBuffer<UnlockedAchievement> _unlockBuffer; ///< 서버 푸시라 게임이 꺼내지 않으면 최근 것만 남긴다
    };
} // namespace sw
