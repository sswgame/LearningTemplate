// FlagTableTest: 팩 플래그 표 파일(<팩>/definitions/**/*.flags.xml)의 선언 꼴과 선언 표(FlagRegistry). 선언된 이름만 플래그이고(대소문자 무시), 두 팩이 다른 철자로 적으면 오류다.
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/World/Object/Component/DeclarationCatalogSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFlagCatalog )

using namespace sw;

/** @brief [FlagTableTest] 표의 `<Flag name>` 을 선언하고, 이름 없는 줄 · 같은 이름 둘 · 모르는 원소는 읽기 오류이며 아무것도 선언하지 않는다 */
SW_TEST_CASE( FlagTableTest, TableDeclaresItsFlags )
{
    FlagCatalog table;
    SW_REQUIRE_TRUE( table.loadFromDetachedText( R"xml(<Flags><Flag name="flagTableTest.door"/><Flag name="flagTableTestPower"/></Flags>)xml", "FlagTableTest" ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, table.getCount() );
    SW_REQUIRE_TRUE( table.declareAll( "FlagTableTest" ) );
    SW_EXPECT_TRUE( FlagRegistry::isDeclared( "flagTableTest.door" ) );
    SW_EXPECT_TRUE( FlagRegistry::isDeclared( "FLAGTABLETESTPOWER" ) );
    SW_EXPECT_FALSE( FlagRegistry::isDeclared( "flagTableTest.dor" ) );

    SW_EXPECT_LOG( "FlagCatalog.NameInvalid" );
    SW_EXPECT_LOG( "FlagCatalog.UnknownElement" );
    FlagCatalog bad;
    SW_EXPECT_FALSE( bad.loadFromDetachedText( R"xml(<Flags><Flag name="flagTableBad"/><Flag name="flagTableBad"/></Flags>)xml", "FlagTableTest" ) );
    SW_EXPECT_FALSE( bad.loadFromDetachedText( R"xml(<Flags><Tag name="flagTableBad"/></Flags>)xml", "FlagTableTest" ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, bad.getCount() );
    SW_EXPECT_FALSE( FlagRegistry::isDeclared( "flagTableBad" ) );
}

/** @brief [FlagTableTest] `lifetime` 을 적지 않은 플래그는 영구이고, 적은 수명은 선언 표에 남는다. 같은 플래그를 다른 수명으로 다시 선언하면 오류다 */
SW_TEST_CASE( FlagTableTest, TableDeclaresTheLifetime )
{
    FlagCatalog table;
    SW_REQUIRE_TRUE( table.loadFromDetachedText( R"xml(<Flags><Flag name="flagLifeTest.keep"/><Flag name="flagLifeTest.run" lifetime="Run"/><Flag name="flagLifeTest.room" lifetime="Room"/></Flags>)xml", "FlagTableTest" ) );
    SW_REQUIRE_TRUE( table.declareAll( "FlagTableTest" ) );
    struct DeclaredLifetime
    {
        const utf8*  _pName;
        FlagLifetime _lifetime;
    };
    for ( const DeclaredLifetime& row : {
              DeclaredLifetime{"flagLifeTest.keep", FlagLifetime::Permanent},
              DeclaredLifetime{ "flagLifeTest.run",       FlagLifetime::Run},
              DeclaredLifetime{"flagLifeTest.room",      FlagLifetime::Room}
    } )
    {
        const optional<FlagName> flag = FlagRegistry::find( row._pName );
        SW_REQUIRE_TRUE( flag.has_value() );
        const optional<FlagLifetime> lifetime = FlagRegistry::findLifetime( *flag );
        SW_REQUIRE_TRUE( lifetime.has_value() );
        SW_EXPECT_TRUE( *lifetime == row._lifetime );
    }
    SW_EXPECT_TRUE( table.declareAll( "FlagTableTest" ) ); // 같은 수명의 다시 선언은 된다
    SW_EXPECT_FALSE( FlagRegistry::declare( hashed_string( "flagLifeTest.run" ), FlagLifetime::Room ).has_value() );
    SW_EXPECT_FALSE( FlagRegistry::declare( hashed_string( "flagLifeTest.run" ) ).has_value() );
    SW_EXPECT_FALSE( FlagRegistry::findLifetime( FlagName{} ).has_value() );
}

/** @brief [FlagTableTest] `scope` 를 적지 않은 플래그는 판의 것이고, 적은 범위는 수명과 함께 선언 표에 남는다. 같은 플래그를 다른 범위로 다시 선언하면 오류다 */
SW_TEST_CASE( FlagTableTest, TableDeclaresTheScope )
{
    FlagCatalog table;
    SW_REQUIRE_TRUE( table.loadFromDetachedText( R"xml(<Flags><Flag name="flagScopeTable.world"/><Flag name="flagScopeTable.party" scope="Party"/><Flag name="flagScopeTable.player" scope="Player" lifetime="Run"/></Flags>)xml", "FlagTableTest" ) );
    SW_REQUIRE_TRUE( table.declareAll( "FlagTableTest" ) );
    struct DeclaredScope
    {
        const utf8*  _pName;
        FlagScope    _scope;
        FlagLifetime _lifetime;
    };
    for ( const DeclaredScope& row : { DeclaredScope{ "flagScopeTable.world", FlagScope::World, FlagLifetime::Permanent }, DeclaredScope{ "flagScopeTable.party", FlagScope::Party, FlagLifetime::Permanent },
                                       DeclaredScope{ "flagScopeTable.player", FlagScope::Player, FlagLifetime::Run } } )
    {
        const optional<FlagName> flag = FlagRegistry::find( row._pName );
        SW_REQUIRE_TRUE( flag.has_value() );
        SW_EXPECT_TRUE( FlagRegistry::findScope( *flag ) == row._scope );
        SW_EXPECT_TRUE( FlagRegistry::findLifetime( *flag ) == row._lifetime );
    }
    SW_EXPECT_TRUE( table.declareAll( "FlagTableTest" ) ); // 같은 범위의 다시 선언은 된다
    SW_EXPECT_FALSE( FlagRegistry::declare( hashed_string( "flagScopeTable.party" ) ).has_value() );
    SW_EXPECT_FALSE( FlagRegistry::declare( hashed_string( "flagScopeTable.player" ), FlagLifetime::Run, FlagScope::Party ).has_value() );
    SW_EXPECT_FALSE( FlagRegistry::findScope( FlagName{} ).has_value() );
}

/** @brief [FlagTableTest] 같은 플래그를 두 팩이 같은 철자로 적으면 하나이고(둘째 선언은 더하지 않았다고 답한다), 철자가 다르면 선언 오류다 */
SW_TEST_CASE( FlagTableTest, SameFlagInTwoTablesMustMatchItsSpelling )
{
    SW_REQUIRE_TRUE( FlagRegistry::declare( hashed_string( "flagTableShared" ) ).has_value() );
    const expected<FlagName::DeclareResult> again = FlagRegistry::declare( hashed_string( "flagTableShared" ) );
    SW_REQUIRE_TRUE( again.has_value() );
    SW_EXPECT_FALSE( again->_bAdded );
    SW_EXPECT_FALSE( FlagRegistry::declare( hashed_string( "FlagTableShared" ) ).has_value() );
    SW_EXPECT_FALSE( FlagRegistry::declare( hashed_string{} ).has_value() );
}

/** @brief [FlagTableTest] 기동은 게임 목록의 팩마다 플래그 표를 읽는다(testbed · ghosthunt · coopscavenger 의 *.flags.xml). 확장 팩(모드)의 깃발은 기본 팩이 선언하지 않는다 */
SW_TEST_CASE( FlagTableTest, PackTableIsDeclaredAtStartup )
{
    SW_EXPECT_TRUE( FlagRegistry::isDeclared( "alarm" ) );
    SW_EXPECT_TRUE( FlagRegistry::isDeclared( "door.parlor" ) );
    SW_EXPECT_TRUE( FlagRegistry::isDeclared( "scavenger.unlocked.room1" ) );
    SW_EXPECT_FALSE( FlagRegistry::isDeclared( "velmora.visited.tidecaves" ) ); // mods/velmora_tidecaves/definitions/velmora_tidecaves.flags.xml
    // 디렉터가 새 판마다 통째로 비우는 플래그는 판 수명이다(유령 사냥 · 서바이벌 호러 · 메트로배니아)
    for ( const utf8* pName : { "door.parlor", "lit.foyer", "lit.parlor", "bellsDone", "culpritFound", "gateOpen", "redDoorOpen", "ability_wings", "boss_warden" } )
    {
        const optional<FlagName> flag = FlagRegistry::find( pName );
        SW_REQUIRE_TRUE( flag.has_value() );
        SW_EXPECT_TRUE( FlagRegistry::findLifetime( *flag ) == FlagLifetime::Run );
    }
}

/** @brief [FlagTableTest] 세션 중에 붙는 팩이 더한 플래그만 모아 뺀다. 다른 표가 이미 선언한 플래그는 남고, 선택기 목록(`collectAll`)은 이름순이다 */
SW_TEST_CASE( FlagTableTest, PackFlagsAreUndeclared )
{
    SW_REQUIRE_TRUE( FlagRegistry::declare( hashed_string( "flagTableMod.shared" ) ).has_value() );
    FlagCatalog      modTable;
    vector<FlagName> listAdded;
    SW_REQUIRE_TRUE( modTable.loadFromDetachedText( R"xml(<Flags><Flag name="flagTableMod.zeta"/><Flag name="flagTableMod.shared"/><Flag name="flagTableMod.alpha"/></Flags>)xml", "mod pack" ) );
    SW_REQUIRE_TRUE( modTable.declareAll( "mod pack", &listAdded ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listAdded.size() );

    vector<FlagName> listAll;
    FlagRegistry::collectAll( listAll );
    for ( size_t index = 1; index < listAll.size(); ++index )
    {
        SW_EXPECT_TRUE( StringUtil::compare( listAll[index - 1].getString(), listAll[index].getString(), TextCase::IgnoreCase ) < 0 );
    }

    for ( const FlagName& flag : listAdded )
    {
        SW_EXPECT_TRUE( FlagRegistry::remove( flag ).has_value() );
    }
    SW_EXPECT_FALSE( FlagRegistry::isDeclared( "flagTableMod.zeta" ) );
    SW_EXPECT_FALSE( FlagRegistry::isDeclared( "flagTableMod.alpha" ) );
    SW_EXPECT_TRUE( FlagRegistry::isDeclared( "flagTableMod.shared" ) );
    SW_EXPECT_FALSE( FlagRegistry::remove( listAdded[0] ).has_value() );
}

SW_TEST_FILE_END()
