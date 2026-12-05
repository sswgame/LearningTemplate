// StatBlockTest — 속성 읽기(`readAttributes`)는 건너뛸 이름만 빼고 모든 속성이 유한한 숫자여야 한다.
#include "pch.h"

#include "Engine/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"

using namespace sw;

/** @brief [StatBlockTest] 건너뛸 이름은 대소문자와 상관없이 빼고, 나머지 숫자 속성을 능력치로 더한다 */
SW_TEST_CASE( StatBlockTest, ReadAttributesSkipsOnlyListedNames )
{
    XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( R"(<Cost ID="tower" gold="10" wood="-2.5"/>)" ) );
    StatBlock         stats;
    ValidationContext context( "test" );
    SW_EXPECT_TRUE( stats.readAttributes( document.getRoot( "Cost" ), context, { "id" } ) );
    SW_EXPECT_FALSE( context.hasError() );
    SW_EXPECT_EQUAL( size_t( 2 ), stats.getCount() );
    SW_EXPECT_EQUAL( 10.0f, stats.getValue( hashed_string( "gold" ) ) );
    SW_EXPECT_EQUAL( -2.5f, stats.getValue( hashed_string( "wood" ) ) );
}

/** @brief [StatBlockTest] 숫자가 아니거나 유한하지 않은 속성은 오류이고 더하지 않는다. 오타(`1O`)가 비용 0 으로 바뀌지 않는다 */
SW_TEST_CASE( StatBlockTest, ReadAttributesRejectsNonNumbers )
{
    SW_EXPECT_LOG( "StatBlock.AttributeNotNumber" );
    XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( R"(<Cost gold="1O" wood="inf" stone="3"/>)" ) );
    StatBlock         stats;
    ValidationContext context( "test" );
    SW_EXPECT_FALSE( stats.readAttributes( document.getRoot( "Cost" ), context ) );
    SW_EXPECT_EQUAL( 2u, context.countWithLogID( "StatBlock.AttributeNotNumber" ) );
    (void)context.report();
    SW_EXPECT_EQUAL( size_t( 1 ), stats.getCount() );
    SW_EXPECT_FALSE( stats.hasValue( hashed_string( "gold" ) ) );
}
