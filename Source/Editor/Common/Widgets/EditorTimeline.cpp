#include "pch.h"

#include "Editor/Common/Widgets/EditorTimeline.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"

#include "Engine/Platform/Input/RawInputEvent.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        struct EditorTimelineInternal
        {
            static constexpr EditorPx kKeyRadius{ 4.0f };        ///< 키 마름모 반지름(픽셀, DPI 전). 누름 판정도 이 반지름 안이다
            static constexpr float32  kSelectedKeyScale = 1.25f; ///< 고른 키는 조금 크게
            static constexpr float32  kWheelZoom        = 0.8f;  ///< 휠 한 칸에 폭이 0.8 배(유니티 Timeline 과 비슷한 걸음)
            static constexpr float32  kWheelScroll      = 0.1f;  ///< 휠 한 칸에 보이는 폭의 1/10 만큼 이동
            static constexpr EditorPx kMinTickSpacing{ 64.0f };  ///< 눈금 글 사이 최소 폭(픽셀, DPI 전)
            static constexpr float32  kMajorTickRatio    = 0.4f; ///< 큰 눈금 길이(눈금자 높이 비)
            static constexpr float32  kMinorTickRatio    = 0.2f; ///< 작은 눈금 길이
            static constexpr int32    kMinorTickCount    = 5;    ///< 큰 눈금 사이를 나누는 수
            static constexpr int32    kMaxTickCount      = 512;  ///< 폭이 망가져도 눈금을 끝없이 그리지 않는다
            static constexpr uint32   kInputFocusFrames  = 3;    ///< 입력 칸이 이만큼 지나도록 포커스를 받지 못하면 닫는다
            static constexpr float32  kSelectionAlpha    = 0.35f;
            static constexpr float64  kMinSpan           = 1e-9; ///< 0 으로 나누지 않게 하는 가장 좁은 보이는 범위
            static constexpr float64  kTickBase          = 10.0; ///< 눈금 걸음의 자릿수 밑
            static constexpr float64  kTickHalfBase      = 5.0;
            static constexpr float64  kArrTickMultiple[] = { 1.0, 2.0, kTickHalfBase, kTickBase }; ///< 눈금 걸음은 1 · 2 · 5 × 10^n
            static constexpr size_t   kTextCapacity      = 64;

            struct Strip
            {
                float32 _left;
                float32 _width;
            };

            static float64 computeSpan( const EditorTimeline& desc ) { return MathUtil::max( desc._viewEnd - desc._viewBegin, kMinSpan ); }

            /** @brief 보이는 범위 [@p viewBegin, @p viewEnd] 의 @p time 이 폭 @p width 인 띠(왼쪽 @p left)에서 놓이는 화면 x 입니다. 눈금자 · 행 칸이 같은 식을 쓴다. */
            static float32 mapTimeToX( float64 viewBegin, float64 viewEnd, float32 left, float32 width, float64 time )
            {
                return left + static_cast<float32>( ( time - viewBegin ) / MathUtil::max( viewEnd - viewBegin, kMinSpan ) * static_cast<float64>( width ) );
            }

            static float32 computeX( const EditorTimeline& desc, const Strip& strip, float64 time ) { return mapTimeToX( desc._viewBegin, desc._viewEnd, strip._left, strip._width, time ); }

            static float64 findTimeAtX( const EditorTimeline& desc, const Strip& strip, float32 x )
            {
                const float64 ratio = MathUtil::clamp( static_cast<float64>( ( x - strip._left ) / strip._width ), 0.0, 1.0 );
                return desc._viewBegin + ratio * computeSpan( desc );
            }

            static float64 snapDelta( const EditorTimeline& desc, float64 delta ) { return desc._snap > 0.0 ? MathUtil::round( delta / desc._snap ) * desc._snap : delta; }

            static float64 snapTime( const EditorTimeline& desc, float64 time )
            {
                return MathUtil::clamp( snapDelta( desc, time ), desc._rangeBegin, MathUtil::max( desc._rangeBegin, desc._rangeEnd ) );
            }

            static float32 computeTextTop( float32 top, float32 height ) { return top + ( height - ImGui::GetTextLineHeight() ) * 0.5f; }

            /** @brief 이름 열의 화면 px 폭입니다. 0 이면 이름 열이 없습니다. */
            static float32 computeLabelWidth( const EditorTimeline& desc ) { return MathUtil::max( desc._labelWidth.toImGui(), 0.0f ); }

            /** @brief 이름 열을 뺀 시각 열의 자리입니다. 커서가 행(또는 눈금자) 왼쪽에 있을 때 부른다. */
            static Strip layoutStrip( const EditorTimeline& desc, float32 originX )
            {
                const float32 labelWidth = computeLabelWidth( desc );
                const float32 total      = MathUtil::max( desc._width.computeScreen(), labelWidth + 1.0f );
                return Strip{ originX + labelWidth, MathUtil::max( total - labelWidth, 1.0f ) };
            }

            /** @brief 직전 항목(시각 열 칸) 위의 Ctrl+휠(끌기 = 이동이면 그냥 휠)은 확대 · 축소, Shift+휠(가로 휠)은 이동 요청입니다. */
            static void handleWheel( const EditorTimeline& desc, const Strip& strip, EditorTimelineResult& result )
            {
                if ( ImGui::IsItemHovered() == false )
                    return;
                const EditorPointerState pointer    = EditorInputGUI::getPointerState();
                const bool               bZoomWheel = desc._drag == EditorTimelineDrag::Pan ? pointer.hasModifier( ModifierKey::Shift ) == false : pointer.hasModifier( ModifierKey::Ctrl );
                if ( pointer._wheel != 0.0f && bZoomWheel )
                {
                    result._zoomFactor = MathUtil::pow( kWheelZoom, pointer._wheel );
                    result._zoomAnchor = MathUtil::clamp( ( pointer._position._x - strip._left ) / strip._width, 0.0f, 1.0f );
                    return;
                }
                const float32 scrollWheel = pointer.hasModifier( ModifierKey::Shift ) ? pointer._wheel : pointer._wheelHorizontal;
                if ( scrollWheel != 0.0f )
                    result._scrollDelta = -static_cast<float64>( scrollWheel * kWheelScroll ) * computeSpan( desc );
            }

            /** @brief 직전 항목(시각 열 칸)을 누른 채 끌면 끈 만큼 보이는 범위를 옮기는 요청입니다(`EditorTimelineDrag::Pan`). */
            static void handlePanDrag( const EditorTimeline& desc, const Strip& strip, EditorTimelineResult& result )
            {
                const EditorPointerState pointer = EditorInputGUI::getPointerState();
                if ( ImGui::IsItemActive() && pointer.isDragging( EditorMouseButton::Left ) )
                    result._scrollDelta -= static_cast<float64>( pointer._delta._x / strip._width ) * computeSpan( desc );
            }

            /** @brief 1 · 2 · 5 × 10^n 가운데 눈금 글이 겹치지 않는 가장 작은 걸음입니다(맞춤 걸음보다 작지 않다). */
            static float64 chooseTickStep( const EditorTimeline& desc, const Strip& strip )
            {
                float64 minStep = computeSpan( desc ) * static_cast<float64>( kMinTickSpacing.toScreen() / strip._width );
                minStep         = MathUtil::max( minStep, desc._snap );
                if ( desc._pScale != nullptr && desc._pScale->_tickStepCount > 0 )
                {
                    const EditorTimelineScale& scale = *desc._pScale;
                    for ( uint32 index = 0; index < scale._tickStepCount; ++index )
                    {
                        if ( scale._pArrTickStep[index] >= minStep )
                            return scale._pArrTickStep[index];
                    }
                    const float64 largest = scale._pArrTickStep[scale._tickStepCount - 1];
                    return MathUtil::ceil( minStep / largest ) * largest;
                }
                float64 magnitude{ 1.0 };
                while ( magnitude > minStep )
                {
                    magnitude /= kTickBase;
                }
                while ( magnitude * kTickBase <= minStep )
                {
                    magnitude *= kTickBase;
                }
                for ( const float64 multiple : kArrTickMultiple )
                {
                    if ( magnitude * multiple >= minStep )
                        return magnitude * multiple;
                }
                return magnitude * kTickBase;
            }

            static void drawTicks( ImDrawList& drawList, const EditorTimeline& desc, const Strip& strip, float32 top, float32 bottom )
            {
                const float64 step       = chooseTickStep( desc, strip );
                const float64 minorStep  = step / static_cast<float64>( kMinorTickCount );
                const bool    bMinor     = desc._snap <= 0.0 || minorStep >= desc._snap;
                const float32 height     = bottom - top;
                const uint32  color      = ImGui::GetColorU32( ImGuiCol_TextDisabled );
                const float32 textY      = computeTextTop( top, height );
                const float32 padding    = ImGui::GetStyle().FramePadding.x * 0.5f;
                const float64 firstIndex = MathUtil::floor( desc._viewBegin / step );
                for ( int32 index = 0; index < kMaxTickCount; ++index )
                {
                    const float64 time = ( firstIndex + static_cast<float64>( index ) ) * step;
                    if ( time > desc._viewEnd )
                        break;
                    const float32 x = computeX( desc, strip, time );
                    if ( time >= desc._viewBegin )
                    {
                        drawList.AddLine( ImVec2( x, bottom - height * kMajorTickRatio ), ImVec2( x, bottom ), color );
                        utf8 arrText[kTextCapacity]{};
                        if ( desc._pScale != nullptr && desc._pScale->_pFormat != nullptr )
                            desc._pScale->_pFormat( time, arrText, sizeof( arrText ) );
                        else
                            ImFormatString( arrText, sizeof( arrText ), desc._pValueFormat, time );
                        drawList.AddText( ImVec2( x + padding, textY ), color, arrText );
                    }
                    if ( bMinor == false )
                        continue;
                    for ( int32 minor = 1; minor < kMinorTickCount; ++minor )
                    {
                        const float32 minorX = computeX( desc, strip, time + minorStep * static_cast<float64>( minor ) );
                        drawList.AddLine( ImVec2( minorX, bottom - height * kMinorTickRatio ), ImVec2( minorX, bottom ), color );
                    }
                }
            }

            /** @brief 재생 머리(1px 선, 데이터 색)입니다. 보이는 범위 밖이거나 끌기 = 이동이면 그리지 않는다. */
            static void drawCurrentTimeLine( ImDrawList& drawList, const EditorTimeline& desc, const Strip& strip, float32 top, float32 bottom )
            {
                const bool bOutOfView = desc._time < desc._viewBegin || desc._time > desc._viewEnd;
                if ( desc._drag == EditorTimelineDrag::Pan || bOutOfView )
                    return;
                const float32 x = computeX( desc, strip, desc._time );
                drawList.AddLine( ImVec2( x, top ), ImVec2( x, bottom ), ImGui::GetColorU32( ImGuiCol_CheckMark ) );
            }

            /** @brief 포인터 x 에 가장 가까운 키(반지름 안)의 번호입니다. 없으면 -1(`constant::invalid_index::kInt32`)입니다. */
            static int32 findKeyUnderPointer( const vector<EditorTimelineKey>& listKey, const EditorTimeline& desc, const Strip& strip, float32 radius, float32 pointerX )
            {
                int32   hit          = constant::invalid_index::kInt32;
                float32 bestDistance = radius;
                for ( size_t index = 0; index < listKey.size(); ++index )
                {
                    const float32 distance = MathUtil::abs( computeX( desc, strip, listKey[index]._time ) - pointerX );
                    if ( distance <= bestDistance )
                    {
                        bestDistance = distance;
                        hit          = static_cast<int32>( index );
                    }
                }
                return hit;
            }

            /** @brief @p time 을 덮는 구간 번호입니다(겹치면 뒤의 것). 없으면 -1(`constant::invalid_index::kInt32`)입니다. */
            static int32 findSectionAt( const vector<EditorTimelineSection>& listSection, float64 time )
            {
                int32 hit = constant::invalid_index::kInt32;
                for ( size_t index = 0; index < listSection.size(); ++index )
                {
                    if ( listSection[index]._begin <= time && time < listSection[index]._end )
                        hit = static_cast<int32>( index );
                }
                return hit;
            }

            /** @brief 포인터 x 가 구간의 어느 자리를 잡았는지입니다. 가장자리에서 @p grip 픽셀 안이면 그 가장자리, 아니면 구간 통째입니다. */
            static EditorTimelineDragTarget findSectionGrip( const EditorTimelineSection& section, const EditorTimeline& desc, const Strip& strip, float32 grip, float32 pointerX )
            {
                if ( MathUtil::abs( computeX( desc, strip, section._end ) - pointerX ) <= grip )
                    return EditorTimelineDragTarget::SectionEnd;
                if ( MathUtil::abs( computeX( desc, strip, section._begin ) - pointerX ) <= grip )
                    return EditorTimelineDragTarget::SectionBegin;
                return EditorTimelineDragTarget::Section;
            }

            /** @brief 끄는 구간을 놓을 자리로 옮깁니다(그리기용 사본). 가장자리는 맞은편을 넘지 않는다. */
            static void offsetSection( EditorTimelineSection& inoutSection, EditorTimelineDragTarget target, float64 delta )
            {
                if ( target != EditorTimelineDragTarget::SectionEnd )
                    inoutSection._begin = target == EditorTimelineDragTarget::Section ? inoutSection._begin + delta : MathUtil::min( inoutSection._begin + delta, inoutSection._end );
                if ( target != EditorTimelineDragTarget::SectionBegin )
                    inoutSection._end = target == EditorTimelineDragTarget::Section ? inoutSection._end + delta : MathUtil::max( inoutSection._end + delta, inoutSection._begin );
            }

            static void drawSections( ImDrawList& drawList, const vector<EditorTimelineSection>& listSection, const EditorTimeline& desc, const Strip& strip, float32 top, float32 bottom )
            {
                const float32 right   = strip._left + strip._width;
                const float32 padding = ImGui::GetStyle().FramePadding.x;
                const float32 textY   = computeTextTop( top, bottom - top );
                for ( const EditorTimelineSection& section : listSection )
                {
                    const float32 left = MathUtil::clamp( computeX( desc, strip, section._begin ), strip._left, right );
                    const float32 end  = MathUtil::clamp( computeX( desc, strip, section._end ), strip._left, right );
                    const uint32  fill = section._bSelected ? ImGui::GetColorU32( ImGuiCol_HeaderActive ) : section._color;
                    drawList.AddRectFilled( ImVec2( left, top ), ImVec2( MathUtil::max( end - 1.0f, left + 1.0f ), bottom ), fill );
                    if ( section._pLabel == nullptr )
                        continue;
                    const ImVec4 clip( left, top, end, bottom );
                    drawList.AddText( nullptr, 0.0f, ImVec2( left + padding, textY ), ImGui::GetColorU32( ImGuiCol_Text ), section._pLabel, nullptr, 0.0f, &clip );
                }
            }

            static void drawKeys( ImDrawList& drawList, const vector<EditorTimelineKey>& listKey, const EditorTimeline& desc, const Strip& strip, float32 centerY, float32 radius, float64 dragDelta )
            {
                for ( const EditorTimelineKey& key : listKey )
                {
                    const float64 time = key._bSelected ? key._time + dragDelta : key._time; // 끄는 중이면 놓을 자리에 그린다
                    if ( time < desc._viewBegin || time > desc._viewEnd )
                        continue;
                    const float32 x    = computeX( desc, strip, time );
                    const float32 size = key._bSelected ? radius * kSelectedKeyScale : radius;
                    drawList.AddQuadFilled( ImVec2( x, centerY - size ), ImVec2( x + size, centerY ), ImVec2( x, centerY + size ), ImVec2( x - size, centerY ),
                                            ImGui::GetColorU32( key._bSelected ? ImGuiCol_CheckMark : ImGuiCol_PlotHistogram ) );
                }
            }

            /** @brief 눈금자에서 고른 구간을 옅게 칠합니다(눈금자와 행이 같이 쓴다). */
            static void drawSelectionBand( const EditorTimelineState& state, const EditorTimeline& desc, const Strip& strip, float32 top, float32 bottom )
            {
                if ( state._bHasSelection == SW_FALSE )
                    return;
                const float32 right = strip._left + strip._width;
                const float32 begin = MathUtil::clamp( computeX( desc, strip, state._selectionBegin ), strip._left, right );
                const float32 end   = MathUtil::clamp( computeX( desc, strip, state._selectionEnd ), strip._left, right );
                if ( end > begin )
                    ImGui::GetWindowDrawList()->AddRectFilled( ImVec2( begin, top ), ImVec2( end, bottom ), ImGui::GetColorU32( ImGuiCol_Header, kSelectionAlpha ) );
            }

            /** @brief 눈금자 자리의 시각 입력 칸입니다(Ctrl+누름으로 연다). */
            static void drawTimeInput( EditorTimelineState& state, const EditorTimeline& desc, float32 width, EditorTimelineResult& result )
            {
                float64 value = desc._time;
                ImGui::SetNextItemWidth( width );
                if ( state._inputFrames == 0 )
                    ImGui::SetKeyboardFocusHere();
                if ( EditorWidgets::inputScalar( SW_WIDGET_ID( "##timelineTime" ), ImGuiDataType_Double, &value, nullptr, nullptr, desc._pValueFormat, 0, nullptr ) )
                {
                    result._time         = snapTime( desc, value );
                    result._bTimeChanged = SW_TRUE;
                }
                ++state._inputFrames;
                // 칸을 떠나면(Enter · Esc · 바깥 누름) 눈금자로 돌아간다. 포커스를 끝내 받지 못한 칸도 몇 프레임 뒤 닫는다.
                const bool bInputClosed = ImGui::IsItemDeactivated() || ( ImGui::IsItemActive() == false && state._inputFrames > kInputFocusFrames );
                if ( bInputClosed )
                    state._bTypingTime = SW_FALSE;
            }

            /** @brief 눈금자 칸을 누르고 끈 결과입니다. Ctrl+누름은 입력 칸을, Shift 끌기는 구간 선택을, 그 밖은 문지르기를 한다. */
            static void handleRulerPointer( EditorTimelineState& state, const EditorTimeline& desc, const Strip& strip, EditorTimelineResult& result )
            {
                const EditorPointerState pointer    = EditorInputGUI::getPointerState();
                const bool               bActivated = ImGui::IsItemActivated();
                if ( bActivated && pointer.hasModifier( ModifierKey::Ctrl ) )
                {
                    state._bTypingTime = SW_TRUE;
                    state._inputFrames = 0;
                }
                else if ( ImGui::IsItemActive() )
                {
                    const float64 time = snapTime( desc, findTimeAtX( desc, strip, pointer._position._x ) );
                    if ( bActivated )
                    {
                        state._bDraggingSelection = pointer.hasModifier( ModifierKey::Shift ) ? SW_TRUE : SW_FALSE;
                        state._bHasSelection      = SW_FALSE; // 누르면 앞 구간을 버린다. Shift 면 새 구간을 시작한다
                        state._selectionAnchor    = time;
                    }
                    if ( state._bDraggingSelection != SW_FALSE )
                    {
                        state._selectionBegin = MathUtil::min( state._selectionAnchor, time );
                        state._selectionEnd   = MathUtil::max( state._selectionAnchor, time );
                        state._bHasSelection  = state._selectionEnd > state._selectionBegin ? SW_TRUE : SW_FALSE;
                    }
                    else if ( bActivated || time != desc._time )
                    {
                        result._time         = time;
                        result._bTimeChanged = SW_TRUE;
                    }
                }
                if ( ImGui::IsItemDeactivated() )
                    state._bDraggingSelection = SW_FALSE;
            }
        };
    } // namespace

    EditorTimelineResult::EditorTimelineResult()
        : _time{ 0.0 }
        , _scrollDelta{ 0.0 }
        , _zoomFactor{ 1.0f }
        , _zoomAnchor{ 0.0f }
        , _bTimeChanged{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    EditorTimelineKey::EditorTimelineKey( float64 time, bool bSelected )
        : _time{ time }
        , _bSelected{ bSelected ? SW_TRUE : SW_FALSE }
        , _reserved{ 0 }
    {
    }

    EditorTimelineSection::EditorTimelineSection( float64 begin, float64 end, uint32 color, const utf8* pLabel, bool bSelected )
        : _begin{ begin }
        , _end{ end }
        , _color{ color }
        , _pLabel{ pLabel }
        , _bSelected{ bSelected ? SW_TRUE : SW_FALSE }
        , _reserved{ 0 }
    {
    }

    EditorTimelinePress::EditorTimelinePress()
        : _time{ 0.0 }
        , _keyTime{ 0.0 }
        , _keyIndex{ constant::invalid_index::kInt32 }
        , _sectionIndex{ constant::invalid_index::kInt32 }
        , _selectionMode{ SelectionMode::Replace }
    {
    }

    float32 EditorTimelineRowArea::computeX( float64 time ) const
    {
        return EditorTimelineInternal::mapTimeToX( _viewBegin, _viewEnd, _left, _right - _left, time );
    }

    void EditorTimelineRowArea::recordSectionMarks( float64 begin, float64 end, const utf8* pName ) const
    {
        if ( EditorAutomationTags::isEnabled() == false )
            return;
        const float32 beginX = computeX( begin );
        const float32 endX   = computeX( end );
        // 가장자리 띠는 구간의 절반을 넘지 않는다(좁은 구간에서 두 띠가 서로를 덮지 않게)
        const float32 grip = MathUtil::min( EditorTimelineInternal::kKeyRadius.toScreen(), ( endX - beginX ) * 0.5f );
        EditorAutomationTags::recordRect( pName, float2{ beginX, _top }, float2{ endX, _bottom } );
        EditorAutomationTags::recordRectFormat( float2{ beginX, _top }, float2{ beginX + grip, _bottom }, "%#.begin", pName );
        EditorAutomationTags::recordRectFormat( float2{ endX - grip, _top }, float2{ endX, _bottom }, "%#.end", pName );
    }

    EditorTimelineResult EditorTimeline::drawRuler( EditorTimelineState& state ) const
    {
        using Internal = EditorTimelineInternal;
        EditorTimelineResult result;
        {
            const ScopedEditorID  idScope( _pID );
            const ImVec2          origin    = ImGui::GetCursorScreenPos();
            const Internal::Strip strip     = Internal::layoutStrip( *this, origin.x );
            const float32         height    = ImGui::GetFrameHeight();
            const float32         bottom    = origin.y + height;
            ImDrawList*           pDrawList = ImGui::GetWindowDrawList();

            if ( Internal::computeLabelWidth( *this ) > 0.0f && _pTimeLabelFormat != nullptr )
            {
                utf8 arrText[Internal::kTextCapacity]{};
                ImFormatString( arrText, sizeof( arrText ), _pTimeLabelFormat, _time );
                const ImVec4 clip( origin.x, origin.y, strip._left, bottom );
                pDrawList->AddText( nullptr, 0.0f, ImVec2( origin.x + ImGui::GetStyle().FramePadding.x, Internal::computeTextTop( origin.y, height ) ), ImGui::GetColorU32( ImGuiCol_Text ), arrText,
                                    nullptr, 0.0f, &clip );
            }

            ImGui::SetCursorScreenPos( ImVec2( strip._left, origin.y ) );
            if ( state._bTypingTime != SW_FALSE )
            {
                Internal::drawTimeInput( state, *this, strip._width, result );
            }
            else
            {
                (void)ImGui::InvisibleButton( "##ruler", ImVec2( strip._width, height ) );
                if ( _drag == EditorTimelineDrag::Pan )
                    Internal::handlePanDrag( *this, strip, result );
                else
                    Internal::handleRulerPointer( state, *this, strip, result );
                if ( _pTooltip != nullptr )
                    EditorWidgets::drawTooltip( _pTooltip );
                Internal::handleWheel( *this, strip, result );

                pDrawList->AddRectFilled( ImVec2( strip._left, origin.y ), ImVec2( strip._left + strip._width, bottom ), ImGui::GetColorU32( ImGuiCol_FrameBg ) );
                pDrawList->PushClipRect( ImVec2( strip._left, origin.y ), ImVec2( strip._left + strip._width, bottom ), true );
                Internal::drawSelectionBand( state, *this, strip, origin.y, bottom );
                Internal::drawTicks( *pDrawList, *this, strip, origin.y, bottom );
                Internal::drawCurrentTimeLine( *pDrawList, *this, strip, origin.y, bottom );
                pDrawList->PopClipRect();
            }
            if ( _pMark != nullptr ) // 입력 칸을 연 동안에도 같은 자리에 찍는다
                EditorAutomationTags::recordRect( _pMark, float2{ strip._left, origin.y }, float2{ strip._left + strip._width, bottom } );
        }
        return result;
    }

    EditorTimelineResult EditorTimeline::drawTracks( EditorTimelineState& state, IEditorTimelineTrackSource& source ) const
    {
        using Internal = EditorTimelineInternal;
        EditorTimelineResult           result;
        vector<EditorTimelineKey>&     listKey     = state._listRowKey; // 상태가 저장 공간을 쥐어 프레임마다 다시 할당하지 않는다
        vector<EditorTimelineSection>& listSection = state._listRowSection;
        {
            const ScopedEditorID  idScope( _pID );
            const ImVec2          groupOrigin = ImGui::GetCursorScreenPos();
            const Internal::Strip strip       = Internal::layoutStrip( *this, groupOrigin.x );
            const float32         radius      = Internal::kKeyRadius.toScreen();
            const float32         labelWidth  = Internal::computeLabelWidth( *this );
            const float64         span        = Internal::computeSpan( *this );
            ImDrawList*           pDrawList   = ImGui::GetWindowDrawList();
            float32               groupBottom = groupOrigin.y;
            const int32           rowCount    = source.getRowCount();
            for ( int32 row = 0; row < rowCount; ++row )
            {
                const ScopedEditorID idScope2( row );
                const ImVec2         rowOrigin = ImGui::GetCursorScreenPos();
                const float32        height    = MathUtil::max( source.getRowHeightLines( row ), 1.0f ) * ImGui::GetTextLineHeight();
                const float32        top       = rowOrigin.y;
                const float32        bottom    = top + height;
                // 화면 밖 행은 자리만 차지한다(이름 열 · 키 수집 · 그리기를 하지 않는다). 끄는 중인 행은 스크롤돼 나가도 끝까지 처리한다
                const ImGuiID rowItemID = ImGui::GetID( "##row" );
                const bool    bVisible  = ImGui::IsRectVisible( ImVec2( rowOrigin.x, top ), ImVec2( strip._left + strip._width, bottom ) );
                const bool    bHeld     = ImGui::GetActiveID() == rowItemID || state._dragItemID == rowItemID;
                if ( bVisible == false && bHeld == false )
                {
                    ImGui::SetCursorScreenPos( ImVec2( strip._left, top ) );
                    ImGui::Dummy( ImVec2( strip._width, height ) );
                    source.recordRowMark( row );
                    groupBottom = bottom;
                    continue;
                }
                if ( labelWidth > 0.0f )
                    source.drawRowLabel( row, labelWidth - ImGui::GetStyle().ItemSpacing.x );
                ImGui::SetCursorScreenPos( ImVec2( strip._left, top ) );
                listKey.clear();
                listSection.clear();
                source.collectRow( row, listKey, listSection );
                (void)ImGui::InvisibleButton( "##row", ImVec2( strip._width, height ) );
                const uint32 itemID = ImGui::GetItemID();
                source.recordRowMark( row );
                const utf8* pTooltip = source.findRowTooltip( row );
                if ( pTooltip != nullptr )
                    EditorWidgets::drawTooltip( pTooltip );
                Internal::handleWheel( *this, strip, result );

                const EditorPointerState pointer        = EditorInputGUI::getPointerState();
                const bool               bSectionDrag   = source.allowsSectionDrag( row );
                const int32              hoveredSection = bSectionDrag && ImGui::IsItemHovered() ? Internal::findSectionAt( listSection, Internal::findTimeAtX( *this, strip, pointer._position._x ) ) : constant::invalid_index::kInt32;
                if ( hoveredSection >= 0 && Internal::findSectionGrip( listSection[static_cast<size_t>( hoveredSection )], *this, strip, radius, pointer._position._x ) != EditorTimelineDragTarget::Section )
                    ImGui::SetMouseCursor( ImGuiMouseCursor_ResizeEW ); // 가장자리를 끌면 길이가 바뀐다
                if ( ImGui::IsItemActivated() )
                {
                    // 누른 구간은 포인터가 가리킨 자리로 고른다(위의 가장자리 커서와 같은 판정). 맞춘 시각으로 고르면 구간 끝 쪽 반 걸음이 구간 끝으로 맞춰져
                    // 구간 밖이 되고([시작, 끝) 이다), 맞춤 걸음이 잡는 반지름의 두 배보다 넓은 행에서는 끝 가장자리를 잡을 수 없다.
                    const float64       pointerTime = Internal::findTimeAtX( *this, strip, pointer._position._x );
                    EditorTimelinePress press;
                    press._time          = Internal::snapTime( *this, pointerTime );
                    press._keyIndex      = Internal::findKeyUnderPointer( listKey, *this, strip, radius, pointer._position._x );
                    press._sectionIndex  = Internal::findSectionAt( listSection, pointerTime );
                    press._selectionMode = SelectionModeInfo::fromModifiers( pointer._modifierMask );
                    if ( press._keyIndex >= 0 )
                        press._keyTime = listKey[static_cast<size_t>( press._keyIndex )]._time;
                    source.onRowPressed( row, press );
                    if ( press._keyIndex >= 0 )
                    {
                        state._dragItemID = itemID;
                        state._dragDelta  = 0.0;
                        state._dragTarget = EditorTimelineDragTarget::Keys;
                    }
                    else if ( press._sectionIndex >= 0 && bSectionDrag )
                    {
                        state._dragItemID       = itemID;
                        state._dragDelta        = 0.0;
                        state._dragSectionIndex = static_cast<uint32>( press._sectionIndex );
                        state._dragTarget       = Internal::findSectionGrip( listSection[static_cast<size_t>( press._sectionIndex )], *this, strip, radius, pointer._position._x );
                    }
                    else if ( _drag == EditorTimelineDrag::Scrub )
                    {
                        result._time         = press._time;
                        result._bTimeChanged = SW_TRUE;
                    }
                }
                if ( _drag == EditorTimelineDrag::Pan && state._dragItemID != itemID )
                    Internal::handlePanDrag( *this, strip, result );
                if ( state._dragItemID == itemID )
                {
                    if ( ImGui::IsItemActive() && pointer.isDragging( EditorMouseButton::Left ) )
                        state._dragDelta = Internal::snapDelta( *this, static_cast<float64>( pointer._arrDragDelta[static_cast<size_t>( EditorMouseButton::Left )]._x / strip._width ) * span );
                    if ( ImGui::IsItemDeactivated() )
                    {
                        // 놓을 때 한 번 옮긴다(되돌리기 한 단계)
                        if ( state._dragDelta != 0.0 && state._dragTarget == EditorTimelineDragTarget::Keys )
                            source.onKeysMoved( state._dragDelta );
                        else if ( state._dragDelta != 0.0 )
                            source.onSectionMoved( row, static_cast<int32>( state._dragSectionIndex ), state._dragTarget, state._dragDelta );
                        state._dragItemID = 0;
                        state._dragDelta  = 0.0;
                    }
                }

                pDrawList->AddRectFilled( ImVec2( strip._left, top ), ImVec2( strip._left + strip._width, bottom ), ImGui::GetColorU32( ImGuiCol_FrameBg ) );
                pDrawList->PushClipRect( ImVec2( strip._left, top ), ImVec2( strip._left + strip._width, bottom ), true );
                Internal::drawSelectionBand( state, *this, strip, top, bottom );
                const bool bSectionDragged = state._dragItemID == itemID && state._dragTarget != EditorTimelineDragTarget::Keys;
                if ( bSectionDragged && state._dragSectionIndex < listSection.size() )
                    Internal::offsetSection( listSection[state._dragSectionIndex], state._dragTarget, state._dragDelta ); // 끄는 중이면 놓을 자리에 그린다
                Internal::drawSections( *pDrawList, listSection, *this, strip, top, bottom );
                source.drawRowGraph( row, EditorTimelineRowArea{ strip._left, top, strip._left + strip._width, bottom, _viewBegin, _viewEnd } );
                // 고른 키는 모든 행에서 함께 움직인다. 어느 행에서 끌든 고른 키를 놓을 자리에 그린다
                Internal::drawKeys( *pDrawList, listKey, *this, strip, top + height * 0.5f, radius, state.isDraggingKeys() ? state._dragDelta : 0.0 );
                const utf8* pEmptyHint = listKey.empty() && listSection.empty() ? source.findRowEmptyHint( row ) : nullptr;
                if ( pEmptyHint != nullptr )
                    pDrawList->AddText( ImVec2( strip._left + ImGui::GetStyle().FramePadding.x, Internal::computeTextTop( top, height ) ), ImGui::GetColorU32( ImGuiCol_TextDisabled ), pEmptyHint );
                pDrawList->PopClipRect();
                groupBottom = bottom;
            }
            if ( rowCount > 0 )
            {
                pDrawList->PushClipRect( ImVec2( strip._left, groupOrigin.y ), ImVec2( strip._left + strip._width, groupBottom ), true );
                Internal::drawCurrentTimeLine( *pDrawList, *this, strip, groupOrigin.y, groupBottom );
                pDrawList->PopClipRect();
            }
            state.finishOrphanedDrag( EditorInputGUI::getPointerState().isDown( EditorMouseButton::Left ) );
        }
        return result;
    }
} // namespace sw::editor
