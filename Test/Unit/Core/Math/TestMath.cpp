// Math — float2/3/4 · double3 · float4x4 · quaternion 연산, TRS · 역행렬 · 분해, 투영의 폭 0 보호, 방향 변환, MathUtil 상수 · 함수, xorshift32 · splitmix64 · 결정적 난수 수열, 운영체제 난수.
#include "pch.h"

#include "Core/Hash/RandomMix.h"
#include "Core/Math/AABB.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/ImageSample.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Ray.h"
#include "Core/Math/SecureRandom.h"
#include "Core/Math/Noise.h"
#include "Core/Math/VectorMath.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestMath )

using namespace sw;

// roundUpToPowerOfTwo: 0 · 1 은 1, 2의 거듭제곱은 그대로, 사이 값은 위로, 담기지 않으면 0.
static_assert( MathUtil::roundUpToPowerOfTwo( 0u ) == 1u && MathUtil::roundUpToPowerOfTwo( 1u ) == 1u && MathUtil::roundUpToPowerOfTwo( 3000u ) == 4096u, "rounds up" );
static_assert( MathUtil::roundUpToPowerOfTwo( 4096u ) == 4096u && MathUtil::roundUpToPowerOfTwo( ( 1u << 31 ) + 1u ) == 0u, "keeps powers, 0 on overflow" );
static_assert( MathUtil::roundUpToPowerOfTwo( ( uint64{ 1 } << 40 ) | 1u ) == ( uint64{ 1 } << 41 ) && MathUtil::roundUpToPowerOfTwo( uint8{ 129 } ) == uint8{ 0 }, "every unsigned width" );
static_assert( MathUtil::wrapIndex( 4, 5 ) == 4 && MathUtil::wrapIndex( 5, 5 ) == 0 && MathUtil::wrapIndex( -1, 5 ) == 4 && MathUtil::wrapIndex( -11, 5 ) == 4, "wraps both ways" );

/** @brief [MathTest] wrapAngle 은 범위 안은 그대로, 큰 값은 [−π, π] 로, 유한하지 않은 값은 NaN 으로 곧바로 돌려준다(예전에는 무한대 · 1e10 에서 반복이 끝나지 않았다) */
SW_TEST_CASE( MathTest, WrapAngleEndsForHugeAndNonFiniteValues )
{
    SW_EXPECT_EQUAL( 1.0f, MathUtil::wrapAngle( 1.0f ) );
    SW_EXPECT_EQUAL( MathUtil::kPi, MathUtil::wrapAngle( MathUtil::kPi ) );
    SW_EXPECT_NEAR( -MathUtil::kPi + 0.5f, MathUtil::wrapAngle( MathUtil::kPi + 0.5f ), 1e-5 );
    const float32 huge = MathUtil::wrapAngle( 1e10f );
    SW_EXPECT_TRUE( -MathUtil::kPi <= huge && huge <= MathUtil::kPi );
    SW_EXPECT_TRUE( MathUtil::isNan( MathUtil::wrapAngle( std::numeric_limits<float32>::infinity() ) ) );
    SW_EXPECT_TRUE( MathUtil::isNan( MathUtil::wrapAngle( std::numeric_limits<float32>::quiet_NaN() ) ) );
}

/** @brief [MathTest] roundToIntClamped 는 범위 안은 반올림, 범위 밖 · 무한대는 끝, NaN 은 아래 끝이다 — 범위 밖 실수를 정수로 바꾸지 않는다 */
SW_TEST_CASE( MathTest, RoundToIntClampedSaturatesBeforeConverting )
{
    SW_EXPECT_EQUAL( 3, MathUtil::roundToIntClamped<int32>( 2.6f, -10, 10 ) );
    SW_EXPECT_EQUAL( -3, MathUtil::roundToIntClamped<int32>( -2.6f, -10, 10 ) );
    SW_EXPECT_EQUAL( 127, MathUtil::roundToIntClamped<int32>( 1.0e20f, -127, 127 ) );
    SW_EXPECT_EQUAL( -127, MathUtil::roundToIntClamped<int32>( -1.0e20f, -127, 127 ) );
    SW_EXPECT_EQUAL( MathUtil::kMaxInt32, MathUtil::roundToIntClamped<int32>( std::numeric_limits<float32>::infinity(), 0, MathUtil::kMaxInt32 ) );
    SW_EXPECT_EQUAL( 0, MathUtil::roundToIntClamped<int32>( std::numeric_limits<float32>::quiet_NaN(), 0, MathUtil::kMaxInt32 ) );
}

/** @brief [MathTest] roundToIntClamped 는 범위 안은 roundToInt 와 같고, 범위 밖 · 무한은 끝값으로 자른다(float 로 옮긴 int32 최대 2^31 도 끝값) */
SW_TEST_CASE( MathTest, RoundToIntClampedCoversTheWholeType )
{
    SW_EXPECT_EQUAL( 3, MathUtil::roundToIntClamped<int32>( 2.5f ) );
    SW_EXPECT_EQUAL( -3, MathUtil::roundToIntClamped<int32>( -2.5f ) );
    SW_EXPECT_EQUAL( std::numeric_limits<int32>::max(), MathUtil::roundToIntClamped<int32>( 2147483648.0f ) );
    SW_EXPECT_EQUAL( std::numeric_limits<int32>::max(), MathUtil::roundToIntClamped<int32>( 1.0e30f ) );
    SW_EXPECT_EQUAL( std::numeric_limits<int32>::min(), MathUtil::roundToIntClamped<int32>( -std::numeric_limits<float32>::infinity() ) );
    SW_EXPECT_EQUAL( std::numeric_limits<int64>::max(), MathUtil::roundToIntClamped<int64>( 1.0e30 ) );
    SW_EXPECT_EQUAL( 2147483647, MathUtil::roundToIntClamped<int32>( 2147483647.0 ) ); // float64 는 int32 끝값을 그대로 담는다
}

/** @brief [MathTest] floorToIntClamped 는 범위 안은 내림, 범위 밖 · 무한대는 끝, NaN 은 아래 끝이다. 값 노이즈 · 텍셀 샘플 · 색상 구간이 실수에서 칸을 셀 때 쓴다 */
SW_TEST_CASE( MathTest, FloorToIntClampedSaturatesBeforeConverting )
{
    SW_EXPECT_EQUAL( 2, MathUtil::floorToIntClamped<int32>( 2.9f, -10, 10 ) );
    SW_EXPECT_EQUAL( -3, MathUtil::floorToIntClamped<int32>( -2.1f, -10, 10 ) );
    SW_EXPECT_EQUAL( 10, MathUtil::floorToIntClamped<int32>( 1.0e20f, -10, 10 ) );
    SW_EXPECT_EQUAL( -10, MathUtil::floorToIntClamped<int32>( -std::numeric_limits<float32>::infinity(), -10, 10 ) );
    SW_EXPECT_EQUAL( -10, MathUtil::floorToIntClamped<int32>( std::numeric_limits<float32>::quiet_NaN(), -10, 10 ) );
    SW_EXPECT_EQUAL( std::numeric_limits<int32>::max(), MathUtil::floorToIntClamped<int32>( 2147483648.0f, std::numeric_limits<int32>::min(), std::numeric_limits<int32>::max() ) );
    SW_EXPECT_EQUAL( 0u, MathUtil::floorToIntClamped<uint32>( -0.5f, 0u, 7u ) );

    // 값 노이즈는 NaN · 큰 좌표에서도 정해진 값을 낸다(정수 변환이 정의되지 않은 동작이던 자리)
    const float32 nanValue = Noise::sampleValue( std::numeric_limits<float32>::quiet_NaN(), 0.0f, 7u );
    SW_EXPECT_TRUE( MathUtil::isNan( nanValue ) || ( -1.0f <= nanValue && nanValue <= 1.0f ) );
    SW_EXPECT_TRUE( MathUtil::isFinite( Noise::sampleValue3D( float3{ 1.0e20f, -1.0e20f, 0.5f }, 7u ) ) );
}

/** @brief [MathTest] snapToStep 은 가장 가까운 배수(반쯤은 0 에서 먼 쪽)이고 걸음이 0 이하면 그대로다. roundToFraction 은 1 / n 의 배수, isWithinDistance 는 경계를 안으로 친다 */
SW_TEST_CASE( MathTest, SnapToStepRoundToFractionAndWithinDistance )
{
    SW_EXPECT_EQUAL( 1.5f, MathUtil::snapToStep( 1.6f, 0.5f ) );
    SW_EXPECT_EQUAL( -1.5f, MathUtil::snapToStep( -1.25f, 0.5f ) );
    SW_EXPECT_EQUAL( 1.6f, MathUtil::snapToStep( 1.6f, 0.0f ) );
    SW_EXPECT_EQUAL( 30.0, MathUtil::snapToStep( 37.0, 15.0 ) );
    SW_EXPECT_EQUAL( 0.123f, MathUtil::roundToFraction( 0.12345f, 1000.0f ) );
    SW_EXPECT_EQUAL( -2.5, MathUtil::roundToFraction( -2.49, 2.0 ) );
    SW_EXPECT_TRUE( float2::isWithinDistance( float2{ 0.0f, 0.0f }, float2{ 3.0f, 4.0f }, 5.0f ) );
    SW_EXPECT_FALSE( float2::isWithinDistance( float2{ 0.0f, 0.0f }, float2{ 3.0f, 4.0f }, 4.9f ) );
}

/** @brief [MathTest] normalizedOr 는 길이가 문턱 이하이거나 유한하지 않으면 대신값을, 아니면 단위 벡터를 낸다 */
SW_TEST_CASE( MathTest, NormalizeOrFallsBackForShortOrNonFiniteVectors )
{
    const float3 unit = float3( 3.0f, 0.0f, 4.0f ).normalizedOr( float3::UnitY, MathUtil::kEpsilon );
    SW_EXPECT_NEAR( 0.6f, unit._x, 1e-6 );
    SW_EXPECT_NEAR( 0.8f, unit._z, 1e-6 );
    const float3 zero      = float3::Zero.normalizedOr( float3::UnitY, MathUtil::kEpsilon );
    const float3 atLimit   = float3( 0.01f, 0.0f, 0.0f ).normalizedOr( float3::UnitY, 0.01f ); // 문턱과 같으면 방향이 없다
    const float3 nonFinite = float3( std::numeric_limits<float32>::infinity(), 0.0f, 0.0f ).normalizedOr( float3::UnitY, MathUtil::kEpsilon );
    SW_EXPECT_TRUE( zero == float3::UnitY );
    SW_EXPECT_TRUE( atLimit == float3::UnitY );
    SW_EXPECT_TRUE( nonFinite == float3::UnitY );
    const float2 flat = float2( 0.0f, -2.0f ).normalizedOr( float2::UnitX, 1.0e-2f );
    const float2 tiny = float2( 0.001f, 0.0f ).normalizedOr( float2::UnitY, 1.0e-2f );
    SW_EXPECT_NEAR( -1.0f, flat._y, 1e-6 );
    SW_EXPECT_TRUE( tiny == float2::UnitY );
}

// ------------------------------------------------------------------------------
// 1) Core_Math — float2/3/4·행렬·쿼터니언·MathUtil
// ------------------------------------------------------------------------------
/**
 * @brief [MathTest] float2 전체
 */
