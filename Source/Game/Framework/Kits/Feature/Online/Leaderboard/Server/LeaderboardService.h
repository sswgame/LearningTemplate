/**
 * @file LeaderboardService.h
 * @brief 순위표의 스트림 바인딩입니다. 프로토콜 표(`OnlineProtocolService`, 영역 `kLeaderboard`)로 섭니다.
 * @details 요청은 호출 번호를 요청 태그로 삼아 로직에 맡기고, 완료는 응답으로 보내며, 업적 달성은 그 계정에 알린다.
 *          - 점수 제출은 보드 정의의 `_bClientSubmit` 이 켜진 보드만 받는다. 아니면 로직에 넘기지 않고 NotAllowed 로 끝낸다. 점수는 서버가 낸다는 것이 사용자가 정한 정책이다.
 *            표시 이름은 이 프로세스의 계정 디렉터리(`IAccountDirectory`)에서 가져온다.
 *          - 업적 달성 알림은 받는 계정이 이 프로세스에 접속해 있지 않으면 접속 상태 관리자(`AccountPresence::sendRemotePush`)로 보낸다.
 *          - 호스트에 등록하는 일은 호출하는 쪽이 한다(`host.registerServerService( &server )`, 호스트 `initialize` 전에).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Server/LeaderboardLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProtocolService.h"

namespace sw
{
    class AccountPresence;
    class IAccountDirectory;
    class MetricRegistry;
    struct OnlineCallContext;
    class OnlineServiceHost;

    /**
     * @class LeaderboardService
     * @brief 순위표 바인딩입니다. 호스트 `tick` 스레드에서 씁니다.
     */
    class SW_KIT_SERVER_API LeaderboardService final : public OnlineProtocolService<LeaderboardService, LeaderboardProtocol>
    {
    public:
        LeaderboardService();

        /** @brief 넘긴 객체는 빌려 씁니다. @p pDirectory 는 점수 제출의 표시 이름에 쓰며 없으면 빈 이름이고, @p pPresence 는 서버가 여러 대일 때만 넘깁니다. */
        void initialize( LeaderboardLogic* pService, const IAccountDirectory* pDirectory, AccountPresence* pPresence, MetricRegistry& metricRegistry );
        void shutdown();

        // 프로토콜 표의 메서드 - 결과는 호출 번호로 `takeCompletions` 에서 받는다.
        void handleCall( OnlineServerCall<LeaderboardMethod::GetTop> call, const OnlineCallContext& context, const LeaderboardTopRequest& request );
        void handleCall( OnlineServerCall<LeaderboardMethod::GetAround> call, const OnlineCallContext& context, const LeaderboardAroundRequest& request );
        void handleCall( OnlineServerCall<LeaderboardMethod::GetStats> call, const OnlineCallContext& context, const LeaderboardListPageRequest& request );
        void handleCall( OnlineServerCall<LeaderboardMethod::SubmitScore> call, const OnlineCallContext& context, const LeaderboardSubmitRequest& request );
        void handleCall( OnlineServerCall<LeaderboardMethod::GetAchievements> call, const OnlineCallContext& context, const LeaderboardListPageRequest& request );
        void handleCall( OnlineServerCall<LeaderboardMethod::GetSeasonResult> call, const OnlineCallContext& context, const LeaderboardSeasonRequest& request );
        void handleCall( OnlineServerCall<LeaderboardMethod::GetScoresOf> call, const OnlineCallContext& context, const LeaderboardScoresRequest& request );
        void handleCall( OnlineServerCall<LeaderboardMethod::GetAchievementProgress> call, const OnlineCallContext& context, const OnlineNoBody& request );

        // IOnlineServerService
        void onServiceTick( OnlineServiceHost& host, UnixMilliseconds now ) override;
        void onAccountJoined( OnlineServiceHost& host, AccountID accountID ) override;
        void onAccountLeft( OnlineServiceHost& host, AccountID accountID ) override;

        // 완료를 호출의 메서드가 정한 응답 타입으로 옮긴다(`completeByMethod`)
        static void fillReply( LeaderboardSubmitReply& reply, LeaderboardCompletion& completion );
        static void fillReply( LeaderboardEntriesReply& reply, LeaderboardCompletion& completion );
        static void fillReply( LeaderboardStatsReply& reply, LeaderboardCompletion& completion );
        static void fillReply( LeaderboardAchievementsReply& reply, LeaderboardCompletion& completion );
        static void fillReply( LeaderboardProgressReply& reply, LeaderboardCompletion& completion );
        static void fillReply( LeaderboardSeasonReply& reply, LeaderboardCompletion& completion );

    private:
        vector<LeaderboardCompletion> _listCompletionScratch;
        vector<AchievementUnlock>     _listUnlockScratch;
        LeaderboardLogic*             _pService;
        const IAccountDirectory*      _pDirectory;
        AccountPresence*              _pPresence;
    };
} // namespace sw
