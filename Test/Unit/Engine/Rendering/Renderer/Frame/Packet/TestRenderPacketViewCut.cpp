/**
 * @file TestRenderPacketViewCut.cpp
 * @brief 주 시점이 지난 프레임과 이어지는가(`RenderPacketViewSetup::isMainViewCut` — 이어지지 않으면 시간 누적 기록을 버린다)와 추가 뷰 자리 나누기, 패킷 없이 끝난 게임 걸음이 볼 LOD 뷰입니다.
 */
#include "pch.h"

#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/View/LODView.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderPacketViewSetup.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderViewCollector.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderViewScheduler.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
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
        static void   setLastGameOutput( RenderPacketViewSetup& views, uint32 width, uint32 height )
        {
            test::ReflectedFieldRead::write( views, "_lastGameOutputWidth", width );
            test::ReflectedFieldRead::write( views, "_lastGameOutputHeight", height );
        }

        /** @brief 화면 왼쪽 절반에 초당 @p updateRate 번(0 이면 매 프레임) 그리는 카메라를 만듭니다. */
        static CameraComponent* createHalfScreenCamera( GameObjectManager& manager, const utf8* pName, float32 updateRate )
        {
            GameObject* const      pObject = manager.createGameObject( hashed_string( pName ) );
            CameraComponent* const pCamera = pObject != nullptr ? pObject->addComponent<CameraComponent>() : nullptr;
            if ( pCamera == nullptr )
                return nullptr;
            CameraRenderOutput output{};
            output._target     = CameraOutputTarget::ScreenRect;
            output._screenRect = float4{ 0.0f, 0.0f, 0.5f, 1.0f };
            output._updateRate = updateRate;
            pCamera->setRenderOutput( output );
            return pCamera;
        }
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

/**
 * @brief [RenderPacketViewCutTest] 패킷 없이 끝난 게임 걸음(배속 프레임의 앞 걸음) 뒤 LOD 가 보는 주 시점은 그 걸음의 게임 카메라다. 게임 화면을 그린 패킷이 없으면(씬 뷰가 주 출력이어도) 뷰를 바꾸지 않는다
 * @details 지난 패킷의 뷰를 그대로 두면 애니메이션 갱신 주기가 한 프레임에 묶인 걸음 수에 따라 갈려 쓰러진 자세가 실행마다 달랐다(`shooter_3d_enemy_death`).
 */
SW_TEST_CASE( RenderPacketViewCutTest, SteppedMainViewFollowsTheGameCamera )
{
    Scene scene{ "SteppedView" };
    SW_REQUIRE_TRUE( scene.resolveActiveGameCamera() );
    CameraComponent* const pCamera = scene.getActiveGameCamera();
    SW_REQUIRE_NOT_NULL( pCamera );
    LODView hostDriven{};
    hostDriven._position    = float3{ 9.0f, 0.0f, 0.0f };
    hostDriven._bHostDriven = SW_TRUE;
    vector<LODView>       listView{ LODView{}, hostDriven };
    RenderPacketViewSetup views;
    SW_EXPECT_FALSE( views.updateSteppedLODViews( scene, listView ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, listView.size() );

    RenderPacketViewSetupTestAccess::setLastGameOutput( views, 200, 100 );
    for ( const float32 x : { 3.0f, 7.0f } )
    {
        pCamera->setLocalPosition( float3{ x, 0.0f, 0.0f } );
        SW_REQUIRE_TRUE( views.updateSteppedLODViews( scene, listView ) );
        SW_REQUIRE_EQUAL( size_t{ 2 }, listView.size() ); // 지난 걸음의 주 시점은 쌓이지 않고, 호스트가 정하는 뷰는 남는다
        SW_EXPECT_NEAR( 9.0f, listView[0]._position._x, 1e-6f );
        SW_EXPECT_NEAR( x, listView[1]._position._x, 1e-5f );
        SW_EXPECT_TRUE( listView[1]._bHostDriven == SW_FALSE );
        SW_EXPECT_TRUE( listView[1]._viewProj == pCamera->getViewProjectionMatrix( 2.0f ) );
    }
}

/**
 * @brief [RenderPacketViewCutTest] 매 프레임 그리는 화면 사각형(분할 화면)은 게임 걸음마다 패킷과 같은 투영으로 다시 짓고, 갱신 주기가 있는 것은 호스트가 정하는 뷰다
 * @details 홀수 폭이라 사각형의 픽셀 수가 반올림된다. 변이: 걸음 쪽이 반올림하지 않은 크기로 화면비를 내면 투영 단언이 진다.
 */
SW_TEST_CASE( RenderPacketViewCutTest, SteppedScreenRectViewMatchesThePacket )
{
    using Access = RenderPacketViewSetupTestAccess;
    Scene scene{ "SteppedSplitScreen" };
    SW_REQUIRE_TRUE( scene.resolveActiveGameCamera() );
    CameraComponent* const pMain = scene.getActiveGameCamera();
    SW_REQUIRE_NOT_NULL( pMain );
    GameObjectManager&     manager    = *scene.getObjectManager();
    CameraComponent* const pSplit     = Access::createHalfScreenCamera( manager, "Split", 0.0f );
    CameraComponent* const pScheduled = Access::createHalfScreenCamera( manager, "Scheduled", 5.0f );
    SW_REQUIRE_NOT_NULL( pSplit );
    SW_REQUIRE_NOT_NULL( pScheduled );
    manager.mergePendingAdds();
    pSplit->setLocalPosition( float3{ 4.0f, 0.0f, 0.0f } );

    constexpr uint32          kWidth  = 201;
    constexpr uint32          kHeight = 99;
    RenderViewScheduler       scheduler;
    vector<RenderViewRequest> listRequest;
    (void)RenderViewCollector::collectExtraViews( manager, pMain, float4x4::Identity, float3{}, kWidth, kHeight, 1.0f, 0.0, 4u, RenderViewBudget{}, scheduler, nullptr, listRequest );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listRequest.size() );
    const bool               bSplitFirst = listRequest[0]._viewID == pSplit->getComponentID();
    const RenderViewRequest& split       = listRequest[bSplitFirst ? 0 : 1];
    const RenderViewRequest& scheduled   = listRequest[bSplitFirst ? 1 : 0];
    SW_EXPECT_TRUE( split._bHostDriven == SW_FALSE );
    SW_EXPECT_TRUE( scheduled._bHostDriven == SW_TRUE );

    RenderPacketViewSetup views;
    Access::setLastGameOutput( views, kWidth, kHeight );
    vector<LODView> listView;
    SW_REQUIRE_TRUE( views.updateSteppedLODViews( scene, listView ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listView.size() ); // 주 시점과 분할 화면
    SW_EXPECT_NEAR( 4.0f, listView[1]._position._x, 1e-5f );
    SW_EXPECT_TRUE( listView[1]._viewProj == split._viewProj );
}

SW_TEST_FILE_END()
