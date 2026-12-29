#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/RopeLineComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRopeLine )
using namespace sw;

namespace
{
    /** @struct RopeLineComponentTestAccess @brief `RopeLineComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RopeLineComponentTestAccess
    {
        static constexpr const utf8* kMakeLineTransform = "makeLineTransform";

        static float4x4 makeLineTransform( const float3& from, const float3& to, float32 thickness ) { return test::ReflectedMethod<float4x4( const float3&, const float3&, float32 )>::callStatic<RopeLineComponent>( kMakeLineTransform, from, to, thickness ); }
    };
} // namespace

// 길이 1(Z)인 상자를 두 끝에 정확히 늘인다: 비스듬한 선도 양 끝이 맞고 굵기는 그대로다.
SW_TEST_CASE( RopeLineTest, LineTransformSpansBothEnds )
{
    const sw::float3 from{ 1.0f, 5.0f, 2.0f };
    const sw::float3 to{ 4.0f, 1.0f, -3.0f };
    const sw::float4x4 world = RopeLineComponentTestAccess::makeLineTransform( from, to, 0.05f );
    const sw::float3   start = sw::float3::transform( sw::float3{ 0.0f, 0.0f, -0.5f }, world );
    const sw::float3   end   = sw::float3::transform( sw::float3{ 0.0f, 0.0f, 0.5f }, world );
    SW_EXPECT_NEAR( 0.0f, sw::float3::getDistance( from, start ), 0.001f );
    SW_EXPECT_NEAR( 0.0f, sw::float3::getDistance( to, end ), 0.001f );
    const sw::float3 side = sw::float3::transformVector( sw::float3{ 1.0f, 0.0f, 0.0f }, world );
    SW_EXPECT_NEAR( 0.05f, side.getLength(), 0.0001f );

    // 곧게 내려간 로프(윈치)도 같다.
    const sw::float4x4 down = RopeLineComponentTestAccess::makeLineTransform( from, from - sw::float3{ 0.0f, 3.0f, 0.0f }, 0.05f );
    SW_EXPECT_NEAR( 2.0f, sw::float3::transform( sw::float3{ 0.0f, 0.0f, 0.5f }, down )._y, 0.001f );
}

SW_TEST_FILE_END()
