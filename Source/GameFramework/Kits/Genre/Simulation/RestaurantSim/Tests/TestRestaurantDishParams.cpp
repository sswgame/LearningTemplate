#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "GameFramework/Kits/Genre/Simulation/RestaurantSim/RestaurantCatalog.h"

using namespace sw;

namespace
{
    constexpr const utf8* kDishHead = "<Dish id=\"d\" name=\"D\" recipe=\"r\" ";
} // namespace

// 수 목록 칸도 속성 하나에 낱말을 잇는다.
SW_TEST_CASE( XMLFieldsNumberListTest, ReadsEveryToken )
{
    XMLDocument                              document;
    StringBuilder<constant::buffer::kMax256> text;
    text.appendFormat( "%#quality=\"3, 1;2\"/>", kDishHead );
    SW_REQUIRE_TRUE( document.parse( text.view() ) );
    DishDef               dish;
    sw::ValidationContext context( "test" );
    SW_REQUIRE_TRUE( XMLFields::readProperties( document.getRoot(), dish, context ) );
    (void)context.report();
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( dish._listQualityLevel.size() ) );
    SW_EXPECT_EQUAL( 3, dish._listQualityLevel[0] );
    SW_EXPECT_EQUAL( 2, dish._listQualityLevel[2] );
}

// 범위는 원소마다 본다 — 목록 안의 값 하나가 벗어나도 오류다.
SW_TEST_CASE( XMLFieldsNumberListTest, RejectsAnElementOutOfRange )
{
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    XMLDocument                              document;
    StringBuilder<constant::buffer::kMax256> text;
    text.appendFormat( "%#quality=\"1, 0\"/>", kDishHead );
    SW_REQUIRE_TRUE( document.parse( text.view() ) );
    DishDef               dish;
    sw::ValidationContext context( "test" );
    SW_EXPECT_FALSE( XMLFields::readProperties( document.getRoot(), dish, context ) );
    (void)context.report();
}

// 읽지 못한 낱말은 건너뛰지 않고 오류다.
SW_TEST_CASE( XMLFieldsNumberListTest, RejectsAnUnreadableToken )
{
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    XMLDocument                              document;
    StringBuilder<constant::buffer::kMax256> text;
    text.appendFormat( "%#quality=\"1, x\"/>", kDishHead );
    SW_REQUIRE_TRUE( document.parse( text.view() ) );
    DishDef               dish;
    sw::ValidationContext context( "test" );
    SW_EXPECT_FALSE( XMLFields::readProperties( document.getRoot(), dish, context ) );
    (void)context.report();
}
