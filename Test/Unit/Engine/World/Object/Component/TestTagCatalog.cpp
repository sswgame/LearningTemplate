// TagTableTest: 팩 태그 표 파일(<팩>/definitions/**/*.tags.xml)의 선언 꼴. 겹친 <Tag> 가 계층이고, 틀린 표는 아무것도 선언하지 않으며, 두 표가 같은 이름을 다른 철자로 적으면 오류다.
// 기동 단계는 마운트된 팩(엔진 · 에디터 · 공용 · 게임)의 표를 모두 읽는다.
#include "pch.h"

#include "Core/String/Name/TagRegistry.h"

#include "Engine/World/Object/Component/DeclarationCatalogSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"

SW_TEST_FILE_BEGIN( TestTagCatalog )

using namespace sw;

/** @brief [TagTableTest] 태그 표 파일은 겹친 <Tag> 로 계층을 선언한다. 점을 담은 이름 · 같은 부모 아래 같은 이름 · 모르는 원소는 읽기 오류이고 아무것도 선언하지 않는다 */
SW_TEST_CASE( TagTableTest, TagTableDeclaresNestedTags )
{
    // 틀리면: 겹친 원소를 부모로 잇지 않으면 isSubtagOf 단언이, 틀린 표를 반쯤 선언하면 `TagTableBad` 찾기 단언이 진다.
    TagCatalog table;
    SW_REQUIRE_TRUE( table.loadFromDetachedText( R"xml(<Tags><Tag name="TagTableTest"><Tag name="Ammo"><Tag name="Arrow"/></Tag></Tag></Tags>)xml", "TagTableTest" ) );
    SW_EXPECT_EQUAL( size_t{ 3 }, table.getCount() );
    SW_REQUIRE_TRUE( table.declareAll( "TagTableTest" ) );
    const optional<TagID> arrow = TagRegistry::find( "TagTableTest.Ammo.Arrow" );
    const optional<TagID> ammo  = TagRegistry::find( "TagTableTest.Ammo" );
    SW_REQUIRE_TRUE( arrow.has_value() && ammo.has_value() );
    SW_EXPECT_TRUE( arrow->isSubtagOf( *ammo ) );

    SW_EXPECT_LOG( "TagCatalog.NameInvalid" );
    SW_EXPECT_LOG( "TagCatalog.NameDuplicate" );
    SW_EXPECT_LOG( "TagCatalog.UnknownElement" );
    TagCatalog bad;
    SW_EXPECT_FALSE( bad.loadFromDetachedText( R"xml(<Tags><Tag name="TagTableBad.Ammo"/></Tags>)xml", "TagTableTest" ) );
    SW_EXPECT_FALSE( bad.loadFromDetachedText( R"xml(<Tags><Tag name="TagTableBad"/><Tag name="tagtablebad"/></Tags>)xml", "TagTableTest" ) );
    SW_EXPECT_FALSE( bad.loadFromDetachedText( R"xml(<Tags><Layer name="TagTableBad"/></Tags>)xml", "TagTableTest" ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, bad.getCount() );
    SW_EXPECT_FALSE( TagRegistry::find( "TagTableBad" ).has_value() );
}

/** @brief [TagTableTest] 두 표(팩)가 같은 태그를 같은 철자로 적으면 하나로 합쳐지고, 철자가 다르면 선언 오류다 — 어느 쪽이 맞는지 정하지 않는다 */
SW_TEST_CASE( TagTableTest, SameNameInTwoTablesMustMatchItsSpelling )
{
    TagCatalog first;
    TagCatalog same;
    TagCatalog other;
    SW_REQUIRE_TRUE( first.loadFromDetachedText( R"xml(<Tags><Tag name="TagTableShared"><Tag name="Root"/></Tag></Tags>)xml", "first pack" ) );
    SW_REQUIRE_TRUE( same.loadFromDetachedText( R"xml(<Tags><Tag name="TagTableShared"><Tag name="Leaf"/></Tag></Tags>)xml", "second pack" ) );
    SW_REQUIRE_TRUE( other.loadFromDetachedText( R"xml(<Tags><Tag name="tagtableshared"/></Tags>)xml", "third pack" ) );
    SW_REQUIRE_TRUE( first.declareAll( "first pack" ) );
    SW_EXPECT_TRUE( same.declareAll( "second pack" ) );
    SW_EXPECT_TRUE( TagRegistry::find( "TagTableShared.Leaf" ).has_value() );
    SW_EXPECT_LOG( "TagCatalog.DeclareFailed" );
    SW_EXPECT_FALSE( other.declareAll( "third pack" ) );
}

/**
 * @brief [TagTableTest] 세션 중에 붙는 팩(모드)이 더한 태그만 모아 역순으로 뺀다. 다른 표가 이미 선언한 태그는 모으지 않고, 자식이 남은 태그는 빼기를 거절한다.
 *        선택기 목록(`collectAll`)은 이름순이고 뺀 태그는 빠진다
 */
SW_TEST_CASE( TagTableTest, PackTagsAreUndeclaredInReverse )
{
    TagCatalog baseTable;
    SW_REQUIRE_TRUE( baseTable.loadFromDetachedText( R"xml(<Tags><Tag name="TagTableMod"><Tag name="Base"/></Tag></Tags>)xml", "base pack" ) );
    SW_REQUIRE_TRUE( baseTable.declareAll( "base pack" ) );

    TagCatalog    modTable;
    vector<TagID> listAdded;
    SW_REQUIRE_TRUE( modTable.loadFromDetachedText( R"xml(<Tags><Tag name="TagTableMod"><Tag name="Zeta"/><Tag name="Alpha"><Tag name="Leaf"/></Tag></Tag></Tags>)xml", "mod pack" ) );
    SW_REQUIRE_TRUE( modTable.declareAll( "mod pack", &listAdded ) );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listAdded.size() ); // TagTableMod 는 기본 팩의 것이다
    SW_EXPECT_EQUAL( string( "TagTableMod.Zeta" ), string( listAdded[0].getString() ) );

    vector<TagID> listAll;
    TagRegistry::collectAll( listAll );
    const auto findIndex = [&listAll]( const utf8* pName )
    {
        for ( size_t index = 0; index < listAll.size(); ++index )
        {
            if ( string_view( listAll[index].getString() ) == string_view( pName ) )
                return index;
        }
        return listAll.size();
    };
    SW_EXPECT_TRUE( findIndex( "TagTableMod.Alpha" ) < findIndex( "TagTableMod.Alpha.Leaf" ) );
    SW_EXPECT_TRUE( findIndex( "TagTableMod.Alpha.Leaf" ) < findIndex( "TagTableMod.Zeta" ) );

    const optional<TagID> alpha = TagRegistry::find( "TagTableMod.Alpha" );
    SW_REQUIRE_TRUE( alpha.has_value() );
    SW_EXPECT_FALSE( TagRegistry::remove( *alpha ).has_value() ); // 자식 Leaf 가 남았다

    for ( auto it = listAdded.rbegin(); it != listAdded.rend(); ++it )
    {
        SW_EXPECT_TRUE( TagRegistry::remove( *it ).has_value() );
    }
    SW_EXPECT_FALSE( TagRegistry::find( "TagTableMod.Alpha.Leaf" ).has_value() );
    SW_EXPECT_FALSE( TagRegistry::find( "TagTableMod.Zeta" ).has_value() );
    SW_EXPECT_TRUE( TagRegistry::find( "TagTableMod.Base" ).has_value() );
    SW_EXPECT_FALSE( TagRegistry::remove( listAdded[0] ).has_value() ); // 이미 뺐다
    TagRegistry::collectAll( listAll );
    SW_EXPECT_EQUAL( listAll.size(), findIndex( "TagTableMod.Zeta" ) );
}

