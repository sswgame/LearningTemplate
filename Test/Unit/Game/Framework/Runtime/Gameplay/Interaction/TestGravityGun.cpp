#include "pch.h"

#include "Core/Math/VectorMath.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/ForceGrabComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGravityGun )
using namespace sw;

namespace
{
    /** @struct ForceGrabComponentTestAccess @brief `ForceGrabComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ForceGrabComponentTestAccess
    {
        static constexpr const utf8* kComputePullVelocity = "computePullVelocity";

        static float3 computePullVelocity( const float3& from, const float3& to, float32 speed, float32 stepSeconds ) { return test::ReflectedMethod<float3( const float3&, const float3&, float32, float32 )>::callStatic<ForceGrabComponent>( kComputePullVelocity, from, to, speed, stepSeconds ); }
    };
} // namespace

SW_TEST_CASE( GravityGunTest, PullDoesNotOvershootTheGoal )
{
    const sw::float3 goal{ 0.0f, 0.0f, 0.0f };
    SW_EXPECT_NEAR( -10.0f, ForceGrabComponentTestAccess::computePullVelocity( sw::float3{ 5.0f, 0.0f, 0.0f }, goal, 10.0f, 0.1f )._x, 1.0e-4f );
    SW_EXPECT_NEAR( -2.0f, ForceGrabComponentTestAccess::computePullVelocity( sw::float3{ 0.2f, 0.0f, 0.0f }, goal, 10.0f, 0.1f )._x, 1.0e-4f );
    SW_EXPECT_EQUAL( 0.0f, ForceGrabComponentTestAccess::computePullVelocity( goal, goal, 10.0f, 0.1f )._x );
}

SW_TEST_FILE_END()
