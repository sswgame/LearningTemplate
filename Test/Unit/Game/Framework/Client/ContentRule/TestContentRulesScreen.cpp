// ContentRulesScreenTest — 규칙 화면의 줄은 선언마다 하나이고, 권한 있는 월드에서는 누를 수 있다(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Client/ContentRule/ContentRulesScreenComponent.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/Security/FakeNetSecurityProvider.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/ImmediateLocalStore.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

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

/** @brief [ContentRulesScreenTest] 숫자판의 취소는 친 값 · 옛 PIN 을 남기지 않고, 틀린 PIN 은 거절 줄만 남기고 상한을 바꾸지 않는다 */
SW_TEST_CASE( ContentRulesScreenTest, KeypadCancelAndWrongPINChangeNothing )
{
    // 규칙이 없으면 줄은 0 연령 확인 · 1 PIN · 2 보호자 상한 · 3 이용 시간 늘리기다. 숫자판은 숫자 d 가 1 + d, 확인 12, 취소 13 이다.
    constexpr int32 kPinRow     = 1;
    constexpr int32 kLimitRow   = 2;
    constexpr int32 kConfirmRow = 12;
    constexpr int32 kCancelRow  = 13;

    test::FakeNetSecurityProvider provider;
    provider._bRandomOk = SW_TRUE;
    provider._bHashOk   = SW_TRUE;
    MemoryLocalStoreBackend database;
    LocalStoreSubsystem     store{ make_unique<test::ImmediateLocalStore>( &database, LocalSealContext{} ) };
    const GameSettings      settings; // 등급 카탈로그가 없으면 기본 정책(PIN 네 자리, 보호자 상한 15 · 12)이다
    ContentRatingSubsystem  rating{ store, settings };
    SubsystemCollection     scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &rating ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed( static_cast<INetSecurityProvider*>( &provider ) ) );
    const game::ScopedGameScope scoped{ scope };

    GameObjectManager manager;
    GameObject* const pObject = manager.createGameObject( hashed_string( "Rules" ) );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<ContentRulesComponent>() );
    ContentRulesScreenComponent* const pScreen = pObject->addComponent<ContentRulesScreenComponent>();
    SW_REQUIRE_NOT_NULL( pScreen );

    const auto press = [&]( int32 row )
    { SW_EXPECT_TRUE( pScreen->pickRuleRow( row ) ); };
    const auto type = [&]( string_view digits )
    {
        for ( const utf8 digit : digits )
        {
            press( 1 + ( digit - '0' ) );
        }
    };
    const auto read = [&]( const utf8* pName ) -> const string&
    { return test::ReflectedFieldRead::readReference<string>( *pScreen, pName ); };

    press( kPinRow );
    type( "12" );
    press( kCancelRow );
    SW_EXPECT_TRUE( read( "_digits" ).empty() );
    SW_EXPECT_FALSE( rating.getProfile().hasPin() );

    press( kPinRow );
    type( "1234" ); // 취소 앞에 친 12 가 남았으면 네 자리를 넘어 PIN 이 서지 않는다
    press( kConfirmRow );
    SW_EXPECT_TRUE( rating.getProfile().hasPin() );
    SW_EXPECT_TRUE( read( "_status" ) == SW_LOCKEYREF( "ContentRules", "Done" ) );

    press( kLimitRow );
    type( "9999" );
    press( kConfirmRow );
    SW_EXPECT_TRUE( read( "_status" ) == SW_LOCKEYREF( "ContentRules", "PinRejected" ) );
    SW_EXPECT_EQUAL( ContentAgeProfile::kUnknown, rating.getProfile()._lockAge );
    SW_EXPECT_TRUE( read( "_digits" ).empty() );

    // PIN 바꾸기: 옛 PIN 을 낸 뒤 취소하면 옛 PIN 도 지운다
    press( kPinRow );
    type( "1234" );
    press( kConfirmRow );
    press( kCancelRow );
    SW_EXPECT_TRUE( read( "_oldPin" ).empty() );

    press( kLimitRow );
    type( "1234" );
    press( kConfirmRow );
    SW_EXPECT_TRUE( read( "_status" ) == SW_LOCKEYREF( "ContentRules", "Done" ) );
    SW_EXPECT_EQUAL( 15, rating.getProfile()._lockAge );
}

SW_TEST_FILE_END()
