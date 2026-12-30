// GameDataCurveTest — 게임 데이터의 곡선 키(`<Key>`)는 `FloatCurveKey` 의 칸으로 읽는다. 속성 이름의 원본은 리플렉션 하나다.
#include "pch.h"

#include "Engine/Data/Curve/FloatCurve.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/CurveDef.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ValidationContextTestAccess.h"

SW_TEST_FILE_BEGIN( TestGameDataCurve )

using namespace sw;

namespace
{
    [[nodiscard]] bool readCurve( const XMLNode& node, FloatCurve& outCurve, ValidationContext& context )
    {
        const auto [def, bRead] = GameDataXML::readLeafDef<CurveDef>( node, context );
        return def.rebuildCurve( 0.0f, outCurve, context ) && bRead;
    }
} // namespace

/** @brief [GameDataCurveTest] 키 칸은 `FloatCurveKey` 에서 나온다: 보간을 적지 않으면 직선, 열거 이름으로 고른다. 빠진 값 · 최솟값 아래 · 모르는 속성은 오류이고 곡선은 빈다 */
SW_TEST_CASE( GameDataCurveTest, KeyAttributesComeFromFloatCurveKey )
{
    XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( R"(<Curve><Key time="0" value="0.5"/><Key time="10" value="2" interpolation="Constant"/></Curve>)" ) );
    FloatCurve        curve;
    ValidationContext context;
    SW_REQUIRE_TRUE( readCurve( document.getRoot( "Curve" ), curve, context ) );
    SW_REQUIRE_EQUAL( curve._listKey.size(), size_t{ 2 } );
    SW_EXPECT_TRUE( curve._listKey[0]._interpolation == CurveInterpolation::Linear );
    SW_EXPECT_TRUE( curve._listKey[1]._interpolation == CurveInterpolation::Constant );
    SW_EXPECT_NEAR( curve._listKey[1]._value, 2.0f, 1.0e-6f );

    XMLDocument broken;
    SW_REQUIRE_TRUE( broken.parse( R"(<Curve><Key time="0"/><Key time="1" value="-1"/><Key time="2" value="1" scale="1"/></Curve>)" ) );
    ValidationContext brokenContext;
    SW_EXPECT_FALSE( readCurve( broken.getRoot( "Curve" ), curve, brokenContext ) );
    SW_EXPECT_TRUE( curve._listKey.empty() );
    SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( brokenContext, "XMLFields.RequiredFieldMissing" ), uint32{ 1 } );
    SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( brokenContext, "GameData.CurveKeyBelowMinimum" ), uint32{ 1 } );
    SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( brokenContext, "XMLFields.UnknownField" ), uint32{ 1 } );
}

/** @brief [GameDataCurveTest] 곡선 원소의 속성은 오류다 — 키를 `<Curve>` 에 바로 적은 표가 곡선 없이 읽히지 않는다 */
SW_TEST_CASE( GameDataCurveTest, CurveElementTakesNoAttributes )
{
    XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( R"(<Curve time="0" scale="0.5"/>)" ) );
    FloatCurve        curve;
    ValidationContext context;
    SW_EXPECT_FALSE( readCurve( document.getRoot( "Curve" ), curve, context ) );
}

SW_TEST_FILE_END()
