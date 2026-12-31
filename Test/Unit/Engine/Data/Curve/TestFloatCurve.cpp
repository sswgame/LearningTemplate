#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Curve/FloatCurve.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFloatCurve )

using namespace sw;

namespace
{
    constexpr float32 kCurveTolerance = MathUtil::kLooseEpsilon;

    /** @brief 키 둘((0, 0) · (2, 4))에 보간 하나를 단 커브입니다. */
    FloatCurve makeTwoKeys( CurveInterpolation interpolation )
    {
        FloatCurve curve;
        curve.addKey( 0.0f, 0.0f, interpolation );
        curve.addKey( 2.0f, 4.0f, interpolation );
        return curve;
    }
} // namespace

/**
 * @brief [FloatCurveTest] 키가 없으면 대체값, 첫 키 앞 · 끝 키 뒤는 끝 값이다
 */
SW_TEST_CASE( FloatCurveTest, EmptyUsesFallbackAndEndsHold )
{
    FloatCurve empty;
    SW_EXPECT_FALSE( empty.evaluate( 1.0f ).has_value() );
    const FloatCurve curve = makeTwoKeys( CurveInterpolation::Linear );
    SW_EXPECT_NEAR( 0.0f, curve.evaluate( -5.0f ).value(), kCurveTolerance );
    SW_EXPECT_NEAR( 4.0f, curve.evaluate( 9.0f ).value(), kCurveTolerance );
}

/**
 * @brief [FloatCurveTest] Constant 는 앞 키 값, Linear 는 직선이다
 */
SW_TEST_CASE( FloatCurveTest, ConstantAndLinear )
{
    const FloatCurve constant = makeTwoKeys( CurveInterpolation::Constant );
    SW_EXPECT_NEAR( 0.0f, constant.evaluate( 1.5f ).value(), kCurveTolerance );
    const FloatCurve linear = makeTwoKeys( CurveInterpolation::Linear );
    SW_EXPECT_NEAR( 1.0f, linear.evaluate( 0.5f ).value(), kCurveTolerance );
    SW_EXPECT_NEAR( 3.0f, linear.evaluate( 1.5f ).value(), kCurveTolerance );
}

/**
 * @brief [FloatCurveTest] Cubic 은 에르미트다 — 접선이 0 이면 가운데가 평균이고, 접선을 주면 손으로 센 값과 같다
 */
SW_TEST_CASE( FloatCurveTest, CubicIsHermite )
{
    FloatCurve curve = makeTwoKeys( CurveInterpolation::Cubic );
    // 끝 키 둘의 자동 접선은 평평(0)이다 — 가운데는 (0 + 4) / 2, 1/4 지점은 h01(0.25) × 4 = 0.15625 × 4.
    SW_EXPECT_NEAR( 2.0f, curve.evaluate( 1.0f ).value(), kCurveTolerance );
    SW_EXPECT_NEAR( 0.625f, curve.evaluate( 0.5f ).value(), kCurveTolerance );
    // 접선 1 · 1, t = 0.25: h10 = 0.140625, h01 = 0.15625, h11 = -0.046875 → 0.140625 × 2 + 0.15625 × 4 - 0.046875 × 2 = 0.8125.
    curve._listKey[0]._bAutoTangent  = false;
    curve._listKey[0]._leaveTangent  = 1.0f;
    curve._listKey[1]._bAutoTangent  = false;
    curve._listKey[1]._arriveTangent = 1.0f;
    SW_EXPECT_NEAR( 2.0f, curve.evaluate( 1.0f ).value(), kCurveTolerance );
    SW_EXPECT_NEAR( 0.8125f, curve.evaluate( 0.5f ).value(), kCurveTolerance );
}

/**
 * @brief [FloatCurveTest] 가운데 키의 자동 접선은 이웃 기울기를 넘침 한도(양옆 구간 기울기의 3 배)로 묶은 값, 끝 키는 평평하다 · addKey 는 시각 순 자리에 넣는다
 */
