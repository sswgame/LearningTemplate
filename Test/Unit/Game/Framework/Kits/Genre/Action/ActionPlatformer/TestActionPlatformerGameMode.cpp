// ActionPlatformerGameModeTest — 액션 플랫포머 디렉터의 명령(`submitPlayerInput` · `killPlayer`)은 스테이지가 진행 중일 때만 받는다(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/Component/ActionPlatformerGameModeComponent.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestActionPlatformerGameMode )

using namespace sw;

namespace
{
    /** @struct ActionPlatformerGameModeComponentTestAccess @brief `ActionPlatformerGameModeComponent` 의 비공개 값을 테스트에 엽니다. */
    struct ActionPlatformerGameModeComponentTestAccess
    {
        static constexpr const utf8* kRunField = "_run";
        static constexpr const utf8* kBodyField = "_body";

        static optional<int32> findHitCount( const ActionPlatformerGameModeComponent& self )
        {
            return test::ReflectedFieldRead::readReference<optional<ActionStageRun>>( self, kRunField ).transform( []( const ActionStageRun& run )
            { return run.computeResult()._hitCount; } );
        }
        static ActionMoveMode getMoveMode( const ActionPlatformerGameModeComponent& self ) { return test::ReflectedFieldRead::readReference<ActionPlatformerMotor>( self, kBodyField ).getMode(); }
    };
} // namespace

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
    command._presses    = ActionPlatformerPress::Attack;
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
    SW_EXPECT_FALSE( ActionPlatformerGameModeComponentTestAccess::findHitCount( *pGameMode ).has_value() );
    SW_EXPECT_FALSE( pGameMode->findEnemiesAlive().has_value() );
    SW_EXPECT_TRUE( pGameMode->findCombat() == nullptr );
    SW_EXPECT_TRUE( pGameMode->getEnemies().empty() );
    SW_EXPECT_TRUE( ActionPlatformerGameModeComponentTestAccess::getMoveMode( *pGameMode ) == ActionMoveMode::Normal );
}

/** @brief [ActionPlatformerGameModeTest] 걸음이 쓰기 전에 다음 프레임의 명령이 덮어도 대시 누름은 남고 한 번만 꺼내지며, 누름 비우기는 이동 · 든 상태를 두고 누름만 버린다 */
SW_TEST_CASE( ActionPlatformerGameModeTest, DashPressSurvivesTheNextFrameAndClearsWithTheOtherPresses )
{
    ActionPlatformerPlayerCommand queued;
    queued._presses = ActionPlatformerPress::Dash;
    ActionPlatformerPlayerCommand command;
    command._move      = float2{ 0.0f, 1.0f };
    command._bJumpHeld = SW_TRUE;
    command.mergeQueuedPresses( queued );
    SW_EXPECT_TRUE( command.takePress( ActionPlatformerPress::Dash ) );
    SW_EXPECT_FALSE( command.takePress( ActionPlatformerPress::Dash ) );
    command._presses = ActionPlatformerPress::Parry;
    command.clearPresses();
    SW_EXPECT_FALSE( command.takePress( ActionPlatformerPress::Parry ) );
    SW_EXPECT_TRUE( command._bJumpHeld == SW_TRUE );
    SW_EXPECT_EQUAL( 1.0f, command._move._y );
}

/** @brief [ActionPlatformerGameModeTest] 갈림길 판의 설정은 안쪽 구조체에 있어도 컴포넌트의 저작 칸이다 — 씬이 `<ActionPlatformerGameModeComponent _rogueID="…">` 로 적는다 */
SW_TEST_CASE( ActionPlatformerGameModeTest, RogueSetupIsWrittenOnTheComponent )
{
    for ( const utf8* pName : { "_rogueID", "_upgradeDataPath", "_rogueSeed" } )
    {
        const PropertyInfo* pProperty = ActionPlatformerGameModeComponent::StaticType()->findProperty( hashed_string( pName ) );
        SW_EXPECT_TRUE_MSG( pProperty != nullptr && pProperty->_metadata->isAuthored(), pName );
    }
    SW_EXPECT_TRUE( ActionPlatformerGameModeComponent::StaticType()->findProperty( hashed_string( "_rogueSetup" ) ) == nullptr );
}

SW_TEST_FILE_END()
