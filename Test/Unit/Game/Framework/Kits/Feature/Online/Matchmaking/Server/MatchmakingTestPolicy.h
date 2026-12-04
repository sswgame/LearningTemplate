/**
 * @file MatchmakingTestPolicy.h
 * @brief 매칭 키트 테스트가 쓰는 운영 값입니다(Tests 폴더 — 배포에 없다). 서버 설정 `Config/Server/Online/Playground.online.json` 의 값과 같게 둔다.
 */
#pragma once
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchQueueLogic.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchServerAgent.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/PartyLobbyLogic.h"

namespace sw::test
{
    struct MatchmakingTestPolicy
    {
        static constexpr int32 kMaxPartySize = 4; ///< 서버 설정 `_maxPartySize` 와 같은 값

        static PartyLobbyPolicy makePartyLobby()
        {
            PartyLobbyPolicy policy;
            policy._partyTTLMs  = Duration::fromMilliseconds( 1800000 );
            policy._lobbyTTLMs  = Duration::fromMilliseconds( 7200000 );
            policy._inviteTTLMs = Duration::fromMilliseconds( 300000 );
            return policy;
        }

        static MatchQueuePolicy makeQueue()
        {
            MatchQueuePolicy policy;
            policy._leaseTTLMs       = Duration::fromMilliseconds( 10000 );
            policy._leaseRenewMs     = Duration::fromMilliseconds( 3000 );
            policy._noServerGiveUpMs = Duration::fromMilliseconds( 30000 );
            policy._resultGraceMs    = Duration::fromMilliseconds( 10000 );
            policy._ratingWaitMs     = Duration::fromMilliseconds( 3000 );
            return policy;
        }

        static MatchServerAgentPolicy makeAgent()
        {
            MatchServerAgentPolicy policy;
            policy._expectTTLMs     = Duration::fromMilliseconds( 120000 );
            policy._recordRefreshMs = Duration::fromMilliseconds( 1000 );
            policy._maxRecordCount  = 256;
            return policy;
        }
    };
} // namespace sw::test
