// CreatureTownGameModeTest — 생물 마을 디렉터의 명령(`submitTalk`)은 판이 열린 동안만 받고, 카탈로그가 없으면 판을 열지 않는다(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Simulation/CreatureLife/Component/CreatureTownGameModeComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCreatureTownGameMode )

using namespace sw;

/** @brief [CreatureTownGameModeTest] 판이 열리기 전의 대화 명령은 거절한다 — 클라이언트가 먼저 돌아도 판을 바꾸지 않는다 */
SW_TEST_CASE( CreatureTownGameModeTest, TalkBeforeTheTownOpensIsRefused )
{
    GameObjectManager              manager;
    CreatureTownGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<CreatureTownGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->submitTalk( "sprout" ) );
    SW_EXPECT_EQUAL( 0u, pGameMode->getViewRevision() ); // 뷰는 맞출 마을이 없다
}

/** @brief [CreatureTownGameModeTest] 판이 열리기 전의 선물 · 배달 · 능력 · 집 짓기 명령은 모두 거절한다 — 플레이어 가방도 마을도 없다 */
SW_TEST_CASE( CreatureTownGameModeTest, CommandsBeforeTheTownOpensAreRefused )
{
    GameObjectManager              manager;
    CreatureTownGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<CreatureTownGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->submitGift( "sprout", "herb_wild" ) );
    SW_EXPECT_FALSE( pGameMode->submitDeliver( "herb_wild" ) );
    SW_EXPECT_FALSE( pGameMode->submitUseAbility( "sprout", "forage", 3, 0 ) );
    SW_EXPECT_FALSE( pGameMode->submitBuildHouse( 4, 3, 2 ) );
    SW_EXPECT_FALSE( pGameMode->findHouseCount().has_value() );
    SW_EXPECT_EQUAL( 0u, pGameMode->getViewRevision() );
}

/** @brief [CreatureTownGameModeTest] 씬이 카탈로그 셋(생물 · 부탁 · 호감도)을 적지 않았으면 오류를 남기고 판을 열지 않는다 — C++ 기본값으로 열지 않는다 */
SW_TEST_CASE( CreatureTownGameModeTest, TownWithoutCatalogsDoesNotOpen )
{
    SW_EXPECT_LOG( "GameMode.RequiredAssetMissing" );
    SW_EXPECT_LOG( "GameMode.BoundCatalogMissing" ); // 가방 카탈로그(items)도 묶이지 않은 판이다
    GameObjectManager              manager;
    CreatureTownGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<CreatureTownGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    manager.beginPlay();
    SW_EXPECT_FALSE( pGameMode->isStarted() );
    SW_EXPECT_FALSE( pGameMode->submitTalk( "sprout" ) );
    SW_EXPECT_EQUAL( 0u, pGameMode->getViewRevision() );
    manager.endPlay();
}

SW_TEST_FILE_END()
