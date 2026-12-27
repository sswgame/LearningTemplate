/**
 * @file MatchBackfillSink.h
 * @brief 전용 게임 서버가 경기 중 빈 슬롯(백필)을 권한 매처에 맡기는 입구(`IMatchBackfillSink`, Runtime)의 구현입니다(감사 O-6).
 * @details - 게임 서버가 아는 것은 경기 · 모드 · 팀마다 빈 슬롯 · 남은 사람의 평균 실력뿐이다. 채운 사람이 접속할 서버 id · 지역 · 주소 · 포트는 이 서버의 설명(`ServerDescriptor`,
 *            디렉터리 등록과 같은 값)에서 채운다 — 호출자가 다른 서버를 적어 사람을 엉뚱한 곳으로 보낼 수 없다.
 *          - 매칭 키트가 `gameServer` 로 조립되면 `IMatchBackfillSink` 로 건다. 다른 키트 · 게임 서버 조립이 형식 목록(`OnlineKitOptional` · `ServerKitOptional`)으로 받는다.
 *          PlayFab Matchmaking 의 `CreateServerBackfillTicket`(서버 정보는 게임 서버가 아는 자기 정보), Agones · GameLift FlexMatch 의 `StartMatchBackfill` 에 해당한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/IMatchBackfillSink.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingTypes.h"

namespace sw
{
    class MatchQueueLogic;
    class MatchServerRoster;
    struct ServerDescriptor;

    /**
     * @class MatchBackfillSink
     * @brief 이 게임 서버의 설명으로 백필 요청을 채워 대기열에 맡깁니다.
     */
    class SW_KIT_SERVER_API MatchBackfillSink final : public IMatchBackfillSink
    {
    public:
        MatchBackfillSink();

        /** @brief 대기열 · 명단(빌려 쓴다, 필수)과 디렉터리에 올리는 이 서버의 설명(빌려 쓴다 — `setPlayerCapacity` 가 정원을 바꾼다)을 받습니다. */
        void initialize( MatchQueueLogic* pQueue, MatchServerRoster* pAgent, ServerDescriptor& descriptor );

        [[nodiscard]] MatchmakingServiceResult       submitBackfill( const MatchBackfillSlots& slots, UnixMilliseconds now ) override;
        [[nodiscard]] MatchmakingServiceResult       submitPlayerLeft( AccountID leftAccountID, UnixMilliseconds now ) override;
        void                                         setPlayerCapacity( int32 seatCount ) override;
        bool                                         isMatchOwner( AccountID callerID, AccountID targetID ) const override;
        [[nodiscard]] optional<vector<LobbySetting>> findMatchSettings( AccountID accountID ) const override;

    private:
        ServerDescriptor*  _pDescriptor;
        MatchQueueLogic*   _pQueue;
        MatchServerRoster* _pAgent;
    };
} // namespace sw
