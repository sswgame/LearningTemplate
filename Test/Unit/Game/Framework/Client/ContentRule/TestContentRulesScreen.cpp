// ContentRulesScreenTest — 규칙 화면의 줄은 선언마다 하나이고, 권한 있는 월드에서는 누를 수 있다(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/ContentRule/ContentRulesScreenComponent.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestContentRulesScreen )

using namespace sw;

/** @brief [ContentRulesScreenTest] 규칙 줄은 머리 줄(`_verb` 0)이 아니라 누를 수 있는 줄이다 */
SW_TEST_CASE( ContentRulesScreenTest, RuleRowsArePressableWithAuthority )
{
    GameObjectManager      manager;
    GameObject* const      pObject = manager.createGameObject( hashed_string( "Rules" ) );
    ContentRulesComponent* pRules  = pObject->addComponent<ContentRulesComponent>();
    SW_REQUIRE_NOT_NULL( pRules );
    ContentRulesScreenComponent* const pScreen = pObject->addComponent<ContentRulesScreenComponent>();
    SW_REQUIRE_NOT_NULL( pScreen );
    ContentRuleDef rule;
    rule._id = hashed_string( "auto_play" );
    test::ReflectedFieldRead::edit<vector<ContentRuleDef>>( *pRules, "_listRule" ).push_back( rule );

    vector<PanelRow> listRow;
    pScreen->buildRows( listRow );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRow.size() );
    SW_EXPECT_TRUE( listRow[0]._verb != 0 );
    SW_EXPECT_TRUE( listRow[0]._bEnabled );
}

SW_TEST_FILE_END()
