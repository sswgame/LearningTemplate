// 미리보기 창 바탕의 그리기(뷰포트 · 재생 막대)입니다 — MVVM View. 미리보기 씬 · 선택 · 창 스택은 `Model/EditorPreviewPanelScene.cpp` 다.
#include "pch.h"

#include "Editor/Common/GUI/Panel/EditorPreviewPanel.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/formatString.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Input/Model/EditorInputActionNames.h"
#include "Editor/Common/Widgets/EditorTimeline.h"
#include "Editor/Common/Widgets/EditorWidgets.h"

#include "Engine/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct EditorPreviewPanelViewInternal
        {
            /// @brief 재생 속도 칸 — 언리얼 Persona 재생 속도 메뉴 · 유니티 타임라인 배속과 같은 결의 고정 단계.
            static constexpr float32     kArrPreviewSpeed[] = { 0.1f, 0.25f, 0.5f, 1.0f, 2.0f };
            static constexpr const utf8* kArrSpeedLabel[]   = { "0.1x", "0.25x", "0.5x", "1x", "2x" };
            /// @brief 뷰포트 최소 높이(96 DPI 픽셀) - 창이 낮아도 미리보기가 이 높이 아래로 줄지 않는다. 패널마다 160 · 200 · 220 으로 따로 두던 값을 하나로 합쳤다.
            static constexpr EditorPx kMinViewportHeight{ 200.0f };
        };
    } // namespace

    void EditorPreviewPanel::beginPreviewFrame()
    {
        preparePreviewFrame( ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows ) );
    }

    float2 EditorPreviewPanel::computeViewportFillSize() const
    {
        const float32 minHeight  = EditorPreviewPanelViewInternal::kMinViewportHeight.toScreen();
        const ImVec2  available  = ImGui::GetContentRegionAvail();
        const bool    bScrollbar = ImGui::GetScrollMaxY() > 0.0f; // 이 창에 지금 세로 스크롤바가 있다 — 그 폭은 이미 빠졌다
        const float32 width      = available.x - ( bScrollbar ? 0.0f : ImGui::GetStyle().ScrollbarSize );
        return float2{ width > 1.0f ? width : 1.0f, available.y > minHeight ? available.y : minHeight };
    }

    void EditorPreviewPanel::drawPreviewViewport( const float2& size, bool bOrbitBlocked )
    {
        const bool   bFocused = ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows );
        const bool   bHovered = ImGui::IsWindowHovered( ImGuiHoveredFlags_RootAndChildWindows );
        const ImVec2 origin   = ImGui::GetCursorScreenPos();
        // 막대는 이미지보다 먼저 연 자식 창이다 — 자식 창은 부모 내용 위에 그려지고 마우스도 먼저 받으며, 뒤에 놓는 이미지가 커서를 정상으로 되돌린다.
        drawPreviewBar( float2{ origin.x, origin.y }, size );
        ImGui::SetCursorScreenPos( origin );
        applyPreviewBar( EditorPreviewPanelViewInternal::kArrPreviewSpeed[_speedIndex] );
        _viewport.draw( size, ( bFocused || bHovered ) && bOrbitBlocked == false );
        const bool bImageHovered = ImGui::IsItemHovered();
        if ( _bAxesShown )
            _viewport.drawAxisIndicator();
        if ( bImageHovered && EditorInputGUI::wasActionTriggered( EditorInputAction::ViewFrameHovered ) )
            framePreviewSubject();
        publishPreviewBarState( EditorPreviewPanelViewInternal::kArrPreviewSpeed[_speedIndex] );
    }

    void EditorPreviewPanel::framePreviewSubject()
    {
        float3  center{};
        float32 radius{ 0.0f };
        if ( findPreviewFrameSphere( center, radius ) )
            _viewport.frameSphere( center, radius );
    }

    void EditorPreviewPanel::drawPreviewBar( const float2& origin, const float2& size )
    {
        const bool bTooSmall = size._x <= 1.0f || size._y <= 1.0f;
        if ( _viewport.isInitialized() == false || bTooSmall )
            return;
        StringBuilder<constant::buffer::kMax128> scopeBuilder;
        scopeBuilder.appendFormat( "%#.preview", getDocumentKind().getID() );
        const string_view scope  = scopeBuilder.view();
        const float32     margin = ImGui::GetStyle().ItemSpacing.x;
        ImGui::SetCursorScreenPos( ImVec2{ origin._x + margin, origin._y + margin } );
        const EditorStyleScope colors{
            { ImGuiCol_ChildBg, SW_THEME_COLOR( "Base", "PanelBg" ) }
        };
        const ImGuiChildFlags childFlags = ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding;
        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##previewBar", EditorSize::inherit(), childFlags, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings ) )
        {
            const Color& toggleOn  = SW_THEME_COLOR( "Base", "ToggleActive" );
            const Color& toggleOff = SW_THEME_COLOR( "Base", "ToggleInactive" );
            // 재생 · 멈춤 한 단추(라벨이 상태를 말한다) — 언리얼 Persona · 유니티 미리보기의 재생 단추.
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, _bPreviewPaused ? EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewPlay" ), "PreviewPlayPause" )
                                                                                            : EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewPause" ), "PreviewPlayPause" ) } ) )
                _bPreviewPaused = _bPreviewPaused == false;
            EditorAutomationMarks::recordFormat( "%#.pause", scope );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewPauseTip" ) );
            ImGui::SameLine();
            {
                const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _bPreviewPaused == false );
                if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewStep" ), "PreviewStep" ) } ) )
                    _stepFramesLeft = 1;
            }
            EditorAutomationMarks::recordFormat( "%#.step", scope );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewStepTip" ) );
            ImGui::SameLine();
            EditorChrome::setNextItemWidthColumns( 6.0f );
            if ( const EditorMenuScope combo = EditorWidgets::beginCombo( "##previewSpeed", EditorPreviewPanelViewInternal::kArrSpeedLabel[_speedIndex] ) )
            {
                for ( uint32 index = 0; index < static_cast<uint32>( SW_COUNT_OF( EditorPreviewPanelViewInternal::kArrPreviewSpeed ) ); ++index )
                {
                    if ( EditorWidgets::drawSelectable( { EditorPreviewPanelViewInternal::kArrSpeedLabel[index], index == _speedIndex } ) )
                        _speedIndex = index;
                }
            }
            EditorAutomationMarks::recordFormat( "%#.speed", scope );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewSpeedTip" ) );

            float32 time{ 0.0f };
            float32 duration{ 0.0f };
            if ( readPreviewTimeline( time, duration ) && duration > 0.0f )
            {
                ImGui::SameLine();
                StringBuilder<constant::buffer::kMax128> scrubMark;
                scrubMark.appendFormat( "%#.scrub", scope );
                const float32  labelWidth = ImGui::CalcTextSize( "00.00 s" ).x + ImGui::GetStyle().FramePadding.x * 2.0f;
                EditorTimeline ruler;
                ruler._pID              = "##previewScrub";
                ruler._viewEnd          = static_cast<float64>( duration );
                ruler._rangeEnd         = static_cast<float64>( duration );
                ruler._time             = static_cast<float64>( time );
                ruler._labelWidth       = EditorWidth::measured( labelWidth );
                ruler._pValueFormat     = "%.2f";
                ruler._pTimeLabelFormat = "%.2f s";
                ruler._pMark            = scrubMark.c_str();
                ruler._pTooltip         = SW_LOCKEY( "EdCommon", "PreviewScrubTip" );
                EditorChrome::setNextItemWidthColumns( 16.0f );
                ruler._width                      = EditorWidth::measured( labelWidth + ImGui::CalcItemWidth() ); // 막대 폭은 앞 슬라이더와 같은 16 칸
                const EditorTimelineResult result = ruler.drawRuler( _scrubTimeline );
                if ( result._bTimeChanged != SW_FALSE )
                {
                    _bPreviewPaused = SW_TRUE; // 문지르는 동안은 멈춘다(언리얼 Persona 타임라인과 같다)
                    seekPreviewTimeline( static_cast<float32>( result._time ) );
                }
            }

            float3     center{};
            float32    radius{ 0.0f };
            const bool bCanFrame = findPreviewFrameSphere( center, radius );
            ImGui::SameLine();
            {
                const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bCanFrame == false );
                if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewFrame" ), "PreviewFrame" ) } ) )
                    framePreviewSubject();
            }
            EditorAutomationMarks::recordFormat( "%#.frame", scope );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewFrameTip" ) );
            if ( _viewport.hasFloor() || _bFloorShown == false )
            {
                ImGui::SameLine();
                {
                    const EditorStyleScope toggleColor{
                        { ImGuiCol_Button, _bFloorShown ? toggleOn : toggleOff }
                    };
                    if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewFloor" ), "PreviewFloor" ) } ) )
                    {
                        _bFloorShown   = _bFloorShown == false;
                        _bFloorChanged = SW_TRUE; // 씬의 바닥 오브젝트는 Model(`applyPreviewBar`)이 켜고 끈다
                    }
                }
                EditorAutomationMarks::recordFormat( "%#.floor", scope );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewFloorTip" ) );
            }
            ImGui::SameLine();
            {
                const EditorStyleScope toggleColor{
                    { ImGuiCol_Button, _bAxesShown ? toggleOn : toggleOff }
                };
                if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewAxes" ), "PreviewAxes" ) } ) )
                    _bAxesShown = _bAxesShown == false;
            }
            EditorAutomationMarks::recordFormat( "%#.axes", scope );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewAxesTip" ) );
            const ImVec2 barSize = ImGui::GetWindowSize();
            _previewBarSize      = float2{ barSize.x, barSize.y };
        }
    }

} // namespace sw::editor