SW_TEST_CASE( MathTest, Float2FullTest )
{

    sw::float2 v0;
    SW_EXPECT_NEAR( 0.0f, v0._x, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, v0._y, 1e-4f );

    sw::float2 vScalar( 5.0f );
    SW_EXPECT_NEAR( 5.0f, vScalar._x, 1e-4f );
    SW_EXPECT_NEAR( 5.0f, vScalar._y, 1e-4f );

    sw::float2 vComp( 3.0f, 4.0f );
    SW_EXPECT_NEAR( 3.0f, vComp._x, 1e-4f );
    SW_EXPECT_NEAR( 4.0f, vComp._y, 1e-4f );

    float32    arr[2] = { 1.0f, 2.0f };
    sw::float2 vArr( arr );
    SW_EXPECT_NEAR( 1.0f, vArr._x, 1e-4f );
    SW_EXPECT_NEAR( 2.0f, vArr._y, 1e-4f );

    SW_EXPECT_NEAR( 5.0f, vComp.getLength(), 1e-4f );
    SW_EXPECT_NEAR( 25.0f, vComp.getLengthSquared(), 1e-4f );

    const sw::float2 constVComp  = vComp;
    sw::float2       vNormalized = constVComp.normalized();
    SW_EXPECT_NEAR( 0.6f, vNormalized._x, 1e-4f );
    SW_EXPECT_NEAR( 0.8f, vNormalized._y, 1e-4f );

    sw::float2 vMutable = vComp;
    vMutable            = vMutable.normalized();
    SW_EXPECT_NEAR( 1.0f, vMutable.getLength(), 1e-4f );

    SW_EXPECT_NEAR( 11.0f, vComp.dot( sw::float2( 1.0f, 2.0f ) ), 1e-4f );

    sw::float2 clampedValue = vComp.clamped( sw::float2( 0.0f, 0.0f ), sw::float2( 3.5f, 3.5f ) );
    SW_EXPECT_NEAR( 3.0f, clampedValue._x, 1e-4f );
    SW_EXPECT_NEAR( 3.5f, clampedValue._y, 1e-4f );

    SW_EXPECT_NEAR( 5.0f, sw::float2::getDistance( sw::float2( 0.0f, 0.0f ), sw::float2( 3.0f, 4.0f ) ), 1e-4f );
    SW_EXPECT_NEAR( 25.0f, sw::float2::getDistanceSquared( sw::float2( 0.0f, 0.0f ), sw::float2( 3.0f, 4.0f ) ), 1e-4f );
    // 선분 안쪽 · 양 끝 너머 · 길이 0 선분
    SW_EXPECT_NEAR( 4.0f, sw::float2::getDistanceSquaredToSegment( sw::float2( 1.0f, 2.0f ), sw::float2( 0.0f, 0.0f ), sw::float2( 4.0f, 0.0f ) ), 1e-4f );
    SW_EXPECT_NEAR( 2.0f, sw::float2::getDistanceSquaredToSegment( sw::float2( -1.0f, 1.0f ), sw::float2( 0.0f, 0.0f ), sw::float2( 4.0f, 0.0f ) ), 1e-4f );
    SW_EXPECT_NEAR( 1.0f, sw::float2::getDistanceSquaredToSegment( sw::float2( 5.0f, 0.0f ), sw::float2( 0.0f, 0.0f ), sw::float2( 4.0f, 0.0f ) ), 1e-4f );
    SW_EXPECT_NEAR( 25.0f, sw::float3::getDistanceSquaredToSegment( sw::float3( 3.0f, 4.0f, 0.0f ), sw::float3::Zero, sw::float3::Zero ), 1e-4f );
    SW_EXPECT_NEAR( 1.0f, sw::float2::getClosestPointOnSegment( sw::float2( 1.0f, 2.0f ), sw::float2( 0.0f, 0.0f ), sw::float2( 4.0f, 0.0f ) )._x, 1e-4f );
    // 두 선분: 엇갈려 지남 · 끝점끼리 · 나란함 · 한쪽이 점
    SW_EXPECT_NEAR( 4.0f, sw::float3::getDistanceSquaredBetweenSegments( sw::float3( -1.0f, 0.0f, 0.0f ), sw::float3( 1.0f, 0.0f, 0.0f ), sw::float3( 0.0f, -1.0f, 2.0f ), sw::float3( 0.0f, 1.0f, 2.0f ) ), 1e-4f );
    SW_EXPECT_NEAR( 2.0f, sw::float2::getDistanceSquaredBetweenSegments( sw::float2( 0.0f, 0.0f ), sw::float2( 1.0f, 0.0f ), sw::float2( 2.0f, 1.0f ), sw::float2( 3.0f, 1.0f ) ), 1e-4f );
    SW_EXPECT_NEAR( 1.0f, sw::float2::getDistanceSquaredBetweenSegments( sw::float2( 0.0f, 0.0f ), sw::float2( 4.0f, 0.0f ), sw::float2( 1.0f, 1.0f ), sw::float2( 3.0f, 1.0f ) ), 1e-4f );
    SW_EXPECT_NEAR( 4.0f, sw::float2::getDistanceSquaredBetweenSegments( sw::float2( 1.0f, 2.0f ), sw::float2( 1.0f, 2.0f ), sw::float2( 0.0f, 0.0f ), sw::float2( 4.0f, 0.0f ) ), 1e-4f );

    sw::float2 minV = sw::float2::min( sw::float2( 1.0f, 5.0f ), sw::float2( 2.0f, 3.0f ) );
    SW_EXPECT_NEAR( 1.0f, minV._x, 1e-4f );
    SW_EXPECT_NEAR( 3.0f, minV._y, 1e-4f );

    sw::float2 maxV = sw::float2::max( sw::float2( 1.0f, 5.0f ), sw::float2( 2.0f, 3.0f ) );
    SW_EXPECT_NEAR( 2.0f, maxV._x, 1e-4f );
    SW_EXPECT_NEAR( 5.0f, maxV._y, 1e-4f );

    sw::float2 lerpV = sw::float2::lerp( sw::float2( 0.0f, 0.0f ), sw::float2( 10.0f, 20.0f ), 0.5f );
    SW_EXPECT_NEAR( 5.0f, lerpV._x, 1e-4f );
    SW_EXPECT_NEAR( 10.0f, lerpV._y, 1e-4f );

    sw::float2 smoothV = sw::float2::smoothStep( sw::float2( 0.0f, 0.0f ), sw::float2( 10.0f, 20.0f ), 0.5f );
    SW_EXPECT_NEAR( 5.0f, smoothV._x, 1e-4f );
    SW_EXPECT_NEAR( 10.0f, smoothV._y, 1e-4f );

    sw::float2 baryV = sw::float2::barycentric( sw::float2( 0.0f, 0.0f ), sw::float2( 10.0f, 0.0f ), sw::float2( 0.0f, 10.0f ), 0.5f, 0.25f );
    SW_EXPECT_NEAR( 5.0f, baryV._x, 1e-4f );
    SW_EXPECT_NEAR( 2.5f, baryV._y, 1e-4f );

    sw::float2 catmullV = sw::float2::catmullRom( sw::float2( 0.0f ), sw::float2( 10.0f ), sw::float2( 20.0f ), sw::float2( 30.0f ), 0.5f );
    SW_EXPECT_NEAR( 15.0f, catmullV._x, 1e-4f );

    sw::float2 hermiteV = sw::float2::hermite( sw::float2( 0.0f ), sw::float2( 10.0f ), sw::float2( 20.0f ), sw::float2( 10.0f ), 0.5f );
    SW_EXPECT_NEAR( 10.0f, hermiteV._x, 1e-4f );

    sw::float2 reflV = sw::float2::reflect( sw::float2( 1.0f, -1.0f ), sw::float2( 0.0f, 1.0f ) );
    SW_EXPECT_NEAR( 1.0f, reflV._x, 1e-4f );
    SW_EXPECT_NEAR( 1.0f, reflV._y, 1e-4f );

    sw::float2 a( 2.0f, 3.0f );
    sw::float2 b( 4.0f, 5.0f );
    SW_EXPECT_TRUE( a == sw::float2( 2.0f, 3.0f ) );
    SW_EXPECT_TRUE( a != b );

    sw::float2 addV = a + b;
    SW_EXPECT_NEAR( 6.0f, addV._x, 1e-4f );
    SW_EXPECT_NEAR( 8.0f, addV._y, 1e-4f );

    sw::float2 subV = b - a;
    SW_EXPECT_NEAR( 2.0f, subV._x, 1e-4f );
    SW_EXPECT_NEAR( 2.0f, subV._y, 1e-4f );

    sw::float2 mulV = a * 2.0f;
    SW_EXPECT_NEAR( 4.0f, mulV._x, 1e-4f );
    SW_EXPECT_NEAR( 6.0f, mulV._y, 1e-4f );

    sw::float2 divV = b / 2.0f;
    SW_EXPECT_NEAR( 2.0f, divV._x, 1e-4f );
    SW_EXPECT_NEAR( 2.5f, divV._y, 1e-4f );

    sw::float2 negV = -a;
    SW_EXPECT_NEAR( -2.0f, negV._x, 1e-4f );
    SW_EXPECT_NEAR( -3.0f, negV._y, 1e-4f );
}

/**
 * @brief [MathTest] float3 전체
 */
SW_TEST_CASE( MathTest, Float3FullTest )
{

    SW_EXPECT_NEAR( 0.0f, sw::float3::Zero._x, 1e-4f );
    SW_EXPECT_NEAR( 1.0f, sw::float3::UnitX._x, 1e-4f );
    SW_EXPECT_NEAR( 1.0f, sw::float3::UnitY._y, 1e-4f );
    SW_EXPECT_NEAR( 1.0f, sw::float3::UnitZ._z, 1e-4f );

    sw::float3 v3( 1.0f, 2.0f, 2.0f );
    SW_EXPECT_NEAR( 3.0f, v3.getLength(), 1e-4f );
    SW_EXPECT_NEAR( 9.0f, v3.getLengthSquared(), 1e-4f );

    const sw::float3 constV3 = v3;
    sw::float3       vNorm   = constV3.normalized();
    SW_EXPECT_NEAR( 1.0f / 3.0f, vNorm._x, 1e-4f );

    sw::float3 v1( 1.0f, 0.0f, 0.0f );
    sw::float3 v2( 0.0f, 1.0f, 0.0f );
    SW_EXPECT_NEAR( 0.0f, v1.dot( v2 ), 1e-4f );

    sw::float3 crossV = v1.cross( v2 );
    SW_EXPECT_NEAR( 0.0f, crossV._x, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, crossV._y, 1e-4f );
    SW_EXPECT_NEAR( 1.0f, crossV._z, 1e-4f );

    SW_EXPECT_TRUE( v1.isInBounds( sw::float3( 2.0f ) ) );

    sw::float3 lerpV = sw::float3::lerp( sw::float3::Zero, sw::float3( 10.0f, 20.0f, 30.0f ), 0.5f );
    SW_EXPECT_NEAR( 5.0f, lerpV._x, 1e-4f );
    SW_EXPECT_NEAR( 10.0f, lerpV._y, 1e-4f );
    SW_EXPECT_NEAR( 15.0f, lerpV._z, 1e-4f );

    sw::float3 smoothV = sw::float3::smoothStep( sw::float3::Zero, sw::float3( 10.0f, 20.0f, 30.0f ), 0.5f );
    SW_EXPECT_NEAR( 5.0f, smoothV._x, 1e-4f );
    SW_EXPECT_NEAR( 10.0f, smoothV._y, 1e-4f );
    SW_EXPECT_NEAR( 15.0f, smoothV._z, 1e-4f );

    sw::float3 baryV = sw::float3::barycentric( sw::float3( 0.0f ), sw::float3( 10.0f, 0.0f, 0.0f ), sw::float3( 0.0f, 10.0f, 0.0f ), 0.5f, 0.25f );
    SW_EXPECT_NEAR( 5.0f, baryV._x, 1e-4f );
    SW_EXPECT_NEAR( 2.5f, baryV._y, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, baryV._z, 1e-4f );

    sw::float3 catmullV = sw::float3::catmullRom( sw::float3( 0.0f ), sw::float3( 10.0f ), sw::float3( 20.0f ), sw::float3( 30.0f ), 0.5f );
    SW_EXPECT_NEAR( 15.0f, catmullV._x, 1e-4f );

    sw::float3 hermiteV = sw::float3::hermite( sw::float3( 0.0f ), sw::float3( 10.0f ), sw::float3( 20.0f ), sw::float3( 10.0f ), 0.5f );
    SW_EXPECT_NEAR( 10.0f, hermiteV._x, 1e-4f );

    sw::float3 minV = sw::float3::min( sw::float3( 1.0f, 5.0f, 9.0f ), sw::float3( 2.0f, 3.0f, 4.0f ) );
    SW_EXPECT_NEAR( 1.0f, minV._x, 1e-4f );
    SW_EXPECT_NEAR( 3.0f, minV._y, 1e-4f );
    SW_EXPECT_NEAR( 4.0f, minV._z, 1e-4f );

    sw::float3 addV = v1 + v2;
    SW_EXPECT_NEAR( 1.0f, addV._x, 1e-4f );
    SW_EXPECT_NEAR( 1.0f, addV._y, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, addV._z, 1e-4f );

    sw::float3 mulV = v3 * 3.0f;
    SW_EXPECT_NEAR( 3.0f, mulV._x, 1e-4f );
    SW_EXPECT_NEAR( 6.0f, mulV._y, 1e-4f );
    SW_EXPECT_NEAR( 6.0f, mulV._z, 1e-4f );
}

/**
 * @brief [MathTest] float4 전체
 */
SW_TEST_CASE( MathTest, Float4FullTest )
{
    sw::float4 v0;
    SW_EXPECT_NEAR( 0.0f, v0._x, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, v0._w, 1e-4f );

    sw::float4 vComp( 1.0f, 2.0f, 3.0f, 4.0f );
    SW_EXPECT_NEAR( 1.0f, vComp._x, 1e-4f );
    SW_EXPECT_NEAR( 4.0f, vComp._w, 1e-4f );

    SW_EXPECT_NEAR( 30.0f, vComp.getLengthSquared(), 1e-4f );
    SW_EXPECT_NEAR( sw::MathUtil::sqrt( 30.0f ), vComp.getLength(), 1e-4f );

    const sw::float4 constVComp = vComp;
    sw::float4       vNorm      = constVComp.normalized();
    SW_EXPECT_NEAR( 1.0f, vNorm.getLength(), 1e-4f );

    SW_EXPECT_NEAR( 30.0f, vComp.dot( vComp ), 1e-4f );

    sw::float4 lerpV = sw::float4::lerp( sw::float4::Zero, sw::float4( 10.0f, 20.0f, 30.0f, 40.0f ), 0.5f );
    SW_EXPECT_NEAR( 5.0f, lerpV._x, 1e-4f );
    SW_EXPECT_NEAR( 20.0f, lerpV._w, 1e-4f );

    sw::float4 smoothV = sw::float4::smoothStep( sw::float4::Zero, sw::float4( 10.0f, 20.0f, 30.0f, 40.0f ), 0.5f );
    SW_EXPECT_NEAR( 5.0f, smoothV._x, 1e-4f );
    SW_EXPECT_NEAR( 20.0f, smoothV._w, 1e-4f );

    sw::float4 baryV = sw::float4::barycentric( sw::float4( 0.0f ), sw::float4( 10.0f, 0.0f, 0.0f, 0.0f ), sw::float4( 0.0f, 10.0f, 0.0f, 0.0f ), 0.5f, 0.25f );
    SW_EXPECT_NEAR( 5.0f, baryV._x, 1e-4f );
    SW_EXPECT_NEAR( 2.5f, baryV._y, 1e-4f );

    sw::float4 addV = vComp + sw::float4( 1.0f );
    SW_EXPECT_NEAR( 2.0f, addV._x, 1e-4f );
    SW_EXPECT_NEAR( 5.0f, addV._w, 1e-4f );
}

/**
 * @brief [MathTest] float4x4 전체
 */
