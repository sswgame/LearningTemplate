#include "pch.h"

#include "Core/Math/VectorMath.h"

#include "Game/Framework/Runtime/Gameplay/Law/LawResponderComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestLawResponder )
using namespace sw;

namespace
{
    /** @struct LawResponderComponentTestAccess @brief `LawResponderComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LawResponderComponentTestAccess
    {
        static constexpr const utf8* kComputeStep = "computeStep";

        static float3 computeStep( const float3& from, const float3& goal, float32 maxDistance, float32 standOff ) { return test::ReflectedMethod<float3( const float3&, const float3&, float32, float32 )>::callStatic<LawResponderComponent>( kComputeStep, from, goal, maxDistance, standOff ); }
    };
} // namespace

// LawResponderTest — 신고된 곳으로 걷는 한 걸음(nogpu).

SW_TEST_CASE( LawResponderTest, WalksFlatTowardTheGoalAndStopsShortOfIt )
{
    const sw::float3 step = LawResponderComponentTestAccess::computeStep( sw::float3{ 0.0f, 1.0f, 0.0f }, sw::float3{ 10.0f, 0.0f, 0.0f }, 2.0f, 3.0f );
    SW_EXPECT_EQUAL( step._x, 2.0f );
    SW_EXPECT_EQUAL( step._y, 1.0f );
    SW_EXPECT_EQUAL( LawResponderComponentTestAccess::computeStep( sw::float3{ 6.0f, 0.0f, 0.0f }, sw::float3{ 10.0f, 0.0f, 0.0f }, 5.0f, 3.0f )._x, 7.0f );
    SW_EXPECT_EQUAL( LawResponderComponentTestAccess::computeStep( sw::float3{ 8.0f, 0.0f, 0.0f }, sw::float3{ 10.0f, 0.0f, 0.0f }, 5.0f, 3.0f )._x, 8.0f );
}

SW_TEST_FILE_END()
