// 미리보기 뷰포트의 포인터 입력(Model 쪽) — 왼쪽 끌기 회전과 피치 한계, 휠 거리와 최소 거리, 자유 카메라의 휠 이동. 크고 작은 대상 맞추기, 렌더 타깃 넘기기, 환경 하늘 바꾸기.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Shell/GUI/Panel/Model/EditorPreviewViewport.h"
#include "Editor/Shell/Input/Model/EditorShortcutMap.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/World/Environment/Sky/SkyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/ScenePreviewPolicy.h"
#include "Engine/World/Scene/Scene.h"

#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Environment/Sky/SkyComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestEditorPreviewViewport )
using namespace sw;
using namespace sw::editor;

namespace
{
    struct EditorPreviewViewportTestInternal
    {
        static EditorPointerState makeDrag( EditorMouseButton button, const float2& delta )
        {
            EditorPointerState pointer{};
            pointer._downArray[static_cast<size_t>( button )] = true;
            pointer._delta                                  = delta;
            return pointer;
        }
        static EditorPointerState makeWheel( float32 wheel )
        {
            EditorPointerState pointer{};
            pointer._wheel = wheel;
            return pointer;
        }
        static float3 computeEye( const EditorPreviewViewport& viewport )
        {
            float4x4 viewProjection{};
            float3   eye{};
            viewport.computeViewProjection( 1.0f, viewProjection, eye );
            return eye;
        }
        static float3 computeForward( const EditorPreviewViewport& viewport )
        {
            float3 forward{};
            float3 right{};
            float3 up{};
            viewport.computeViewBasis( forward, right, up );
            return forward;
        }
        /** @brief 켜진 하늘입니다. 하나가 아니면 nullptr 이다 — 둘이면 엔진도 그리지 않는다. */
        static const SkyComponent* findOnlySky( const EditorPreviewViewport& viewport )
        {
            const SkyComponent* pFound = nullptr;
            for ( const SkyComponent* pSky : viewport.getScene()->getObjectManager()->getComponentRegistry().getAll<SkyComponent>() )
            {
                if ( pSky->isPendingDestroy() || pSky->isActiveInHierarchy() == false )
                    continue;
                if ( pFound != nullptr )
                    return nullptr;
                pFound = pSky;
            }
            return pFound;
        }
    };
} // namespace

/** @brief [EditorPreviewViewportTest] 왼쪽 끌기는 회전만 하고(거리는 그대로) 피치는 한계에서 멈춥니다. */
SW_TEST_CASE( EditorPreviewViewportTest, LeftDragOrbitsAndClampsPitch )
{
    using Internal = EditorPreviewViewportTestInternal;
    EditorPreviewViewport viewport;
    viewport.setOrbit( float3{ 0.0f, 0.0f, 0.0f }, 3.0f, 0.0f, 0.0f );
    const float3 before = Internal::computeForward( viewport );
    viewport.processPointerInput( Internal::makeDrag( EditorMouseButton::Left, float2{ 40.0f, 0.0f } ) );
    SW_EXPECT_TRUE( MathUtil::abs( Internal::computeForward( viewport )._x - before._x ) > 0.1f );
    SW_EXPECT_NEAR( viewport.getOrbitDistance(), 3.0f, 0.0001f );

    viewport.processPointerInput( Internal::makeDrag( EditorMouseButton::Left, float2{ 0.0f, 100000.0f } ) );
    SW_EXPECT_NEAR( Internal::computeForward( viewport )._y, -MathUtil::sin( EditorPreviewViewport::kMaxPitch ), 0.0001f );
}