SW_TEST_CASE( MathTest, Float4x4FullTest )
{

    sw::float4x4 identity = sw::float4x4::Identity;
    SW_EXPECT_NEAR( 1.0f, identity._11, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, identity._12, 1e-4f );
    SW_EXPECT_NEAR( 1.0f, identity.determinant(), 1e-4f );

    sw::float4x4 transM               = sw::float4x4::makeTranslation( 10.0f, 20.0f, 30.0f );
    sw::float3   extractedTranslation = transM.getTranslation();
    SW_EXPECT_NEAR( 10.0f, extractedTranslation._x, 1e-4f );
    SW_EXPECT_NEAR( 20.0f, extractedTranslation._y, 1e-4f );
    SW_EXPECT_NEAR( 30.0f, extractedTranslation._z, 1e-4f );

    sw::float4x4 scaleM = sw::float4x4::makeScale( 2.0f, 3.0f, 4.0f );
    sw::float3   scale  = scaleM.getAxisLengths();
    SW_EXPECT_NEAR( 2.0f, scale._x, 1e-4f );
    SW_EXPECT_NEAR( 3.0f, scale._y, 1e-4f );
    SW_EXPECT_NEAR( 4.0f, scale._z, 1e-4f );

    const sw::float4x4 constTransM = transM;
    sw::float4x4       transResult = constTransM.transpose();
    SW_EXPECT_NEAR( 10.0f, transResult._14, 1e-4f );

    sw::float4x4 invM          = constTransM.inverse();
    sw::float4x4 identityCheck = transM * invM;
    SW_EXPECT_NEAR( 1.0f, identityCheck._11, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, identityCheck._12, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, identityCheck._41, 1e-4f );

    sw::float4x4 projM = sw::float4x4::makePerspectiveFieldOfView( sw::MathUtil::toRadian( 60.0f ), 16.0f / 9.0f, 0.1f, 1000.0f );
    SW_EXPECT_TRUE( projM.determinant() != 0.0f );

    sw::float4x4 viewM = sw::float4x4::makeLookAt( sw::float3( 0.0f, 0.0f, -10.0f ), sw::float3::Zero, sw::float3::Up );
    SW_EXPECT_TRUE( viewM.determinant() != 0.0f );
}

/**
 * @brief [MathTest] Quaternion 전체
 */
SW_TEST_CASE( MathTest, QuaternionFullTest )
{

    sw::quaternion identity = sw::quaternion::Identity;
    SW_EXPECT_NEAR( 0.0f, identity._x, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, identity._y, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, identity._z, 1e-4f );
    SW_EXPECT_NEAR( 1.0f, identity._w, 1e-4f );
    SW_EXPECT_NEAR( 1.0f, identity.norm(), 1e-4f );

    sw::quaternion qRot = sw::quaternion::makeFromAxisAngle( sw::float3::Up, sw::MathUtil::toRadian( 90.0f ) );
    SW_EXPECT_NEAR( 1.0f, qRot.norm(), 1e-4f );

    sw::float3 forward( 0.0f, 0.0f, 1.0f );
    sw::float3 rotated = sw::float3::transform( forward, qRot );
    SW_EXPECT_NEAR( 1.0f, rotated._x, 1e-3f );
    SW_EXPECT_NEAR( 0.0f, rotated._z, 1e-3f );

    // 행렬 없이 돌린 값(`rotateVector`)은 회전 행렬을 행벡터로 곱한 값과 반올림 차이만 난다. float4 는 w 를 그대로 둔다
    const sw::quaternion qTilted   = sw::quaternion::makeFromYawPitchRoll( 0.7f, -0.4f, 1.9f );
    const sw::float3     sample    = sw::float3( 2.5f, -1.25f, 4.0f );
    const sw::float3     byMatrix  = sw::float3::transform( sample, qTilted.toMatrix() );
    const sw::float3     byRotate  = qTilted.rotateVector( sample );
    const sw::float4     rotated4D = sw::float4::transform( sw::float4( sample._x, sample._y, sample._z, 0.5f ), qTilted );
    SW_EXPECT_NEAR( byMatrix._x, byRotate._x, 1e-4f );
    SW_EXPECT_NEAR( byMatrix._y, byRotate._y, 1e-4f );
    SW_EXPECT_NEAR( byMatrix._z, byRotate._z, 1e-4f );
    SW_EXPECT_NEAR( byMatrix._x, rotated4D._x, 1e-4f );
    SW_EXPECT_EQUAL( 0.5f, rotated4D._w );

    sw::quaternion invQ    = qRot.inverse(); // const 아닌 값에서도 값을 돌려준다(제자리 판이 없다)
    sw::quaternion resultQ = qRot * invQ;
    SW_EXPECT_NEAR( 0.0f, resultQ._x, 1e-4f );
    SW_EXPECT_NEAR( 1.0f, resultQ._w, 1e-4f );

    sw::quaternion slerpQ = sw::quaternion::slerp( identity, qRot, 0.5f );
    SW_EXPECT_NEAR( 1.0f, slerpQ.norm(), 1e-4f );

    sw::quaternion qYawPitchRoll = sw::quaternion::makeFromYawPitchRoll( sw::MathUtil::toRadian( 45.0f ), 0.0f, 0.0f );
    sw::float3     euler         = qYawPitchRoll.getEulerAngles();
    SW_EXPECT_NEAR( sw::MathUtil::toRadian( 45.0f ), euler._y, 1e-3f );
}

/**
 * @brief [MathTest] MathUtil 함수 전체
 */
SW_TEST_CASE( MathTest, MathUtilFunctionsFull )
{
    float32 clamped = sw::MathUtil::clamp( 15.0f, 0.0f, 10.0f );
    SW_EXPECT_NEAR( 10.0f, clamped, 1e-4f );

    float32 saturated = sw::MathUtil::saturate( 1.5f );
    SW_EXPECT_NEAR( 1.0f, saturated, 1e-4f );
    SW_EXPECT_EQUAL( 0.0f, sw::MathUtil::saturate( std::numeric_limits<float32>::quiet_NaN() ) ); // 레이어 가중치 같은 0..1 값이 NaN 으로 남지 않는다
    SW_EXPECT_EQUAL( 0.25f, sw::MathUtil::saturate( 0.25f ) );

    float32 lerped = sw::MathUtil::lerp( 0.0f, 100.0f, 0.5f );
    SW_EXPECT_NEAR( 50.0f, lerped, 1e-4f );

    // 키 목록: 앞 · 뒤 바깥은 끝 키, 사이는 직선, 같은 시각 키가 둘이면 그 시각에는 앞 키
    struct Key
    {
        float32 _time;
        float32 _value;
    };
    const sw::vector<Key> listKey{ Key{ 0.0f, 0.0f }, Key{ 1.0f, 10.0f }, Key{ 1.0f, 20.0f }, Key{ 3.0f, 0.0f } };
    SW_EXPECT_EQUAL( 0.0f, sw::MathUtil::lerpKeys( listKey, -1.0f ) );
    SW_EXPECT_NEAR( 5.0f, sw::MathUtil::lerpKeys( listKey, 0.5f ), 1e-4f );
    SW_EXPECT_EQUAL( 10.0f, sw::MathUtil::lerpKeys( listKey, 1.0f ) );
    SW_EXPECT_NEAR( 10.0f, sw::MathUtil::lerpKeys( listKey, 2.0f ), 1e-4f );
    SW_EXPECT_EQUAL( 0.0f, sw::MathUtil::lerpKeys( listKey, 5.0f ) );

    float32 invLerp = sw::MathUtil::inverseLerp( 10.0f, 20.0f, 15.0f );
    SW_EXPECT_NEAR( 0.5f, invLerp, 1e-4f );

    float32 smoothstepValue = sw::MathUtil::smoothstep( 0.0f, 10.0f, 5.0f );
    SW_EXPECT_NEAR( 0.5f, smoothstepValue, 1e-4f );

    float32 sq = sw::MathUtil::square( 4.0f );
    SW_EXPECT_NEAR( 16.0f, sq, 1e-4f );

    float32 fractional = sw::MathUtil::frac( 3.75f );
    SW_EXPECT_NEAR( 0.75f, fractional, 1e-4f );

    uint32 aligned = sw::MathUtil::align( 13u, 8u );
    SW_EXPECT_EQUAL( 16u, aligned );

    float32 rad = sw::MathUtil::toRadian( 180.0f );
    SW_EXPECT_NEAR( sw::MathUtil::kPi, rad, 1e-4f );
}

/**
 * @brief [MathTest] min · max · clamp · isNearlyEqual 의 경계: NaN 은 min/max 의 둘째 인자로, clamp 는 그대로 나가고 isNearlyEqual 은 엄격한 `<` 다
 */
SW_TEST_CASE( MathTest, MathUtilComparisonEdges )
{
    const float32 nan = std::numeric_limits<float32>::quiet_NaN();
    SW_EXPECT_EQUAL( 0.0f, sw::MathUtil::max( nan, 0.0f ) );
    SW_EXPECT_TRUE( sw::MathUtil::isNan( sw::MathUtil::max( 0.0f, nan ) ) );
    SW_EXPECT_EQUAL( 1.0f, sw::MathUtil::min( nan, 1.0f ) );
    SW_EXPECT_TRUE( sw::MathUtil::isNan( sw::MathUtil::clamp( nan, 0.0f, 1.0f ) ) );

    SW_EXPECT_FALSE( sw::MathUtil::isNearlyEqual( 1.0f, 1.5f, 0.5f ) ); // 차이가 꼭 허용치면 같지 않다
    SW_EXPECT_TRUE( sw::MathUtil::isNearlyEqual( 1.0f, 1.25f, 0.5f ) );
    SW_EXPECT_FALSE( sw::MathUtil::isNearlyEqual( 1.0f, 1.0f, 0.0f ) );
    SW_EXPECT_FALSE( sw::MathUtil::isNearlyEqual( nan, nan ) );
    SW_EXPECT_FALSE( sw::MathUtil::isNearlyZero( 0.5f, 0.5f ) );
}

/**
 * @brief [MathTest] forEachSetBit 는 켜진 비트 번호를 낮은 쪽부터 한 번씩 넘기고, getMipExtent 는 내림 크기를 1 아래로 내리지 않는다
 */
SW_TEST_CASE( MathTest, ForEachSetBitAndMipExtent )
{
    sw::vector<uint32> listBit;
    sw::MathUtil::forEachSetBit( ( uint64{ 1 } << 63 ) | 0b1010u, [&listBit]( uint32 bit )
    { listBit.push_back( bit ); } );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listBit.size() );
    SW_EXPECT_EQUAL( 1u, listBit[0] );
    SW_EXPECT_EQUAL( 3u, listBit[1] );
    SW_EXPECT_EQUAL( 63u, listBit[2] );
    sw::MathUtil::forEachSetBit( 0u, [&listBit]( uint32 bit )
    { listBit.push_back( bit ); } );
    SW_EXPECT_EQUAL( size_t{ 3 }, listBit.size() );

    SW_EXPECT_EQUAL( 0u, sw::MathUtil::countSetBits( 0u ) );
    SW_EXPECT_EQUAL( 64u, sw::MathUtil::countSetBits( ~uint64{ 0 } ) );

    SW_EXPECT_EQUAL( 256u, sw::MathUtil::getMipExtent( 1024u, 2u ) );
    SW_EXPECT_EQUAL( 2u, sw::MathUtil::getMipExtent( 5u, 1u ) ); // 내림
    SW_EXPECT_EQUAL( 1u, sw::MathUtil::getMipExtent( 5u, 3u ) );
    SW_EXPECT_EQUAL( 1u, sw::MathUtil::getMipExtent( 0u, 0u ) );
    SW_EXPECT_EQUAL( 1u, sw::MathUtil::getMipExtent( 0xFFFFFFFFu, 40u ) );
}

/**
 * @brief [MathTest] float4x4 TRS 합성, 전치, 역행렬 및 벡터 변환 검증
 */
SW_TEST_CASE( MathTest, Matrix4x4TRSAndInversion )
{
    // 1) 이동 행렬과 벡터 변환 (Row-Major)
    const sw::float4x4 trans = sw::float4x4::makeTranslation( sw::float3( 10.0f, 20.0f, 30.0f ) );
    const sw::float4   point( 1.0f, 2.0f, 3.0f, 1.0f );
    const sw::float4   transformed = sw::float4::transform( point, trans );

    SW_EXPECT_NEAR( 11.0f, transformed._x, 1e-4f );
    SW_EXPECT_NEAR( 22.0f, transformed._y, 1e-4f );
    SW_EXPECT_NEAR( 33.0f, transformed._z, 1e-4f );
    SW_EXPECT_NEAR( 1.0f, transformed._w, 1e-4f );

    // 2) 스케일 행렬
    const sw::float4x4 scale  = sw::float4x4::makeScale( sw::float3( 2.0f, 3.0f, 4.0f ) );
    const sw::float4   scaled = sw::float4::transform( point, scale );
    SW_EXPECT_NEAR( 2.0f, scaled._x, 1e-4f );
    SW_EXPECT_NEAR( 6.0f, scaled._y, 1e-4f );
    SW_EXPECT_NEAR( 12.0f, scaled._z, 1e-4f );

    // 3) 전치 행렬 검증
    const sw::float4x4 transposed = trans.transpose();
    SW_EXPECT_NEAR( 10.0f, transposed._14, 1e-4f );
    SW_EXPECT_NEAR( 20.0f, transposed._24, 1e-4f );
    SW_EXPECT_NEAR( 30.0f, transposed._34, 1e-4f );

    // 4) 역행렬 검증 (M * M^-1 = Identity)
    const sw::float4x4 combined    = scale * trans;
    const sw::float4x4 invCombined = combined.inverse();
    const sw::float4x4 identity    = combined * invCombined;

    SW_EXPECT_NEAR( 1.0f, identity._11, 1e-3f );
    SW_EXPECT_NEAR( 1.0f, identity._22, 1e-3f );
    SW_EXPECT_NEAR( 1.0f, identity._33, 1e-3f );
    SW_EXPECT_NEAR( 1.0f, identity._44, 1e-3f );
    SW_EXPECT_NEAR( 0.0f, identity._12, 1e-3f );
    SW_EXPECT_NEAR( 0.0f, identity._14, 1e-3f );

    // 5) 아핀 역행렬은 회전 · 부등 스케일 · 이동이 섞여도 일반 역행렬과 같다
    const sw::float4x4 affine = sw::float4x4::makeTrs( sw::float3( 1.0f, -2.0f, 3.0f ), sw::quaternion::makeFromAxisAngle( sw::float3( 0.0f, 1.0f, 1.0f ), 0.7f ), sw::float3( 2.0f, 0.5f, 3.0f ) );
    const sw::float4x4 general = affine.inverse();
    const sw::float4x4 fast    = affine.inverseAffine();
    for ( uint32 index = 0; index < 16; ++index )
    {
        SW_EXPECT_NEAR( general.data()[index], fast.data()[index], 1e-4f );
    }
    SW_EXPECT_TRUE( sw::float4x4::makeScale( sw::float3( 0.0f, 1.0f, 1.0f ) ).inverseAffine() == sw::float4x4::Identity );
}

