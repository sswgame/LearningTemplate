#include "pch.h"

#include "Core/Math/VectorMath.h"

#include "Game/Framework/Runtime/Character/Camera/GroupCameraComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGroupCamera )

using namespace sw;

namespace
{
    /** @struct GroupCameraComponentTestAccess @brief `GroupCameraComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GroupCameraComponentTestAccess
    {
        static constexpr const utf8* kComputeFraming = "computeFraming";

        static optional<GroupFraming> computeFraming( const vector<float3>& listPosition, float32 freeExtent, float32 zoomPerMeter, float32 maxZoom ) { return test::ReflectedMethod<optional<GroupFraming>( const vector<float3>&, float32, float32, float32 )>::callStatic<GroupCameraComponent>( kComputeFraming, listPosition, freeExtent, zoomPerMeter, maxZoom ); }
    };
} // namespace

SW_TEST_CASE( GroupCameraTest, BacksOffOnlyWhenPlayersSpread )
{
    SW_EXPECT_FALSE( GroupCameraComponentTestAccess::computeFraming( {}, 3.0f, 0.1f, 2.0f ).has_value() );

    const vector<float3> listClose{
        float3{0.0f, 0.0f, 0.0f},
        float3{4.0f, 0.0f, 0.0f}
    };
    const auto tight = GroupCameraComponentTestAccess::computeFraming( listClose, 3.0f, 0.1f, 2.0f );
    SW_REQUIRE_TRUE( tight.has_value() );
    SW_EXPECT_NEAR( 2.0f, tight->_focus._x, 1e-5f );
    SW_EXPECT_NEAR( 1.0f, tight->_zoom, 1e-5f );

    const vector<float3> listFar{
        float3{-8.0f, 0.0f, 0.0f},
        float3{ 8.0f, 0.0f, 2.0f}
    };
    const auto spread = GroupCameraComponentTestAccess::computeFraming( listFar, 3.0f, 0.1f, 2.0f );
    SW_REQUIRE_TRUE( spread.has_value() );
    SW_EXPECT_NEAR( 1.5f, spread->_zoom, 1e-5f ); // 반 너비 8 m 는 여유 3 m 를 5 m 넘는다

    const vector<float3> listBeyond{
        float3{-100.0f, 0.0f, 0.0f},
        float3{ 100.0f, 0.0f, 0.0f}
    };
    SW_EXPECT_NEAR( 2.0f, GroupCameraComponentTestAccess::computeFraming( listBeyond, 3.0f, 0.1f, 2.0f )->_zoom, 1e-5f );
}

SW_TEST_FILE_END()
