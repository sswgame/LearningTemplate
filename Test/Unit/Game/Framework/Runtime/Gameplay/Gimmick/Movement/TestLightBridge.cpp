#include "pch.h"

#include "Core/Math/VectorMath.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/LightBridgeComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestLightBridge )
using namespace sw;

namespace
{
    /** @struct LightBridgeComponentTestAccess @brief `LightBridgeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LightBridgeComponentTestAccess
    {
        static constexpr const utf8* kComputeSlab = "computeSlab";

        static void computeSlab( float32 length, float32 width, float32 thickness, float3& outHalfExtents, float3& outCenter ) { test::ReflectedMethod<void( float32, float32, float32, float3&, float3& )>::callStatic<LightBridgeComponent>( kComputeSlab, length, width, thickness, outHalfExtents, outCenter ); }
    };
} // namespace

SW_TEST_CASE( LightBridgeTest, SlabStartsAtTheEmitterAndReachesTheLength )
{
    sw::float3 halfExtents{};
    sw::float3 center{};
    LightBridgeComponentTestAccess::computeSlab( 8.0f, 2.0f, 0.1f, halfExtents, center );
    SW_EXPECT_EQUAL( 1.0f, halfExtents._x );
    SW_EXPECT_EQUAL( 4.0f, halfExtents._z );
    SW_EXPECT_EQUAL( 4.0f, center._z );
    SW_EXPECT_EQUAL( 0.0f, center._z - halfExtents._z );
}

SW_TEST_FILE_END()