/**
 * @brief [MathTest] 벡터의 `data()` 는 성분 차례의 연속 배열이다(float2 · float3 · float4 · double3) — 성분 포인터를 받는 API 에 `&v._x` 대신 넘긴다
 */
SW_TEST_CASE( MathTest, VectorDataIsTheComponentArray )
{
    sw::float2 two{ 1.0f, 2.0f };
    SW_EXPECT_TRUE( two.data() == &two._x );
    two.data()[1] = 5.0f;
    SW_EXPECT_EQUAL( 5.0f, two._y );

    const sw::float3 three{ 1.0f, 2.0f, 3.0f };
    SW_EXPECT_EQUAL( 3.0f, three.data()[2] );

    sw::float4 four{ 1.0f, 2.0f, 3.0f, 4.0f };
    SW_EXPECT_TRUE( four.data() == &four._x );
    four.data()[3] = 9.0f;
    SW_EXPECT_EQUAL( 9.0f, four._w );

    const sw::double3 wide{ 1.0, 2.0, 3.0 };
    SW_EXPECT_EQUAL( 3.0, wide.data()[2] );
}

/**
 * @brief [MathTest] MathUtil::align 에 0 정렬을 주면 0 으로 나누지 않고 원본을 돌려준다
 */
SW_TEST_CASE( MathTest, MathUtilAlignZero )
{
    SW_EXPECT_EQUAL( 13u, sw::MathUtil::align( 13u, 0u ) );
    SW_EXPECT_EQUAL( 27u, sw::MathUtil::align( 27u, 0u ) );
}

/**
 * @brief [MathTest] float4x4::makePerspectiveFieldOfView Near >= Far 입력 시 안전 클램핑 검증
 */
SW_TEST_CASE( MathTest, PerspectiveFieldOfViewNearFarEdgeCase )
{
    // Near >= Far 시 near/far 역전 크래시 방지 및 유효한 투영 행렬 생성
    sw::float4x4 proj = sw::float4x4::makePerspectiveFieldOfView( sw::MathUtil::kPi / 4.0f, 1.777f, 100.0f, 10.0f );
    SW_EXPECT_TRUE( proj._33 != 0.0f );
    SW_EXPECT_TRUE( proj._34 != 0.0f );
}

/**
 * @brief [MathTest] 폭이 0 인 투영(가로 · 세로 · 깊이)은 무한대 · NaN 없이 폭 1 로 계산된다
 * @details 원근 · 직교, 가운데 · 비대칭 넷이 같은 보호(`getNonZeroSpan`)를 쓴다. 한 함수에서라도 빠지면 0 으로 나눠 행렬에 inf 가 든다.
 */
SW_TEST_CASE( MathTest, ProjectionWithZeroSpanStaysFinite )
{
    const sw::float4x4 arrProj[] = {
        sw::float4x4::makePerspective( 0.0f, 0.0f, 1.0f, 1.0f ),
        sw::float4x4::makePerspectiveOffCenter( 2.0f, 2.0f, 3.0f, 3.0f, 1.0f, 1.0f ),
        sw::float4x4::makeOrthographic( 0.0f, 0.0f, 5.0f, 5.0f ),
        sw::float4x4::makeOrthographicOffCenter( 2.0f, 2.0f, 3.0f, 3.0f, 5.0f, 5.0f ),
    };
    for ( const sw::float4x4& proj : arrProj )
    {
        const float32* pElement = &proj._11;
        for ( uint32 index = 0; index < 16; ++index )
        {
            SW_EXPECT_TRUE( sw::MathUtil::isFinite( pElement[index] ) );
        }
    }

    // 폭 1 로 계산된다: 직교의 x 배율은 2 / 1, 비대칭 원근의 x 배율은 2 * near / 1 이다.
    SW_EXPECT_NEAR( 2.0f, arrProj[2]._11, 1e-6f );
    SW_EXPECT_NEAR( 2.0f, arrProj[1]._11, 1e-6f );
}

/**
 * @brief [MathTest] float3::transformVector 는 방향 변환이다 — 평행 이동은 무시하고 스케일 · 회전은 건다(법선 변환이 아니다)
 * @details 축에 정렬된 법선만 보면 방향 변환과 법선 변환이 구별되지 않는다 — 기운 면의 법선은 이 함수로 옮기면 면에서 기운다
 *          (셰이더에서도 같은 함정이다). 법선은 역전치 행렬을 넘겨야 수직이 남는다.
 */
SW_TEST_CASE( MathTest, VectorTransformIsADirectionTransform )
{
    const sw::float4x4 scaleThenMove = sw::float4x4::makeScale( sw::float3{ 2.0f, 5.0f, 2.0f } ) *
                                       sw::float4x4::makeTranslation( sw::float3{ 10.0f, 20.0f, 30.0f } );
    const sw::float3 moved = sw::float3::transformVector( sw::float3{ 1.0f, 1.0f, 0.0f }, scaleThenMove );
    SW_EXPECT_NEAR( 2.0f, moved._x, 1e-4f ); // 스케일은 걸리고
    SW_EXPECT_NEAR( 5.0f, moved._y, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, moved._z, 1e-4f ); // 평행 이동은 없다

    // 기운 면(법선 (1,1,0)/√2, 면 위의 방향 (1,-1,0))에 비균등 스케일 — 방향 변환으로 옮긴 법선은 옮긴 면 방향과 수직이 아니다.
    const sw::float4x4 nonUniformScale = sw::float4x4::makeScale( sw::float3{ 2.0f, 5.0f, 2.0f } );
    const sw::float3   normal          = sw::float3{ 1.0f, 1.0f, 0.0f }.normalized();
    const sw::float3   tangent         = sw::float3::transformVector( sw::float3{ 1.0f, -1.0f, 0.0f }, nonUniformScale );
    const sw::float3   wrongNormal     = sw::float3::transformVector( normal, nonUniformScale ).normalized();
    const sw::float3   rightNormal     = sw::float3::transformVector( normal, nonUniformScale.inverse().transpose() ).normalized();
    SW_EXPECT_TRUE( sw::MathUtil::abs( wrongNormal.dot( tangent.normalized() ) ) > 0.1f );
    SW_EXPECT_NEAR( 0.0f, rightNormal.dot( tangent.normalized() ), 1e-4f );
}

// ------------------------------------------------------------------------------
// 5) MathTest — Double3 벡터
// ------------------------------------------------------------------------------
/**
 * @brief [MathTest] double3 벡터 연산
 */
SW_TEST_CASE( MathTest, Double3VectorOperations )
{
    sw::double3 v1( 3.0, 4.0, 0.0 );
    SW_EXPECT_NEAR( 5.0, v1.getLength(), 1e-6 );

    v1 = v1.normalized();
    SW_EXPECT_NEAR( 0.6, v1._x, 1e-6 );
    SW_EXPECT_NEAR( 0.8, v1._y, 1e-6 );

    sw::float3  f3( 10.0f, 20.0f, 30.0f );
    sw::double3 d3FromF3( f3 );
    SW_EXPECT_NEAR( 10.0, d3FromF3._x, 1e-6 );
    SW_EXPECT_NEAR( 20.0, d3FromF3._y, 1e-6 );
    SW_EXPECT_NEAR( 30.0, d3FromF3._z, 1e-6 );

    sw::float3 convertedF3 = d3FromF3.toFloat3();
    SW_EXPECT_NEAR( 10.0f, convertedF3._x, 1e-4f );
}

/**
 * @brief [MathTest] 네 벡터 타입의 `isInBounds` 가 같은 답을 낸다
 * @details 경계는 포함이고 범위는 `[-bound, +bound]` 다. `float4` 만 비교를 뒤집어 적고 있었는데
 *          (docs/agents/CppStyle.md "Layout and branches" 의 범위 검사 `kMin <= value && value <= kMax` 와도 어긋난다) 결과는 같아야 한다 —
 *          같은 이름의 함수가 타입마다 다르게 읽히면 그 자체가 다음 실수의 씨앗이다.
 */
SW_TEST_CASE( MathTest, IsInBoundsAgreesAcrossVectorTypes )
{
    const sw::float2 bound2{ 2.0f, 2.0f };
    const sw::float3 bound3{ 2.0f, 2.0f, 2.0f };
    const sw::float4 bound4{ 2.0f, 2.0f, 2.0f, 2.0f };

    // 안쪽
    SW_EXPECT_TRUE( sw::float2( 1.0f, -1.0f ).isInBounds( bound2 ) );
    SW_EXPECT_TRUE( sw::float3( 1.0f, -1.0f, 0.0f ).isInBounds( bound3 ) );
    SW_EXPECT_TRUE( sw::float4( 1.0f, -1.0f, 0.0f, -2.0f ).isInBounds( bound4 ) );

    // 경계는 포함
    SW_EXPECT_TRUE( sw::float2( 2.0f, -2.0f ).isInBounds( bound2 ) );
    SW_EXPECT_TRUE( sw::float3( 2.0f, -2.0f, 2.0f ).isInBounds( bound3 ) );
    SW_EXPECT_TRUE( sw::float4( 2.0f, -2.0f, 2.0f, -2.0f ).isInBounds( bound4 ) );

    // 어느 성분이든 넘으면 false — w 성분도 마찬가지다.
    SW_EXPECT_FALSE( sw::float2( 2.5f, 0.0f ).isInBounds( bound2 ) );
    SW_EXPECT_FALSE( sw::float3( 0.0f, 0.0f, -2.5f ).isInBounds( bound3 ) );
    SW_EXPECT_FALSE( sw::float4( 0.0f, 0.0f, 0.0f, 2.5f ).isInBounds( bound4 ) );
    SW_EXPECT_FALSE( sw::float4( 0.0f, 0.0f, 0.0f, -2.5f ).isInBounds( bound4 ) );
}

/**
 * @brief [MathTest] 뒤집을 수 없는 행렬은 Identity 로 돌아온다 (조용히 쓰레기를 내지 않는다)
 * @details 실패를 알리는 경로가 없어서 그렇게 정해 두었다. 그 계약을 여기서 못박는다 — 스케일 0 인
 *          트랜스폼을 뒤집으면 렌더러가 엉뚱한 자리에 그리는데, 적어도 값은 예측 가능해야 한다.
 */
SW_TEST_CASE( MathTest, SingularMatrixInvertsToIdentity )
{
    sw::float4x4 singular = sw::float4x4::Identity;
    singular._11          = 0.0f; // X 스케일 0 — 되돌릴 수 없다
    singular._22          = 0.0f;

    SW_EXPECT_TRUE( sw::MathUtil::abs( singular.determinant() ) < 1e-7f );

    const sw::float4x4 inverted = singular.inverse();
    SW_EXPECT_TRUE_MSG( inverted == sw::float4x4::Identity,
                        "특이행렬의 역행렬이 Identity 가 아니다 — 문서가 약속한 값과 다르다" );

    // 정상 행렬은 실제로 뒤집힌다(위 계약이 정상 경로를 망가뜨리지 않았는지).
    sw::float4x4 scale              = sw::float4x4::Identity;
    scale._11                       = 2.0f;
    scale._22                       = 4.0f;
    const sw::float4x4 scaleInverse = scale.inverse();
    SW_EXPECT_TRUE( sw::MathUtil::abs( scaleInverse._11 - 0.5f ) < 1e-5f );
    SW_EXPECT_TRUE( sw::MathUtil::abs( scaleInverse._22 - 0.25f ) < 1e-5f );
}

/**
 * @brief [MathTest] `makeTrs` 는 행렬 셋을 곱한 것과 같은 값이다
 * @details 곱을 생략하는 지름길이라 "빠른데 값이 다르다" 가 가장 무서운 실패다. 비교 대상을 손으로
 *          적지 않고 원래 식 그대로(S * R * T) 두어, 규격(행-벡터 · 요/피치/롤 해석)이 바뀌면
 *          둘이 함께 움직이게 한다. 비대칭 스케일·세 축 회전·0 이 아닌 이동을 섞어야 행이 뒤바뀐
 *          구현이 통과하지 못한다.
 */
