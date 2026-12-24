// SkirmishGameModeTest — 1 대 1 디렉터: 찾기(`findInScene`)는 씬에 하나를 지키고, 명령은 판이 열린 동안만 받으며, 유닛 카탈로그가 없으면 판을 열지 않는다(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Component/SkirmishGameModeComponent.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCommand.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestSkirmishGameMode )

using namespace sw;

/** @brief [SkirmishGameModeTest] 콘텐츠 규칙 auto_play 를 끄면 씬이 자동 플레이를 켜도 게임 모드는 꺼진 것으로 읽는다 */
SW_TEST_CASE( SkirmishGameModeTest, AutoPlayRuleOverridesTheScene )
{
    GameObjectManager                manager;
    SkirmishGameModeComponent* const pMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<SkirmishGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pMode );
    SW_EXPECT_TRUE( pMode->isAutoPlayOn( true ) ); // 플레이어가 켠 자동 모드(자동 사냥 · 자동 계획)는 씬 값이 꺼져 있어도 켜진다
    test::ReflectedFieldRead::write( *pMode, "_bAutoPlay", true );
    SW_EXPECT_TRUE( pMode->isAutoPlayOn() ); // 선언이 없으면 씬 값 그대로다

    ContentRulesComponent* const pRules = manager.createGameObject( hashed_string( "Rules" ) )->addComponent<ContentRulesComponent>();
    SW_REQUIRE_NOT_NULL( pRules );
    ContentRuleDef rule;
    rule._id           = hashed_string( "auto_play" );
    rule._defaultValue = 1;
    test::ReflectedFieldRead::edit<vector<ContentRuleDef>>( *pRules, "_listRule" ).push_back( rule );
    SW_EXPECT_TRUE( pMode->isAutoPlayOn() );
    SW_EXPECT_TRUE( pRules->setRule( hashed_string( "auto_play" ), 0 ) );
    SW_EXPECT_FALSE( pMode->isAutoPlayOn() );
    SW_EXPECT_FALSE( pMode->isAutoPlayOn( true ) ); // 규칙은 플레이어가 켠 자동 모드도 누른다
}

/** @brief [SkirmishGameModeTest] 디렉터가 하나면 그것이고, 둘이면 등록 순서로 첫 것을 고르지 않고 오류와 nullptr 이다 */
SW_TEST_CASE( SkirmishGameModeTest, SecondDirectorIsAnError )
{
    SW_EXPECT_LOG( "ComponentRegistry.DuplicateUnique" );
    GameObjectManager          manager;
    SkirmishGameModeComponent* pFirst = manager.createGameObject( hashed_string( "DirectorA" ) )->addComponent<SkirmishGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_EXPECT_TRUE( SkirmishGameModeComponent::findInScene( manager ) == pFirst );
    SW_REQUIRE_NOT_NULL( manager.createGameObject( hashed_string( "DirectorB" ) )->addComponent<SkirmishGameModeComponent>() );
    SW_EXPECT_NULL( SkirmishGameModeComponent::findInScene( manager ) );
}

/** @brief [SkirmishGameModeTest] 씬이 유닛 카탈로그를 적지 않았으면 오류를 남기고 판을 열지 않으며, 열리지 않은 판은 명령 · 속도 입력을 받지 않는다 */
SW_TEST_CASE( SkirmishGameModeTest, MatchWithoutUnitDataDoesNotOpenAndTakesNoCommand )
{
    SW_EXPECT_LOG( "GameMode.RequiredAssetMissing" );
    GameObjectManager          manager;
    SkirmishGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<SkirmishGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    manager.beginPlay();
    SW_EXPECT_FALSE( pGameMode->isStarted() );
    SW_EXPECT_EQUAL( uint64{ 0 }, pGameMode->getMatchID() );
    SW_EXPECT_EQUAL( 0, pGameMode->submitCommand( RTSCommand{} ) );
    SW_EXPECT_FALSE( pGameMode->submitTimeInput( GameSpeedCommand::TogglePause ) );
    manager.endPlay();
}

SW_TEST_FILE_END()
