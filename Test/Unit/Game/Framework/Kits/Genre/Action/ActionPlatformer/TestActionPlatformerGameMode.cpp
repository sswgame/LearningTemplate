// ActionPlatformerGameModeTest — 액션 플랫포머 디렉터의 명령(`submitPlayerInput` · `killPlayer`)은 스테이지가 진행 중일 때만 받고, 로그라이트 판은 진행 파일 이름 없이 열지 않는다(nogpu, 시작 검사만 키트 시연 데이터).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCatalog.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/Component/ActionPlatformerGameModeComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/ProgressFileStartCheck.h"

SW_TEST_FILE_BEGIN( TestActionPlatformerGameMode )

using namespace sw;

/** @brief [ActionPlatformerGameModeTest] 스테이지가 열리기 전에는 입력 명령도 죽이기 명령도 거절한다 — 클라이언트 · 개발 명령이 먼저 와도 진행을 바꾸지 않는다 */
SW_TEST_CASE( ActionPlatformerGameModeTest, CommandsBeforeTheStageOpensAreRefused )
{
    GameObjectManager                  manager;
    ActionPlatformerGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<ActionPlatformerGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->isAcceptingInput() );
    ActionPlatformerPlayerCommand command;
    command._move       = float2{ 1.0f, 0.0f };
    command._bJumpHeld  = SW_TRUE;
    command._presses    = ActionPlatformerPress::kAttack;
    SW_EXPECT_FALSE( pGameMode->submitPlayerInput( command ) );
    SW_EXPECT_FALSE( pGameMode->killPlayer() );
    SW_EXPECT_EQUAL( 0, pGameMode->getRespawnCount() );
}

/** @brief [ActionPlatformerGameModeTest] 열리기 전에는 싸움 감시 값(맞은 수 · 남은 적)이 비어 있고 싸움 시뮬레이션도 없다 — 시나리오가 판이 열린 뒤의 값만 읽게 한다 */
SW_TEST_CASE( ActionPlatformerGameModeTest, CombatWatchesAreEmptyBeforeTheStageOpens )
{
    GameObjectManager                  manager;
    ActionPlatformerGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<ActionPlatformerGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->findHitCount().has_value() );
    SW_EXPECT_FALSE( pGameMode->findEnemiesAlive().has_value() );
    SW_EXPECT_TRUE( pGameMode->findCombat() == nullptr );
    SW_EXPECT_TRUE( pGameMode->getEnemies().empty() );
    SW_EXPECT_TRUE( pGameMode->getMoveMode() == ActionMoveMode::Normal );
}

/** @brief [ActionPlatformerGameModeTest] 걸음이 쓰기 전에 다음 프레임의 명령이 덮어도 대시 누름은 남고 한 번만 꺼내지며, 누름 비우기는 이동 · 든 상태를 두고 누름만 버린다 */
SW_TEST_CASE( ActionPlatformerGameModeTest, DashPressSurvivesTheNextFrameAndClearsWithTheOtherPresses )
{
    ActionPlatformerPlayerCommand queued;
    queued._presses = ActionPlatformerPress::kDash;
    ActionPlatformerPlayerCommand command;
    command._move      = float2{ 0.0f, 1.0f };
    command._bJumpHeld = SW_TRUE;
    command.mergeQueuedPresses( queued );
    SW_EXPECT_TRUE( command.takePress( ActionPlatformerPress::kDash ) );
    SW_EXPECT_FALSE( command.takePress( ActionPlatformerPress::kDash ) );
    command._presses = ActionPlatformerPress::kParry;
    command.clearPresses();
    SW_EXPECT_FALSE( command.takePress( ActionPlatformerPress::kParry ) );
    SW_EXPECT_TRUE( command._bJumpHeld == SW_TRUE );
    SW_EXPECT_EQUAL( 1.0f, command._move._y );
}

/** @brief [ActionPlatformerGameModeTest] 결함: 진행 파일 이름(`_progressFile`)을 빠뜨린 로그라이트 판이 오류 로그만 남기고 열려 영구 강화 · 금화를 저장 없이 돌렸다. 이름이 있으면 열리고 없으면 열지 않는다 */
SW_TEST_CASE( ActionPlatformerGameModeTest, RogueWithoutAProgressFileDoesNotOpen )
{
    test::ProgressFileStartCheck::runOnCatalog<ActionPlatformerGameModeComponent, ActionPlatformerCatalog>(
        "game/definitions/kit_demos/kit_demos.actionplatformer.xml",
        R"(<ActionPlatformerGameModeComponent _progressFile="action_rogue_test.progress" _stageID="rogue-1" _startPosition="1.5,1.6" _goalX="40" _fallY="-3" _pickupRadius="0.6"
            _comboID="slash" _moveDataPath="game/definitions/kit_demos/platformer_combat.moves.xml" _rogueID="descent"
            _upgradeDataPath="game/definitions/kit_demos/kit_demos.runupgrades.xml" _rogueSeed="1">
  <_listTerrainRow>
    <item>........................</item>
    <item>#......................#</item>
    <item>#......................#</item>
    <item>########################</item>
  </_listTerrainRow>
</ActionPlatformerGameModeComponent>)" );
}

SW_TEST_FILE_END()
