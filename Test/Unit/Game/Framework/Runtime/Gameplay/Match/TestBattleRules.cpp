#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Match/BattleSoldierComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/KillStreak.h"
#include "Game/Framework/Runtime/Gameplay/Match/SquadSpawnMember.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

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

SW_TEST_CASE( BattleRulesTest, DownedSoldierIsRevivedOnlyByANearbyTeammate )
{
    GameObjectManager manager;
    const auto        addSoldier = [&manager]( float32 x )
    {
        GameObject* const pObject = manager.createGameObject( hashed_string( "Soldier" ) );
        pObject->addComponent<SceneComponent>()->setLocalPosition( float3{ x, 0.0f, 0.0f } );
        BattleSoldierComponent* const pSoldier = pObject->addComponent<BattleSoldierComponent>();
        LoadoutPreset                 preset;
        preset._id = hashed_string( "assault" );
        test::ReflectedFieldRead::edit<vector<LoadoutPreset>>( *pSoldier, "_listPreset" ).push_back( preset );
        test::ReflectedFieldRead::write<hashed_string>( *pSoldier, "_classID", preset._id );
        HealthRules rules;
        rules._bDownedEnabled = SW_TRUE;
        rules._reviveTime     = Duration::fromMilliseconds( 500 );
        test::ReflectedFieldRead::edit<HealthRules>( *pSoldier, "_healthRules" ) = rules; // `write` 는 `==` 를 요구한다
        pSoldier->onBeginPlay();
        return pSoldier;
    };
    BattleSoldierComponent* const pDowned  = addSoldier( 0.0f );
    BattleSoldierComponent* const pRescuer = addSoldier( 10.0f );

    SW_REQUIRE_TRUE( pDowned->wound() );
    SW_REQUIRE_TRUE( pDowned->isDowned() );
    for ( int32 step = 0; step < 60; ++step )
    {
        manager.update( GameSeconds{ 1.0f / 60.0f } );
    }
    SW_EXPECT_TRUE( pDowned->isDowned() ); // 살려 줄 사람이 멀다

    pRescuer->getOwner().getComponent<SceneComponent>()->setLocalPosition( float3{ 1.0f, 0.0f, 0.0f } );
    for ( int32 step = 0; step < 60; ++step )
    {
        manager.update( GameSeconds{ 1.0f / 60.0f } );
    }
    SW_EXPECT_TRUE( pDowned->isAlive() );
    SW_EXPECT_EQUAL( 1, test::ReflectedFieldRead::read<int32>( *pDowned, "_revives" ) );
}

SW_TEST_FILE_END()