/** @brief [EditorPreviewViewportTest] 휠은 오빗 거리를 줄이되 최소 거리에서 멈추고, 자유 카메라에서는 거리를 두고 눈을 시선 방향으로 옮깁니다. */
SW_TEST_CASE( EditorPreviewViewportTest, WheelDolliesOrbitAndMovesFreeCamera )
{
    using Internal = EditorPreviewViewportTestInternal;
    EditorPreviewViewport viewport;
    viewport.setOrbit( float3{ 0.0f, 0.0f, 0.0f }, 3.0f, 0.0f, 0.0f );
    viewport.processPointerInput( Internal::makeWheel( 1.0f ) );
    SW_EXPECT_TRUE( viewport.getOrbitDistance() < 3.0f );
    viewport.processPointerInput( Internal::makeWheel( 1000.0f ) );
    SW_EXPECT_TRUE( viewport.getOrbitDistance() >= EditorPreviewViewport::kMinDistance );

    const float3  startEye{ 1.0f, 2.0f, 3.0f };
    const float32 distance = viewport.getOrbitDistance();
    viewport.setFreeCamera( startEye, 0.0f, 0.0f, 0.0f );
    viewport.processPointerInput( Internal::makeWheel( 1.0f ) );
    const float3 moved = Internal::computeEye( viewport ) - startEye;
    SW_EXPECT_NEAR( moved._x, 0.0f, 0.0001f );
    SW_EXPECT_NEAR( moved._y, 0.0f, 0.0001f );
    SW_EXPECT_TRUE( moved._z < -0.1f ); // 요 0 · 피치 0 은 -Z 를 본다
    SW_EXPECT_NEAR( viewport.getOrbitDistance(), distance, 0.0001f );
}

/** @brief [EditorPreviewViewportTest] 작은 대상은 반지름만큼 다가가고, 기본 먼 면(200 m)보다 큰 대상은 맞춘 뒤 휠로 다가가도 뒤쪽 끝까지 먼 면 안에 듭니다. */
SW_TEST_CASE( EditorPreviewViewportTest, FramesSmallAndHugeSubjects )
{
    EditorPreviewViewport viewport;
    viewport.frameSphere( float3{}, 0.2f );
    const float32 smallDistance = viewport.getOrbitDistance();
    viewport.frameSphere( float3{}, 0.4f );
    SW_EXPECT_NEAR( viewport.getOrbitDistance(), smallDistance * 2.0f, 0.0001f );

    const float32 radius = 400.0f;
    viewport.frameSphere( float3{}, radius );
    const auto containsBack = [&viewport, radius]() -> bool
    {
        float4x4 view{};
        float4x4 projection{};
        float3   eye{};
        viewport.computeViewAndProjection( 1.0f, view, projection, eye );
        const float32 farPlane = projection._43 / ( 1.0f - projection._33 );
        return farPlane >= ( viewport.getOrbitDistance() + radius ) * 0.99f; // 행렬에서 되짚은 값의 반올림 여유
    };
    SW_EXPECT_TRUE( containsBack() );
    viewport.processPointerInput( EditorPreviewViewportTestInternal::makeWheel( 1000.0f ) );
    SW_EXPECT_TRUE( viewport.getOrbitDistance() < radius );
    SW_EXPECT_TRUE( containsBack() );
}

/** @brief [EditorPreviewViewportTest] 그린 타깃을 넘기면 뷰포트는 새 타깃을 쓰고 그린 수를 처음부터 셉니다. 연 적이 없으면 넘길 타깃이 없습니다. */
SW_TEST_CASE( EditorPreviewViewportTest, TakenRenderTargetIsReplaced )
{
    SW_REQUIRE_NOT_NULL( editor::EditorSubsystem::findEditorScope() );
    EditorPreviewViewport viewport;
    SW_EXPECT_EQUAL( viewport.takeRenderTarget(), 0u );
    SW_REQUIRE_TRUE( viewport.initialize( "TakenTarget", ScenePreviewPolicy{}, EditorPreviewEnvironment{} ) );
    const uint32 first  = viewport.takeRenderTarget();
    const uint32 second = viewport.takeRenderTarget();
    SW_EXPECT_NOT_EQUAL( first, 0u );
    SW_EXPECT_NOT_EQUAL( second, 0u );
    SW_EXPECT_NOT_EQUAL( first, second );
    SW_EXPECT_EQUAL( viewport.getSubmittedFrameCount(), 0u );
}

