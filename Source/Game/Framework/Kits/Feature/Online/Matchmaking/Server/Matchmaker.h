/**
 * @file Matchmaker.h
 * @brief 모드 하나의 대기열과 경기 만들기를 담당합니다. 결과가 결정적이며 전송과 저장은 모릅니다. 권한 서버의 서비스 스레드 하나에서 씁니다.
 * @details - 앵커: 가장 오래 기다린 티켓부터 처리한다. 실력 허용 범위는 기본값에 초당 넓힘을 기다린 초만큼 곱해 더한 값이며 상한이 있다.
 *            후보는 평균 실력 차가 두 티켓의 허용 범위 중 큰 쪽 안에 속하는 티켓이다.
 *          - 지역: 같은 지역끼리 묶는다. 앵커나 후보가 `_regionRelax` 를 넘게 기다렸으면 지역을 따지지 않는다. 경기의 지역은 앵커의 지역이다.
 *          - 채우기: 후보를 앵커에 가까운 실력 순(같으면 오래 기다린 순)으로 넣어 슬롯(팀 수 × 팀 인원)을 정확히 채운다.
 *            파티는 쪼개지 않는다. 큰 티켓부터 슬롯이 남은 팀 중 실력 합이 가장 낮은 팀에 넣는 그리디 방식이며, 나눌 수 없으면 이번 처리에서는 그 앵커를 건너뛴다.
 *          - 시한: `_maxWait` 를 넘긴 티켓은 빼서 돌려준다.
 *          - 다시 보기: 경기를 만들지 못한 앵커는 결과가 달라질 수 있는 시각(`Matchmaker::QueuedTicket::_nextAttempt` — 거절한 후보의 실력 · 지역이 풀리는 가장 이른 시각)까지 건너뛴다.
 *            그 시각은 티켓을 넣은 시각과 규칙에서 바로 나오므로 틱마다 앵커 전부를 다시 훑던 것과 같은 경기를 만든다. 티켓이 들어오면 닿는 앵커의 시각만 당긴다.
 *          - 백필: 새 경기를 만들기 전에 경기 중 빈 슬롯(`MatchBackfillRequest`)를 오래된 요청부터 채운다. 티켓은 오래 기다린 순으로 보고,
 *            파티를 쪼개지 않고 한 팀의 빈 슬롯에 다 들어가야 하며, 평균 실력 차가 티켓의 허용 범위 안이고 지역이 같거나 완화돼야 한다.
 *
 *          PlayFab Matchmaking 의 규칙 세 가지(실력 확장, 지역 완화, 팀 균형)를 데이터 구조체 하나(`MatchModeDef`)로 표현한 것이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingTypes.h"

namespace sw
{
    /**
     * @class Matchmaker
     * @brief 모드 하나의 대기열입니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_SERVER_API Matchmaker
    {
    public:
        /** @brief 대기열에 든 티켓 하나와 매처가 티켓마다 한 번만 재는 값입니다(`Matchmaker` 가 든다). */
        struct QueuedTicket
        {
            MatchTicket      _ticket{};
            UnixMilliseconds _nextAttempt{ UnixMilliseconds::min() }; ///< 앵커로 다시 볼 시각이다. 이 전에는 후보가 늘지 않아 결과가 같다
            int32            _averageRating{ 0 };                     ///< 넣을 때 잰 평균 실력이다
            uint8            _bNew{ SW_TRUE };                        ///< 넣은 뒤 아직 `process` 를 지나지 않았다. 다른 앵커의 시각을 당겨야 한다
            uint8            _bRetryOnRemoval{ SW_FALSE };            ///< 인원이 넘치거나 팀을 나누지 못해 졌다. 티켓이 빠지면 고르는 후보가 바뀌어 될 수 있다
        };

        REFLECT_BODY( DevReflect );

        Matchmaker();

        /**
         * @brief 규칙으로 빈 대기열을 만듭니다.
         * @return 규칙이 선언된 범위 밖이면 오류를 남기고 false 입니다. 대기열은 그대로입니다.
         */
        [[nodiscard]] bool initialize( const MatchModeDef& definition );

        /**
         * @brief 경기를 만듭니다. 만든 경기는 @p outListMatch 뒤에, 시한을 넘긴 티켓은 @p outListTimedOut 뒤에 덧붙입니다.
         * @details 경기 id 는 비워 둡니다(0). 대기열마다 세면 다른 모드 · 재시작 앞뒤의 id 가 겹쳐 명단 기록을 덮으므로, 서버에 하나인 발급기(`MatchQueueLogic`)가 매긴다.
         */
        void process( UnixMilliseconds now, vector<MatchFormed>& outListMatch, vector<MatchTicket>& outListTimedOut );

        /** @brief 빈 슬롯을 채워 @p outListBackfilled 뒤에 덧붙입니다. 다 찼거나 시한이 지난 요청은 지웁니다. `process` 보다 먼저 부릅니다. */
        void processBackfills( UnixMilliseconds now, vector<MatchBackfilled>& outListBackfilled );
        /** @brief 빈 슬롯 요청을 넣습니다. 같은 경기 id 가 있으면 바꿉니다. 모드가 다르거나 팀 수가 다르거나 빈 슬롯이 음수면 Invalid 입니다. */
        MatchmakingServiceResult addBackfill( const MatchBackfillRequest& request );
        /** @brief @p request 가 모드 @p mode 의 모양(모드 id, 팀 수, 팀마다 0 ~ 팀 인원의 빈 슬롯, 경기 id)에 맞으면 true 입니다. 권한 서버의 `addBackfill` 과 버스로 보내기 전의 확인이 같은 규칙을 쓴다. */
        [[nodiscard]] static bool isBackfillShapeValid( const MatchModeDef& mode, const MatchBackfillRequest& request );

        /** @brief 티켓을 넣습니다. 인원이 0이거나 팀 인원을 넘으면 PartyTooLarge, 같은 id 가 있으면 AlreadyQueued 를 반환합니다. */
        MatchmakingServiceResult addTicket( const MatchTicket& ticket );
        [[nodiscard]] bool       removeTicket( uint64 ticketID );
        /** @brief 티켓을 모두 뺍니다. 규칙은 그대로입니다. 권한을 잃은 대기열이 씁니다. */
        void clearTickets();

        int32               getTicketCount() const { return static_cast<int32>( _listTicket.size() ); }
        const MatchModeDef& getDefinition() const { return _definition; }

    private:
        /** @brief 앵커 하나로 경기를 짭니다. 짜지 못하면 그 앵커의 다시 볼 시각을 적고 false 입니다. 쓴 티켓은 `_listUsed` 에 표시한다. */
        [[nodiscard]] bool tryFormMatch( int32 anchorIndex, UnixMilliseconds now, MatchFormed& outMatch );
        [[nodiscard]] bool partitionIntoTeams( const vector<int32>& listTicketIndex, MatchFormed& outMatch ) const;
        /** @brief 티켓의 실력 허용 범위가 @p distance 에 닿는 시각입니다. 처음부터 닿으면 `min`, 끝내 닿지 않으면 `max` 입니다. */
        UnixMilliseconds computeWindowTime( const MatchTicket& ticket, int64 distance ) const;
        /** @brief 두 티켓을 한 경기에 넣을 수 있게 되는 시각입니다(실력 거리와 지역 완화). 두 티켓을 바꿔도 같습니다. */
        UnixMilliseconds computePairTime( const MatchTicket& left, const MatchTicket& right, int64 distance ) const;
        /** @brief 새 티켓이 후보로 닿는 앵커들의 다시 볼 시각을 당깁니다. */
        void applyNewTickets();
        /** @brief 티켓이 바뀌었으면 실력 색인을 다시 만듭니다. */
        void refreshRatingOrder();
        /** @brief 표시한 티켓을 빼고 순서 · id 집합 · 다시 볼 시각을 맞춥니다. 표시가 없으면 아무것도 하지 않습니다. */
        void removeMarkedTickets( const vector<uint8>& listMarked );
        /** @brief 티켓이 빠진 뒤입니다. 빠지면 결과가 달라질 수 있는 앵커를 다시 보게 합니다. */
        void onTicketsRemoved();
        FUNCTION( TestCallable )
        bool hasTicket( uint64 ticketID ) const;
        /** @brief 티켓의 현재 실력 허용 범위입니다. 테스트와 클라이언트의 "넓히는 중" 표시에 씁니다. */
        FUNCTION( TestCallable )
        int32 computeRatingWindow( const MatchTicket& ticket, UnixMilliseconds now ) const;

    private:
        vector<QueuedTicket>  _listTicket;      ///< 늘 오래 기다린 순(넣은 시각, 같으면 티켓 id)이다. `addTicket` 이 제자리에 넣고 빼기는 순서를 지킨다
        vector<int32>         _listRatingOrder; ///< (실력, 티켓 번호) 오름차순의 티켓 번호다. `_bRatingOrderDirty` 면 낡았다
        vector<uint8>         _listUsed;        ///< `process` 가 경기에 쓴 티켓 표시다. 용량을 이어 쓴다
        unordered_set<uint64> _uniqueTicketID;  ///< `_listTicket` 의 id 다. 같은 id 를 다시 넣는지 목록을 훑지 않고 본다
        PROPERTY( NoSave )
        vector<MatchBackfillRequest> _listBackfill; ///< 들어온 순서(오래된 것 먼저)이다
        PROPERTY( NoSave )
        SW_DEV_MEMBER( DevCounter )
        _anchorAttemptCount; ///< 앵커로 경기를 짜 본 수다. 테스트가 헛돌지 않는지 본다
        MatchModeDef     _definition;
        UnixMilliseconds _nextAttempt;       ///< 앵커들의 다시 볼 시각 가운데 가장 이른 것이다
        uint8            _bRatingOrderDirty; ///< 티켓이 들어오거나 빠져 실력 색인을 다시 만들어야 한다
    };
} // namespace sw
