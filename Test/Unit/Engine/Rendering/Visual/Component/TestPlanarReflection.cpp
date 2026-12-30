#include "pch.h"

#include "Core/Math/MatrixMath.h"

#include "Engine/Rendering/Visual/Component/PlanarReflectionComponent.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Scene/Scene.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPlanarReflection )
using namespace sw;

namespace
{
    /** @struct PlanarReflectionComponentTestAccess @brief `PlanarReflectionComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PlanarReflectionComponentTestAccess
    {
        static constexpr const utf8* kComputeView = "computeView";

        static optional<CameraWindowView> computeView( const float4x4& mirrorWorld, const float3& viewerEye ) { return test::ReflectedMethod<optional<CameraWindowView>( const float4x4&, const float3& )>::callStatic<PlanarReflectionComponent>( kComputeView, mirrorWorld, viewerEye ); }
    };
} // namespace

// PlanarReflectionTest — 평면 거울: 반사 카메라의 화면 네 귀가 거울의 네 귀와 맞는지. 디바이스 없음(nogpu).

/**
 * @brief [PlanarReflectionTest] 비스듬히 선 거울을 옆에서 봐도 반사 카메라의 NDC 네 귀가 거울 사각형의 네 귀다
 * @details 렌즈 시프트의 부호나 카메라의 좌우가 틀리면 귀가 ±1 을 벗어난다. 엔진 카메라의 뷰 · 투영 행렬로 그대로 검사한다.
 */
SW_TEST_CASE( PlanarReflectionTest, CaptureCameraFramesExactlyTheMirror )
{
    sw::Scene scene( "MirrorScene" );
    SW_REQUIRE_TRUE( scene.resolveActiveGameCamera() );
    sw::CameraComponent* pViewer = scene.getActiveGameCamera();
    SW_REQUIRE_NOT_NULL( pViewer );
    pViewer->setLocalPosition( sw::float3{ 3.0f, 2.5f, -4.0f } );

    sw::GameObject* pMirrorObject = scene.getObjectManager()->createGameObject( sw::hashed_string( "Mirror" ) );
    SW_REQUIRE_NOT_NULL( pMirrorObject );
    sw::SceneComponent* pMirror = pMirrorObject->addComponent<sw::SceneComponent>();
    SW_REQUIRE_NOT_NULL( pMirror );
    pMirror->setLocalPosition( sw::float3{ -1.0f, 1.0f, 2.0f } );
    pMirror->setLocalRotation( sw::float3{ 0.0f, 0.4f, 0.0f } );
    pMirror->setLocalScale( sw::float3{ 4.0f, 2.0f, 1.0f } );

    sw::GameObject* pCaptureObject = scene.getObjectManager()->createGameObject( sw::hashed_string( "MirrorCamera" ) );
    SW_REQUIRE_NOT_NULL( pCaptureObject );
    sw::CameraComponent* pCapture = pCaptureObject->addComponent<sw::CameraComponent>();
    SW_REQUIRE_NOT_NULL( pCapture );
    pCapture->setRole( sw::CameraRole::Capture );
    sw::CameraRenderOutput output;
    output._target              = sw::CameraOutputTarget::RenderTexture;
    output._renderTexture       = sw::hashed_string( "rendertarget/test_mirror" );
    output._renderTextureWidth  = 512;
    output._renderTextureHeight = 256;
    pCapture->setRenderOutput( output );
    sw::PlanarReflectionComponent* pReflection = pCaptureObject->addComponent<sw::PlanarReflectionComponent>();
    SW_REQUIRE_NOT_NULL( pReflection );
    pReflection->setMirrorObject( pMirrorObject->getHandle() );

    {
        sw::TickContext context{ pReflection->getOwner(), sw::GameSeconds{ 0.016f } };
        pReflection->onTick( context );
    }

    const sw::float4x4 mirrorWorld    = pMirror->getWorldMatrix();
    const sw::float4x4 viewProjection = pCapture->getViewProjectionMatrix( 2.0f );
    for ( int32 cornerIndex = 0; cornerIndex < 4; ++cornerIndex )
    {
        const sw::float4 local{ ( cornerIndex & 1 ) != 0 ? 0.5f : -0.5f, ( cornerIndex & 2 ) != 0 ? 0.5f : -0.5f, 0.0f, 1.0f };
        const sw::float4 clip = sw::float4::transform( sw::float4::transform( local, mirrorWorld ), viewProjection );
        SW_REQUIRE_TRUE( clip._w > 0.0f );
        SW_EXPECT_NEAR( -2.0f * local._x, clip._x / clip._w, 1e-3f ); // 거울 너머에서 보므로 좌우가 뒤집힌다
        SW_EXPECT_NEAR( 2.0f * local._y, clip._y / clip._w, 1e-3f );
    }
}

/**
 * @brief [PlanarReflectionTest] 눈이 거울 평면에 붙으면 뷰를 만들지 않고, 어느 면에서 보든 눈은 거울 너머에 비친다
 */
SW_TEST_CASE( PlanarReflectionTest, EyeOnThePlaneHasNoView )
{
    const sw::float4x4 mirrorWorld = sw::float4x4::makeTrs( sw::float3{ 0.0f, 0.0f, 0.0f }, sw::float3{ 0.0f, 0.0f, 0.0f }, sw::float3{ 1.0f, 1.0f, 1.0f } );
    SW_EXPECT_FALSE( PlanarReflectionComponentTestAccess::computeView( mirrorWorld, sw::float3{ 5.0f, 0.0f, 0.0f } ).has_value() );
    const sw::optional<sw::CameraWindowView> view = PlanarReflectionComponentTestAccess::computeView( mirrorWorld, sw::float3{ 0.0f, 0.0f, 3.0f } );
    SW_REQUIRE_TRUE( view.has_value() );
    SW_EXPECT_NEAR( -3.0f, view->_eye._z, 1e-4f );
}

SW_TEST_FILE_END()