SW_TEST_CASE( MathTest, CreateTrsMatchesTheProductOfThree )
{
    const sw::float3 position{ 3.0f, -7.5f, 2.25f };
    const sw::float3 rotation{ 0.37f, -1.1f, 0.62f }; // 피치 · 요 · 롤 (라디안)
    const sw::float3 scale{ 2.0f, 0.5f, 3.25f };      // 축마다 달라야 행을 바꿔치기한 구현이 걸린다

    const sw::float4x4 expected = sw::float4x4::makeScale( scale ) *
                                  sw::float4x4::makeFromYawPitchRoll( rotation._y, rotation._x, rotation._z ) *
                                  sw::float4x4::makeTranslation( position );
    const sw::float4x4 actual = sw::float4x4::makeTrs( position, rotation, scale );

    const float32* pExpected = &expected._11;
    const float32* pActual   = &actual._11;
    for ( int32 elementIndex = 0; elementIndex < 16; ++elementIndex )
    {
        SW_EXPECT_NEAR( pExpected[elementIndex], pActual[elementIndex], 1e-5f );
    }

    // 쿼터니언 오버로드도 같은 값이어야 한다 — 오일러 쪽이 그쪽으로 넘기므로 둘이 갈라지면
    // 애니메이션(쿼터니언)과 컴포넌트(오일러)가 서로 다른 행렬을 쓰게 된다.
    const sw::quaternion rotationQuat = sw::quaternion::makeFromYawPitchRoll( rotation._y, rotation._x, rotation._z );
    const sw::float4x4   fromQuat     = sw::float4x4::makeTrs( position, rotationQuat, scale );
    const float32*       pFromQuat    = &fromQuat._11;
    for ( int32 elementIndex = 0; elementIndex < 16; ++elementIndex )
    {
        SW_EXPECT_NEAR( pExpected[elementIndex], pFromQuat[elementIndex], 1e-5f );
    }

    // 점 하나를 실제로 변환해 본다 — 16개 성분이 맞아도 규격을 잘못 읽었으면 여기서 갈린다.
    const sw::float4 point{ 1.0f, 2.0f, 3.0f, 1.0f };
    const sw::float4 byExpected = sw::float4::transform( point, expected );
    const sw::float4 byActual   = sw::float4::transform( point, actual );
    SW_EXPECT_NEAR( byExpected._x, byActual._x, 1e-4f );
    SW_EXPECT_NEAR( byExpected._y, byActual._y, 1e-4f );
    SW_EXPECT_NEAR( byExpected._z, byActual._z, 1e-4f );
}

/**
 * @brief [MathTest] 회전이 없는 `makeTrs` 지름길은 단위 사원수를 거친 값과 같다
 * @details 오일러 오버로드는 세 각이 모두 0 이면 사원수를 만들지 않고 대각선에 스케일만 놓는다(움직이는 컴포넌트마다 지나는
 *          자리라 삼각 함수 여섯 번이 아깝다). 지름길이 틀리면 회전 없는 물체만 조용히 틀어지므로, 원래 경로(단위 사원수 오버로드)와
 *          성분마다 정확히 비교한다. 음수 스케일과 -0 각도도 섞는다 — 둘 다 "0 인가" 판정과 부호가 엇갈리기 쉬운 자리다.
 */
SW_TEST_CASE( MathTest, CreateTrsWithoutRotationMatchesIdentityQuaternion )
{
    const sw::float3 position{ -4.0f, 12.5f, 0.75f };
    const sw::float3 arrScale[] = {
        sw::float3{ 1.0f, 1.0f,   1.0f},
        sw::float3{ 2.0f, 0.5f,  3.25f},
        sw::float3{-1.5f, 2.0f, -0.25f}
    };
    const sw::float3 arrRotation[] = {
        sw::float3{ 0.0f, 0.0f,  0.0f},
        sw::float3{-0.0f, 0.0f, -0.0f}
    };

    for ( const sw::float3& scale : arrScale )
    {
        const sw::float4x4 expected  = sw::float4x4::makeTrs( position, sw::quaternion{ 0.0f, 0.0f, 0.0f, 1.0f }, scale );
        const float32*     pExpected = &expected._11;
        for ( const sw::float3& rotation : arrRotation )
        {
            const sw::float4x4 actual  = sw::float4x4::makeTrs( position, rotation, scale );
            const float32*     pActual = &actual._11;
            for ( int32 elementIndex = 0; elementIndex < 16; ++elementIndex )
            {
                SW_EXPECT_EQUAL( pExpected[elementIndex], pActual[elementIndex] );
            }
        }
    }

    // 한 축이라도 돌면 지름길을 타지 않는다 — 요만 준 회전이 곱 셋과 같은 값인지로 본다.
    const sw::float3   yawOnly{ 0.0f, 0.8f, 0.0f };
    const sw::float3   scale{ 2.0f, 0.5f, 3.25f };
    const sw::float4x4 expectedYaw = sw::float4x4::makeScale( scale ) * sw::float4x4::makeFromYawPitchRoll( yawOnly._y, yawOnly._x, yawOnly._z ) *
                                     sw::float4x4::makeTranslation( position );
    const sw::float4x4 actualYaw  = sw::float4x4::makeTrs( position, yawOnly, scale );
    const float32*     pExpected  = &expectedYaw._11;
    const float32*     pActualYaw = &actualYaw._11;
    for ( int32 elementIndex = 0; elementIndex < 16; ++elementIndex )
    {
        SW_EXPECT_NEAR( pExpected[elementIndex], pActualYaw[elementIndex], 1e-5f );
    }
}

/**
 * @brief [MathTest] 행렬식이 작아도 뒤집히는 행렬은 뒤집힌다. 거울 행렬의 분해 · 굴절 · nullptr 생성도 맞다.
 * @details `inverse` 가 |det| 고정 임계값(1e-7 등)으로 특이를 판정하면 균일 스케일 0.001(det 1e-9)이나 높이 200 인 직교 투영(det 5.6e-8)이 항등 행렬이 된다.
 *          `decomposeLossy` 는 거울 행렬의 반사를 회전으로 보면 안 된다.
 */
SW_TEST_CASE( MathTest, SmallDeterminantMirrorRefractAndNullConstruct )
{
    const sw::float4x4 tinyScale = sw::float4x4::makeScale( 0.001f ) * sw::float4x4::makeTranslation( 5.f, -3.f, 2.f );
    const sw::float4x4 roundTrip = tinyScale * tinyScale.inverse();
    for ( uint32 row = 0; row < 4; ++row )
    {
        for ( uint32 column = 0; column < 4; ++column )
        {
            const float32 expected = ( row == column ) ? 1.f : 0.f;
            SW_EXPECT_NEAR( expected, ( &roundTrip._11 )[row * 4 + column], 1e-3f );
        }
    }

    // 높이 200 · 깊이 1000 인 직교 투영
    const sw::float4x4 ortho        = sw::float4x4::makeScale( 2.f / 355.f, 2.f / 200.f, 1.f / 1000.f );
    const sw::float4x4 orthoInverse = ortho.inverse();
    SW_EXPECT_NEAR( 355.f / 2.f, orthoInverse._11, 1e-2f );
    SW_EXPECT_NEAR( 100.f, orthoInverse._22, 1e-2f );

    // 거울(X 반전) 행렬을 분해해 다시 합치면 원래 행렬이다.
    const sw::float4x4 mirrored = sw::float4x4::makeScale( -2.f, 3.f, 4.f ) * sw::float4x4::makeRotationY( 0.7f ) * sw::float4x4::makeTranslation( 1.f, 2.f, 3.f );
    sw::float3         scale{};
    sw::quaternion     rotation{};
    sw::float3         translation{};
    SW_REQUIRE_TRUE( mirrored.decomposeLossy( scale, rotation, translation ) );
    SW_EXPECT_TRUE( scale._x < 0.f );
    const sw::float4x4 recomposed = sw::float4x4::makeScale( scale ) * sw::float4x4::makeFromQuaternion( rotation ) * sw::float4x4::makeTranslation( translation );
    for ( uint32 row = 0; row < 4; ++row )
    {
        for ( uint32 column = 0; column < 4; ++column )
        {
            SW_EXPECT_NEAR( ( &mirrored._11 )[row * 4 + column], ( &recomposed._11 )[row * 4 + column], 1e-3f );
        }
    }

    // 굴절: 굴절률 1 이면 그대로, 전반사면 영 벡터
    const sw::float3 incident = sw::float3{ 1.f, -1.f, 0.f }.normalized();
    const sw::float3 same     = sw::float3::refract( incident, sw::float3{ 0.f, 1.f, 0.f }, 1.f );
    SW_EXPECT_NEAR( incident._x, same._x, 1e-4f );
    SW_EXPECT_NEAR( incident._y, same._y, 1e-4f );
    const sw::float3 total = sw::float3::refract( incident, sw::float3{ 0.f, 1.f, 0.f }, 1.5f );
    SW_EXPECT_NEAR( 0.f, total.getLength(), 1e-6f );

    const sw::float4x4 fromNull( static_cast<const float32*>( nullptr ) );
    SW_EXPECT_TRUE( fromNull == sw::float4x4::Identity );
}

// 리터럴로 흩어져 있던 값을 MathUtil 로 모았다 — 같은 float 이어야 결정적 시뮬레이션 · 파도 CPU↔GPU 값이 그대로다.
static_assert( sw::MathUtil::kTwoPi == 6.28318530718f, "kTwoPi 는 옛 리터럴과 같은 float 이어야 한다" );
static_assert( sw::MathUtil::kTwoPi == 6.2831853f, "kTwoPi 는 옛 리터럴과 같은 float 이어야 한다" );
static_assert( sw::MathUtil::kHalfPi == 1.5707964f, "kHalfPi 는 옛 리터럴과 같은 float 이어야 한다" );
static_assert( sw::MathUtil::kPi == 3.14159265358979f, "kPi 는 옛 리터럴과 같은 float 이어야 한다" );
static_assert( sw::MathUtil::kDegreeToRadian == 3.14159265358979f / 180.0f, "kDegreeToRadian 은 옛 식과 같아야 한다" );
static_assert( sw::MathUtil::kRadianToDegree == 180.0f / 3.14159265358979f, "kRadianToDegree 는 옛 식과 같아야 한다" );
static_assert( sw::MathUtil::kPi64 / 180.0 == 0.017453292519943295769237, "도 → 라디안(float64)은 ReflectionUnits 의 옛 리터럴과 같아야 한다" );
static_assert( sw::MathUtil::kSqrt2 == 1.41421356f, "kSqrt2 는 옛 kDiagonalFactor 와 같은 float 이어야 한다" );

/**
 * @brief [MathTest] xorshift32 는 씨앗 1 에서 기록해 둔 수열을 낸다 — 상태 바이트가 사본 일곱 곳의 옛 구현과 같다
 */
SW_TEST_CASE( MathTest, XorShift32SequenceMatchesTheRecordedValues )
{
    uint32           state          = 1u;
    constexpr uint32 kArrExpected[] = { 0x00042021u, 0x04080601u, 0x9DCCA8C5u, 0x1255994Fu };
    for ( const uint32 expected : kArrExpected )
    {
        state = sw::DeterministicRandom32::step( state );
        SW_EXPECT_EQUAL( expected, state );
    }
    SW_EXPECT_EQUAL( 0u, sw::DeterministicRandom32::step( 0u ) ); // 0 은 고정점이다 — 부르는 쪽이 0 이 아닌 씨앗을 준다
    SW_EXPECT_TRUE( sw::DeterministicRandom32::toUnit24( 0xFFFFFFFFu ) < 1.0f );
    SW_EXPECT_EQUAL( 0.0f, sw::DeterministicRandom32::toUnit24( 0xFFu ) );
}

/**
 * @brief [MathTest] splitmix64 는 씨앗 0 에서 기록해 둔 수열을 낸다
 */
SW_TEST_CASE( MathTest, SplitMix64NextMatchesTheRecordedValues )
{
    uint64 state = 0;
    SW_EXPECT_EQUAL( 0xE220A8397B1DCDAFull, sw::RandomMix::splitMix64Next( state ) );
    SW_EXPECT_EQUAL( 0x6E789E6AA1B965F4ull, sw::RandomMix::splitMix64Next( state ) );
    SW_EXPECT_EQUAL( 0x06C45D188009454Full, sw::RandomMix::splitMix64Next( state ) );
}

/**
 * @brief [MathTest] 수평 거리는 높이(y)를 보지 않고 XZ 평면에서만 측정한다
 */
SW_TEST_CASE( MathTest, HorizontalDistanceIgnoresHeight )
{
    const sw::float3 from{ 1.0f, 100.0f, 2.0f };
    const sw::float3 to{ 4.0f, -50.0f, 6.0f };
    SW_EXPECT_NEAR( 25.0f, sw::float3::getHorizontalDistanceSquared( from, to ), 1e-5f );
    SW_EXPECT_NEAR( 5.0f, sw::float3::getHorizontalDistance( from, to ), 1e-5f );
    SW_EXPECT_NEAR( 5.0f, sw::float3::getHorizontalDistance( to, from ), 1e-5f );
}

SW_TEST_CASE( MathTest, ClosestSegmentRatioClampsToEnds )
{
    const sw::float3 from{ 0.0f, 0.0f, 0.0f };
    const sw::float3 to{ 4.0f, 0.0f, 0.0f };
    SW_EXPECT_NEAR( 0.25f, sw::float3::getClosestRatioOnSegment( sw::float3{ 1.0f, 3.0f, 0.0f }, from, to ), 1e-6f );
    SW_EXPECT_NEAR( 0.0f, sw::float3::getClosestRatioOnSegment( sw::float3{ -2.0f, 0.0f, 0.0f }, from, to ), 1e-6f );
    SW_EXPECT_NEAR( 1.0f, sw::float3::getClosestRatioOnSegment( sw::float3{ 9.0f, 1.0f, 0.0f }, from, to ), 1e-6f );
    SW_EXPECT_NEAR( 0.0f, sw::float3::getClosestRatioOnSegment( sw::float3{ 1.0f, 0.0f, 0.0f }, from, from ), 1e-6f ); // 점 선분
}

