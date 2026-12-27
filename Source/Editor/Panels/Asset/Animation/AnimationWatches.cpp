/**
 * @file AnimationWatches.cpp
 * @brief 애니메이션 그래프 · 시퀀서 패널의 자동화 감시 값입니다 — `Editor.AnimationGraph*Count` · `Editor.SequencerKeyFrameCount` · `Editor.ObjectPositionX`(시퀀서 키 트랙 미리보기가 옮긴 값).
 * @details 감시 값 레지스트리(`Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다. 등록은 이 .cpp 의 정적 등록자가 하며 대상 id 를 정하는 시나리오용 전역 변수는
 *          `EditorWatchState.h` 에 있습니다.
 */
#include "pch.h"

#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Common/GUI/Panel/Model/EditorWatchState.h"
#include "Editor/Panels/Asset/Animation/AnimationGraphPanel.h"
#include "Editor/Panels/Asset/Animation/SequencerPanel.h"

namespace sw::editor
{
    namespace
    {
        /** @brief `-gv_editorWatchObject` 오브젝트의 로컬 위치 X 입니다. 시퀀서 키 트랙 미리보기가 옮긴 값입니다. */
        [[nodiscard]] bool tryGetObjectPositionX( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            float3 position{};
            if ( EditorWatchUtil::tryGetWatchedObjectLocalPosition( position ) == false )
                return false;
            outValue = static_cast<float64>( position._x );
            return true;
        }
    } // namespace

    SW_AUTOMATION_PANEL_WATCH( editorSequencerFrame, "Editor.SequencerFrame", "Current frame of the Sequencer panel's time bar (play, play reverse and scrubbing move it)",
                               SequencerPanel, &SequencerPanel::getCurrentFrame, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorSequencerPlaying, "Editor.SequencerPlaying", "1 while the Sequencer panel's preview plays (not paused)", SequencerPanel, &SequencerPanel::isPreviewPlaying, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorSequencerReversed, "Editor.SequencerReversed", "1 while the Sequencer panel's preview plays backwards", SequencerPanel, &SequencerPanel::isPreviewReversed, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorSequencerRulerVisible, "Editor.SequencerRulerVisible", "1 when the Sequencer panel's time ruler was inside the panel on its last draw (it stays in the fixed header while the tracks scroll)",
                               SequencerPanel, &SequencerPanel::isRulerVisible, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorSequencerBindingCount, "Editor.SequencerBindingCount", "Bindings in the sequence open in the Sequencer panel", SequencerPanel, &SequencerPanel::getBindingCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorSequencerUnboundCount, "Editor.SequencerUnboundCount", "Bindings of the open sequence that the scene's Sequence Player does not bind to a live object",
                               SequencerPanel, &SequencerPanel::countUnboundBindings, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorSequencerCutCount, "Editor.SequencerCutCount", "Camera cuts in the sequence open in the Sequencer panel", SequencerPanel, &SequencerPanel::countCuts, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorSequencerSelectedKeyCount, "Editor.SequencerSelectedKeyCount", "Keys selected in the Sequencer panel's key strips", SequencerPanel, &SequencerPanel::getSelectedKeyCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorSequencerTrackIssueCount, "Editor.SequencerTrackIssueCount", "Key tracks with an error badge in the Sequencer panel (unknown binding, channel count, empty target path, keys outside the timeline)",
                               SequencerPanel, &SequencerPanel::countTrackIssues, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorSequencerSelectedTrack, "Editor.SequencerSelectedTrack", "Index of the key track selected in the Sequencer panel (-1: none)", SequencerPanel, &SequencerPanel::getSelectedTrack, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorSequencerViewFrameSpan, "Editor.SequencerViewFrameSpan", "Frames the Sequencer panel's key strips and cut lane show (the timeline length when fitted)",
                               SequencerPanel, &SequencerPanel::getViewFrameSpan, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorSequencerItemCount, "Editor.SequencerItemCount", "Span items (camera cuts included) in the sequence open in the Sequencer panel", SequencerPanel, &SequencerPanel::getItemCount, Simulation );
    // 애니메이션 그래프 값은 연 문서의 값이라 닫힌 패널도 읽는다.
    SW_AUTOMATION_ANY_PANEL_WATCH( editorAnimationGraphLinkCount, "Editor.AnimationGraphLinkCount", "Transitions in the open animation graph document",
                                   AnimationGraphPanel, &AnimationGraphPanel::getLinkCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorAnimationGraphConditionCount, "Editor.AnimationGraphConditionCount", "Transitions with a condition in the open animation graph document",
                                   AnimationGraphPanel, &AnimationGraphPanel::countConditionLinks, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorAnimationGraphLayerCount, "Editor.AnimationGraphLayerCount", "Layers in the open animation graph document",
                                   AnimationGraphPanel, &AnimationGraphPanel::getLayerCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorAnimationGraphBoneMaskCount, "Editor.AnimationGraphBoneMaskCount", "Bone masks in the open animation graph document",
                                   AnimationGraphPanel, &AnimationGraphPanel::getBoneMaskCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorAnimationGraphMaskEntryCount, "Editor.AnimationGraphMaskEntryCount", "Entries of every bone mask in the open animation graph document",
                                   AnimationGraphPanel, &AnimationGraphPanel::countBoneMaskEntries, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorAnimationGraphBranchSectionCount, "Editor.AnimationGraphBranchSectionCount", "Montage sections with a branch in the open animation graph document",
                                   AnimationGraphPanel, &AnimationGraphPanel::countBranchSections, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorAnimationGraphSectionStartMs, "Editor.AnimationGraphSectionStartMs", "Start (milliseconds) of the latest montage section in the open animation graph document",
                                   AnimationGraphPanel, &AnimationGraphPanel::computeLastSectionStartMs, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorAnimationGraphMaskBoneRowCount, "Editor.AnimationGraphMaskBoneRowCount",
                                   "Bones the Layers tab skeleton view laid out for the selected bone mask (0 without a skeleton)", AnimationGraphPanel, &AnimationGraphPanel::getMaskBoneRowCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorAnimationGraphParameterCount, "Editor.AnimationGraphParameterCount", "Parameters the open animation graph document declares",
                                   AnimationGraphPanel, &AnimationGraphPanel::getParameterCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorAnimationGraphUndeclaredParameterUses, "Editor.AnimationGraphUndeclaredParameterUses",
                                   "Fields in the open animation graph document that name a parameter the declarations lack or declare with another kind (the saved file would not load)",
                                   AnimationGraphPanel, &AnimationGraphPanel::countUndeclaredParameterUses, Simulation );
    SW_AUTOMATION_WATCH( editorObjectPositionX, "Editor.ObjectPositionX", "Local position X of the object named by gv_editorWatchObject",
                         &tryGetObjectPositionX, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorSequencerKeyFrameCount, "Editor.SequencerKeyFrameCount", "Key frames of the key track selected in the Sequencer panel",
                               SequencerPanel, &SequencerPanel::findSelectedTrackKeyFrameCount, Simulation );
} // namespace sw::editor
