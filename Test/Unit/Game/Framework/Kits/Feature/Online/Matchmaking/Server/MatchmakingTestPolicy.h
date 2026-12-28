/**
 * @file MatchmakingTestPolicy.h
 * @brief 매칭 키트 테스트가 쓰는 운영 값입니다(Tests 폴더 — 배포에 없다). 서버 설정 `Config/Server/Online/Hub.online.json` 의 값과 같게 둔다.
 */
#pragma once
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchQueueLogic.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchServerRoster.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/PartyLobbyLogic.h"

namespace sw::test
{
    struct MatchmakingTestPolicy
    {
        static constexpr int32 kMaxPartySize = 4; ///< 서버 설정 `_maxPartySize` 와 같은 값

        static PartyLobbySettings makePartyLobby()
        {
            PartyLobbySettings policy;
            policy._partyTTL  = Duration::fromMilliseconds( 1800000 );
            policy._lobbyTTL  = Duration::fromMilliseconds( 7200000 );
            policy._inviteTTL = Duration::fromMilliseconds( 300000 );
            policy._minKickVote = 2;
            policy._maxLobbyBan = 64;
            policy._inviteSentBurst      = 10;
            policy._inviteSentRefill     = Duration::fromMilliseconds( 6000 );
            policy._inviteReceivedBurst  = 5;
            policy._inviteReceivedRefill = Duration::fromMilliseconds( 12000 );
            return policy;
        }

        static MatchQueueSettings makeQueue()
        {
            MatchQueueSettings policy;
            policy._leaseTTL       = Duration::fromMilliseconds( 10000 );
            policy._leaseRenew     = Duration::fromMilliseconds( 3000 );
            policy._noServerGiveUp = Duration::fromMilliseconds( 30000 );
            policy._resultGrace    = Duration::fromMilliseconds( 10000 );
            policy._ratingWait     = Duration::fromMilliseconds( 3000 );
            policy._registryRefreshPeriod = Duration::fromMilliseconds( 2000 );
            return policy;
        }

        static MatchServerRosterSettings makeAgent()
        {
            MatchServerRosterSettings policy;
            policy._expectTTL      = Duration::fromMilliseconds( 120000 );
            policy._recordRefresh  = Duration::fromMilliseconds( 1000 );
            policy._maxRecordCount = 256;
            return policy;
        }
    };
} // namespace sw::test