namespace
{
    /** @brief 같은 길이의 두 바이트 배열에 다른 바이트가 하나라도 있는지입니다. */
    bool hasDifferentByte( const uint8 ( &arrLhs )[32], const uint8 ( &arrRhs )[32] )
    {
        for ( size_t index = 0; index < 32; ++index )
        {
            if ( arrLhs[index] != arrRhs[index] )
                return true;
        }
        return false;
    }

    /** @brief 정수 격자 점입니다(`computeOrientation2D` 가 `_x` · `_y` 만 읽는다). */
    struct GridPoint
    {
        int32 _x;
        int32 _y;
    };
} // namespace

/**
 * @brief [MathTest] 운영체제 난수는 요청한 바이트를 모두 채우고 두 번 읽으면 다르다
 * @details 같은 32 바이트가 두 번 나올 확률은 2^-256 이다 — 같으면 난수가 아니라 고정 값(폴백)이 나온 것이다.
 */
SW_TEST_CASE( MathTest, SecureRandomFillsEveryByteWithFreshValues )
{
    uint8 arrFirst[32]{};
    uint8 arrSecond[32]{};
    sw::SecureRandom::fill( arrFirst, sizeof( arrFirst ) );
    sw::SecureRandom::fill( arrSecond, sizeof( arrSecond ) );
    SW_EXPECT_TRUE( hasDifferentByte( arrFirst, arrSecond ) );
    const uint8 kZero[32]{};
    SW_EXPECT_TRUE( hasDifferentByte( arrFirst, kZero ) );
    SW_EXPECT_TRUE( sw::SecureRandom::nextUint64() != sw::SecureRandom::nextUint64() );
    sw::SecureRandom::fill( arrFirst, 0 ); // 0 바이트는 아무것도 하지 않는다
}

/**
 * @brief [MathTest] 결정적 난수 둘은 기존 수열(xorshift32 · splitmix64)과 같은 값을 내고 범위를 지킨다
 * @details 게임 규칙 · 파괴 · 오디오가 저마다 들던 난수 래퍼를 합쳤다 — 수열이 바뀌면 리플레이 · 기록된 테스트 값이 깨진다.
 */
SW_TEST_CASE( MathTest, DeterministicRandomKeepsTheRecordedSequences )
{
    sw::DeterministicRandom32 random32{ 1234u };
    uint32                    state32 = 1234u;
    sw::DeterministicRandom64 random64{ 0u }; // splitmix64 는 씨앗 0 도 쓴다
    uint64                    state64  = 0u;
    bool                      bSame    = true;
    bool                      bBounded = true;
    for ( uint32 drawIndex = 0; drawIndex < 1000; ++drawIndex )
    {
        state32                = sw::DeterministicRandom32::step( state32 );
        bSame                  = bSame && random32.nextUint() == state32;
        bSame                  = bSame && random64.nextUint64() == sw::RandomMix::splitMix64Next( state64 );
        const float32 unit32   = random32.nextFloat();
        const float32 unit64   = random64.nextFloat();
        const int32   number32 = random32.nextInt( -2, 2 );
        const int32   number64 = random64.nextInt( -2, 2 );
        state32                = random32.getState();
        state64                = random64.getState();
        bBounded               = bBounded && 0.0f <= unit32 && unit32 < 1.0f && 0.0f <= unit64 && unit64 < 1.0f;
        bBounded               = bBounded && -2 <= number32 && number32 <= 2 && -2 <= number64 && number64 <= 2;
    }
    SW_EXPECT_TRUE( bSame );
    SW_EXPECT_TRUE( bBounded );
    SW_EXPECT_EQUAL( 7, random32.nextInt( 7, 7 ) );
    SW_EXPECT_EQUAL( sw::DeterministicRandom32::kDefaultSeed, sw::DeterministicRandom32{}.getState() );
}

/**
 * @brief [MathTest] 폭이 2^31 이상인 범위와 int32 전 범위도 양 끝까지 고른다
 * @details 폭을 int32 뺄셈으로 구하면 넘치고, uint32 로 `+ 1` 하면 전 범위의 폭이 0 이 되어 늘 최솟값이 나왔다.
 */
SW_TEST_CASE( MathTest, DeterministicRandomCoversTheFullInt32Range )
{
    using sw::DeterministicRandom32;
    constexpr int32 kMin = std::numeric_limits<int32>::min();
    constexpr int32 kMax = std::numeric_limits<int32>::max();
    SW_EXPECT_EQUAL( kMin, DeterministicRandom32::mapToRange( 0u, kMin, kMax ) );
    SW_EXPECT_EQUAL( kMax, DeterministicRandom32::mapToRange( 0xFFFFFFFFu, kMin, kMax ) );
    SW_EXPECT_EQUAL( 0, DeterministicRandom32::mapToRange( 0x80000000u, kMin, kMax ) );
    SW_EXPECT_EQUAL( -2000000000, DeterministicRandom32::mapToRange( 0u, -2000000000, 2000000000 ) );
    SW_EXPECT_EQUAL( 2000000000, DeterministicRandom32::mapToRange( 0xFFFFFFFFu, -2000000000, 2000000000 ) );

    sw::DeterministicRandom64 random64{ 7u };
    bool                      bAnyNonMin = false;
    for ( uint32 drawIndex = 0; drawIndex < 16; ++drawIndex )
    {
        bAnyNonMin = bAnyNonMin || random64.nextInt( kMin, kMax ) != kMin;
    }
    SW_EXPECT_TRUE( bAnyNonMin );
}

#if defined( SW_DO_CHECKS )
/** @brief [MathTest] 빈 격자(너비 0)를 쌍선형으로 읽으면 단언한다. 그대로 두면 `width - 1u` 가 감겨 범위 밖 텍셀을 읽는다 */
SW_TEST_CASE( MathTest, ImageSampleAssertsOnEmptyGrid )
{
    const sw::test::ScopedAssertCapture capture;
    const float32                       value = sw::ImageSample::sampleBilinearClamped( 0u, 4u, 1.0f, 1.0f, []( uint32, uint32 )
    { return 1.0f; } );
    SW_EXPECT_EQUAL( 1u, capture.getCount() );
    SW_EXPECT_NEAR( 1.0f, value, 0.001f );
}
#endif

/**
 * @brief [MathTest] 32 비트 결정적 난수의 씨앗 0 은 단언 로그를 남기고 거절하며 상태를 그대로 둔다
 * @details 0 은 xorshift 의 고정점이다 — 받으면 수열이 0 에 멈춘다. 고정점으로 바꾸지도, 다른 씨앗으로 대신하지도 않는다.
 */
SW_TEST_CASE( MathTest, DeterministicRandomRejectsAZeroSeed )
{
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
    const test::ScopedAssertCapture assertCapture;
    sw::DeterministicRandom32       rejected{ 5u };
    rejected.setSeed( 0u );
    SW_EXPECT_EQUAL( 5u, rejected.getState() );
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, assertCapture.getCount() );
}

/**
 * @brief [MathTest] 피치 ±90° 에서도 오일러 → 쿼터니언 왕복이 같은 회전이다(감사 C-1 — 요 · 롤이 잡음을 받아 수직 카메라의 요가 사라졌다)
 */
SW_TEST_CASE( MathTest, EulerRoundTripSurvivesGimbalLock )
{
    for ( const float32 pitchDegrees : { 90.0f, -90.0f, 89.999f, -89.999f } )
    {
        for ( int32 yawStep = -4; yawStep <= 4; ++yawStep )
        {
            for ( int32 rollStep = -3; rollStep <= 3; ++rollStep )
            {
                const sw::quaternion q     = sw::quaternion::makeFromYawPitchRoll( 0.37f * static_cast<float32>( yawStep ), sw::MathUtil::toRadian( pitchDegrees ),
                                                                                   0.41f * static_cast<float32>( rollStep ) );
                const sw::quaternion again = sw::quaternion::makeFromYawPitchRoll( q.getEulerAngles() );
                SW_EXPECT_NEAR( 1.0f, sw::MathUtil::abs( q.dot( again ) ), 1.0e-4f ); // ±q 는 같은 회전이다
            }
        }
    }
}

/** @brief [MathTest] remap 은 입력 범위의 비율을 출력 범위로 옮기고(밖은 그대로 이어감), remapClamped 는 출력 범위에 머문다. 입력 범위 폭이 0 이면 출력 시작값이다 */
SW_TEST_CASE( MathTest, RemapMapsRangesAndClampedStaysInside )
{
    SW_EXPECT_NEAR( 50.0f, MathUtil::remap( 5.0f, 0.0f, 10.0f, 0.0f, 100.0f ), 1e-4 );
    SW_EXPECT_NEAR( 150.0f, MathUtil::remap( 15.0f, 0.0f, 10.0f, 0.0f, 100.0f ), 1e-4 );
    SW_EXPECT_NEAR( 100.0f, MathUtil::remapClamped( 15.0f, 0.0f, 10.0f, 0.0f, 100.0f ), 1e-4 );
    SW_EXPECT_NEAR( 1.0f, MathUtil::remapClamped( -3.0f, 0.0f, 10.0f, 1.0f, 0.0f ), 1e-6 ); // 출력이 거꾸로여도 된다
    SW_EXPECT_EQUAL( 7.0f, MathUtil::remap( 3.0f, 2.0f, 2.0f, 7.0f, 9.0f ) );
}

/** @brief [MathTest] sign 은 −1 · 0 · 1, isNearlyZero 는 허용치 안, divideAndRoundUp 은 올림 나눗셈이다 */
SW_TEST_CASE( MathTest, SignNearZeroAndDivideAndRoundUp )
{
    SW_EXPECT_EQUAL( -1.0f, MathUtil::sign( -2.5f ) );
    SW_EXPECT_EQUAL( 0.0f, MathUtil::sign( 0.0f ) );
    SW_EXPECT_EQUAL( 1, MathUtil::sign( 7 ) );
    SW_EXPECT_TRUE( MathUtil::isNearlyZero( 1e-7f ) );
    SW_EXPECT_FALSE( MathUtil::isNearlyZero( 1e-3f ) );
    SW_EXPECT_TRUE( MathUtil::isNearlyZero( 1e-3f, 1e-2f ) );
    SW_EXPECT_FALSE( MathUtil::isNearlyZero( std::numeric_limits<float32>::quiet_NaN() ) );
    SW_EXPECT_EQUAL( 3u, MathUtil::divideAndRoundUp( 9u, 4u ) );
    SW_EXPECT_EQUAL( 2u, MathUtil::divideAndRoundUp( 8u, 4u ) );
    SW_EXPECT_EQUAL( 0u, MathUtil::divideAndRoundUp( 0u, 4u ) );
}

/** @brief [MathTest] divideAndRoundUp · align 은 타입 최댓값 근처에서도 중간 합이 넘치지 않는다 */
SW_TEST_CASE( MathTest, DivideAndRoundUpNearTypeMaximum )
{
    SW_EXPECT_EQUAL( 2147483648u, MathUtil::divideAndRoundUp( MathUtil::kMaxUInt32, 2u ) );
    SW_EXPECT_EQUAL( 1u, MathUtil::divideAndRoundUp( MathUtil::kMaxUInt32, MathUtil::kMaxUInt32 ) );
    SW_EXPECT_EQUAL( 1073741824, MathUtil::divideAndRoundUp( MathUtil::kMaxInt32, 2 ) );
    SW_EXPECT_EQUAL( uint64{ 1 } << 63, MathUtil::divideAndRoundUp( MathUtil::kMaxUInt64, uint64{ 2 } ) );
    SW_EXPECT_EQUAL( -1, MathUtil::divideAndRoundUp( -5, 3 ) );
    // 2 의 거듭제곱이 아닌 정렬: 답이 담기는데 중간 합만 넘치던 값이다(uint32 최댓값은 3 의 배수).
    SW_EXPECT_EQUAL( MathUtil::kMaxUInt32, MathUtil::align( MathUtil::kMaxUInt32, 3u ) );
    SW_EXPECT_EQUAL( -3, MathUtil::align( -3, 3 ) );
}

/** @brief [MathTest] repeat 은 [0, 길이) 로 감고(음수 포함), pingPong 은 0 → 길이 → 0 을 오간다, deltaAngle 은 짧은 쪽의 부호 있는 차이다 */
SW_TEST_CASE( MathTest, RepeatPingPongAndDeltaAngle )
{
    SW_EXPECT_NEAR( 0.5f, MathUtil::repeat( 2.5f, 1.0f ), 1e-6 );
    SW_EXPECT_NEAR( 0.75f, MathUtil::repeat( -0.25f, 1.0f ), 1e-6 );
    SW_EXPECT_EQUAL( 0.0f, MathUtil::repeat( 3.0f, 1.0f ) );
    const float32 tiny = MathUtil::repeat( -1e-9f, 1.0f ); // 반올림으로 1 이 나오면 0 으로 감는다
    SW_EXPECT_TRUE( 0.0f <= tiny && tiny < 1.0f );
    SW_EXPECT_NEAR( 0.75, MathUtil::repeat( -0.25, 1.0 ), 1e-12 ); // float64 판(시계 누적)
    SW_EXPECT_EQUAL( 0.0, MathUtil::repeat( 3.0, 1.0 ) );
    const float64 tinyDouble = MathUtil::repeat( -1e-20, 1.0 ); // 반올림으로 길이가 나오면 0 으로 감는다
    SW_EXPECT_TRUE( 0.0 <= tinyDouble && tinyDouble < 1.0 );
    const float32 large = MathUtil::repeat( 15000005.0f, MathUtil::kTwoPi ); // 몫을 floor 로 곱해 빼던 식은 -1 을 냈다
    SW_EXPECT_TRUE( 0.0f <= large && large < MathUtil::kTwoPi );
    SW_EXPECT_NEAR( 1.0f, MathUtil::pingPong( 1.0f, 2.0f ), 1e-6 );
    SW_EXPECT_NEAR( 1.5f, MathUtil::pingPong( 2.5f, 2.0f ), 1e-6 );
    SW_EXPECT_NEAR( 0.0f, MathUtil::pingPong( 4.0f, 2.0f ), 1e-6 );
    SW_EXPECT_NEAR( -0.2f, MathUtil::deltaAngle( 0.1f, -0.1f ), 1e-6 );
    SW_EXPECT_NEAR( 0.2f, MathUtil::deltaAngle( MathUtil::kPi - 0.1f, -MathUtil::kPi + 0.1f ), 1e-5 ); // ±π 를 넘는 짧은 쪽
}

