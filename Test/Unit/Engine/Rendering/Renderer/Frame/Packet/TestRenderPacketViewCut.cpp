/**
 * @file TestRenderPacketViewCut.cpp
 * @brief 주 시점이 지난 프레임과 이어지는가(`RenderPacketViewSetup::isMainViewCut` — 이어지지 않으면 시간 누적 기록을 버린다)와 추가 뷰 자리를 나누는 규칙입니다.
 */
#include "pch.h"

#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Renderer/Frame/Packet/RenderPacketViewSetup.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRenderPacketViewCut )

using namespace sw;

namespace
{
    /** @struct RenderPacketViewSetupTestAccess @brief `RenderPacketViewSetup` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RenderPacketViewSetupTestAccess
    {
        static constexpr const utf8* kIsMainViewCut = "isMainViewCut";
        static constexpr const utf8* kComputeMaxCameraViewCount = "computeMaxCameraViewCount";

        static bool   isMainViewCut( uint64 previousCameraID, uint64 cameraID, const double3& previousOrigin, const double3& origin ) { return test::ReflectedMethod<bool( uint64, uint64, const double3&, const double3& )>::callStatic<RenderPacketViewSetup>( kIsMainViewCut, previousCameraID, cameraID, previousOrigin, origin ); }
        static uint32 computeMaxCameraViewCount( uint32 maxExtraViewCount, bool bCaptureView ) { return test::ReflectedMethod<uint32( uint32, bool )>::callStatic<RenderPacketViewSetup>( kComputeMaxCameraViewCount, maxExtraViewCount, bCaptureView ); }
    };
} // namespace

/** @brief [RenderPacketViewCutTest] 같은 카메라 · 같은 원점만 이어진다 — 다른 카메라(시퀀서 컷 · 씬 전환)와 원점 이동은 컷이다. 변이: 둘 중 하나의 비교를 빼면 그 단언이 진다. */
SW_TEST_CASE( RenderPacketViewCutTest, CameraChangeAndOriginShiftAreCuts )
{
    const double3 origin{ 100.0, 0.0, -200.0 };
    SW_EXPECT_FALSE( RenderPacketViewSetupTestAccess::isMainViewCut( 7u, 7u, origin, origin ) );
    SW_EXPECT_TRUE( RenderPacketViewSetupTestAccess::isMainViewCut( 7u, 8u, origin, origin ) );
    SW_EXPECT_TRUE( RenderPacketViewSetupTestAccess::isMainViewCut( 7u, 7u, origin, double3{ 1100.0, 0.0, -200.0 } ) );
    SW_EXPECT_TRUE( RenderPacketViewSetupTestAccess::isMainViewCut( 0u, 7u, origin, origin ) ); // 카메라가 없던 프레임 뒤
}

/** @brief [RenderPacketViewCutTest] 실시간 반사를 찍는 뷰가 있으면 카메라 뷰가 한 자리를 남긴다. 자리가 하나면 카메라 뷰의 것이다. 변이: 한 자리를 빼지 않으면 카메라 뷰가 다 찬 장면에서 반사가 굶는다. */
SW_TEST_CASE( RenderPacketViewCutTest, ReflectionCaptureKeepsOneViewSlot )
{
    SW_EXPECT_EQUAL( RenderPacketViewSetupTestAccess::computeMaxCameraViewCount( 4u, true ), 3u );
    SW_EXPECT_EQUAL( RenderPacketViewSetupTestAccess::computeMaxCameraViewCount( 4u, false ), 4u );
    SW_EXPECT_EQUAL( RenderPacketViewSetupTestAccess::computeMaxCameraViewCount( 1u, true ), 1u );
}

SW_TEST_FILE_END()