SW_TEST_CASE( FloatCurveTest, AutoTangentsAndKeyOrder )
{
    FloatCurve curve;
    curve.addKey( 0.0f, 0.0f );
    curve.addKey( 4.0f, 8.0f );
    const uint32 middle = curve.addKey( 2.0f, 1.0f );
    SW_REQUIRE_EQUAL( middle, 1u );
    SW_REQUIRE_EQUAL( curve._listKey.size(), size_t{ 3 } );
    // 이웃 기울기는 (8 - 0) / 4 = 2 지만 앞 구간 기울기가 0.5 라 3 × 0.5 = 1.5 로 묶인다 — 2 면 첫 구간이 0 아래로 넘친다
    SW_EXPECT_NEAR( 1.5f, curve._listKey[1]._leaveTangent, kCurveTolerance );
    SW_EXPECT_NEAR( 1.5f, curve._listKey[1]._arriveTangent, kCurveTolerance );
    SW_EXPECT_NEAR( 0.0f, curve._listKey[0]._leaveTangent, kCurveTolerance );
    SW_EXPECT_NEAR( 0.0f, curve._listKey[2]._arriveTangent, kCurveTolerance );
}

/**
 * @brief [FloatCurveTest] JSON 왕복이 키를 그대로 둔다(`_listKey` 는 JSON 배열)
 */
SW_TEST_CASE( FloatCurveTest, JSONRoundTrip )
{
    FloatCurve source                 = makeTwoKeys( CurveInterpolation::Linear );
    source._listKey[1]._bAutoTangent  = false;
    source._listKey[1]._arriveTangent = -3.5f;
    const string json                 = JSONSerializer::serialize( &source, *FloatCurve::StaticType() ).value();
    SW_EXPECT_TRUE( json.find( "\"_listKey\":[" ) != string::npos );
    FloatCurve parsed;
    SW_REQUIRE_TRUE( JSONSerializer::deserialize( &parsed, *FloatCurve::StaticType(), json ).isRead() );
    SW_REQUIRE_EQUAL( parsed._listKey.size(), size_t{ 2 } );
    SW_EXPECT_NEAR( 2.0f, parsed._listKey[1]._time, kCurveTolerance );
    SW_EXPECT_NEAR( -3.5f, parsed._listKey[1]._arriveTangent, kCurveTolerance );
    SW_EXPECT_TRUE( parsed._listKey[1]._interpolation == CurveInterpolation::Linear );
    SW_EXPECT_FALSE( parsed._listKey[1]._bAutoTangent );
}

/** @brief [FloatCurveTest] 키 뷰로 구한 값은 `evaluate` 와 같다 — 가운데 구간의 뷰는 그 키들만으로 잰다(입자 시뮬레이션이 뷰를 한 번 꺼내 되풀이해 부른다) */
SW_TEST_CASE( FloatCurveTest, KeyViewEvaluatesTheSameValue )
{
    FloatCurve curve;
    curve.addKey( 0.0f, 1.0f, CurveInterpolation::Linear );
    curve.addKey( 1.0f, 3.0f, CurveInterpolation::Cubic );
    curve.addKey( 2.0f, 2.0f, CurveInterpolation::Constant );
    curve.addKey( 4.0f, 6.0f, CurveInterpolation::Linear );
    const span<const FloatCurveKey> listKey = curve._listKey;
    for ( const float32 time : { -1.0f, 0.0f, 0.5f, 1.0f, 1.25f, 2.0f, 3.0f, 4.0f, 5.0f } )
    {
        const optional<float32> value = FloatCurve::evaluateKeys( listKey, time );
        SW_REQUIRE_TRUE( value.has_value() );
        SW_EXPECT_EQUAL( *curve.evaluate( time ), *value );
    }
    SW_EXPECT_EQUAL( 2.0f, FloatCurve::evaluateKeys( listKey.first( 2 ), 0.5f ).value() );
    SW_EXPECT_EQUAL( 3.0f, FloatCurve::evaluateKeys( listKey.first( 2 ), 5.0f ).value() );
    SW_EXPECT_FALSE( FloatCurve::evaluateKeys( span<const FloatCurveKey>{}, 0.5f ).has_value() );
}

/** @brief [FloatCurveTest] NaN 시간은 첫 키 값이다 — 키 하나짜리 커브도 범위 밖을 읽지 않는다 */
SW_TEST_CASE( FloatCurveTest, NaNTimeHoldsTheFirstKey )
{
    const float32 kNaN = std::numeric_limits<float32>::quiet_NaN();
    FloatCurve    single;
    single.addKey( 1.0f, 7.0f, CurveInterpolation::Linear );
    const optional<float32> singleValue = single.evaluate( kNaN );
    SW_REQUIRE_TRUE( singleValue.has_value() );
    SW_EXPECT_EQUAL( 7.0f, *singleValue );
    const optional<float32> pairValue = makeTwoKeys( CurveInterpolation::Linear ).evaluate( kNaN );
    SW_REQUIRE_TRUE( pairValue.has_value() );
    SW_EXPECT_EQUAL( 0.0f, *pairValue );
}

SW_TEST_FILE_END()
