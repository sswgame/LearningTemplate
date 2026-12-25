// 미리보기 뷰포트의 포인터 입력(Model 쪽) — 왼쪽 끌기 회전과 피치 한계, 휠 거리와 최소 거리, 자유 카메라의 휠 이동.
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Common/GUI/Panel/Model/EditorPreviewViewport.h"
#include "Editor/Common/Input/Model/EditorShortcutMap.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorPreviewViewport )
using namespace sw;
using namespace sw::editor;

namespace
{
    struct TestEditorPreviewViewportInternal
    {
        static EditorPointerState makeDrag( EditorMouseButton button, const float2& delta )
        {
            EditorPointerState pointer{};
            pointer._arrDown[static_cast<size_t>( button )] = true;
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
    };
} // namespace

/** @brief [EditorPreviewViewportTest] 왼쪽 끌기는 회전만 하고(거리는 그대로) 피치는 한계에서 멈춥니다. */
SW_TEST_CASE( EditorPreviewViewportTest, LeftDragOrbitsAndClampsPitch )
{
    using Internal = TestEditorPreviewViewportInternal;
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
    using Internal = TestEditorPreviewViewportInternal;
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

SW_TEST_FILE_END()
