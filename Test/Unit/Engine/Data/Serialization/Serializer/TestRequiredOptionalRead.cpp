// 폴백 인자 없는 값 읽기(필수 · 선택)가 "있음 · 없음 · 깨짐" 을 가르는지 본다 — XML 속성 · 자식, JSON 의 null · 정수를 실수 칸에(nogpu).
// JSON 의 형 거절 · 없는 필수 멤버는 `JSONDocumentTest.TypedReadsRefuseWrongValues` 가 본다.
#include "pch.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRequiredOptionalRead )

/**
 * @brief [RequiredOptionalReadTest] XML 읽기는 필수면 없을 때 false, 선택이면 없을 때 비고 true, 깨지면 둘 다 false 다. 기본값을 받지 않고, 오류는 로그가 아니라 문맥에 적힌다
 */
SW_TEST_CASE( RequiredOptionalReadTest, XMLAttributeAndChild )
{
    using sw::Requirement;
    sw::XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( "<Unit hp=\"12\" speed=\"1.5\" flying=\"yes\" name=\"Orc\" bad=\"twelve\" huge=\"-3\"><Armor>4</Armor><Broken>x</Broken></Unit>" ) );
    const sw::XMLNode unit = doc.getRoot( "Unit" );
    SW_REQUIRE_TRUE( unit.isValid() );

    sw::ValidationContext    context( "unit.xml" );
    sw::optional<int32>      hp;
    sw::optional<float32>    speed;
    sw::optional<bool>       flying;
    sw::optional<sw::string> name;
    sw::optional<int32>      armor;
    SW_EXPECT_TRUE( unit.readAttribute( "hp", Requirement::Required, hp, context ) );
    SW_EXPECT_EQUAL( 12, hp.value_or( 0 ) );
    SW_EXPECT_TRUE( unit.readAttribute( "speed", Requirement::Required, speed, context ) );
    SW_EXPECT_NEAR( 1.5f, speed.value_or( 0.0f ), 1e-6 );
    SW_EXPECT_TRUE( unit.readAttribute( "flying", Requirement::Required, flying, context ) );
    SW_EXPECT_TRUE( flying.value_or( false ) );
    SW_EXPECT_TRUE( unit.readAttribute( "name", Requirement::Required, name, context ) );
    SW_EXPECT_EQUAL( sw::string( "Orc" ), name.value_or( sw::string{} ) );
    SW_EXPECT_TRUE( unit.readChild( "Armor", Requirement::Required, armor, context ) );
    SW_EXPECT_EQUAL( 4, armor.value_or( 0 ) );

    sw::optional<int32> maybe;
    SW_EXPECT_TRUE( unit.readAttribute( "missing", Requirement::Optional, maybe, context ) );
    SW_EXPECT_FALSE( maybe.has_value() );
    SW_EXPECT_TRUE( unit.readAttribute( "hp", Requirement::Optional, maybe, context ) );
    SW_EXPECT_EQUAL( 12, maybe.value_or( 0 ) );
    SW_EXPECT_TRUE( context.getIssues().empty() );

    sw::optional<uint32> huge;
    SW_EXPECT_FALSE( unit.readAttribute( "missing", Requirement::Required, maybe, context ) );
    SW_EXPECT_FALSE( unit.readAttribute( "bad", Requirement::Required, maybe, context ) );
    SW_EXPECT_FALSE( unit.readAttribute( "huge", Requirement::Required, huge, context ) ); // 음수는 부호 없는 칸에 감기지 않는다
    SW_EXPECT_FALSE( huge.has_value() );
    SW_EXPECT_FALSE( unit.readAttribute( "bad", Requirement::Optional, maybe, context ) );
    SW_EXPECT_FALSE( maybe.has_value() );
    sw::optional<int32> child;
    SW_EXPECT_FALSE( unit.readChild( "Broken", Requirement::Optional, child, context ) );
    SW_EXPECT_FALSE( unit.readChild( "Shield", Requirement::Required, child, context ) );

    // 없음 둘(missing · Shield), 속성 형식 셋(bad · huge · bad), 자식 형식 하나(Broken) — 로그 id 가 결과의 id 다.
    const sw::vector<sw::ValidationIssue>& listIssue = context.getIssues();
    SW_REQUIRE_EQUAL( 6u, static_cast<uint32>( listIssue.size() ) );
    SW_EXPECT_EQUAL( sw::string( "Xml.MissingRequired" ), sw::string( listIssue[0]._pLogID ) );
    SW_EXPECT_EQUAL( sw::string( "Xml.AttributeTypeMismatch" ), sw::string( listIssue[1]._pLogID ) );
    SW_EXPECT_EQUAL( sw::string( "Xml.AttributeTypeMismatch" ), sw::string( listIssue[2]._pLogID ) );
    SW_EXPECT_EQUAL( sw::string( "Xml.AttributeTypeMismatch" ), sw::string( listIssue[3]._pLogID ) );
    SW_EXPECT_EQUAL( sw::string( "Xml.ChildTypeMismatch" ), sw::string( listIssue[4]._pLogID ) );
    SW_EXPECT_EQUAL( sw::string( "Xml.MissingRequired" ), sw::string( listIssue[5]._pLogID ) );
    SW_EXPECT_TRUE( context.hasError() );
}

/**
 * @brief [RequiredOptionalReadTest] JSON 의 null 은 없음이고, 정수는 실수 칸에 읽히며, 선택 읽기도 타입이 다르면 false 다
 */
SW_TEST_CASE( RequiredOptionalReadTest, JSONNullIsAbsentAndIntegerReadsAsFloat )
{
    sw::JSONDocument doc;
    SW_REQUIRE_TRUE( doc.parse( R"({ "count": 3, "ratio": 0.25, "fraction": 1.5, "text": "7", "none": null })" ) );
    using sw::Requirement;
    const sw::JSONValue root  = doc.getRoot();
    float32             ratio = 0.0f;
    float32             count = 0.0f;
    SW_EXPECT_TRUE( root.readMember( "ratio", Requirement::Required, ratio ) );
    SW_EXPECT_TRUE( root.readMember( "count", Requirement::Required, count ) );
    SW_EXPECT_NEAR( 0.25f, ratio, 1e-6 );
    SW_EXPECT_NEAR( 3.0f, count, 1e-6 ); // 정수는 실수 칸에 읽힌다

    int32 number = 5;
    SW_EXPECT_TRUE( root.readMember( "none", Requirement::Optional, number ) );
    SW_EXPECT_EQUAL( 5, number );
    SW_EXPECT_LOG( "JSON.MissingRequired" );
    SW_EXPECT_FALSE( root.readMember( "none", Requirement::Required, number ) ); // null 은 없음이다

    bool bFlag = false;
    SW_EXPECT_LOG( "JSON.WrongType" );
    SW_EXPECT_FALSE( root.readMember( "text", Requirement::Required, number ) ); // 글로 쓴 숫자는 숫자가 아니다
    SW_EXPECT_FALSE( root.readMember( "count", Requirement::Required, bFlag ) );
    SW_EXPECT_FALSE( root.readMember( "fraction", Requirement::Optional, number ) );
    SW_EXPECT_EQUAL( 5, number );
}

SW_TEST_FILE_END()
