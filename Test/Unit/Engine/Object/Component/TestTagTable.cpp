// TagTableTest: 팩 태그 표 파일(<팩>/data/tags.xml)의 선언 꼴. 겹친 <Tag> 가 계층이고, 틀린 표는 아무것도 선언하지 않으며, 두 표가 같은 이름을 다른 철자로 적으면 오류다.
// 기동 단계는 마운트된 팩(엔진 · 에디터 · 공용 · 게임)의 표를 모두 읽는다.
#include "pch.h"

#include "Core/String/Name/TagRegistry.h"

#include "Engine/Object/Component/TagTable.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

/** @brief [TagTableTest] 태그 표 파일은 겹친 <Tag> 로 계층을 선언한다. 점을 담은 이름 · 같은 부모 아래 같은 이름 · 모르는 원소는 읽기 오류이고 아무것도 선언하지 않는다 */
SW_TEST_CASE( TagTableTest, TagTableDeclaresNestedTags )
{
    // 틀리면: 겹친 원소를 부모로 잇지 않으면 isSubtagOf 단언이, 틀린 표를 반쯤 선언하면 `TagTableBad` 찾기 단언이 진다.
    TagTable table;
    SW_REQUIRE_TRUE( table.loadFromDetachedText( R"xml(<Tags><Tag name="TagTableTest"><Tag name="Ammo"><Tag name="Arrow"/></Tag></Tag></Tags>)xml", "TagTableTest" ) );
    SW_EXPECT_EQUAL( size_t{ 3 }, table.getCount() );
    SW_REQUIRE_TRUE( table.declareAll( "TagTableTest" ) );
    const optional<TagID> arrow = TagRegistry::find( "TagTableTest.Ammo.Arrow" );
    const optional<TagID> ammo  = TagRegistry::find( "TagTableTest.Ammo" );
    SW_REQUIRE_TRUE( arrow.has_value() && ammo.has_value() );
    SW_EXPECT_TRUE( arrow->isSubtagOf( *ammo ) );

    SW_EXPECT_LOG( "TagTable.NameInvalid" );
    SW_EXPECT_LOG( "TagTable.NameDuplicate" );
    SW_EXPECT_LOG( "TagTable.UnknownElement" );
    TagTable bad;
    SW_EXPECT_FALSE( bad.loadFromDetachedText( R"xml(<Tags><Tag name="TagTableBad.Ammo"/></Tags>)xml", "TagTableTest" ) );
    SW_EXPECT_FALSE( bad.loadFromDetachedText( R"xml(<Tags><Tag name="TagTableBad"/><Tag name="tagtablebad"/></Tags>)xml", "TagTableTest" ) );
    SW_EXPECT_FALSE( bad.loadFromDetachedText( R"xml(<Tags><Layer name="TagTableBad"/></Tags>)xml", "TagTableTest" ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, bad.getCount() );
    SW_EXPECT_FALSE( TagRegistry::find( "TagTableBad" ).has_value() );
}

/** @brief [TagTableTest] 두 표(팩)가 같은 태그를 같은 철자로 적으면 하나로 합쳐지고, 철자가 다르면 선언 오류다 — 어느 쪽이 맞는지 정하지 않는다 */
SW_TEST_CASE( TagTableTest, SameNameInTwoTablesMustMatchItsSpelling )
{
    TagTable first;
    TagTable same;
    TagTable other;
    SW_REQUIRE_TRUE( first.loadFromDetachedText( R"xml(<Tags><Tag name="TagTableShared"><Tag name="Root"/></Tag></Tags>)xml", "first pack" ) );
    SW_REQUIRE_TRUE( same.loadFromDetachedText( R"xml(<Tags><Tag name="TagTableShared"><Tag name="Leaf"/></Tag></Tags>)xml", "second pack" ) );
    SW_REQUIRE_TRUE( other.loadFromDetachedText( R"xml(<Tags><Tag name="tagtableshared"/></Tags>)xml", "third pack" ) );
    SW_REQUIRE_TRUE( first.declareAll( "first pack" ) );
    SW_EXPECT_TRUE( same.declareAll( "second pack" ) );
    SW_EXPECT_TRUE( TagRegistry::find( "TagTableShared.Leaf" ).has_value() );
    SW_EXPECT_LOG( "TagTable.DeclareFailed" );
    SW_EXPECT_FALSE( other.declareAll( "third pack" ) );
}

/** @brief [TagTableTest] 기동은 팩마다 표를 읽는다 — 공용 팩의 프레임워크 태그 · 게임 팩의 콘텐츠 태그 · 엔진 팩의 엔진 콘텐츠 태그가 모두 찾아진다 */
SW_TEST_CASE( TagTableTest, PackTablesAreDeclaredAtStartup )
{
    const optional<TagID> rifle = TagRegistry::find( "Ammo.Rifle" ); // game/playground/data/tags.xml
    const optional<TagID> ammo  = TagRegistry::find( "Ammo" );
    SW_REQUIRE_TRUE( rifle.has_value() && ammo.has_value() );
    SW_EXPECT_TRUE( rifle->isSubtagOf( *ammo ) );
    SW_EXPECT_TRUE( TagRegistry::find( "State.Dead" ).has_value() );          // common/data/tags.xml
    SW_EXPECT_TRUE( TagRegistry::find( "Scenario.Probe.Child" ).has_value() ); // engine/data/tags.xml
}
