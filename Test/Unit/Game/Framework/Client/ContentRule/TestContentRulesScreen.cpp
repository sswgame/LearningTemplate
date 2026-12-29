// ContentRulesScreenTest — 규칙 화면의 줄은 선언마다 하나이고, 권한 있는 월드에서는 누를 수 있다(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Client/ContentRule/ContentRulesScreenComponent.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestContentRulesScreen )

using namespace sw;

namespace
{
    /** @struct ContentRulesScreenComponentTestAccess @brief `ContentRulesScreenComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ContentRulesScreenComponentTestAccess
    {
        static constexpr const utf8* kPopulateRows = "populateRows";

        static void populateRows( ContentRulesScreenComponent& self, vector<PanelRow>& outListRow ) { test::ReflectedMethod<void( vector<PanelRow>& )>::call( self, kPopulateRows, outListRow ); }
    };
} // namespace

/** @brief [ContentRulesScreenTest] 규칙 줄은 머리 줄(빈 `_command`)이 아니라 누를 수 있는 줄이고, 누르면 줄에 실린 함수 이름(`cycleRule`)으로 값이 넘어간다 */
SW_TEST_CASE( ContentRulesScreenTest, RuleRowsArePressableWithAuthority )
{
    GameObjectManager      manager;
    GameObject* const      pObject = manager.createGameObject( hashed_string( "Rules" ) );
    ContentRulesComponent* pRules  = pObject->addComponent<ContentRulesComponent>();
    SW_REQUIRE_NOT_NULL( pRules );
    ContentRulesScreenComponent* const pScreen = pObject->addComponent<ContentRulesScreenComponent>();
    SW_REQUIRE_NOT_NULL( pScreen );
    ContentRuleDef rule;
    rule._id       = hashed_string( "auto_play" );
    rule._maxValue = 1;
    test::ReflectedFieldRead::edit<vector<ContentRuleDef>>( *pRules, "_listRule" ).push_back( rule );

    vector<PanelRow> listRow;
    ContentRulesScreenComponentTestAccess::populateRows( *pScreen, listRow );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRow.size() );
    SW_EXPECT_TRUE( listRow[0]._command == hashed_string( "cycleRule" ) );
    SW_EXPECT_TRUE( listRow[0]._bEnabled );
    const int32 before = pRules->getChosenValue( pRules->getRules()[0] );
    SW_EXPECT_TRUE( pScreen->pickRuleRow( 0 ) );
    SW_EXPECT_TRUE( pRules->getChosenValue( pRules->getRules()[0] ) != before );
    SW_EXPECT_FALSE( pScreen->pickRuleRow( 1 ) ); // 없는 줄
}

/** @brief [ContentRulesScreenTest] 서버의 월드(클라이언트 사본)에서는 줄이 잠기고 눌러도 값이 그대로다 */
SW_TEST_CASE( ContentRulesScreenTest, RuleRowsAreLockedWithoutAuthority )
{
    GameObjectManager      manager;
    GameObject* const      pObject = manager.createGameObject( hashed_string( "Rules" ) );
    ContentRulesComponent* pRules  = pObject->addComponent<ContentRulesComponent>();
    SW_REQUIRE_NOT_NULL( pRules );
    ContentRulesScreenComponent* const pScreen = pObject->addComponent<ContentRulesScreenComponent>();
    SW_REQUIRE_NOT_NULL( pScreen );
    ContentRuleDef rule;
    rule._id       = hashed_string( "auto_play" );
    rule._maxValue = 1;
    test::ReflectedFieldRead::edit<vector<ContentRuleDef>>( *pRules, "_listRule" ).push_back( rule );
    manager.getSubsystem<SceneNetContextSubsystem>().markServerWorld();

    vector<PanelRow> listRow;
    ContentRulesScreenComponentTestAccess::populateRows( *pScreen, listRow );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRow.size() );
    SW_EXPECT_TRUE( listRow[0]._bEnabled == false );
    const int32 before = pRules->getChosenValue( pRules->getRules()[0] );
    SW_EXPECT_TRUE( pScreen->pickRuleRow( 0 ) == false );
    SW_EXPECT_EQUAL( before, pRules->getChosenValue( pRules->getRules()[0] ) );
}

SW_TEST_FILE_END()
