#include "pch.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Kits/Genre/Simulation/RestaurantSim/RestaurantCatalog.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRestaurantDishParams )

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
    sw::ValidationContext context( "test" );
    auto [dish, bDishRead] = XMLFields::readProperties<DishDef>( document.getRoot(), context );
    SW_REQUIRE_TRUE( bDishRead );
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
    sw::ValidationContext context( "test" );
    SW_EXPECT_FALSE( XMLFields::readProperties<DishDef>( document.getRoot(), context )._bValid );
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
    sw::ValidationContext context( "test" );
    SW_EXPECT_FALSE( XMLFields::readProperties<DishDef>( document.getRoot(), context )._bValid );
    (void)context.report();
}

SW_TEST_FILE_END()