/** @brief [TagTableTest] 코드가 아는 태그(`requireNative`)는 `find` 와 같은 값이고, 두 번째 부름은 풀이 쥔 값에서 오며, 태그를 빼면 쥔 값도 비워 다시 선언한 값을 돌려준다 */
SW_TEST_CASE( TagTableTest, NativeTagIsCachedAndDroppedWithItsDeclaration )
{
    static constexpr HashedNameLiteral kName{ "TagTableNative" };
    const TagID                        declared = test::TestRunner::declareTestTag( kName._pName );
    SW_EXPECT_TRUE( TagRegistry::requireNative( kName ) == declared );
    SW_EXPECT_TRUE( TagRegistry::requireNative( kName ) == declared );
    SW_REQUIRE_TRUE( TagRegistry::remove( declared ).has_value() );
    SW_EXPECT_FALSE( TagRegistry::find( kName._pName ).has_value() );
    const TagID second = test::TestRunner::declareTestTag( kName._pName );
    SW_EXPECT_TRUE( TagRegistry::requireNative( kName ) == second );
}

/** @brief [TagTableTest] 이름 해시가 같은(같은 칸을 쥐는) 두 태그는 서로의 값을 받지 않고, 한쪽을 빼 다른 id 의 태그가 남아도 낡은 값이 나오지 않는다 */
SW_TEST_CASE( TagTableTest, NativeTagsWithTheSameNameHashKeepTheirOwnValues )
{
    static constexpr HashedNameLiteral kFirstName{ "TagClashzhpyqmx" };
    static constexpr HashedNameLiteral kSecondName{ "TagClashwbcisns" };
    static_assert( kFirstName._hash == kSecondName._hash, "the pair must collide on the 32-bit name hash (FNV-1a, case-insensitive)" );
    const TagID first  = test::TestRunner::declareTestTag( kFirstName._pName );
    const TagID second = test::TestRunner::declareTestTag( kSecondName._pName );
    SW_REQUIRE_FALSE( first == second );
    SW_EXPECT_TRUE( TagRegistry::requireNative( kFirstName ) == first );
    SW_EXPECT_TRUE( TagRegistry::requireNative( kSecondName ) == second ); // 칸에 든 것은 첫 이름의 값이다
    SW_EXPECT_TRUE( TagRegistry::requireNative( kFirstName ) == first );
    SW_REQUIRE_TRUE( TagRegistry::remove( first ).has_value() );
    SW_EXPECT_TRUE( TagRegistry::requireNative( kSecondName ) == second );
    SW_REQUIRE_TRUE( TagRegistry::remove( second ).has_value() );
}

/** @brief [TagTableTest] 기동은 팩마다 표를 읽는다 — 공용 팩의 프레임워크 태그 · 게임 팩의 콘텐츠 태그 · 엔진 팩의 엔진 콘텐츠 태그가 모두 찾아진다 */
SW_TEST_CASE( TagTableTest, PackTablesAreDeclaredAtStartup )
{
    const optional<TagID> gameTag = TagRegistry::find( "West.Carryable" ); // game/definitions/wild_west/wild_west.tags.xml
    const optional<TagID> west    = TagRegistry::find( "West" );
    SW_REQUIRE_TRUE( gameTag.has_value() && west.has_value() );
    SW_EXPECT_TRUE( gameTag->isSubtagOf( *west ) );
    SW_EXPECT_TRUE( TagRegistry::find( "State.Dead" ).has_value() );           // common/definitions/catalogs/common.tags.xml
    SW_EXPECT_TRUE( TagRegistry::find( "Scenario.Probe.Child" ).has_value() ); // engine/definitions/catalogs/engine.tags.xml
}

SW_TEST_FILE_END()
