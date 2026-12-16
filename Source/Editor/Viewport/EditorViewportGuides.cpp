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

#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Input/Model/EditorInputActionNames.h"
#include "Editor/Viewport/EditorViewportProjectionUtil.h"
#include "Editor/Viewport/Model/EditorGridLevel.h"
#include "Editor/Viewport/Model/EditorViewportProjection.h"
#include "Editor/Viewport/Model/EditorViewportRayPick.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct EditorViewportGuidesInternal
        {
            static constexpr Color kCubeBackground{ Color::fromBytes( 18, 22, 30, 200 ) };
            static constexpr Color kCubeRing{ Color::fromBytes( 55, 65, 85, 180 ) };
            static constexpr Color kAxisNegativeX{ Color::fromBytes( 130, 60, 60, 200 ) };
            static constexpr Color kAxisNegativeY{ Color::fromBytes( 50, 130, 70, 200 ) };
            static constexpr Color kAxisNegativeZ{ Color::fromBytes( 50, 70, 140, 200 ) };
            static constexpr Color kCubeHandleHovered{ Color::fromBytes( 255, 255, 255, 255 ) };
            static constexpr Color kCubeLabel{ Color::fromBytes( 15, 15, 20, 255 ) };
            static constexpr Color kRulerLine{ Color::fromBytes( 255, 215, 40, 240 ) };
            static constexpr Color kRulerAccent{ Color::fromBytes( 255, 230, 80, 255 ) };
            static constexpr Color kRulerLabelBg{ Color::fromBytes( 20, 24, 32, 220 ) };

            // 축 색의 원본이다. 그리드와 오리엔테이션 큐브가 같은 값을 읽는다. 기즈모(ImGuizmo)도 같은 관례(X 빨강, Y 초록, Z 파랑)를 쓴다.
            static constexpr Color kAxisX{ Color::fromBytes( 235, 65, 65 ) };
            static constexpr Color kAxisY{ Color::fromBytes( 65, 220, 95 ) };
            static constexpr Color kAxisZ{ Color::fromBytes( 65, 130, 245 ) };

            // 선 하나를 이 개수의 조각으로 나눠 그려서 가장자리가 흐려 보이게 한다. ImGui 의 선은 한 가지 색이다.
            static constexpr uint32  kSegmentCount    = 8;
            static constexpr float32 kMinVisibleAlpha = 0.01f;
            static constexpr float32 kMinorWidth      = 1.0f;
            static constexpr float32 kMajorWidth      = 1.5f;
            static constexpr float32 kByteMax         = 255.0f;
            static constexpr float32 kMinorColor[4]   = { 60.0f, 65.0f, 80.0f, 55.0f };
            static constexpr float32 kMajorColor[4]   = { 90.0f, 100.0f, 120.0f, 100.0f };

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
                const Color            axisColor  = bAlongV ? ( ctx._b2D ? kAxisY : kAxisZ ) : kAxisX;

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

                    float32 arrColor[4];
                    for ( uint32 channel = 0; channel < 4; ++channel )
                    {
                        arrColor[channel] = MathUtil::lerp( kMinorColor[channel], kMajorColor[channel], style._majorWeight );
                    }
                    const float32 lineAlpha = bOrigin ? 1.0f : style._visibility;
                    const float32 width     = bOrigin ? kMajorWidth : MathUtil::lerp( kMinorWidth, kMajorWidth, style._majorWeight );

                    if ( bOrigin == false && style._majorWeight >= 0.5f )
                    {
                        ++ctx._stats._majorLineCount;
                        const float32 majorPeriod = level._step * static_cast<float32>( EditorGridLevel::kMajorEvery );
                        const float32 phase       = MathUtil::abs( coordinate - MathUtil::round( coordinate / majorPeriod ) * majorPeriod );
                        if ( phase > 0.001f * level._step )
                            ++ctx._stats._misplacedMajorCount;
                    }

                    // 색이 같은 이웃 조각은 한 선으로 잇는다 — 흐림은 가장자리에만 있어 가운데 조각들은 같은 색이다(선 한 줄이 그리기 8 번이던 것을 대개 3 번 안팎으로 줄인다).
                    ImU32   runColor = 0;
                    float32 runFrom  = 0.0f;
                    float32 runTo    = 0.0f;
                    auto    flushRun = [&]()
                    {
                        if ( runColor == 0 )
                            return;
                        const float3 worldA = bAlongV ? toWorld( ctx._b2D, coordinate, across + runFrom ) : toWorld( ctx._b2D, across + runFrom, coordinate );
                        const float3 worldB = bAlongV ? toWorld( ctx._b2D, coordinate, across + runTo ) : toWorld( ctx._b2D, across + runTo, coordinate );
                        ImVec2       screenA, screenB;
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

                        ImU32 color = 0;
                        if ( bOrigin )
                        {
                            color = EditorColorUtil::toImU32( axisColor.scaleAlpha( alpha ) );
                        }
                        else
                        {
                            // 바이트 단위(0~255)로 자른 값을 0~1 로 되돌려 같은 ImU32 가 되게 한다.
                            const float32 red       = static_cast<float32>( static_cast<uint8>( arrColor[0] ) ) / kByteMax;
                            const float32 green     = static_cast<float32>( static_cast<uint8>( arrColor[1] ) ) / kByteMax;
                            const float32 blue      = static_cast<float32>( static_cast<uint8>( arrColor[2] ) ) / kByteMax;
                            const float32 alphaUnit = static_cast<float32>( MathUtil::roundToInt<uint8>( arrColor[3] * alpha ) ) / kByteMax;
                            color                   = EditorColorUtil::toImU32( Color{ red, green, blue, alphaUnit } );
                        }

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
} // namespace sw::editor

namespace sw::editor
{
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
        layout._center = float2{ canvasPosition._x + canvasSize._x - 45.0f, canvasPosition._y + topInset + 45.0f }; // HUD 박스 아래

        const float32 pitchRad = MathUtil::toRadian( cameraRotation._x );
        const float32 yawRad   = MathUtil::toRadian( cameraRotation._y );
        const float3  forward{ MathUtil::sin( yawRad ) * MathUtil::cos( pitchRad ), -MathUtil::sin( pitchRad ), MathUtil::cos( yawRad ) * MathUtil::cos( pitchRad ) };
        const float3  right{ MathUtil::cos( yawRad ), 0.0f, -MathUtil::sin( yawRad ) };
        const float3  up{ right._y * forward._z - right._z * forward._y, right._z * forward._x - right._x * forward._z, right._x * forward._y - right._y * forward._x };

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
            float3{  0.0f, -90.0f, 0.0f},
            float3{  0.0f,  90.0f, 0.0f},
            float3{ 89.0f,   0.0f, 0.0f},
            float3{-89.0f,   0.0f, 0.0f},
            float3{  0.0f, 180.0f, 0.0f},
            float3{  0.0f,   0.0f, 0.0f}
        };
        for ( uint32 axisIndex = 0; axisIndex < kOrientationAxisCount; ++axisIndex )
        {
            const float3&          direction = arrDirection[axisIndex];
            OrientationCubeHandle& handle    = layout._arrHandle[axisIndex];
            handle._axisIndex                = axisIndex;
            handle._targetRotation           = arrTarget[axisIndex];
            handle._depth                    = direction.dot( forward );
            handle._position                 = float2{ layout._center._x + direction.dot( right ) * kOrientationCubeRadius * 0.78f, layout._center._y - direction.dot( up ) * kOrientationCubeRadius * 0.78f };
            handle._radius                   = handle._depth > 0.0f ? 6.5f : 4.5f;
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
        pDrawList->AddCircleFilled( center, kOrientationCubeRadius + 6.0f, EditorColorUtil::toImU32( Internal::kCubeBackground ) );
        pDrawList->AddCircle( center, kOrientationCubeRadius + 6.0f, EditorColorUtil::toImU32( Internal::kCubeRing ), 0, 1.5f );

        const Color            arrColor[kOrientationAxisCount] = { Internal::kAxisX, Internal::kAxisNegativeX, Internal::kAxisY, Internal::kAxisNegativeY, Internal::kAxisZ, Internal::kAxisNegativeZ };
        const utf8* const      arrLabel[kOrientationAxisCount] = { "X", "-X", "Y", "-Y", "Z", "-Z" };
        const optional<uint32> hovered                         = layout.findHandleAt( mousePosition );
        for ( uint32 handleIndex = 0; handleIndex < kOrientationAxisCount; ++handleIndex )
        {
            const OrientationCubeHandle& handle = layout._arrHandle[handleIndex];
            const ImU32                  color  = EditorColorUtil::toImU32( arrColor[handle._axisIndex] );
            const ImVec2                 point( handle._position._x, handle._position._y );
            pDrawList->AddLine( center, point, color, 1.8f ); // 중심에서 뻗는 축 선
            pDrawList->AddCircleFilled( point, handle._radius, hovered == optional<uint32>{ handleIndex } ? EditorColorUtil::toImU32( Internal::kCubeHandleHovered ) : color );
            const utf8* const pLabel = arrLabel[handle._axisIndex];
            if ( handle._depth > -0.2f && pLabel[0] != '-' )
                pDrawList->AddText( ImVec2( point.x - 3.5f, point.y - 6.0f ), EditorColorUtil::toImU32( Internal::kCubeLabel ), pLabel );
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
        const bool    bOrtho     = MathUtil::abs( pProj[15] - 1.0f ) < 0.001f;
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
        if ( EditorViewportProjectionUtil::makeMouseRay( viewProj.inverse(), canvasPosition, canvasSize, mouseRay ) &&
             EditorViewportRayPick::rayHitsGround( mouseRay, dimension, groundPt ) )
        {
            if ( EditorInputGUI::readPointer().wasPressed( EditorMouseButton::Left ) )
            {
                _rulerStartWorld = groundPt;
                _rulerEndWorld   = groundPt;
                _bRulerActive    = SW_TRUE;
            }
            else if ( EditorInputGUI::readPointer().isDown( EditorMouseButton::Left ) && _bRulerActive == SW_TRUE )
            {
                _rulerEndWorld = groundPt;
            }
        }

        if ( _bRulerActive == SW_TRUE )
        {
            ImVec2 sStart, sEnd;
            if ( EditorViewportProjectionUtil::projectPoint( viewProj, _rulerStartWorld, canvasPosition, canvasSize, sStart ) &&
                 EditorViewportProjectionUtil::projectPoint( viewProj, _rulerEndWorld, canvasPosition, canvasSize, sEnd ) )
            {
                // 측정선
                pDrawList->AddLine( sStart, sEnd, EditorColorUtil::toImU32( EditorViewportGuidesInternal::kRulerLine ), 2.5f );
                pDrawList->AddCircleFilled( sStart, 5.0f, EditorColorUtil::toImU32( EditorViewportGuidesInternal::kRulerAccent ) );
                pDrawList->AddCircleFilled( sEnd, 5.0f, EditorColorUtil::toImU32( EditorViewportGuidesInternal::kRulerAccent ) );

                const float3  delta = _rulerEndWorld - _rulerStartWorld;
                const float32 dist  = delta.getLength();
                const bool    b2D   = dimension == ViewDimension::Flat2D; // 바닥 안의 둘째 축: 2D 는 Y, 3D 는 Z

                const float64                          deltaPlane = static_cast<float64>( b2D ? delta._y : delta._z );
                fixed_string<constant::buffer::kMax64> arrDistText;
                if ( b2D )
                {
                    arrDistText.assignFormat( "%# m (dX: %#, dY: %#)", Fmt( static_cast<float64>( dist ), Format().precision( 2 ) ), Fmt( static_cast<float64>( delta._x ), Format().precision( 2 ) ),
                                              Fmt( deltaPlane, Format().precision( 2 ) ) );
                }
                else
                {
                    arrDistText.assignFormat( "%# m (dX: %#, dZ: %#)", Fmt( static_cast<float64>( dist ), Format().precision( 2 ) ), Fmt( static_cast<float64>( delta._x ), Format().precision( 2 ) ),
                                              Fmt( deltaPlane, Format().precision( 2 ) ) );
                }

                const ImVec2 mid( ( sStart.x + sEnd.x ) * 0.5f, ( sStart.y + sEnd.y ) * 0.5f - 16.0f );
                pDrawList->AddRectFilled( ImVec2( mid.x - 4.0f, mid.y - 2.0f ), ImVec2( mid.x + 160.0f, mid.y + 18.0f ),
                                          EditorColorUtil::toImU32( EditorViewportGuidesInternal::kRulerLabelBg ), 4.0f );
                pDrawList->AddText( mid, EditorColorUtil::toImU32( EditorViewportGuidesInternal::kRulerAccent ), arrDistText.c_str() );
            }
        }
    }
} // namespace sw::editor
