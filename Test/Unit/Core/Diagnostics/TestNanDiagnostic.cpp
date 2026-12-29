// NanDiagnostic — 배열에서 처음 유한하지 않은 값 찾기(실수 · 수학 형식 원소), 개발 구성의 NaN 알림 매크로.
#include "pch.h"

#include "Core/Diagnostics/NanDiagnostic.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct NanDiagnosticTestAccess @brief `NanDiagnostic` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NanDiagnosticTestAccess
    {
        static size_t findFirstNonFinite( const float32* pValue, const size_t count ) { return NanDiagnostic::findFirstNonFinite( pValue, count ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestNanDiagnostic )

using namespace sw;

/**
 * @brief [NanDiagnosticTest] findFirstNonFinite 는 처음 NaN · 무한대의 번호를, 모두 유한하면 개수(끝)를 낸다 — 빈 배열도 끝이다
 */
SW_TEST_CASE( NanDiagnosticTest, FindFirstNonFiniteReturnsIndexOrCount )
{
    const float32 nan         = std::numeric_limits<float32>::quiet_NaN();
    const float32 infinity    = std::numeric_limits<float32>::infinity();
    const float32 finiteArray[] = { 0.0f, -1.0f, 3.5f, std::numeric_limits<float32>::max(), -0.0f };
    const float32 nans[]    = { 0.0f, 1.0f, nan, 2.0f, infinity };
    const float32 negInfs[] = { -infinity };
    SW_EXPECT_EQUAL( static_cast<size_t>( 5 ), NanDiagnosticTestAccess::findFirstNonFinite( finiteArray, 5 ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), NanDiagnosticTestAccess::findFirstNonFinite( nans, 5 ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( 0 ), NanDiagnosticTestAccess::findFirstNonFinite( negInfs, 1 ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( 0 ), NanDiagnosticTestAccess::findFirstNonFinite( finiteArray, 0 ) );
}

/**
 * @brief [NanDiagnosticTest] 수학 형식 배열은 원소 번호를 낸다 — 행렬 셋째의 마지막 성분이 NaN 이면 2, 쿼터니언 둘째의 w 가 무한대면 1
 */
SW_TEST_CASE( NanDiagnosticTest, FindFirstNonFiniteCountsElements )
{
    float4x4 matrices[] = { float4x4::Identity, float4x4::Identity, float4x4::Identity };
    SW_EXPECT_EQUAL( static_cast<size_t>( 3 ), NanDiagnostic::findFirstNonFinite( matrices, 3 ) );
    matrices[2]._44 = std::numeric_limits<float32>::quiet_NaN();
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), NanDiagnostic::findFirstNonFinite( matrices, 3 ) );

    quaternion rotations[] = { quaternion::Identity, quaternion::Identity };
    rotations[1]._w        = std::numeric_limits<float32>::infinity();
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), NanDiagnostic::findFirstNonFinite( rotations, 2 ) );

    const float3 positions[] = { float3::Zero, float3::UnitX };
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), NanDiagnostic::findFirstNonFinite( positions, 2 ) );
}

/**
 * @brief [NanDiagnosticTest] SW_DIAGNOSTIC_CHECK_NAN_ID 는 유한하지 않은 값에서만 Error 를 남긴다(개발 구성) — 유한한 값은 조용하다
 */
SW_TEST_CASE( NanDiagnosticTest, CheckLogsOnlyForNonFiniteValues )
{
#if defined( SW_DO_CHECKS )
    SW_EXPECT_LOG( "NanDiagnosticTest.NonFinite" ); // 이 테스트가 보려는 알림이다
#endif
    const string_view name = "Crate";
    SW_DIAGNOSTIC_CHECK_NAN_ID( "NanDiagnosticTest.NonFinite", float3( 0.0f, std::numeric_limits<float32>::quiet_NaN(), 0.0f ), name, "'%#' is not finite", name.data() );
    SW_DIAGNOSTIC_CHECK_NAN_ID( "NanDiagnosticTest.Finite", float3::UnitY, name, "'%#' must stay quiet", name.data() );
}

SW_TEST_FILE_END()
