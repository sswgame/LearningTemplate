// TagTableTest: 태그 표 파일(engine/data/tags.xml)의 선언 꼴. 겹친 <Tag> 가 계층이고, 틀린 표는 아무것도 선언하지 않으며, 엔진 표는 기동 때 선언된다.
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

/** @brief [TagTableTest] 엔진 태그 표(`engine/data/tags.xml`)는 기동 때 선언된다 — 데이터와 코드가 쓰는 태그가 찾아진다 */
SW_TEST_CASE( TagTableTest, EngineTableIsDeclaredAtStartup )
{
    const optional<TagID> rifle = TagRegistry::find( "Ammo.Rifle" );
    const optional<TagID> ammo  = TagRegistry::find( "Ammo" );
    SW_REQUIRE_TRUE( rifle.has_value() && ammo.has_value() );
    SW_EXPECT_TRUE( rifle->isSubtagOf( *ammo ) );
    SW_EXPECT_TRUE( TagRegistry::find( "State.Dead" ).has_value() );
}
