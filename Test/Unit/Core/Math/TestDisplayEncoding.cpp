// DisplayEncoding — HDR 출력 인코딩의 CPU 거울: PQ(ST 2084) 표 값 · 왕복 · 자르기, Rec.709 → BT.2020 원색 변환(nogpu).
#include "pch.h"

#include "Core/Math/DisplayEncoding.h"
#include "Core/Math/MathUtil.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct DisplayEncodingTestAccess @brief `DisplayEncoding` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DisplayEncodingTestAccess
    {
        static float32 encodePQ( float32 nits )
        {
            const float64 luminance = static_cast<float64>( MathUtil::clamp( nits, 0.0f, DisplayEncoding::kPQMaxNits ) / DisplayEncoding::kPQMaxNits );
            const float64 powered   = MathUtil::pow( luminance, DisplayEncoding::kPQInputExponent );
            return static_cast<float32>( MathUtil::pow( ( DisplayEncoding::kPQOffset + DisplayEncoding::kPQNumeratorScale * powered ) / ( 1.0 + DisplayEncoding::kPQDenominatorScale * powered ), DisplayEncoding::kPQOutputExponent ) );
        }

        static float32 decodePQ( float32 signal )
        {
            const float64 powered   = MathUtil::pow( static_cast<float64>( MathUtil::saturate( signal ) ), 1.0 / DisplayEncoding::kPQOutputExponent );
            const float64 numerator = MathUtil::max( powered - DisplayEncoding::kPQOffset, 0.0 );
            const float64 luminance = MathUtil::pow( numerator / ( DisplayEncoding::kPQNumeratorScale - DisplayEncoding::kPQDenominatorScale * powered ), 1.0 / DisplayEncoding::kPQInputExponent );
            return static_cast<float32>( luminance * static_cast<float64>( DisplayEncoding::kPQMaxNits ) );
        }

        static float3 convertRec709ToRec2020( const float3& linearRec709 )
        {
            const float32( &matrix )[3][3] = DisplayEncoding::kArrRec709ToRec2020;
            return float3{ matrix[0][0] * linearRec709._x + matrix[0][1] * linearRec709._y + matrix[0][2] * linearRec709._z,
                           matrix[1][0] * linearRec709._x + matrix[1][1] * linearRec709._y + matrix[1][2] * linearRec709._z,
                           matrix[2][0] * linearRec709._x + matrix[2][1] * linearRec709._y + matrix[2][2] * linearRec709._z };
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestDisplayEncoding )

using namespace sw;

/**
 * @brief [DisplayEncodingTest] PQ 는 ST 2084 표 값을 낸다 — 0 nits 는 거의 0, 100 nits 0.5081, 1000 nits 0.7518, 10000 nits 1. 결함이면 HDR10 화면의 밝기가 모두 어긋난다
 */
SW_TEST_CASE( DisplayEncodingTest, PQMatchesTheST2084Table )
{
    SW_EXPECT_NEAR( 0.0f, DisplayEncodingTestAccess::encodePQ( 0.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.5081f, DisplayEncodingTestAccess::encodePQ( 100.0f ), 1.0e-4f );
    SW_EXPECT_NEAR( 0.7518f, DisplayEncodingTestAccess::encodePQ( 1000.0f ), 1.0e-4f );
    SW_EXPECT_NEAR( 1.0f, DisplayEncodingTestAccess::encodePQ( DisplayEncoding::kPQMaxNits ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, DisplayEncodingTestAccess::encodePQ( 20000.0f ), 1.0e-6f ); // 10000 위는 자른다
    SW_EXPECT_NEAR( 0.0f, DisplayEncodingTestAccess::encodePQ( -5.0f ), 1.0e-6f );
}

/**
 * @brief [DisplayEncodingTest] 디코딩은 인코딩의 역이다 — 1 ~ 10000 nits 왕복이 0.1 % 안. 되읽은 백버퍼 검사가 이 함수로 휘도를 푼다
 */
SW_TEST_CASE( DisplayEncodingTest, PQRoundTrips )
{
    for ( const float32 nits : { 1.0f, 80.0f, 200.0f, 1000.0f, 4000.0f, 10000.0f } )
    {
        const float32 decoded = DisplayEncodingTestAccess::decodePQ( DisplayEncodingTestAccess::encodePQ( nits ) );
        SW_EXPECT_NEAR( nits, decoded, nits * 1.0e-3f );
    }
}

/**
 * @brief [DisplayEncodingTest] Rec.709 → BT.2020 은 흰색을 그대로 두고 순색 빨강을 BT.2020 의 (0.627, 0.069, 0.016) 으로 옮긴다(ITU-R BT.2087). 결함이면 HDR10 의 색이 바랜다
 */
SW_TEST_CASE( DisplayEncodingTest, Rec709ToRec2020KeepsWhite )
{
    const float3 white = DisplayEncodingTestAccess::convertRec709ToRec2020( float3{ 1.0f, 1.0f, 1.0f } );
    SW_EXPECT_NEAR( 1.0f, white._x, 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, white._y, 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, white._z, 1.0e-5f );
    const float3 red = DisplayEncodingTestAccess::convertRec709ToRec2020( float3{ 1.0f, 0.0f, 0.0f } );
    SW_EXPECT_NEAR( 0.627404f, red._x, 1.0e-5f );
    SW_EXPECT_NEAR( 0.069097f, red._y, 1.0e-5f );
    SW_EXPECT_NEAR( 0.016392f, red._z, 1.0e-5f );
}

SW_TEST_FILE_END()
