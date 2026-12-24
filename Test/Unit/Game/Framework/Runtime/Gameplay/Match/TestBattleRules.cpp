#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/KillStreak.h"
#include "Game/Framework/Runtime/Gameplay/Match/SquadSpawnMember.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

SW_TEST_FILE_BEGIN( BattleRulesTest )

SW_TEST_CASE( BattleRulesTest, StreakCountsUntilDeathAndBountyIsCapped )
{
    int32 streak = 0;
    SW_EXPECT_EQUAL( KillStreak::addKill( streak ), 1 );
    SW_EXPECT_EQUAL( KillStreak::addKill( streak ), 2 );
    SW_EXPECT_EQUAL( KillStreak::endStreak( streak ), 2 );
    SW_EXPECT_EQUAL( streak, 0 );
    SW_EXPECT_EQUAL( KillStreak::computeBounty( 2, 50, 5 ), 100 );
    SW_EXPECT_EQUAL( KillStreak::computeBounty( 9, 50, 5 ), 250 );
}

SW_TEST_CASE( BattleRulesTest, SpawnOnlyOnLivingUnengagedSquadMembers )
{
    vector<SquadSpawnMember> listSoldier;
    listSoldier.push_back( SquadSpawnMember{ float3{ 0.0f, 0.0f, 0.0f }, 0, 0, false } );  // 죽은 자신
    listSoldier.push_back( SquadSpawnMember{ float3{ 10.0f, 0.0f, 0.0f }, 0, 0, true } );  // 안전한 분대원
    listSoldier.push_back( SquadSpawnMember{ float3{ 40.0f, 0.0f, 0.0f }, 0, 0, true } );  // 교전 중
    listSoldier.push_back( SquadSpawnMember{ float3{ 42.0f, 0.0f, 0.0f }, 1, 0, true } );  // 적
    listSoldier.push_back( SquadSpawnMember{ float3{ 12.0f, 0.0f, 0.0f }, 0, 1, true } );  // 다른 분대
    listSoldier.push_back( SquadSpawnMember{ float3{ 14.0f, 0.0f, 0.0f }, 0, 0, false } ); // 죽은 분대원

    vector<int32> listCandidate;
    SquadSpawnMember::collectSpawnCandidates( listSoldier, 0, 8.0f, listCandidate );
    SW_EXPECT_EQUAL( static_cast<int32>( listCandidate.size() ), 1 );
    SW_EXPECT_EQUAL( listCandidate[0], 1 );
}

SW_TEST_FILE_END()
