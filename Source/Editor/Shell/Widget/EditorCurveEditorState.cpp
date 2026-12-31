#include "pch.h"

#include "Editor/Shell/Widget/EditorCurveEditorState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Input/Model/EditorInputAction.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        struct EditorCurveEditorStateInternal
        {
            static constexpr float32 kOneDecimalStep       = 0.1f; ///< 눈금 간격이 이보다 크면 소수 한 자리로 적는다
            static constexpr float32 kTwoDecimalStep       = 0.01f;
            static constexpr float32 kZeroLabelRatio       = 0.01f; ///< 0 에 붙은 눈금은 -0 대신 0 으로 적는다
            static constexpr float32 kEmptyLabelPadX       = 4.0f;
            static constexpr float32 kPreviewFrameInset    = 4.0f;
            static constexpr float32 kPreviewLineThickness = 1.5f;
            static constexpr float32 kMinPreviewWidth      = 32.0f;
            static constexpr float32 kMinPreviewHeight     = 8.0f;
            static constexpr float32 kMinCanvasSize        = 64.0f;
            static constexpr float32 kTangentHandleRatio   = 0.8f;

            static constexpr EditorPx kKeyRadius{ 4.5f };        ///< 키 점 반지름
            static constexpr EditorPx kPickRadius{ 8.0f };       ///< 키 · 손잡이를 맞히는 반경
            static constexpr EditorPx kTangentLength{ 40.0f };   ///< 접선 손잡이 길이
            static constexpr EditorPx kGridMinPixels{ 48.0f };   ///< 격자 줄 사이 최소 간격
            static constexpr float32  kPreviewSamples   = 64.0f; ///< 미리보기 꺾은선 점 수
            static constexpr float32  kWheelZoomPerStep = 1.15f;
            static constexpr float32  kPreviewColumns   = 8.0f; ///< 키 속성 줄의 이징 미리보기 폭(글자 칸)

            static ImVec2 toImVec2( const float2& value ) { return ImVec2{ value._x, value._y }; }

            /** @brief 보이는 시간 범위를 픽셀 두 칸마다 표본으로 꺾은선을 그립니다. */
            static void drawCurveLine( ImDrawList& drawList, const EditorCurveView& view, const FloatCurve& curve, ImU32 color, float32 thickness, float32 pixelStep )
            {
                if ( curve._listKey.empty() )
                    return;
                const uint32 sampleCount = static_cast<uint32>( MathUtil::max( view._frameSize._x / pixelStep, 2.0f ) );
                ImVec2       previous{};
                for ( uint32 sampleIndex = 0; sampleIndex <= sampleCount; ++sampleIndex )
                {
                    const float32 time  = view._timeMin + ( view._timeMax - view._timeMin ) * static_cast<float32>( sampleIndex ) / static_cast<float32>( sampleCount );
                    const ImVec2  point = toImVec2( view.toScreen( time, *curve.evaluate( time ) ) ); // 위에서 키가 있음을 확인했다
                    if ( sampleIndex > 0 )
                        drawList.AddLine( previous, point, color, thickness );
                    previous = point;
                }
            }

            /** @brief 눈금 간격 @p step 에 맞는 소수 자릿수입니다(1 이상은 정수, 0.1 은 한 자리 …). */
            static const utf8* getTickFormat( float32 step )
            {
                if ( step >= 1.0f )
                    return "%.0f";
                if ( step >= kOneDecimalStep )
                    return "%.1f";
                if ( step >= kTwoDecimalStep )
                    return "%.2f";
                return "%.3f";
            }

            /** @brief 격자(시간 · 값 눈금)와 눈금 글을 그립니다. */
            static void drawGrid( ImDrawList& drawList, const EditorCurveView& view, vector<float32>& listTick )
            {
                const ImU32                            lineColor = ImGui::GetColorU32( ImGuiCol_Border );
                const ImU32                            textColor = ImGui::GetColorU32( ImGuiCol_TextDisabled );
                const float32                          gridMin   = kGridMinPixels.toScreen();
                const float32                          left      = view._frameMin._x;
                const float32                          top       = view._frameMin._y;
                const float32                          right     = left + view._frameSize._x;
                const float32                          bottom    = top + view._frameSize._y;
                fixed_string<constant::buffer::kMax32> label;

                const float32 timeStep = EditorCurveView::computeGridStep( view._timeMax - view._timeMin, view._frameSize._x, gridMin );
                EditorCurveView::collectGridTicks( view._timeMin, view._timeMax, timeStep, listTick );
                for ( const float32 time : listTick )
                {
                    const float32 x = view.toScreen( time, 0.0f )._x;
                    drawList.AddLine( ImVec2{ x, top }, ImVec2{ x, bottom }, lineColor );
                    formatstring( label, getTickFormat( timeStep ), MathUtil::abs( time ) < timeStep * kZeroLabelRatio ? 0.0f : time );
                    drawList.AddText( ImVec2{ x + 2.0f, bottom - ImGui::GetTextLineHeight() }, textColor, label.c_str() );
                }
                const float32 valueStep = EditorCurveView::computeGridStep( view._valueMax - view._valueMin, view._frameSize._y, gridMin );
                EditorCurveView::collectGridTicks( view._valueMin, view._valueMax, valueStep, listTick );
                for ( const float32 value : listTick )
                {
                    const float32 y = view.toScreen( 0.0f, value )._y;
                    drawList.AddLine( ImVec2{ left, y }, ImVec2{ right, y }, lineColor );
                    formatstring( label, getTickFormat( valueStep ), MathUtil::abs( value ) < valueStep * kZeroLabelRatio ? 0.0f : value );
                    drawList.AddText( ImVec2{ left + 2.0f, y - ImGui::GetTextLineHeight() }, textColor, label.c_str() );
                }
            }

            /** @brief 방금 둔 아이템의 자리에 미리보기(배경 · 꺾은선)를 그립니다. */
            static void paintPreview( const FloatCurve& curve, const ImVec2& size, ImU32 background )
            {
                const ImVec2 minPoint = ImGui::GetItemRectMin();
                ImDrawList&  drawList = *ImGui::GetWindowDrawList();
                drawList.AddRectFilled( minPoint, ImVec2{ minPoint.x + size.x, minPoint.y + size.y }, background, ImGui::GetStyle().FrameRounding );
                if ( curve._listKey.empty() )
                {
                    drawList.AddText( ImVec2{ minPoint.x + kEmptyLabelPadX, minPoint.y + 2.0f }, ImGui::GetColorU32( ImGuiCol_TextDisabled ), SW_LOCKEY( "EdCommon", "CurveNoKeys" ) );
                    return;
                }
                EditorCurveView view{};
                view._frameMin  = float2{ minPoint.x + 2.0f, minPoint.y + 2.0f };
                view._frameSize = float2{ size.x - kPreviewFrameInset, size.y - kPreviewFrameInset };
                view.fitToCurve( curve, 0.0f );
                drawCurveLine( drawList, view, curve, ImGui::GetColorU32( ImGuiCol_PlotLines ), kPreviewLineThickness, MathUtil::max( view._frameSize._x / kPreviewSamples, 1.0f ) );
            }

            /** @brief 고른 키의 시각 · 값 · 보간 칸입니다. 입력을 마쳤으면 true 입니다. */
            static bool drawSelectedKeyProperties( EditorCurveEditorState& state )
            {
                FloatCurve& curve = state._working;
                if ( state.getSelectedKey() >= curve._listKey.size() )
                {
                    ImGui::TextDisabled( "%s", SW_LOCKEY( "EdCommon", "CurveEditorHint" ) );
                    return false;
                }
                FloatCurveKey&    key              = curve._listKey[state.getSelectedKey()];
                bool              bFinished        = false;
                constexpr float32 kKeyFieldColumns = 16.0f; ///< 글자 칸 수
                const float32     width            = EditorChrome::measureColumns( kKeyFieldColumns );
                // 이름을 필드 앞에 둔다(ImGui 기본은 필드 뒤라 "0.000 Time 0.240 Value" 처럼 이름과 값이 어긋나 읽힌다).
                EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdText", "Time" ) );
                ImGui::SetNextItemWidth( width );
                EditorWidgets::inputFloat( SW_WIDGET_ID( "##time" ), &key._time, 0.0f, 0.0f, "%.3f" );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "CurveKeyTime" ) );
                if ( ImGui::IsItemDeactivatedAfterEdit() )
                {
                    key._time = EditorCurveView::clampKeyTime( curve, state.getSelectedKey(), key._time );
                    bFinished = true;
                }
                ImGui::SameLine();
                EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdText", "Value" ) );
                ImGui::SetNextItemWidth( width );
                EditorWidgets::inputFloat( SW_WIDGET_ID( "##value" ), &key._value, 0.0f, 0.0f, "%.3f" );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "CurveKeyValue" ) );
                bFinished = bFinished || ImGui::IsItemDeactivatedAfterEdit();
                ImGui::SameLine();
                EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdText", "Interpolation" ) );
                ImGui::SetNextItemWidth( width );
                if ( EditorWidgets::comboEnum( SW_WIDGET_ID( "##interpolation" ), key._interpolation ) )
                    bFinished = true;
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "CurveKeyInterpolation" ) );
                // Eased 키만 이징 곡선을 고른다 — 곡선 표는 블렌드와 같다(BlendCurve).
                if ( key._interpolation == CurveInterpolation::Eased )
                {
                    ImGui::SameLine();
                    EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdText", "Easing" ) );
                    ImGui::SetNextItemWidth( width );
                    if ( EditorWidgets::comboEnum( SW_WIDGET_ID( "##easing" ), key._easing ) )
                        bFinished = true;
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "CurveKeyEasing" ) );
                    // 같은 줄에 둔다 — 줄을 더하면 키를 누른 다음 프레임에 캔버스가 내려가 끌기가 튄다.
                    ImGui::SameLine();
                    EditorCurveEditorState::drawReadOnlyPreview( EditorCurveView::makeEasingPreview( key._easing ), EditorWidth::columns( kPreviewColumns ), EditorHeight::measured( ImGui::GetFrameHeight() ) );
                }
                if ( bFinished )
                    curve.sortAndComputeAutoTangents();
                return bFinished;
            }

            /** @brief 오른쪽 클릭 메뉴입니다. 동작을 골랐으면 true 입니다. */
            static bool drawContextMenu( EditorCurveEditorState& state, const utf8* pMarkScope )
            {
                const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "CurveMenu" );
                if ( popupScope.isOpen() == false )
                    return false;
                FloatCurve& curve   = state._working;
                bool        bEdited = false;
                if ( state._menuKey < curve._listKey.size() )
                {
                    FloatCurveKey& key = curve._listKey[state._menuKey];
                    if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "DeleteKey" ) } ) )
                    {
                        VectorUtil::removeAt( curve._listKey, state._menuKey );
                        state.selectKey( constant::InvalidIndex::kUint32 );
                        bEdited = true;
                    }
                    const EnumInfo* pInterpolationInfo = EnumNameCache::findEnumInfo<CurveInterpolation>();
                    SW_ASSERT( pInterpolationInfo != nullptr ); // ENUM() 열거형이고 에디터는 엔진 서비스를 묶은 뒤에 그린다
                    for ( const EnumInfo::EnumeratorInfo& enumerator : pInterpolationInfo->_listEnumerator )
                    {
                        const CurveInterpolation mode = static_cast<CurveInterpolation>( enumerator._value );
                        if ( bEdited == false && EditorWidgets::drawMenuItem( { EditorWidgets::findEnumLabel( pInterpolationInfo, enumerator._value ), key._interpolation == mode } ) )
                        {
                            key._interpolation = mode;
                            bEdited            = true;
                        }
                    }
                    // 이징 곡선은 하위 메뉴다 — 고르면 그 키가 Eased 가 된다(언리얼 키 우클릭의 보간 메뉴와 같은 자리).
                    if ( bEdited == false )
                    {
                        if ( const EditorWidgets::ScopedMenu easingMenu = EditorWidgets::beginMenu( SW_LOCKEY( "EdText", "Easing" ) ) )
                        {
                            const EnumInfo* pEasingInfo = EnumNameCache::findEnumInfo<BlendCurve>();
                            SW_ASSERT( pEasingInfo != nullptr );
                            for ( const EnumInfo::EnumeratorInfo& enumerator : pEasingInfo->_listEnumerator )
                            {
                                const BlendCurve easing   = static_cast<BlendCurve>( enumerator._value );
                                const bool       bCurrent = key._interpolation == CurveInterpolation::Eased && key._easing == easing;
                                if ( bEdited == false && EditorWidgets::drawMenuItem( { EditorWidgets::findEnumLabel( pEasingInfo, enumerator._value ), bCurrent } ) )
                                {
                                    key._interpolation = CurveInterpolation::Eased;
                                    key._easing        = easing;
                                    bEdited            = true;
                                }
                            }
                        }
                    }
                    if ( bEdited == false && EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "AutoTangent" ), key._bAutoTangent } ) )
                    {
                        key._bAutoTangent = key._bAutoTangent == false;
                        bEdited           = true;
                    }
                }
                else
                {
                    if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "AddKey" ) } ) )
                    {
                        state.selectKey( curve.addKey( state._menuTime, state._menuValue ) );
                        bEdited = true;
                    }
                    EditorAutomationTags::recordFormat( "%#.menu.addKey", pMarkScope );
                    const string fitShortcut = EditorInputGUI::makeShortcutLabel( EditorInputAction::ViewFrameHovered );
                    if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "FitView" ), false, nullptr, EditorButtonShortcut::ofText( fitShortcut.c_str() ) } ) )
                        state._bFitPending = true;
                }
                if ( bEdited )
                    curve.sortAndComputeAutoTangents();
                return bEdited;
            }

            /** @brief 캔버스 위의 누름 · 끌기 · 휠 · 키를 처리합니다. 끌기를 놓아 편집을 마쳤으면 true 입니다. */
            static bool handleCanvasInput( EditorCurveEditorState& state, bool bHovered, bool bActive )
            {
                const EditorPointerState pointer      = EditorInputGUI::getPointerState();
                FloatCurve&              curve        = state._working;
                EditorCurveView&         view         = state._view;
                const float32            pickRadius   = kPickRadius.toScreen();
                const float2             mouse        = pointer._position;
                const float32            handleLength = kTangentLength.toScreen();

                if ( bHovered && pointer.wasPressed( MouseButton::Left ) )
                {
                    state._drag       = EditorCurveDrag::None;
                    state._bDragMoved = false;
                    // 고른 Cubic 키의 접선 손잡이가 먼저다(키 점과 겹치지 않는 위치).
                    if ( state.getSelectedKey() < curve._listKey.size() && curve._listKey[state.getSelectedKey()]._interpolation == CurveInterpolation::Cubic )
                    {
                        const FloatCurveKey& key = curve._listKey[state.getSelectedKey()];
                        if ( float2::getDistance( view.computeTangentHandle( key, true, handleLength ), mouse ) <= pickRadius )
                            state._drag = EditorCurveDrag::LeaveTangent;
                        else if ( float2::getDistance( view.computeTangentHandle( key, false, handleLength ), mouse ) <= pickRadius )
                            state._drag = EditorCurveDrag::ArriveTangent;
                    }
                    if ( state._drag == EditorCurveDrag::None )
                    {
                        state.selectKey( view.findKeyAt( curve, mouse, pickRadius ) );
                        if ( state.getSelectedKey() != constant::InvalidIndex::kUint32 )
                            state._drag = EditorCurveDrag::Key;
                    }
                }
                if ( bHovered && pointer.wasPressed( MouseButton::Middle ) )
                    state._drag = EditorCurveDrag::Pan;
                // 메뉴는 오른쪽 단추를 끌기 문턱 안에서 뗀 순간 연다(R1 — 누르는 순간 열면 끌기와 구분되지 않는다).
                if ( bHovered && pointer.wasClickedWithoutDrag( MouseButton::Right ) )
                {
                    state._menuKey = view.findKeyAt( curve, mouse, pickRadius );
                    view.toCurve( mouse, state._menuTime, state._menuValue );
                    EditorInputGUI::openPopup( "CurveMenu" );
                }
                if ( bHovered && pointer._wheel != 0.0f )
                    view.zoomAt( mouse, MathUtil::pow( kWheelZoomPerStep, pointer._wheel ) );
                // F(모두 보기)는 에디터 입력 맵의 액션이다 — 캔버스 위에 있을 때만 읽는다.
                if ( bHovered && EditorInputGUI::wasActionTriggered( EditorInputAction::ViewFrameHovered ) )
                    state._bFitPending = true;

                const bool bMoving = bActive && ( pointer._delta._x != 0.0f || pointer._delta._y != 0.0f );
                if ( bMoving && state._drag == EditorCurveDrag::Pan )
                    view.pan( pointer._delta );
                const bool bDraggingSelectedKey = bMoving && state._drag == EditorCurveDrag::Key && state.getSelectedKey() < curve._listKey.size();
                if ( bDraggingSelectedKey )
                {
                    FloatCurveKey& key = curve._listKey[state.getSelectedKey()];
                    float32        time{ 0.0f };
                    float32        value{ 0.0f };
                    view.toCurve( mouse, time, value );
                    if ( pointer.hasModifier( ModifierKey::Ctrl ) == false )
                        key._time = EditorCurveView::clampKeyTime( curve, state.getSelectedKey(), time ); // Ctrl = 값만
                    if ( pointer.hasModifier( ModifierKey::Shift ) == false )
                        key._value = value; // Shift = 시간만
                    curve.sortAndComputeAutoTangents();
                    state._bDragMoved = true;
                }
                const bool bTangentDrag             = state._drag == EditorCurveDrag::LeaveTangent || state._drag == EditorCurveDrag::ArriveTangent;
                const bool bDraggingSelectedTangent = bMoving && bTangentDrag && state.getSelectedKey() < curve._listKey.size();
                if ( bDraggingSelectedTangent )
                {
                    // 두 접선을 함께 움직인다(매끈한 키 — 언리얼 User 접선). 손으로 정했으니 자동 접선은 끈다.
                    FloatCurveKey& key   = curve._listKey[state.getSelectedKey()];
                    const float32  slope = view.computeTangentFromHandle( key, mouse );
                    key._arriveTangent   = slope;
                    key._leaveTangent    = slope;
                    key._bAutoTangent    = false;
                    state._bDragMoved    = true;
                }

                if ( state._drag == EditorCurveDrag::None || bActive )
                    return false;
                // 단추를 놓았다 — 키 · 접선을 실제로 움직였으면 편집 한 번으로 남긴다.
                const bool bFinished = state._drag != EditorCurveDrag::Pan && state._bDragMoved;
                state._drag          = EditorCurveDrag::None;
                state._bDragMoved    = false;
                return bFinished;
            }
        };
    } // namespace

    bool EditorCurveEditorState::drawPreview( const utf8* pID, const FloatCurve& curve, const EditorHeight& height )
    {
        const float32 width = MathUtil::max( ImGui::GetContentRegionAvail().x, EditorCurveEditorStateInternal::kMinPreviewWidth );
        const ImVec2  size{ width, MathUtil::max( height.toImGui(), EditorCurveEditorStateInternal::kMinPreviewHeight ) };
        const bool    bClicked = ImGui::InvisibleButton( pID, size );
        EditorCurveEditorStateInternal::paintPreview( curve, size, ImGui::GetColorU32( ImGui::IsItemHovered() ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg ) );
        if ( curve._listKey.empty() == false )
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "CurvePreviewEdit" ) );
        return bClicked;
    }

    void EditorCurveEditorState::drawReadOnlyPreview( const FloatCurve& curve, const EditorWidth& width, const EditorHeight& height )
    {
        const ImVec2 size{ width.computeScreen(), height.toImGui() };
        ImGui::Dummy( size );
        EditorCurveEditorStateInternal::paintPreview( curve, size, ImGui::GetColorU32( ImGuiCol_FrameBg ) );
    }

    bool EditorCurveEditorState::drawEditor( EditorCurveEditorState& state, const utf8* pMarkScope )
    {
        bool bFinished = EditorCurveEditorStateInternal::drawSelectedKeyProperties( state );

        const ImVec2 available = ImGui::GetContentRegionAvail();
        const ImVec2 size{ MathUtil::max( available.x, EditorCurveEditorStateInternal::kMinCanvasSize ), MathUtil::max( available.y, EditorCurveEditorStateInternal::kMinCanvasSize ) };
        ImGui::InvisibleButton( "##curveCanvas", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle );
        EditorAutomationTags::recordFormat( "%#.canvas", pMarkScope );
        const bool   bHovered = ImGui::IsItemHovered();
        const bool   bActive  = ImGui::IsItemActive();
        const ImVec2 minPoint = ImGui::GetItemRectMin();

        EditorCurveView& view = state._view;
        view._frameMin        = float2{ minPoint.x, minPoint.y };
        view._frameSize       = float2{ size.x, size.y };
        if ( state._bFitPending )
        {
            view.fitToCurve( state._working );
            state._bFitPending = false;
        }

        bFinished = EditorCurveEditorStateInternal::handleCanvasInput( state, bHovered, bActive ) || bFinished;
        bFinished = EditorCurveEditorStateInternal::drawContextMenu( state, pMarkScope ) || bFinished;

        ImDrawList& drawList = *ImGui::GetWindowDrawList();
        drawList.PushClipRect( minPoint, ImVec2{ minPoint.x + size.x, minPoint.y + size.y }, true );
        drawList.AddRectFilled( minPoint, ImVec2{ minPoint.x + size.x, minPoint.y + size.y }, ImGui::GetColorU32( ImGuiCol_FrameBg ) );
        EditorCurveEditorStateInternal::drawGrid( drawList, view, state._listGridTick );
        EditorCurveEditorStateInternal::drawCurveLine( drawList, view, state._working, ImGui::GetColorU32( ImGuiCol_PlotLines ), 2.0f, 2.0f );

        const ImU32   keyColor     = ImGui::GetColorU32( ImGuiCol_Text );
        const ImU32   selectColor  = ImGui::GetColorU32( ImGuiCol_PlotLinesHovered );
        const float32 keyRadius    = EditorCurveEditorStateInternal::kKeyRadius.toScreen();
        const float32 handleLength = EditorCurveEditorStateInternal::kTangentLength.toScreen();
        for ( size_t index = 0; index < state._working._listKey.size(); ++index )
        {
            const FloatCurveKey& key       = state._working._listKey[index];
            const float2         center    = view.toScreen( key._time, key._value );
            const bool           bSelected = index == state.getSelectedKey();
            if ( bSelected && key._interpolation == CurveInterpolation::Cubic )
            {
                for ( const bool bLeave : { false, true } )
                {
                    const float2 handle = view.computeTangentHandle( key, bLeave, handleLength );
                    drawList.AddLine( EditorCurveEditorStateInternal::toImVec2( center ), EditorCurveEditorStateInternal::toImVec2( handle ), selectColor );
                    drawList.AddCircleFilled( EditorCurveEditorStateInternal::toImVec2( handle ), keyRadius * EditorCurveEditorStateInternal::kTangentHandleRatio, selectColor );
                }
            }
            drawList.AddCircleFilled( EditorCurveEditorStateInternal::toImVec2( center ), keyRadius, bSelected ? selectColor : keyColor );
            EditorAutomationTags::recordRectFormat( float2{ center._x - keyRadius, center._y - keyRadius }, float2{ center._x + keyRadius, center._y + keyRadius }, "%#.key.%#", pMarkScope,
                                                    static_cast<uint32>( index ) );
        }
        drawList.PopClipRect();
        return bFinished;
    }
} // namespace sw::editor