/** @brief [MathTest] asin · acos 는 반올림으로 [−1, 1] 을 살짝 넘은 입력에서 NaN 이 아니라 끝값을 낸다(NaN 입력은 NaN 그대로), float64 isFinite 짝 */
SW_TEST_CASE( MathTest, InverseTrigClampsSlightlyOutOfRangeInput )
{
    SW_EXPECT_EQUAL( 0.0f, MathUtil::acos( 1.0000001f ) );
    SW_EXPECT_NEAR( MathUtil::kPi, MathUtil::acos( -1.0000001f ), 1e-6 );
    SW_EXPECT_NEAR( MathUtil::kHalfPi, MathUtil::asin( 1.0001f ), 1e-6 );
    SW_EXPECT_NEAR( 0.0, MathUtil::acos( 1.0000000001 ), 1e-12 );
    SW_EXPECT_TRUE( MathUtil::isNan( MathUtil::acos( std::numeric_limits<float32>::quiet_NaN() ) ) );
    SW_EXPECT_TRUE( MathUtil::isFinite( 1.0 ) );
    SW_EXPECT_FALSE( MathUtil::isFinite( std::numeric_limits<float64>::infinity() ) );
}

/** @brief [MathTest] 벡터의 isFinite 는 NaN 도 잡는다(isInfinite 는 무한대만), isNearlyEqual 은 주어진 허용치로 비교한다 */
SW_TEST_CASE( MathTest, VectorIsFiniteCatchesNanAndNearEqualUsesTolerance )
{
    const float32 nan = std::numeric_limits<float32>::quiet_NaN();
    SW_EXPECT_TRUE( float3( 1.0f, 2.0f, 3.0f ).isFinite() );
    SW_EXPECT_FALSE( float3( 1.0f, nan, 3.0f ).isFinite() );
    SW_EXPECT_FALSE( float3( 1.0f, nan, 3.0f ).isInfinite() );
    SW_EXPECT_FALSE( float2( std::numeric_limits<float32>::infinity(), 0.0f ).isFinite() );
    SW_EXPECT_FALSE( float4( 0.0f, 0.0f, 0.0f, nan ).isFinite() );
    SW_EXPECT_FALSE( double3( 0.0, std::numeric_limits<float64>::quiet_NaN(), 0.0 ).isFinite() );
    SW_EXPECT_TRUE( double3( 1.0, 2.0, 3.0 ).isFinite() );
    SW_EXPECT_TRUE( float3( 1.0f, 2.0f, 3.0f ).isNearlyEqual( float3( 1.05f, 2.0f, 2.95f ), 0.1f ) );
    SW_EXPECT_FALSE( float3( 1.0f, 2.0f, 3.0f ).isNearlyEqual( float3( 1.2f, 2.0f, 3.0f ), 0.1f ) );
    SW_EXPECT_TRUE( float2( 0.0f, 0.0f ).isNearlyEqual( float2( 0.01f, -0.01f ), 0.02f ) );
    SW_EXPECT_FALSE( float4( 0.0f ).isNearlyEqual( float4( 0.0f, 0.0f, 0.0f, nan ), 1.0f ) );
}

/** @brief [MathTest] 0 벡터 축의 makeFromAxisAngle 은 단위 쿼터니언이다(예전에는 (0, 0, 0, cos) 라 행렬이 줄었다), slerp 결과는 단위 길이다 */
SW_TEST_CASE( MathTest, QuaternionZeroAxisIsIdentityAndSlerpIsNormalized )
{
    SW_EXPECT_TRUE( quaternion::makeFromAxisAngle( float3::Zero, 1.0f ) == quaternion::Identity );
    SW_EXPECT_TRUE( quaternion::makeFromAxisAngle( float3( std::numeric_limits<float32>::quiet_NaN(), 0.0f, 0.0f ), 1.0f ) == quaternion::Identity );
    const quaternion from = quaternion::makeFromAxisAngle( float3::UnitY, 0.0f );
    const quaternion to   = quaternion{ 0.0f, 0.8f, 0.0f, 0.62f }; // 길이가 1 에서 조금 벗어난 입력
    const quaternion mid  = quaternion::slerp( from, to, 0.5f );
    SW_EXPECT_NEAR( 1.0f, mid.norm(), 1e-5 );
}

/** @brief [MathTest] 쿼터니언 isFinite · isNormalized, toAxisAngle 은 makeFromAxisAngle 의 역이고 회전이 없으면 +X 축 · 0 각, enforceShortestArcWith 는 부호만 맞춘다 */
SW_TEST_CASE( MathTest, QuaternionAxisAngleRoundTripAndShortestArc )
{
    SW_EXPECT_TRUE( quaternion::Identity.isFinite() );
    SW_EXPECT_FALSE( quaternion( 0.0f, std::numeric_limits<float32>::quiet_NaN(), 0.0f, 1.0f ).isFinite() );
    SW_EXPECT_TRUE( quaternion::Identity.isNormalized() );
    SW_EXPECT_FALSE( quaternion( 0.0f, 0.0f, 0.0f, 2.0f ).isNormalized() );

    const float3     axis = float3( 1.0f, 2.0f, -2.0f ).normalized();
    const quaternion q    = quaternion::makeFromAxisAngle( axis, 1.2f );
    float3           outAxis{};
    float32          outAngle = 0.0f;
    q.toAxisAngle( outAxis, outAngle );
    SW_EXPECT_NEAR( 1.2f, outAngle, 1e-5 );
    SW_EXPECT_TRUE( outAxis.isNearlyEqual( axis, 1e-5f ) );
    quaternion::Identity.toAxisAngle( outAxis, outAngle );
    SW_EXPECT_NEAR( 0.0f, outAngle, 1e-6 );
    SW_EXPECT_TRUE( outAxis == float3::UnitX );

    quaternion flipped = -q;
    flipped.enforceShortestArcWith( q );
    SW_EXPECT_TRUE( flipped == q );
    quaternion same = q;
    same.enforceShortestArcWith( q );
    SW_EXPECT_TRUE( same == q );
}

/**
 * @brief [MathTest] swing-twist 분해는 swing * twist 로 원래 회전을 되돌리고, twist 는 축 둘레 회전이며 그 각은 부호를 지킨다. 축에 수직인 180° 회전은 비틀림이 없다.
 *        fromToRotation 은 0.08° 안쪽의 작은 각도 버리지 않는다
 */
SW_TEST_CASE( MathTest, QuaternionSwingTwistRecomposesAndFromToKeepsSmallAngles )
{
    const float3     axis     = float3::UnitY;
    const quaternion twistIn  = quaternion::makeFromAxisAngle( axis, -0.7f );
    const quaternion swingIn  = quaternion::makeFromAxisAngle( float3( 1.0f, 0.0f, 1.0f ).normalized(), 0.4f );
    const quaternion combined = ( swingIn * twistIn ).normalized();
    quaternion       swing{};
    quaternion       twist{};
    combined.toSwingTwist( axis, swing, twist );
    const quaternion recomposed = swing * twist;
    SW_EXPECT_NEAR( 1.0f, MathUtil::abs( recomposed.dot( combined ) ), 1e-5 );
    SW_EXPECT_NEAR( 0.0f, twist._x, 1e-6 );
    SW_EXPECT_NEAR( 0.0f, twist._z, 1e-6 );
    SW_EXPECT_NEAR( -0.7f, twist.getTwistAngle( axis ), 1e-4 );
    SW_EXPECT_NEAR( -0.7f, ( -twist ).getTwistAngle( axis ), 1e-4 ); // q 와 −q 는 같은 각이다

    const quaternion halfTurn = quaternion::makeFromAxisAngle( float3::UnitX, MathUtil::kPi );
    halfTurn.toSwingTwist( axis, swing, twist );
    SW_EXPECT_TRUE( twist == quaternion::Identity );
    SW_EXPECT_TRUE( swing == halfTurn );

    const float3     from     = float3::UnitZ;
    const float3     to       = float3( 0.0005f, 0.0f, 1.0f ).normalized(); // 약 0.03°
    const quaternion tinyTurn = quaternion::fromToRotation( from, to );     // `small` 은 Windows rpcndr.h 매크로라 묶음에서 앞 TU 가 연 Windows.h 에 걸린다
    SW_EXPECT_TRUE( float3::transform( from, tinyTurn ).isNearlyEqual( to, 1e-6f ) );
    SW_EXPECT_TRUE( tinyTurn._y > 0.0f );
}

/** @brief [MathTest] 행렬 isFinite 는 열여섯 성분 어디의 NaN 이든 잡고, orthogonalize 는 스케일 · 기울임을 빼 직교 회전을 남기며 거울(행렬식 음수)과 이동을 지킨다 */
SW_TEST_CASE( MathTest, MatrixIsFiniteAndOrthogonalize )
{
    float4x4 m = float4x4::Identity;
    SW_EXPECT_TRUE( m.isFinite() );
    m._43 = std::numeric_limits<float32>::infinity();
    SW_EXPECT_FALSE( m.isFinite() );

    const quaternion rotation = quaternion::makeFromYawPitchRoll( 0.3f, -0.4f, 0.5f );
    float4x4         skewed   = float4x4::makeTrs( float3( 1.0f, 2.0f, 3.0f ), rotation, float3( 2.0f, 3.0f, 0.5f ) );
    skewed._21 += 0.2f; // 기울임
    const float4x4 ortho = skewed.orthogonalize();
    SW_EXPECT_NEAR( 1.0f, ortho.determinant(), 1e-4 );
    SW_EXPECT_TRUE( ortho.getAxisLengths().isNearlyEqual( float3::UnitScale, 1e-5f ) );
    SW_EXPECT_TRUE( ortho.getTranslation() == float3( 1.0f, 2.0f, 3.0f ) );
    const float4x4 clean = float4x4::makeTrs( float3::Zero, rotation, float3( 2.0f, 3.0f, 0.5f ) ).orthogonalize();
    SW_EXPECT_TRUE( clean == float4x4::makeFromQuaternion( rotation ) );

    const float4x4 mirrored = float4x4::makeScale( -1.0f, 1.0f, 1.0f ).orthogonalize();
    SW_EXPECT_NEAR( -1.0f, mirrored.determinant(), 1e-5 );
    const float4x4 degenerate = float4x4::makeScale( 0.0f, 0.0f, 0.0f ).orthogonalize();
    SW_EXPECT_TRUE( degenerate.isFinite() );
    SW_EXPECT_NEAR( 1.0f, MathUtil::abs( degenerate.determinant() ), 1e-5 );
}

/** @brief [MathTest] AABB — 빈 상자를 옮겨도 NaN 이 아닌 빈 상자다, 점으로 넓히기 · 사방 넓히기 · 가장 가까운 점 · 거리 제곱 · 크기 */
SW_TEST_CASE( MathTest, AABBEmptyTransformAndPointQueries )
{
    const AABB moved = AABB::empty().transformedBy( float4x4::makeTranslation( 1.0f, 2.0f, 3.0f ) );
    SW_EXPECT_FALSE( moved.isValid() );
    SW_EXPECT_TRUE( moved._min.isFinite() && moved._max.isFinite() );

    const AABB box = AABB::empty().unionWith( float3( 1.0f, 0.0f, -1.0f ) ).unionWith( float3( -1.0f, 2.0f, 1.0f ) );
    SW_EXPECT_TRUE( box._min == float3( -1.0f, 0.0f, -1.0f ) );
    SW_EXPECT_TRUE( box._max == float3( 1.0f, 2.0f, 1.0f ) );
    SW_EXPECT_TRUE( box.getSize() == float3( 2.0f, 2.0f, 2.0f ) );
    SW_EXPECT_TRUE( AABB::empty().getSize() == float3::Zero );
    SW_EXPECT_TRUE( box.expandBy( 0.5f )._max == float3( 1.5f, 2.5f, 1.5f ) );
    SW_EXPECT_TRUE( box.getClosestPoint( float3( 3.0f, 1.0f, 0.0f ) ) == float3( 1.0f, 1.0f, 0.0f ) );
    SW_EXPECT_EQUAL( 0.0f, box.getDistanceSquared( float3( 0.0f, 1.0f, 0.0f ) ) );
    SW_EXPECT_NEAR( 4.0f, box.getDistanceSquared( float3( 3.0f, 1.0f, 0.0f ) ), 1e-6 );
}

/** @brief [MathTest] Ray::getPoint 는 시작점에서 방향으로 거리만큼 간 점이다 */
SW_TEST_CASE( MathTest, RayGetPointWalksAlongTheDirection )
{
    const Ray ray{ float3( 1.0f, 0.0f, 0.0f ), float3( 0.0f, 0.0f, 1.0f ) };
    SW_EXPECT_TRUE( ray.getPoint( 2.5f ) == float3( 1.0f, 0.0f, 2.5f ) );
    SW_EXPECT_TRUE( ray.getPoint( 0.0f ) == ray._origin );
}