/** @brief [EditorPreviewViewportTest] 환경 하늘을 프리팹으로 바꾸고 빈 경로로 되돌려도 켜진 하늘은 하나이고, 대상이 제 하늘을 가진 동안은 환경 하늘이 꺼집니다. */
SW_TEST_CASE( EditorPreviewViewportTest, EnvironmentSkyStaysUnique )
{
    using Internal = EditorPreviewViewportTestInternal;
    SW_REQUIRE_NOT_NULL( editor::EditorSubsystem::findEditorScope() );
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "sky.prefab.xml" ),
                                          "<Prefab formatVersion=\"0\" name=\"Sky\"><GameObject _schemaVersion=\"0\" _name=\"Sky\" _bActive=\"true\"><_components>"
                                          "<SkyComponent _localID=\"1\" _intensity=\"3\"/></_components></GameObject></Prefab>" )
                         .has_value() );

    EditorPreviewViewport viewport;
    SW_EXPECT_FALSE( viewport.setSkyPrefab( {} ) ); // 씬이 없다
    SW_REQUIRE_TRUE( viewport.initialize( "SkyChoice", ScenePreviewPolicy{}, EditorPreviewEnvironment{} ) );
    SW_EXPECT_TRUE( viewport.hasSky() );
    const SkyComponent* pDefaultSky = Internal::findOnlySky( viewport );
    SW_REQUIRE_NOT_NULL( pDefaultSky );
    const float32 defaultIntensity = SkyComponentTestAccess::makeGradient( *pDefaultSky )._intensity;

    SW_REQUIRE_TRUE( viewport.setSkyPrefab( test::ScopedScratchDomain::makeID( "sky.prefab.xml" ).str() ) );
    const SkyComponent* pPrefabSky = Internal::findOnlySky( viewport );
    SW_REQUIRE_NOT_NULL( pPrefabSky );
    SW_EXPECT_NEAR( SkyComponentTestAccess::makeGradient( *pPrefabSky )._intensity, 3.0f, 0.0001f );

    GameObject* pSubject = viewport.getScene()->getObjectManager()->createGameObject( hashed_string( "SubjectSky" ) );
    SW_REQUIRE_NOT_NULL( pSubject );
    const SkyComponent* pSubjectSky = pSubject->addComponent<SkyComponent>();
    SW_EXPECT_TRUE( Internal::findOnlySky( viewport ) == nullptr ); // 맞추기 전에는 둘이다
    viewport.submitView();
    SW_EXPECT_TRUE( Internal::findOnlySky( viewport ) == pSubjectSky );
    pSubject->setActive( false );
    viewport.submitView();
    SW_EXPECT_TRUE( Internal::findOnlySky( viewport ) == pPrefabSky );

    viewport.shutdown(); // 창을 닫았다 다시 열어도 고른 하늘이다
    SW_REQUIRE_TRUE( viewport.initialize( "SkyChoice", ScenePreviewPolicy{}, EditorPreviewEnvironment{} ) );
    const SkyComponent* pReopenedSky = Internal::findOnlySky( viewport );
    SW_REQUIRE_NOT_NULL( pReopenedSky );
    SW_EXPECT_NEAR( SkyComponentTestAccess::makeGradient( *pReopenedSky )._intensity, 3.0f, 0.0001f );

    SW_EXPECT_TRUE( viewport.setSkyPrefab( {} ) );
    SW_EXPECT_TRUE( viewport.getSkyPrefab().empty() );
    const SkyComponent* pRestoredSky = Internal::findOnlySky( viewport );
    SW_REQUIRE_NOT_NULL( pRestoredSky );
    SW_EXPECT_NEAR( SkyComponentTestAccess::makeGradient( *pRestoredSky )._intensity, defaultIntensity, 0.0001f );
}

SW_TEST_FILE_END()
