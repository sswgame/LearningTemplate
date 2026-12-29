#include "pch.h"

#include "Editor/Viewport/EditorViewportGuides.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Ray.h"
#include "Core/String/fixed_string.h"

#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Input/Model/EditorInputAction.h"
#include "Editor/Viewport/EditorViewportProjectionUtil.h"
#include "Editor/Viewport/Model/EditorGridLevel.h"
#include "Editor/Viewport/Model/EditorViewportCamera.h"
#include "Editor/Viewport/Model/EditorViewportProjection.h"
#include "Editor/Viewport/Model/EditorViewportRayPick.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct EditorViewportGuidesInternal
        {
            static constexpr int32   kProjectionWElement       = 15; ///< 열 우선 투영 행렬의 마지막 원소 — 직교면 1, 원근이면 0
            static constexpr float32 kMajorLinePhaseTolerance  = MathUtil::kCoarseEpsilon;
            static constexpr float32 kOrientationCubeInset     = 45.0f; ///< 캔버스 오른쪽 위 모서리에서 잰 방향 큐브의 중심
            static constexpr float32 kOrientationHandleReach   = 0.78f;
            static constexpr float32 kFrontHandleRadius        = 6.5f;
            static constexpr float32 kBackHandleRadius         = 4.5f;
            static constexpr float32 kOrientationRingPadding   = 6.0f;
            static constexpr float32 kOrientationRingThickness = 1.5f;
            static constexpr float32 kAxisLineThickness        = 1.8f;
            static constexpr float32 kLabelDepthLimit          = 0.2f; ///< 이보다 뒤로 돌아간 축은 글자를 그리지 않는다
            static constexpr float32 kAxisLabelOffsetX         = 3.5f;
            static constexpr float32 kAxisLabelOffsetY         = 6.0f;
            static constexpr float32 kOrthoProjectionEpsilon   = MathUtil::kCoarseEpsilon;
            static constexpr float32 kMeasureLineThickness     = 2.5f;
            static constexpr float32 kMeasureDotRadius         = 5.0f;
            static constexpr float32 kMeasureLabelLift         = 16.0f;
            static constexpr float32 kMeasureLabelPadX         = 4.0f;
            static constexpr float32 kMeasureLabelWidth        = 160.0f;
            static constexpr float32 kMeasureLabelHeight       = 18.0f;
            static constexpr float32 kMeasureLabelRounding     = 4.0f;

            // 축 색은 테마 토큰 Viewport.Axis* 하나다 — 격자 · 방향 큐브 · 미리보기 축 표시가 같은 값을 읽는다. 음의 축 손잡이는 그 색을 어둡게 쓴다.
            static constexpr float32 kNegativeAxisBrightness = 0.55f;

            // 선 하나를 이 개수의 조각으로 나눠 그려서 가장자리가 흐려 보이게 한다. ImGui 의 선은 한 가지 색이다.
            static constexpr uint32  kSegmentCount    = 8;
            static constexpr float32 kMinVisibleAlpha = 0.01f;
            static constexpr float32 kMinorWidth      = 1.0f;
            static constexpr float32 kMajorWidth      = 1.5f;

            /** @brief 격자 선 한 방향 묶음을 그리는 데 필요한 값입니다. u · v 는 격자 평면의 두 축입니다. */
            struct GridDrawContext
            {
                ImDrawList*            _pDrawList;
                const float4x4&        _viewProj;
                const float2&          _canvasPosition;
                const float2&          _canvasSize;
                const EditorGridLevel& _level;
                EditorGridStats&       _stats;
                float32                _centerU;
                float32                _centerV;
                bool                   _b2D;
            };

            static float3 toWorld( bool b2D, float32 u, float32 v )
            {
                return b2D ? float3{ u, v, 0.0f } : float3{ u, 0.0f, v };
            }

            // bAlongV 는 선이 v 방향으로 뻗는다는 뜻이다(좌표는 u). 원점 선의 색은 3D 에서 x == 0 선이 Z 축, z == 0 선이 X 축이고, 2D 에서 x == 0 선이 Y 축이다.
            // 이 둘의 색을 바꿔 쓰면 그리드의 축 색이 오리엔테이션 큐브와 기즈모의 색과 달라진다.
            static void drawGridFamily( const GridDrawContext& ctx, bool bAlongV )
            {
                const EditorGridLevel& level      = ctx._level;
                const float32          radius     = level._radius;
                const float32          center     = bAlongV ? ctx._centerU : ctx._centerV;
                const float32          across     = bAlongV ? ctx._centerV : ctx._centerU;
                const int64            firstIndex = MathUtil::roundToIntClamped<int64>( MathUtil::ceil( ( center - radius ) / level._step ) );
                const int64            lastIndex  = MathUtil::roundToIntClamped<int64>( MathUtil::floor( ( center + radius ) / level._step ) );
                const Color            axisColor  = bAlongV ? ( ctx._b2D ? SW_THEME_COLOR( "Viewport", "AxisY" ) : SW_THEME_COLOR( "Viewport", "AxisZ" ) ) : SW_THEME_COLOR( "Viewport", "AxisX" );

                for ( int64 worldIndex = firstIndex; worldIndex <= lastIndex; ++worldIndex )
                {
                    const float32 coordinate = static_cast<float32>( worldIndex ) * level._step;
                    const float32 offset     = coordinate - center;
                    const float32 halfChord  = MathUtil::sqrt( MathUtil::max( radius * radius - offset * offset, 0.0f ) );
                    if ( halfChord <= 0.0f )
                        continue;

                    const bool                bOrigin = ( worldIndex == 0 );
                    const EditorGridLineStyle style   = EditorGridLevel::evaluateLine( worldIndex, level );
                    if ( bOrigin == false && style._visibility < kMinVisibleAlpha )
                        continue;

                    const Color   lineColor = Color::lerp( SW_THEME_COLOR( "Viewport", "GridMinor" ), SW_THEME_COLOR( "Viewport", "GridMajor" ), style._majorWeight );
                    const float32 lineAlpha = bOrigin ? 1.0f : style._visibility;
                    const float32 width     = bOrigin ? kMajorWidth : MathUtil::lerp( kMinorWidth, kMajorWidth, style._majorWeight );

                    if ( bOrigin == false && style._majorWeight >= 0.5f )
                    {
                        ++ctx._stats._majorLineCount;
                        const float32 majorPeriod = level._step * static_cast<float32>( EditorGridLevel::kMajorEvery );
                        const float32 phase       = MathUtil::abs( coordinate - MathUtil::snapToStep( coordinate, majorPeriod ) );
                        if ( phase > kMajorLinePhaseTolerance * level._step )
                            ++ctx._stats._misplacedMajorCount;
                    }

                    // 색이 같은 이웃 조각은 한 선으로 잇는다 — 흐림은 가장자리에만 있어 가운데 조각들은 같은 색이다(선 한 줄이 그리기 8 번이던 것을 대개 3 번 안팎으로 줄인다).
                    ImU32   runColor = 0;
                    float32 runFrom  = 0.0f;
                    float32 runTo    = 0.0f;
                    auto    flushRun = [&]
                    {
                        if ( runColor == 0 )
                            return;
                        const float3 worldA = bAlongV ? toWorld( ctx._b2D, coordinate, across + runFrom ) : toWorld( ctx._b2D, across + runFrom, coordinate );
                        const float3 worldB = bAlongV ? toWorld( ctx._b2D, coordinate, across + runTo ) : toWorld( ctx._b2D, across + runTo, coordinate );
                        ImVec2       screenA;
                        ImVec2       screenB;
                        if ( EditorViewportProjectionUtil::projectSegment( ctx._viewProj, worldA, worldB, ctx._canvasPosition, ctx._canvasSize, screenA, screenB ) )
                            ctx._pDrawList->AddLine( screenA, screenB, runColor, width );
                        runColor = 0;
                    };
                    for ( uint32 segment = 0; segment < kSegmentCount; ++segment )
                    {
                        const float32 from     = -halfChord + 2.0f * halfChord * static_cast<float32>( segment ) / static_cast<float32>( kSegmentCount );
                        const float32 to       = -halfChord + 2.0f * halfChord * static_cast<float32>( segment + 1 ) / static_cast<float32>( kSegmentCount );
                        const float32 middle   = 0.5f * ( from + to );
                        const float32 edgeFade = EditorGridLevel::computeEdgeFade( MathUtil::sqrt( offset * offset + middle * middle ), radius );
                        const float32 alpha    = lineAlpha * edgeFade;
                        if ( alpha < kMinVisibleAlpha )
                        {
                            flushRun();
                            continue;
                        }

                        const ImU32 color = EditorColorUtil::toImU32( ( bOrigin ? axisColor : lineColor ).scaleAlpha( alpha ) );

                        if ( color != runColor )
                        {
                            flushRun();
                            runColor = color;
                            runFrom  = from;
                        }
                        runTo = to;
                    }
                    flushRun();
                }
            }
        };
    } // namespace

    EditorViewportGuides::EditorViewportGuides()
        : _gridStats{}
        , _rulerStartWorld{ 0.0f, 0.0f, 0.0f }
        , _rulerEndWorld{ 0.0f, 0.0f, 0.0f }
        , _bRulerActive{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    EditorViewportGuides::OrientationCubeLayout EditorViewportGuides::computeOrientationCube( const float2& canvasPosition, const float2& canvasSize, float32 topInset, const float3& cameraRotation )
    {
        OrientationCubeLayout layout{};
        layout._center = float2{ canvasPosition._x + canvasSize._x - EditorViewportGuidesInternal::kOrientationCubeInset, canvasPosition._y + topInset + EditorViewportGuidesInternal::kOrientationCubeInset }; // HUD 박스 아래

        // 깊이는 보는 사람 쪽 성분이다 — 카메라를 향한 축이 앞에 크게 그려진다.
        const float3 toViewer = -EditorViewportCamera::computeForward( cameraRotation );
        const float3 right    = EditorViewportCamera::computeRight( cameraRotation );
        const float3 up       = EditorViewportCamera::computeUp( cameraRotation );

        // 축 번호는 X · -X · Y · -Y · Z · -Z 차례다(`OrientationCubeHandle::_axisIndex`). 누르면 그 축에서 바라보는 회전이다.
        const float3 arrDirection[kOrientationAxisCount] = {
            float3{ 1.0f,  0.0f,  0.0f},
            float3{-1.0f,  0.0f,  0.0f},
            float3{ 0.0f,  1.0f,  0.0f},
            float3{ 0.0f, -1.0f,  0.0f},
            float3{ 0.0f,  0.0f,  1.0f},
            float3{ 0.0f,  0.0f, -1.0f}
        };
        const float3 arrTarget[kOrientationAxisCount] = {
            {  0.0f, -90.0f, 0.0f},
            {  0.0f,  90.0f, 0.0f},
            { 89.0f,   0.0f, 0.0f},
            {-89.0f,   0.0f, 0.0f},
            {  0.0f, 180.0f, 0.0f},
            {  0.0f,   0.0f, 0.0f}
        };
        for ( uint32 axisIndex = 0; axisIndex < kOrientationAxisCount; ++axisIndex )
        {
            const float3&          direction = arrDirection[axisIndex];
            OrientationCubeHandle& handle    = layout._arrHandle[axisIndex];
            handle._axisIndex                = axisIndex;
            handle._targetRotation           = arrTarget[axisIndex];
            handle._depth                    = direction.dot( toViewer );
            handle._position                 = float2{ layout._center._x + direction.dot( right ) * kOrientationCubeRadius * EditorViewportGuidesInternal::kOrientationHandleReach, layout._center._y - direction.dot( up ) * kOrientationCubeRadius * EditorViewportGuidesInternal::kOrientationHandleReach };
            handle._radius                   = handle._depth > 0.0f ? EditorViewportGuidesInternal::kFrontHandleRadius : EditorViewportGuidesInternal::kBackHandleRadius;
        }
        // 깊이 오름차순 — 먼 것부터 그리고, 겹친 손잡이는 앞(나중) 것이 누름을 받는다.
        VectorUtil::sort( layout._arrHandle, []( const OrientationCubeHandle& lhs, const OrientationCubeHandle& rhs )
        { return lhs._depth < rhs._depth; } );
        return layout;
    }

    optional<uint32> EditorViewportGuides::OrientationCubeLayout::findHandleAt( const float2& mousePosition ) const
    {
        constexpr float32 kHoverSlack = 2.0f;
        for ( int32 handleIndex = static_cast<int32>( kOrientationAxisCount ) - 1; handleIndex >= 0; --handleIndex )
        {
            const OrientationCubeHandle& handle = _arrHandle[handleIndex];
            if ( float2::getDistance( mousePosition, handle._position ) <= handle._radius + kHoverSlack )
                return static_cast<uint32>( handleIndex );
        }
        return nullopt;
    }

    void EditorViewportGuides::drawOrientationCube( ImDrawList* pDrawList, const OrientationCubeLayout& layout, const float2& mousePosition )
    {
        if ( pDrawList == nullptr )
            return;
        using Internal = EditorViewportGuidesInternal;
        const ImVec2 center( layout._center._x, layout._center._y );
        pDrawList->AddCircleFilled( center, kOrientationCubeRadius + EditorViewportGuidesInternal::kOrientationRingPadding, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "OverlayBg" ) ) );
        pDrawList->AddCircle( center, kOrientationCubeRadius + EditorViewportGuidesInternal::kOrientationRingPadding, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "OverlayBorder" ) ), 0, EditorViewportGuidesInternal::kOrientationRingThickness );

        const Color            arrColor[kOrientationAxisCount] = { SW_THEME_COLOR( "Viewport", "AxisX" ), SW_THEME_COLOR( "Viewport", "AxisX" ).scaleBrightness( Internal::kNegativeAxisBrightness ), SW_THEME_COLOR( "Viewport", "AxisY" ), SW_THEME_COLOR( "Viewport", "AxisY" ).scaleBrightness( Internal::kNegativeAxisBrightness ), SW_THEME_COLOR( "Viewport", "AxisZ" ), SW_THEME_COLOR( "Viewport", "AxisZ" ).scaleBrightness( Internal::kNegativeAxisBrightness ) };
        const utf8* const      arrLabel[kOrientationAxisCount] = { "X", "-X", "Y", "-Y", "Z", "-Z" };
        const optional<uint32> hovered                         = layout.findHandleAt( mousePosition );
        for ( uint32 handleIndex = 0; handleIndex < kOrientationAxisCount; ++handleIndex )
        {
            const OrientationCubeHandle& handle = layout._arrHandle[handleIndex];
            const ImU32                  color  = EditorColorUtil::toImU32( arrColor[handle._axisIndex] );
            const ImVec2                 point( handle._position._x, handle._position._y );
            pDrawList->AddLine( center, point, color, EditorViewportGuidesInternal::kAxisLineThickness ); // 중심에서 뻗는 축 선
            pDrawList->AddCircleFilled( point, handle._radius, hovered == optional<uint32>{ handleIndex } ? EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "ModifierHover" ) ) : color );
            const utf8* const pLabel = arrLabel[handle._axisIndex];
            if ( handle._depth > -EditorViewportGuidesInternal::kLabelDepthLimit && pLabel[0] != '-' )
                pDrawList->AddText( ImVec2( point.x - EditorViewportGuidesInternal::kAxisLabelOffsetX, point.y - EditorViewportGuidesInternal::kAxisLabelOffsetY ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "TextOnFill" ) ), pLabel );
        }
    }

    void EditorViewportGuides::drawAdaptiveGrid( ImDrawList* pDrawList, const float2& canvasPosition, const float2& canvasSize, const float32* pView,
                                                 const float32* pProj, const float3& cameraPosition, ViewDimension dimension )
    {
        const bool bInvalidOverlayInputs = pDrawList == nullptr || pView == nullptr || pProj == nullptr;
        if ( bInvalidOverlayInputs )
            return;

        float4x4 viewProj{};
        EditorViewportProjection::loadViewProjection( pView, pProj, viewProj );

        // 격자 평면의 두 축(u, v)과 평면까지의 거리다. 2D 는 XY 평면(직교 뷰이며 보이는 반 높이로 단계를 고른다), 3D 는 XZ 바닥이다.
        const bool    b2D        = dimension == ViewDimension::Flat2D;
        const bool    bOrtho     = MathUtil::abs( pProj[EditorViewportGuidesInternal::kProjectionWElement] - 1.0f ) < EditorViewportGuidesInternal::kOrthoProjectionEpsilon;
        const float32 centerU    = cameraPosition._x;
        const float32 centerV    = b2D ? cameraPosition._y : cameraPosition._z;
        const float32 viewHeight = bOrtho && MathUtil::abs( pProj[5] ) > MathUtil::kEpsilon ? 2.0f / MathUtil::abs( pProj[5] ) : ( b2D ? cameraPosition._z : cameraPosition._y );

        const EditorGridLevel level = EditorGridLevel::selectLevel( viewHeight );

        EditorGridStats& stats     = _gridStats;
        stats._step                = level._step;
        stats._cameraPosition      = cameraPosition;
        stats._majorLineCount      = 0;
        stats._misplacedMajorCount = 0;
        stats._frame               = ImGui::GetFrameCount();

        const EditorViewportGuidesInternal::GridDrawContext context{ pDrawList, viewProj, canvasPosition, canvasSize, level, stats, centerU, centerV, b2D };
        EditorViewportGuidesInternal::drawGridFamily( context, true );
        EditorViewportGuidesInternal::drawGridFamily( context, false );
    }

    void EditorViewportGuides::processRulerTool( ImDrawList* pDrawList, const float2& canvasPosition, const float2& canvasSize, const float32* pView,
                                                 const float32* pProj, bool bShowRuler, ViewDimension dimension )
    {
        const bool bInvalidRulerInputs = pDrawList == nullptr || pView == nullptr || pProj == nullptr;
        if ( bInvalidRulerInputs )
            return;

        if ( EditorInputGUI::isActionDown( EditorInputAction::ViewportRulerHold ) == false && bShowRuler == false )
        {
            _bRulerActive = SW_FALSE;
            return;
        }

        float4x4 viewProj{};
        EditorViewportProjection::loadViewProjection( pView, pProj, viewProj );

        // 마우스 아래 바닥(3D 는 Y = 0, 2D 는 Z = 0 — 격자 · 애셋 드롭과 같은 바닥)의 점이 자의 엔드포인트다. 2D 직교 카메라는 Y = 0 과 나란해 맞지 않았다.
        Ray    mouseRay{};
        float3 groundPt{};
        if ( EditorViewportProjectionUtil::tryMakeMouseRay( viewProj.inverse(), canvasPosition, canvasSize, mouseRay ) &&
             EditorViewportRayPick::rayHitsGround( mouseRay, dimension, groundPt ) )
        {
            if ( EditorInputGUI::getPointerState().wasPressed( EditorMouseButton::Left ) )
            {
                _rulerStartWorld = groundPt;
                _rulerEndWorld   = groundPt;
                _bRulerActive    = SW_TRUE;
            }
            else if ( EditorInputGUI::getPointerState().isDown( EditorMouseButton::Left ) && _bRulerActive == SW_TRUE )
            {
                _rulerEndWorld = groundPt;
            }
        }

        if ( _bRulerActive == SW_TRUE )
        {
            ImVec2 sStart;
            ImVec2 sEnd;
            if ( EditorViewportProjectionUtil::projectPoint( viewProj, _rulerStartWorld, canvasPosition, canvasSize, sStart ) &&
                 EditorViewportProjectionUtil::projectPoint( viewProj, _rulerEndWorld, canvasPosition, canvasSize, sEnd ) )
            {
                // 측정선
                pDrawList->AddLine( sStart, sEnd, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "Measure" ) ), EditorViewportGuidesInternal::kMeasureLineThickness );
                pDrawList->AddCircleFilled( sStart, EditorViewportGuidesInternal::kMeasureDotRadius, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "Label" ) ) );
                pDrawList->AddCircleFilled( sEnd, EditorViewportGuidesInternal::kMeasureDotRadius, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "Label" ) ) );

                const float3  delta = _rulerEndWorld - _rulerStartWorld;
                const float32 dist  = delta.getLength();
                const bool    b2D   = dimension == ViewDimension::Flat2D; // 바닥 안의 둘째 축: 2D 는 Y, 3D 는 Z

                const float64                          deltaPlane = static_cast<float64>( b2D ? delta._y : delta._z );
                fixed_string<constant::buffer::kMax64> arrDistText;
                if ( b2D )
                {
                    formatstring( arrDistText, "%# m (dX: %#, dY: %#)", Fmt( static_cast<float64>( dist ), Format().precision( 2 ) ), Fmt( static_cast<float64>( delta._x ), Format().precision( 2 ) ),
                                  Fmt( deltaPlane, Format().precision( 2 ) ) );
                }
                else
                {
                    formatstring( arrDistText, "%# m (dX: %#, dZ: %#)", Fmt( static_cast<float64>( dist ), Format().precision( 2 ) ), Fmt( static_cast<float64>( delta._x ), Format().precision( 2 ) ),
                                  Fmt( deltaPlane, Format().precision( 2 ) ) );
                }

                const ImVec2 mid( ( sStart.x + sEnd.x ) * 0.5f, ( sStart.y + sEnd.y ) * 0.5f - EditorViewportGuidesInternal::kMeasureLabelLift );
                pDrawList->AddRectFilled( ImVec2( mid.x - EditorViewportGuidesInternal::kMeasureLabelPadX, mid.y - 2.0f ), ImVec2( mid.x + EditorViewportGuidesInternal::kMeasureLabelWidth, mid.y + EditorViewportGuidesInternal::kMeasureLabelHeight ),
                                          EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "OverlayBg" ) ), EditorViewportGuidesInternal::kMeasureLabelRounding );
                pDrawList->AddText( mid, EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "Label" ) ), arrDistText.c_str() );
            }
        }
    }
} // namespace sw::editor