/**
 * @brief [MathTest] lookRotation 은 앞(+Z)을 준 방향으로 돌리고, 0 방향 · 위와 나란한 방향에서도 단위 쿼터니언이다
 * @details 기저를 뷰 · 월드 행렬과 같은 함수(`computeBasisFromForwardUp`)로 만든다. 변이: 나란한 경우의 다른 위 방향을 지우면 셋째 단언이 진다.
 */
SW_TEST_CASE( MathTest, LookRotationTurnsForwardOntoTheDirection )
{
    const float3     direction = float3( 1.0f, 0.0f, 1.0f ).normalized();
    const quaternion look      = quaternion::lookRotation( direction, float3::Up );
    SW_EXPECT_NEAR( 1.0f, look.rotateVector( float3::Forward ).dot( direction ), 1e-5 );

    SW_EXPECT_NEAR( 1.0f, quaternion::lookRotation( float3::Zero, float3::Up ).norm(), 1e-5 );
    const quaternion lookUp = quaternion::lookRotation( float3::Up, float3::Up );
    SW_EXPECT_NEAR( 1.0f, lookUp.norm(), 1e-5 );
    SW_EXPECT_NEAR( 1.0f, lookUp.rotateVector( float3::Forward ).dot( float3::Up ), 1e-5 );
}

/** @brief [MathTest] float4x4::getRow 는 행 우선 배치의 한 행, getColumn 은 같은 열 번호의 성분 넷이다 */
SW_TEST_CASE( MathTest, MatrixRowAndColumnFollowRowMajorLayout )
{
    const float4x4 matrix{ 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f, 10.0f, 11.0f, 12.0f, 13.0f, 14.0f, 15.0f, 16.0f };
    SW_EXPECT_TRUE( matrix.getRow( 0 ) == float4( 1.0f, 2.0f, 3.0f, 4.0f ) );
    SW_EXPECT_TRUE( matrix.getRow( 3 ) == float4( 13.0f, 14.0f, 15.0f, 16.0f ) );
    SW_EXPECT_TRUE( matrix.getColumn( 0 ) == float4( 1.0f, 5.0f, 9.0f, 13.0f ) );
    SW_EXPECT_TRUE( matrix.getColumn( 2 ) == float4( 3.0f, 7.0f, 11.0f, 15.0f ) );
    SW_EXPECT_TRUE( matrix.getColumn( 1 ) == matrix.transpose().getRow( 1 ) );
}

/**
 * @brief [MathTest] floorDivide 는 음의 무한대 쪽으로 내리고, packInt32Pair 는 음수 · 최솟값도 그대로 풀리고, addSaturated 는 최댓값에서 멈추고,
 *        countTrailingZeros 는 가장 낮은 켜진 비트의 번호다
 */
SW_TEST_CASE( MathTest, IntegerHelpersAtTheirEdges )
{
    SW_EXPECT_EQUAL( int64{ -1 }, MathUtil::floorDivide( -1, 8 ) );
    SW_EXPECT_EQUAL( int64{ -1 }, MathUtil::floorDivide( -8, 8 ) );
    SW_EXPECT_EQUAL( int64{ -1 }, MathUtil::floorDivide( 7, -8 ) );
    SW_EXPECT_EQUAL( int64{ 1 }, MathUtil::floorDivide( 8, 8 ) );
    SW_EXPECT_EQUAL( int64{ -2 }, MathUtil::floorDivide( -9, 8 ) );
    SW_EXPECT_EQUAL( int64{ 0 }, MathUtil::floorDivide( 7, 8 ) );

    const int32  lowest = std::numeric_limits<int32>::min();
    const uint64 packed = MathUtil::packInt32Pair( -1, lowest );
    SW_EXPECT_EQUAL( -1, MathUtil::unpackHighInt32( packed ) );
    SW_EXPECT_EQUAL( lowest, MathUtil::unpackLowInt32( packed ) );
    SW_EXPECT_TRUE( MathUtil::packInt32Pair( 0, -1 ) != MathUtil::packInt32Pair( -1, 0 ) ); // 낮은 쪽의 부호가 높은 쪽으로 번지지 않는다

    const int64 highest = std::numeric_limits<int64>::max();
    SW_EXPECT_EQUAL( highest, MathUtil::addSaturated( highest, 1 ) );
    SW_EXPECT_EQUAL( highest, MathUtil::addSaturated( highest - 1, 1 ) );
    SW_EXPECT_EQUAL( int64{ 5 }, MathUtil::addSaturated( 2, 3 ) );

    SW_EXPECT_EQUAL( uint32{ 0 }, MathUtil::countTrailingZeros( uint64{ 1 } ) );
    SW_EXPECT_EQUAL( uint32{ 63 }, MathUtil::countTrailingZeros( uint64{ 1 } << 63 ) );
    SW_EXPECT_EQUAL( uint32{ 3 }, MathUtil::countTrailingZeros( uint64{ 0b101000 } ) );
}

/**
 * @brief [MathTest] computeOrientation2D 는 반시계면 양수 · 시계면 음수 · 한 줄이면 0, lerpAngle 은 ±180 도를 넘는 짧은 쪽으로 가고, lerpDelta 는 무게 0 에서 정확히 시작 값이다
 */
SW_TEST_CASE( MathTest, OrientationAndAngleInterpolationPickTheSign )
{
    const GridPoint origin{ 0, 0 };
    const GridPoint right{ 4, 0 };
    const GridPoint up{ 0, 3 };
    const GridPoint farRight{ 8, 0 };
    SW_EXPECT_EQUAL( 12, MathUtil::computeOrientation2D( origin, right, up ) ); // 넓이 × 2
    SW_EXPECT_EQUAL( -12, MathUtil::computeOrientation2D( origin, up, right ) );
    SW_EXPECT_EQUAL( 0, MathUtil::computeOrientation2D( origin, right, farRight ) );
    SW_EXPECT_TRUE( MathUtil::computeOrientation2D( float2( 0.0f, 0.0f ), float2( 1.0f, 0.0f ), float2( 0.0f, 1.0f ) ) > 0.0f );

    // 170 도 → -170 도: 짧은 쪽은 180 도를 지나는 20 도다. 긴 쪽으로 가면 가운데가 0 도다.
    const float32 from = 170.0f * MathUtil::kDegreeToRadian;
    const float32 to   = -170.0f * MathUtil::kDegreeToRadian;
    SW_EXPECT_NEAR( MathUtil::kPi, MathUtil::lerpAngle( from, to, 0.5f ), 1e-5 );
    SW_EXPECT_NEAR( from, MathUtil::lerpAngle( from, to, 0.0f ), 1e-6 );

    const float32 start = 0.1f;
    SW_EXPECT_EQUAL( start, MathUtil::lerpDelta( start, 1.0e30f, 0.0f ) ); // 큰 끝값과 섞어도 시작 값의 비트가 그대로다
    SW_EXPECT_NEAR( 1.5f, MathUtil::lerpDelta( 1.0f, 2.0f, 0.5f ), 1e-6 );
}

/**
 * @brief [MathTest] cubicBezier 는 t = 0 · 1 에서 끝 제어점이고, clampedToLength 는 길이 이하면 비트까지 그대로 · 넘으면 방향을 지키며 상한 길이다
 */
SW_TEST_CASE( MathTest, CubicBezierEndsAndClampedToLength )
{
    const float3 p0( 1.0f, 2.0f, 3.0f );
    const float3 p1( 9.0f, -4.0f, 0.5f );
    const float3 p2( -7.0f, 8.0f, 2.0f );
    const float3 p3( 4.0f, 5.0f, 6.0f );
    SW_EXPECT_TRUE( float3::cubicBezier( p0, p1, p2, p3, 0.0f ) == p0 );
    SW_EXPECT_TRUE( float3::cubicBezier( p0, p1, p2, p3, 1.0f ) == p3 );
    // 제어점이 한 줄에 고르게 놓이면 곡선은 그 선분이고 가운데는 선분의 가운데다.
    const float3 middle = float3::cubicBezier( float3( 0.0f, 0.0f, 0.0f ), float3( 1.0f, 0.0f, 0.0f ), float3( 2.0f, 0.0f, 0.0f ), float3( 3.0f, 0.0f, 0.0f ), 0.5f );
    SW_EXPECT_NEAR( 1.5f, middle._x, 1e-6 );

    const float3 shortVector( 0.3f, -0.4f, 0.0f ); // 길이 0.5
    const float3 kept = shortVector.clampedToLength( 1.0f );
    SW_EXPECT_EQUAL( shortVector._x, kept._x );
    SW_EXPECT_EQUAL( shortVector._y, kept._y );
    SW_EXPECT_EQUAL( shortVector._z, kept._z );

    const float3 longVector( 3.0f, 0.0f, -4.0f ); // 길이 5
    const float3 clamped = longVector.clampedToLength( 2.0f );
    SW_EXPECT_NEAR( 2.0f, clamped.getLength(), 1e-5 );
    SW_EXPECT_NEAR( 1.0f, clamped.normalized().dot( longVector.normalized() ), 1e-5 );
}

/**
 * @brief [MathTest] makeTangentBasis 의 세 축은 서로 수직인 단위 벡터이고(tangent × bitangent = normal), 보조 축과 나란한 법선(±Y)과 ±Z 법선에서도 NaN 이 없다
 */
SW_TEST_CASE( MathTest, TangentBasisIsOrthonormalForEveryAxisNormal )
{
    const float3 arrNormal[] = { float3( 0.0f, 0.0f, 1.0f ), float3( 0.0f, 0.0f, -1.0f ), float3( 0.0f, 1.0f, 0.0f ),
                                 float3( 0.0f, -1.0f, 0.0f ), float3( 1.0f, 0.0f, 0.0f ), float3( 1.0f, 2.0f, 3.0f ).normalized() };
    for ( const float3& normal : arrNormal )
    {
        float3 tangent;
        float3 bitangent;
        float3::makeTangentBasis( normal, tangent, bitangent );
        SW_EXPECT_TRUE( tangent.isFinite() );
        SW_EXPECT_TRUE( bitangent.isFinite() );
        SW_EXPECT_NEAR( 1.0f, tangent.getLength(), 1e-5 );
        SW_EXPECT_NEAR( 1.0f, bitangent.getLength(), 1e-5 );
        SW_EXPECT_NEAR( 0.0f, tangent.dot( normal ), 1e-5 );
        SW_EXPECT_NEAR( 0.0f, bitangent.dot( normal ), 1e-5 );
        SW_EXPECT_NEAR( 0.0f, tangent.dot( bitangent ), 1e-5 );
        SW_EXPECT_NEAR( 1.0f, tangent.cross( bitangent ).dot( normal ), 1e-5 );
    }
}

/**
 * @brief [MathTest] AABB::fromPoints 는 점 하나면 그 점, 여럿이면 축마다의 최소 · 최대이고(빈 목록은 무효), getOriginRadius 는 원점에서 가장 먼 모서리까지의 거리다
 */
SW_TEST_CASE( MathTest, AABBFromPointsAndOriginRadius )
{
    const vector<float3> listNone;
    SW_EXPECT_FALSE( AABB::fromPoints( listNone ).isValid() );

    const float3 arrSingle[] = { float3( 2.0f, -1.0f, 3.0f ) };
    const AABB   single      = AABB::fromPoints( arrSingle );
    SW_EXPECT_TRUE( single.isValid() );
    SW_EXPECT_TRUE( single._min == arrSingle[0] );
    SW_EXPECT_TRUE( single._max == arrSingle[0] );

    const float3 arrMany[] = { float3( 1.0f, 5.0f, -2.0f ), float3( -3.0f, 0.0f, 4.0f ), float3( 2.0f, -1.0f, 1.0f ) };
    const AABB   many      = AABB::fromPoints( arrMany );
    SW_EXPECT_TRUE( many._min == float3( -3.0f, -1.0f, -2.0f ) );
    SW_EXPECT_TRUE( many._max == float3( 2.0f, 5.0f, 4.0f ) );

    // 원점 밖 상자: 가장 먼 모서리는 축마다 절댓값이 큰 쪽(4, -5, 6)이다.
    const AABB away{ float3( 1.0f, -5.0f, 2.0f ), float3( 4.0f, -2.0f, 6.0f ) };
    SW_EXPECT_NEAR( MathUtil::sqrt( 16.0f + 25.0f + 36.0f ), away.getOriginRadius(), 1e-5 );
    const AABB around{ float3( -1.0f, -1.0f, -1.0f ), float3( 1.0f, 1.0f, 1.0f ) };
    SW_EXPECT_NEAR( MathUtil::sqrt( 3.0f ), around.getOriginRadius(), 1e-5 );
}

/**
 * @brief [MathTest] float2 의 오른쪽 수직 벡터는 앞이 +y 일 때 +x 이고, 앞과 직교하며 길이를 지킨다
 * @details 변이: (-y, x)(왼쪽)로 바꾸면 첫 단언이 진다.
 */
SW_TEST_CASE( MathTest, Float2PerpendicularRight )
{
    SW_EXPECT_TRUE( float2( 0.0f, 1.0f ).perpendicularRight() == float2( 1.0f, 0.0f ) );
    SW_EXPECT_TRUE( float2( 1.0f, 0.0f ).perpendicularRight() == float2( 0.0f, -1.0f ) );
    const float2 forward{ 3.0f, -4.0f };
    const float2 right = forward.perpendicularRight();
    SW_EXPECT_NEAR( 0.0f, forward.dot( right ), 1e-6 );
    SW_EXPECT_NEAR( forward.getLength(), right.getLength(), 1e-6 );
}

SW_TEST_FILE_END()
