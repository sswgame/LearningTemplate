#include "pch.h"

#include "Editor/Panels/Asset/Animation/AnimationRewindPanel.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorTimeline.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32  kWindowSliderColumns = 16.0f;                       ///< 글자 칸 수
        constexpr Duration kMaxWindow           = Duration::fromSeconds( 60 ); ///< 되감기 창 슬라이더의 위 끝(초)
        constexpr float32  kResumeButtonColumns = 12.0f;                       ///< 눈금자 오른쪽에 남기는 Resume 단추 자리
        constexpr float32  kCurveTableLines     = 8.0f;
        constexpr float32  kMinRewindHistory    = 0.001f; ///< 0 으로 나누지 않게 하는 기록 길이의 아래 끝(초)
    } // namespace

    SW_EDITOR_PANEL( AnimationRewindPanel, "Animation Rewind", "Records the playing animation graph and steps back through its past frames", EditorPanelCategory::Animation, 340, SW_EDITOR_ICON_NAME( "History" ) );

    AnimationRewindPanel::AnimationRewindPanel()
        : EditorPanel( EditorPanelOpenState::Closed ) // 필요할 때 여는 도구라 닫힌 채 시작한다
        , _viewModel{}
        , _viewState{}
        , _timelineState{}
        , _scrubSecondsAgo{ 0.0f }
        , _bDrawSkeleton{ SW_TRUE }
        , _bAllTracks{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void AnimationRewindPanel::drawContent()
    {
        gatherViewState( _viewModel, _viewState );
        if ( _viewState._content == AnimationRewindContent::NoActiveScene )
        {
            drawEmptyState( SW_LOCKEY( "EdCommon", "NoActiveScene" ) );
            return;
        }
        drawRecordingControls();
        if ( _viewState._content == AnimationRewindContent::NothingRecorded )
        {
            drawEmptyState( SW_LOCKEY( "EditorAnimationRewind", "NothingRecorded" ) );
            return;
        }
        drawTimeline();
        if ( _bDrawSkeleton == SW_TRUE )
            _viewModel.submitSkeletonDraw( _bAllTracks == SW_TRUE, SW_THEME_COLOR( "Base", "Highlight" ).toFloat4(), SW_THEME_COLOR( "Base", "Accent" ).toFloat4() );

        ImGui::Separator();
        if ( _viewState._content == AnimationRewindContent::NoSelection )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAnimationRewind", "SelectCharacter" ) );
            return;
        }
        if ( _viewState._content == AnimationRewindContent::Frame )
            drawFrame();
    }

    void AnimationRewindPanel::drawRecordingControls()
    {
        bool bRecord = _viewState._bRecordingRequested != SW_FALSE;
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "Record" ), &bRecord } ) )
            _viewModel.setRecordingRequested( bRecord );
        EditorAutomationTags::record( "animationRewind.record" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationRewind", "RecordTip" ) );
        ImGui::SameLine();
        float32 seconds = _viewState._requestedSpan.toSecondsFloat32();
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "WindowS" ) );
        EditorChrome::setNextItemWidthColumns( kWindowSliderColumns );
        if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Windows" ), &seconds, 1.0f, kMaxWindow.toSecondsFloat32(), "%.0f" ) )
            _viewModel.setRequestedWindowSeconds( Duration::fromSeconds( seconds ) );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationRewind", "WindowTip" ) );
        bool bDraw = _bDrawSkeleton == SW_TRUE;
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "Skeleton" ) ) );
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "Skeleton" ), &bDraw } ) )
            _bDrawSkeleton = bDraw ? SW_TRUE : SW_FALSE;
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationRewind", "SkeletonTip" ) );
        bool bAll = _bAllTracks == SW_TRUE;
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "All" ) ) );
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "All" ), &bAll } ) )
            _bAllTracks = bAll ? SW_TRUE : SW_FALSE;
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationRewind", "AllTracksTip" ) );
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "TracksSOfHistory", TextArgumentList().addInteger( "tracksCount", static_cast<int64>( _viewState._trackCount ) ).addText( "bytes", StringUtil::formatByteSize( _viewState._byteCount ) ).addDecimal( "latestTime", _viewState._historySeconds, 1 ) ).c_str() );
    }

    void AnimationRewindPanel::drawTimeline()
    {
        const float32 history = static_cast<float32>( _viewState._historySeconds );
        if ( _viewState._bScrubbing == SW_FALSE )
            _scrubSecondsAgo = 0.0f;
        // 왼쪽이 과거다. 값은 "가장 늦은 기록에서 몇 초 전" 이라 눈금자 시각(0 = 가장 이른 기록)으로 뒤집어 준다.
        const float64  range = static_cast<float64>( MathUtil::max( history, kMinRewindHistory ) );
        EditorTimeline ruler;
        ruler._pID              = "##RewindTimeline";
        ruler._viewEnd          = range;
        ruler._rangeEnd         = range;
        ruler._time             = static_cast<float64>( history - _scrubSecondsAgo );
        ruler._labelWidth       = EditorWidth::measured( ImGui::CalcTextSize( "000.00 s" ).x + ImGui::GetStyle().FramePadding.x * 2.0f );
        ruler._pValueFormat     = "%.2f";
        ruler._pTimeLabelFormat = "%.2f s";
        ruler._pMark            = "animationRewind.timeline";
        ruler._pTooltip         = SW_LOCKEY( "EditorAnimationRewind", "TimelineTip" );
        EditorChrome::setNextItemWidthColumns( -kResumeButtonColumns );
        ruler._width                      = EditorWidth::measured( ImGui::CalcItemWidth() ); // 오른쪽 12 칸은 Resume 단추 자리
        const EditorTimelineResult result = ruler.drawRuler( _timelineState );
        if ( result._bTimeChanged != SW_FALSE )
        {
            _scrubSecondsAgo = MathUtil::clamp( history - static_cast<float32>( result._time ), 0.0f, history );
            _viewModel.scrubTo( _scrubSecondsAgo );
        }
        ImGui::SameLine();
        if ( _viewState._bScrubbing != SW_FALSE )
        {
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Resume" ) } ) )
            {
                _viewModel.resume();
                _scrubSecondsAgo = 0.0f;
            }
            EditorAutomationTags::record( "animationRewind.resume" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationRewind", "ResumeTip" ) );
        }
        else
        {
            ImGui::TextDisabled( "live" );
        }
    }

    void AnimationRewindPanel::drawLayers() const
    {
        ImGui::TextUnformatted( SW_LOCKEY( "EditorAnimationRewind", "Layers" ) );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationRewind", "LayersTip" ) );
        if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##RewindLayers", { { "Layer" }, { "Mask" }, { "Weight" }, { "Clips" }, { "Fade" } }, ImGuiTableFlags_SizingFixedFit ) )
        {
            const vector<AnimationDebugLayer>& listLayer = _viewState._frameState._listLayer;
            for ( size_t layerIndex = 0; layerIndex < listLayer.size(); ++layerIndex )
            {
                const AnimationDebugLayer& layer = listLayer[layerIndex];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted( layer._name.c_str() );
                ImGui::TableNextColumn();
                ImGui::TextUnformatted( layer._mask.empty() ? "-" : layer._mask.c_str() );
                ImGui::TableNextColumn();
                ImGui::Text( "%.2f", static_cast<float64>( layer._weight ) );
                ImGui::TableNextColumn();
                ImGui::TextUnformatted( _viewState._listLayerText[layerIndex]._clips.c_str() );
                ImGui::TableNextColumn();
                ImGui::TextUnformatted( _viewState._listLayerText[layerIndex]._transition.c_str() );
            }
        }
    }

    void AnimationRewindPanel::drawFrame() const
    {
        const AnimationDebugState& state = _viewState._frameState;
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "FrameTS", TextArgumentList().addText( "label", _viewState._trackLabel.c_str() ).addInteger( "frameIndex", static_cast<int64>( _viewState._frameIndex ) ).addDecimal( "time", _viewState._frameTime, 3 ) ).c_str() );
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "StateS", TextArgumentList().addText( "stateName", state._stateName.empty() ? "-" : state._stateName.c_str() ).addDecimal( "stateTime", static_cast<float64>( state._stateTime ), 2 ) ).c_str() );
        if ( state._spriteFrame.has_value() )
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "SpriteFrame", TextArgumentList().addInteger( "spriteFrame", static_cast<int64>( *state._spriteFrame ) ) ).c_str() );
        if ( state._listLayer.empty() == false )
            drawLayers();
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "RootMotion", TextArgumentList().addDecimal( "rootMotionTranslationX", static_cast<float64>( state._rootMotionTranslation._x ), 3 ).addDecimal( "rootMotionTranslationY", static_cast<float64>( state._rootMotionTranslation._y ), 3 ).addDecimal( "rootMotionTranslationZ", static_cast<float64>( state._rootMotionTranslation._z ), 3 ) ).c_str() );
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "BonesPoseB", TextArgumentList().addInteger( "boneCount", static_cast<int64>( _viewState._boneCount ) ).addInteger( "poseByteCount", static_cast<int64>( _viewState._poseByteCount ) ) ).c_str() );
        if ( state._listNotify.empty() == false )
        {
            ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Notifies" ) );
            for ( const hashed_string& notify : state._listNotify )
            {
                ImGui::SameLine();
                ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) ), "%s", notify.c_str() );
            }
        }
        if ( state._listCurveName.empty() == false )
        {
            if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##RewindCurves", { { "Curve" }, { "Value" } }, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                                                                                  EditorSize{ EditorWidth::inherit(), EditorHeight::lines( kCurveTableLines ) } ) )
            {
                for ( size_t curveIndex = 0; curveIndex < state._listCurveName.size() && curveIndex < state._listCurveValue.size(); ++curveIndex )
                {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted( state._listCurveName[curveIndex].c_str() );
                    ImGui::TableNextColumn();
                    ImGui::Text( "%.3f", static_cast<float64>( state._listCurveValue[curveIndex] ) );
                }
            }
        }
    }
} // namespace sw::editor
