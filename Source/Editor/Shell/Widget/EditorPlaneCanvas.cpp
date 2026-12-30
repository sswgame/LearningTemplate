#include "pch.h"

#include "Editor/Shell/Widget/EditorPlaneCanvas.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr EditorPx kHandleRadius{ 5.0f };                               ///< 손잡이 반지름(픽셀, DPI 전). 누름 판정은 이 반지름의 정사각형이다
        constexpr float32  kSelectedHandleScale      = 1.25f;                   ///< 고른 손잡이는 조금 크게(시간축 위젯의 고른 키와 같다)
        constexpr float32  kMaxGridLineCount         = 16.0f;                   ///< 한 축의 격자선 수 상한 — 걸음은 이 수를 넘지 않는 가장 작은 1 · 2 · 5 × 10^n
        constexpr float32  kGridAlpha                = 0.25f;                   ///< 격자선의 불투명도(흐린 글자색 기준)
        constexpr float32  kCanvasMinSpan            = MathUtil::kLooseEpsilon; ///< 0 으로 나누지 않게 하는 가장 좁은 보이는 범위
        constexpr float32  kStepBase                 = 10.0f;                   ///< 격자 걸음의 자릿수 밑
        constexpr float32  kArrStepMultiple[]        = { 1.0f, 2.0f, 5.0f, kStepBase };
        constexpr int32    kCanvasCircleSegmentCount = 48; ///< 원 테두리를 그리는 선분 수

        /** @brief 폭 @p span 을 `kMaxGridLineCount` 줄 이하로 나누는 가장 작은 1 · 2 · 5 × 10^n 걸음입니다. 화면 크기를 보지 않아 창이 달라도 같은 걸음이다. */
        float32 chooseGridStep( float32 span )
        {
            const float32 minStep   = span / kMaxGridLineCount;
            float32       magnitude = 1.0f;
            while ( magnitude > minStep )
            {
                magnitude /= kStepBase;
            }
            while ( magnitude * kStepBase <= minStep )
            {
                magnitude *= kStepBase;
            }
            for ( const float32 multiple : kArrStepMultiple )
            {
                if ( magnitude * multiple >= minStep )
                    return magnitude * multiple;
            }
            return magnitude * kStepBase;
        }
    } // namespace

    EditorPlaneCanvas::EditorPlaneCanvas( const utf8* pID, const EditorHeight& height, const float2& viewMin, const float2& viewMax, State& state )
        : _idScope{ pID }
        , _state{ state }
        , _origin{}
        , _size{}
        , _viewMin{ viewMin }
        , _viewMax{ viewMax }
        , _viewCenter{ ( viewMin._x + viewMax._x ) * 0.5f, ( viewMin._y + viewMax._y ) * 0.5f }
        , _scale{ 1.0f }
        , _gridStep{ 1.0f }
    {
        const ImVec2  origin = ImGui::GetCursorScreenPos();
        const float32 spanX  = MathUtil::max( viewMax._x - viewMin._x, kCanvasMinSpan );
        const float32 spanY  = MathUtil::max( viewMax._y - viewMin._y, kCanvasMinSpan );
        _origin              = float2{ origin.x, origin.y };
        _size                = float2{ MathUtil::max( ImGui::GetContentRegionAvail().x, 1.0f ), MathUtil::max( height.toImGui(), 1.0f ) };
        _scale               = MathUtil::min( _size._x / spanX, _size._y / spanY );
        _gridStep            = chooseGridStep( MathUtil::max( spanX, spanY ) );

        ImDrawList*  pDrawList = ImGui::GetWindowDrawList();
        const ImVec2 corner{ _origin._x + _size._x, _origin._y + _size._y };
        pDrawList->AddRectFilled( origin, corner, ImGui::GetColorU32( ImGuiCol_FrameBg ) );
        pDrawList->PushClipRect( origin, corner, true );
    }

    EditorPlaneCanvas::~EditorPlaneCanvas()
    {
        ImGui::GetWindowDrawList()->PopClipRect();
        // 손잡이를 그리며 옮긴 커서를 캔버스 왼쪽 위로 돌리고, 캔버스 크기의 항목 하나로 자리를 잡는다 — 다음 위젯은 캔버스 아래에 온다.
        ImGui::SetCursorScreenPos( ImVec2( _origin._x, _origin._y ) );
        EditorWidgets::dummy( EditorSize::measured( _size._x, _size._y ) );
    }

    float2 EditorPlaneCanvas::toScreen( const float2& point ) const
    {
        // 화면 y 는 아래로 늘고 평면 세로는 위가 + 다
        return float2{ _origin._x + _size._x * 0.5f + ( point._x - _viewCenter._x ) * _scale, _origin._y + _size._y * 0.5f - ( point._y - _viewCenter._y ) * _scale };
    }

    void EditorPlaneCanvas::drawGrid( const utf8* pMarkPrefix ) const
    {
        const uint32  color  = ImGui::GetColorU32( ImGuiCol_TextDisabled, kGridAlpha );
        const float32 radius = kHandleRadius.toScreen();
        const int32   firstX = MathUtil::roundToInt<int32>( MathUtil::ceil( _viewMin._x / _gridStep ) );
        const int32   lastX  = MathUtil::roundToInt<int32>( MathUtil::floor( _viewMax._x / _gridStep ) );
        const int32   firstY = MathUtil::roundToInt<int32>( MathUtil::ceil( _viewMin._y / _gridStep ) );
        const int32   lastY  = MathUtil::roundToInt<int32>( MathUtil::floor( _viewMax._y / _gridStep ) );
        for ( int32 indexX = firstX; indexX <= lastX; ++indexX )
        {
            const float32 x = static_cast<float32>( indexX ) * _gridStep;
            drawLine( float2{ x, _viewMin._y }, float2{ x, _viewMax._y }, color, 1.0f );
        }
        for ( int32 indexY = firstY; indexY <= lastY; ++indexY )
        {
            const float32 y = static_cast<float32>( indexY ) * _gridStep;
            drawLine( float2{ _viewMin._x, y }, float2{ _viewMax._x, y }, color, 1.0f );
        }
        if ( pMarkPrefix == nullptr || EditorAutomationTags::isEnabled() == false )
            return;
        for ( int32 indexY = firstY; indexY <= lastY; ++indexY )
        {
            for ( int32 indexX = firstX; indexX <= lastX; ++indexX )
            {
                const float2 center = toScreen( float2{ static_cast<float32>( indexX ) * _gridStep, static_cast<float32>( indexY ) * _gridStep } );
                EditorAutomationTags::recordRectFormat( float2{ center._x - radius, center._y - radius }, float2{ center._x + radius, center._y + radius }, "%#.grid.%#_%#", pMarkPrefix,
                                                        indexX, indexY );
            }
        }
    }

    void EditorPlaneCanvas::drawLine( const float2& from, const float2& to, uint32 color, float32 thickness ) const
    {
        const float2 screenFrom = toScreen( from );
        const float2 screenTo   = toScreen( to );
        ImGui::GetWindowDrawList()->AddLine( ImVec2( screenFrom._x, screenFrom._y ), ImVec2( screenTo._x, screenTo._y ), color, thickness );
    }

    void EditorPlaneCanvas::drawRectangle( const float2& min, const float2& max, uint32 color ) const
    {
        // 화면에서는 세로가 뒤집혀 위 구석이 작은 y 다
        const float2 screenMin = toScreen( float2{ min._x, max._y } );
        const float2 screenMax = toScreen( float2{ max._x, min._y } );
        ImGui::GetWindowDrawList()->AddRect( ImVec2( screenMin._x, screenMin._y ), ImVec2( screenMax._x, screenMax._y ), color );
    }

    void EditorPlaneCanvas::drawFilledRectangle( const float2& min, const float2& max, uint32 color ) const
    {
        const float2 screenMin = toScreen( float2{ min._x, max._y } );
        const float2 screenMax = toScreen( float2{ max._x, min._y } );
        ImGui::GetWindowDrawList()->AddRectFilled( ImVec2( screenMin._x, screenMin._y ), ImVec2( screenMax._x, screenMax._y ), color );
    }

    void EditorPlaneCanvas::drawCircle( const float2& center, float32 radius, uint32 color ) const
    {
        const float2 screenCenter = toScreen( center );
        ImGui::GetWindowDrawList()->AddCircle( ImVec2( screenCenter._x, screenCenter._y ), radius * _scale, color, kCanvasCircleSegmentCount );
    }

    optional<float2> EditorPlaneCanvas::drawPressArea() const
    {
        const float2 screenMin = toScreen( float2{ _viewMin._x, _viewMax._y } );
        const float2 screenMax = toScreen( float2{ _viewMax._x, _viewMin._y } );
        ImGui::SetCursorScreenPos( ImVec2( screenMin._x, screenMin._y ) );
        (void)EditorWidgets::invisibleButton( "##press", EditorSize::measured( MathUtil::max( screenMax._x - screenMin._x, 1.0f ), MathUtil::max( screenMax._y - screenMin._y, 1.0f ) ) );
        if ( EditorInputGUI::wasItemClicked() == false )
            return nullopt;
        const ImVec2 mouse = ImGui::GetMousePos();
        return float2{ _viewMin._x + ( mouse.x - screenMin._x ) / _scale, _viewMax._y - ( mouse.y - screenMin._y ) / _scale };
    }

    EditorPlaneCanvas::HandleResult EditorPlaneCanvas::drawHandle( int32 handleID, const float2& position, bool bSelected )
    {
        const ScopedEditorID idScope( handleID );
        const float32        radius = kHandleRadius.toScreen();
        const float2         anchor = toScreen( position );
        ImGui::SetCursorScreenPos( ImVec2( anchor._x - radius, anchor._y - radius ) );
        (void)EditorWidgets::invisibleButton( "##handle", EditorSize::measured( radius * 2.0f, radius * 2.0f ) );
        const uint32 itemID = ImGui::GetItemID();

        HandleResult result{};
        result._position = position;
        if ( ImGui::IsItemActivated() )
        {
            _state._dragItemID = itemID;
            _state._dragOffset = float2{};
            result._bPressed   = true;
        }
        if ( _state._dragItemID == itemID )
        {
            const EditorPointerState pointer = EditorInputGUI::getPointerState();
            if ( ImGui::IsItemActive() && pointer.isDragging( MouseButton::Left ) )
            {
                const float2& drag = pointer._arrDragDelta[static_cast<size_t>( MouseButton::Left )];
                _state._dragOffset = float2{ drag._x / _scale, -drag._y / _scale };
            }
            const bool bDragged = _state._dragOffset._x != 0.0f || _state._dragOffset._y != 0.0f;
            if ( bDragged )
            {
                // 놓일 자리는 격자 걸음의 약수에 맞춘다 — 격자점으로 끌면 그 좌표가 그대로 값이 된다
                const float32 snap = _gridStep / kSnapDivisions;
                result._position   = float2{ MathUtil::snapToStep( position._x + _state._dragOffset._x, snap ), MathUtil::snapToStep( position._y + _state._dragOffset._y, snap ) };
            }
            if ( ImGui::IsItemDeactivated() )
            {
                // 놓을 때 한 번 알린다(되돌리기 한 단계)
                result._bReleased  = result._position._x != position._x || result._position._y != position._y;
                _state._dragItemID = 0;
                _state._dragOffset = float2{};
            }
        }

        // 끄는 중이면 놓일 자리에 그린다
        const float2  center = toScreen( result._position );
        const float32 size   = bSelected ? radius * kSelectedHandleScale : radius;
        ImGui::GetWindowDrawList()->AddCircleFilled( ImVec2( center._x, center._y ), size, ImGui::GetColorU32( bSelected ? ImGuiCol_CheckMark : ImGuiCol_PlotHistogram ) );
        return result;
    }
} // namespace sw::editor
