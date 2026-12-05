// FlagTableTest: 팩 플래그 표 파일(<팩>/data/flags.xml)의 선언 꼴과 선언 표(FlagRegistry). 선언된 이름만 플래그이고(대소문자 무시), 두 팩이 다른 철자로 적으면 오류다.
#include "pch.h"

#include "Engine/Behavior/FlagRegistry.h"
#include "Engine/Object/Component/FlagTable.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

/** @brief [FlagTableTest] 표의 `<Flag name>` 을 선언하고, 이름 없는 줄 · 같은 이름 둘 · 모르는 원소는 읽기 오류이며 아무것도 선언하지 않는다 */
SW_TEST_CASE( FlagTableTest, TableDeclaresItsFlags )
{
    FlagTable table;
    SW_REQUIRE_TRUE( table.loadFromDetachedText( R"xml(<Flags><Flag name="flagTableTest.door"/><Flag name="flagTableTestPower"/></Flags>)xml", "FlagTableTest" ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, table.getCount() );
    SW_REQUIRE_TRUE( table.declareAll( "FlagTableTest" ) );
    SW_EXPECT_TRUE( FlagRegistry::isDeclared( "flagTableTest.door" ) );
    SW_EXPECT_TRUE( FlagRegistry::isDeclared( "FLAGTABLETESTPOWER" ) );
    SW_EXPECT_FALSE( FlagRegistry::isDeclared( "flagTableTest.dor" ) );

    SW_EXPECT_LOG( "FlagTable.NameInvalid" );
    SW_EXPECT_LOG( "FlagTable.UnknownElement" );
    FlagTable bad;
    SW_EXPECT_FALSE( bad.loadFromDetachedText( R"xml(<Flags><Flag name="flagTableBad"/><Flag name="flagTableBad"/></Flags>)xml", "FlagTableTest" ) );
    SW_EXPECT_FALSE( bad.loadFromDetachedText( R"xml(<Flags><Tag name="flagTableBad"/></Flags>)xml", "FlagTableTest" ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, bad.getCount() );
    SW_EXPECT_FALSE( FlagRegistry::isDeclared( "flagTableBad" ) );
}

/** @brief [FlagTableTest] 같은 플래그를 두 팩이 같은 철자로 적으면 하나이고, 철자가 다르면 선언 오류다 */
SW_TEST_CASE( FlagTableTest, SameFlagInTwoTablesMustMatchItsSpelling )
{
    SW_REQUIRE_TRUE( FlagRegistry::declare( hashed_string( "flagTableShared" ) ).has_value() );
    SW_EXPECT_TRUE( FlagRegistry::declare( hashed_string( "flagTableShared" ) ).has_value() );
    SW_EXPECT_FALSE( FlagRegistry::declare( hashed_string( "FlagTableShared" ) ).has_value() );
    SW_EXPECT_FALSE( FlagRegistry::declare( hashed_string{} ).has_value() );
}

/** @brief [FlagTableTest] 기동은 게임 팩의 플래그 표를 읽는다(game/playground/data/flags.xml) */
SW_TEST_CASE( FlagTableTest, PackTableIsDeclaredAtStartup )
{
    SW_EXPECT_TRUE( FlagRegistry::isDeclared( "alarm" ) );
    SW_EXPECT_TRUE( FlagRegistry::isDeclared( "door.parlor" ) );
}
