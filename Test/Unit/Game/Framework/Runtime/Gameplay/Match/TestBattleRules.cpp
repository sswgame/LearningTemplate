#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Match/BattleSoldierComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/KillStreak.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

using namespace sw;

SW_TEST_FILE_BEGIN( BattleRulesTest )

struct BattleRulesTestUtil
{
    static constexpr float32 kFrameSeconds = 1.0f / 60.0f;

    /** @brief @p x 에 선 병사입니다. 기절 규칙을 켜고 병과 하나(사거리 10 m · 피해 10)를 줍니다. */
    static BattleSoldierComponent* addSoldier( GameObjectManager& manager, float32 x, int32 team )
    {
        GameObject* const pObject = manager.createGameObject( hashed_string( "Soldier" ) );
        pObject->addComponent<SceneComponent>()->setLocalPosition( float3{ x, 0.0f, 0.0f } );
        BattleSoldierComponent* const pSoldier = pObject->addComponent<BattleSoldierComponent>();
        LoadoutPreset                 preset;
        preset._id     = hashed_string( "assault" );
        preset._range  = 10.0f;
        preset._damage = 10.0f;
        test::ReflectedFieldRead::edit<vector<LoadoutPreset>>( *pSoldier, "_listPreset" ).push_back( preset );
        test::ReflectedFieldRead::write<hashed_string>( *pSoldier, "_classID", preset._id );
        test::ReflectedFieldRead::write( *pSoldier, "_team", team );
        HealthRules rules;
        rules._bDownedEnabled                                                    = SW_TRUE;
        rules._reviveTime                                                        = Duration::fromMilliseconds( 500 );
        test::ReflectedFieldRead::edit<HealthRules>( *pSoldier, "_healthRules" ) = rules; // `write` 는 `==` 를 요구한다
        pSoldier->onBeginPlay();
        return pSoldier;
    }

    static void runFrames( GameObjectManager& manager, int32 frameCount )
    {
        for ( int32 frame = 0; frame < frameCount; ++frame )
        {
            manager.update( GameSeconds{ kFrameSeconds } );
        }
    }
};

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
    listSoldier.push_back( SquadSpawnMember{
        float3{ 0.0f, 0.0f, 0.0f },
        0, 0, false
    } ); // 죽은 자신
    listSoldier.push_back( SquadSpawnMember{
        float3{ 10.0f, 0.0f, 0.0f },
        0, 0, true
    } ); // 안전한 분대원
    listSoldier.push_back( SquadSpawnMember{
        float3{ 40.0f, 0.0f, 0.0f },
        0, 0, true
    } ); // 교전 중
    listSoldier.push_back( SquadSpawnMember{
        float3{ 42.0f, 0.0f, 0.0f },
        1, 0, true
    } ); // 적
    listSoldier.push_back( SquadSpawnMember{
        float3{ 12.0f, 0.0f, 0.0f },
        0, 1, true
    } ); // 다른 분대
    listSoldier.push_back( SquadSpawnMember{
        float3{ 14.0f, 0.0f, 0.0f },
        0, 0, false
    } ); // 죽은 분대원

    vector<int32> listCandidate;
    SquadSpawnMember::collectSpawnCandidates( listSoldier, 0, 8.0f, listCandidate );
    SW_EXPECT_EQUAL( static_cast<int32>( listCandidate.size() ), 1 );
    SW_EXPECT_EQUAL( listCandidate[0], 1 );
}

SW_TEST_CASE( BattleRulesTest, DownedSoldierIsRevivedOnlyByANearbyTeammate )
{
    GameObjectManager             manager;
    BattleSoldierComponent* const pDowned  = BattleRulesTestUtil::addSoldier( manager, 0.0f, 0 );
    BattleSoldierComponent* const pRescuer = BattleRulesTestUtil::addSoldier( manager, 10.0f, 0 );

    SW_REQUIRE_TRUE( pDowned->wound() );
    SW_REQUIRE_TRUE( pDowned->isDowned() );
    BattleRulesTestUtil::runFrames( manager, 60 );
    SW_EXPECT_TRUE( pDowned->isDowned() ); // 살려 줄 사람이 멀다

    pRescuer->getOwner().getComponent<SceneComponent>()->setLocalPosition( float3{ 1.0f, 0.0f, 0.0f } );
    BattleRulesTestUtil::runFrames( manager, 60 );
    SW_EXPECT_TRUE( pDowned->isAlive() );
    SW_EXPECT_EQUAL( 1, test::ReflectedFieldRead::read<int32>( *pDowned, "_revives" ) );
}

/** @brief [BattleRulesTest] 병사는 사거리 안의 가장 가까운 적만 쏘고, 그 적이 물러나면 다음으로 가까운 적을 쏜다 */
SW_TEST_CASE( BattleRulesTest, SoldierShootsOnlyTheNearestEnemyInRange )
{
    GameObjectManager manager;
    (void)BattleRulesTestUtil::addSoldier( manager, 0.0f, 0 );
    BattleSoldierComponent* const pFar  = BattleRulesTestUtil::addSoldier( manager, 8.0f, 1 );
    BattleSoldierComponent* const pNear = BattleRulesTestUtil::addSoldier( manager, 4.0f, 1 );
    BattleSoldierComponent* const pOut  = BattleRulesTestUtil::addSoldier( manager, 30.0f, 1 );
    const float32                 full  = pOut->getHealthReading()._maxHealth;

    BattleRulesTestUtil::runFrames( manager, 5 );
    SW_EXPECT_TRUE( pNear->getHealthReading()._health < full );
    SW_EXPECT_NEAR( full, pFar->getHealthReading()._health, 1.0e-3f );

    pNear->getOwner().getComponent<SceneComponent>()->setLocalPosition( float3{ -60.0f, 0.0f, 0.0f } );
    BattleRulesTestUtil::runFrames( manager, 60 );
    SW_EXPECT_TRUE( pFar->getHealthReading()._health < full );
    SW_EXPECT_NEAR( full, pOut->getHealthReading()._health, 1.0e-3f );
}

/** @brief [BattleRulesTest] 죽은 병사는 대기 시간(3 초)이 다 지난 뒤에만, 그때 분대원이 선 자리 곁에서 나온다 */
SW_TEST_CASE( BattleRulesTest, SquadSpawnUsesTheMatePlaceWhenTheDelayEnds )
{
    GameObjectManager             manager;
    BattleSoldierComponent* const pDead = BattleRulesTestUtil::addSoldier( manager, 0.0f, 0 );
    BattleSoldierComponent* const pMate = BattleRulesTestUtil::addSoldier( manager, 10.0f, 0 );
    SW_REQUIRE_TRUE( pDead->eliminate() );
    BattleRulesTestUtil::runFrames( manager, 120 );
    SW_EXPECT_FALSE( pDead->isAlive() );

    pMate->getOwner().getComponent<SceneComponent>()->setLocalPosition( float3{ 20.0f, 0.0f, 0.0f } );
    BattleRulesTestUtil::runFrames( manager, 120 );
    SW_EXPECT_TRUE( pDead->isAlive() );
    SW_EXPECT_EQUAL( 1, test::ReflectedFieldRead::read<int32>( *pDead, "_squadSpawns" ) );
    SW_EXPECT_NEAR( 21.0f, pDead->getOwner().getComponent<SceneComponent>()->getWorldPosition()._x, 1.0e-3f );
}

SW_TEST_FILE_END()
