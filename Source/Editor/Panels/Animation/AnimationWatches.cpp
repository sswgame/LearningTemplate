/**
 * @file AnimationWatches.cpp
 * @brief 애니메이션 그래프 · 시퀀서 패널의 자동화 감시 값입니다 — `Editor.AnimationGraph*Count` · `Editor.SequencerKeyFrameCount` · `Editor.ObjectPositionX`(시퀀서 키 트랙 미리보기가 옮긴 값).
 * @details 감시 값 레지스트리(`Engine/Automation/Watch`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다. 등록은 이 .cpp 의 정적 등록자가 하며 대상 id 를 정하는 시나리오용 전역 변수는
 *          `EditorWatchState.h` 에 있습니다.
 */
#include "pch.h"

#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/Model/EditorWatchState.h"
#include "Editor/Panels/Animation/AnimationGraphPanel.h"
#include "Editor/Panels/Animation/SequencerPanel.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 애니메이션 그래프 패널의 개수 하나를 읽습니다(@p count 는 패널의 개수 함수). 패널이 없으면 값을 내지 않습니다. */
        [[nodiscard]] bool tryGetAnimationGraphCount( uint32 ( AnimationGraphPanel::*count )() const, float64& outValue )
        {
            const EditorPanelRegistrySubsystem* pPanels = getWatchPanelManager( __func__ );
            if ( pPanels == nullptr )
                return false;
            const AnimationGraphPanel* pPanel = pPanels->findPanel<AnimationGraphPanel>();
            if ( pPanel == nullptr )
                return false;
            outValue = static_cast<float64>( ( pPanel->*count )() );
            return true;
        }

        [[nodiscard]] bool tryGetAnimationGraphLinkCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetAnimationGraphCount( &AnimationGraphPanel::getLinkCount, outValue );
        }

        [[nodiscard]] bool tryGetAnimationGraphConditionCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetAnimationGraphCount( &AnimationGraphPanel::countConditionLinks, outValue );
        }

        [[nodiscard]] bool tryGetAnimationGraphLayerCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetAnimationGraphCount( &AnimationGraphPanel::getLayerCount, outValue );
        }

        [[nodiscard]] bool tryGetAnimationGraphBoneMaskCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetAnimationGraphCount( &AnimationGraphPanel::getBoneMaskCount, outValue );
        }

        [[nodiscard]] bool tryGetAnimationGraphMaskEntryCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetAnimationGraphCount( &AnimationGraphPanel::countBoneMaskEntries, outValue );
        }

        [[nodiscard]] bool tryGetAnimationGraphBranchSectionCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetAnimationGraphCount( &AnimationGraphPanel::countBranchSections, outValue );
        }

        [[nodiscard]] bool tryGetAnimationGraphSectionStartMs( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetAnimationGraphCount( &AnimationGraphPanel::computeLastSectionStartMs, outValue );
        }

        [[nodiscard]] bool tryGetAnimationGraphMaskBoneRowCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetAnimationGraphCount( &AnimationGraphPanel::getMaskBoneRowCount, outValue );
        }

        [[nodiscard]] bool tryGetAnimationGraphParameterCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetAnimationGraphCount( &AnimationGraphPanel::getParameterCount, outValue );
        }

        [[nodiscard]] bool tryGetAnimationGraphUndeclaredParameterUses( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetAnimationGraphCount( &AnimationGraphPanel::countUndeclaredParameterUses, outValue );
        }

        /** @brief `-gv_editorWatchObject` 오브젝트의 로컬 위치 X 입니다. 시퀀서 키 트랙 미리보기가 옮긴 값입니다. */
        [[nodiscard]] bool tryGetObjectPositionX( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            float3 position{};
            if ( readWatchedObjectLocalPosition( position ) == false )
                return false;
            outValue = static_cast<float64>( position._x );
            return true;
        }

        /** @brief Sequencer 패널이 선택한 키 트랙의 키 프레임 수입니다. 패널이 닫혔거나 선택한 트랙이 없으면 값을 내지 않습니다. */
        [[nodiscard]] bool tryGetSequencerKeyFrameCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorPanelRegistrySubsystem* pPanels = getWatchPanelManager( __func__ );
            if ( pPanels == nullptr )
                return false;
            const SequencerPanel* pPanel = pPanels->findPanel<SequencerPanel>();
            uint32                count{ 0 };
            const bool            bKeyFrameCountUnavailable = pPanel == nullptr || pPanel->isOpen() == false || pPanel->findSelectedTrackKeyFrameCount( count ) == false;
            if ( bKeyFrameCountUnavailable )
                return false;
            outValue = static_cast<float64>( count );
            return true;
        }

        /** @brief 열린 Sequencer 패널입니다. 닫혔으면 nullptr 입니다. */
        [[nodiscard]] const SequencerPanel* findOpenSequencer( const utf8* pCaller )
        {
            const EditorPanelRegistrySubsystem* pPanels = getWatchPanelManager( pCaller );
            if ( pPanels == nullptr )
                return nullptr;
            const SequencerPanel* pPanel = pPanels->findPanel<SequencerPanel>();
            return pPanel != nullptr && pPanel->isOpen() ? pPanel : nullptr;
        }

        /** @brief Sequencer 문서의 바인딩 수입니다. */
        [[nodiscard]] bool tryGetSequencerBindingCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const SequencerPanel* pPanel = findOpenSequencer( __func__ );
            if ( pPanel == nullptr )
                return false;
            outValue = static_cast<float64>( pPanel->getDocument()._asset._listBinding.size() );
            return true;
        }

        /** @brief Sequencer 의 바인딩 문맥(이 시퀀스를 트는 플레이어)에서 묶이지 않은 바인딩 수입니다. */
        [[nodiscard]] bool tryGetSequencerUnboundCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const SequencerPanel* pPanel = findOpenSequencer( __func__ );
            if ( pPanel == nullptr )
                return false;
            outValue = static_cast<float64>( pPanel->countUnboundBindings() );
            return true;
        }

        /** @brief Sequencer 문서의 카메라 컷 수입니다(컷 차선). */
        [[nodiscard]] bool tryGetSequencerCutCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const SequencerPanel* pPanel = findOpenSequencer( __func__ );
            if ( pPanel == nullptr )
                return false;
            vector<int32> listCut;
            pPanel->getDocument().collectCutLane( listCut );
            outValue = static_cast<float64>( listCut.size() );
            return true;
        }

        /** @brief Sequencer 에서 고른 키 수입니다. */
        [[nodiscard]] bool tryGetSequencerSelectedKeyCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const SequencerPanel* pPanel = findOpenSequencer( __func__ );
            if ( pPanel == nullptr )
                return false;
            outValue = static_cast<float64>( pPanel->getDocument().getSelectedKeys().size() );
            return true;
        }

        /** @brief Sequencer 의 오류 배지가 붙은 트랙 수입니다. */
        [[nodiscard]] bool tryGetSequencerTrackIssueCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const SequencerPanel* pPanel = findOpenSequencer( __func__ );
            if ( pPanel == nullptr )
                return false;
            outValue = static_cast<float64>( pPanel->getDocument().countTrackIssues() );
            return true;
        }

        /** @brief Sequencer 에서 고른 키 트랙 번호입니다(없으면 -1). */
        [[nodiscard]] bool tryGetSequencerSelectedTrack( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const SequencerPanel* pPanel = findOpenSequencer( __func__ );
            if ( pPanel == nullptr )
                return false;
            outValue = static_cast<float64>( pPanel->getDocument().getSelectedTrack() );
            return true;
        }

        /** @brief Sequencer 의 키 띠 · 컷 차선이 보이는 프레임 폭입니다(확대하면 준다). */
        [[nodiscard]] bool tryGetSequencerViewFrameSpan( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const SequencerPanel* pPanel = findOpenSequencer( __func__ );
            if ( pPanel == nullptr )
                return false;
            outValue = static_cast<float64>( pPanel->getDocument().getViewFrameSpan() );
            return true;
        }

        /** @brief Sequencer 문서의 구간 항목 수입니다(컷 포함). */
        [[nodiscard]] bool tryGetSequencerItemCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const SequencerPanel* pPanel = findOpenSequencer( __func__ );
            if ( pPanel == nullptr )
                return false;
            outValue = static_cast<float64>( pPanel->getDocument()._asset._listItem.size() );
            return true;
        }
        /** @brief Sequencer 시간 막대의 지금 프레임입니다(재생 · 거꾸로 재생 · 스크럽이 바꾼다). */
        [[nodiscard]] bool tryGetSequencerFrame( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const SequencerPanel* pPanel = findOpenSequencer( __func__ );
            if ( pPanel == nullptr )
                return false;
            outValue = static_cast<float64>( pPanel->getCurrentFrame() );
            return true;
        }

        /** @brief Sequencer 미리보기가 재생 중(일시정지 아님)이면 1 입니다. */
        [[nodiscard]] bool tryGetSequencerPlaying( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const SequencerPanel* pPanel = findOpenSequencer( __func__ );
            if ( pPanel == nullptr )
                return false;
            outValue = pPanel->isPreviewPlaying() ? 1.0 : 0.0;
            return true;
        }

        /** @brief Sequencer 미리보기가 거꾸로 재생하면 1 입니다. */
        [[nodiscard]] bool tryGetSequencerReversed( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const SequencerPanel* pPanel = findOpenSequencer( __func__ );
            if ( pPanel == nullptr )
                return false;
            outValue = pPanel->isPreviewReversed() ? 1.0 : 0.0;
            return true;
        }

        /** @brief Sequencer 시간 눈금자가 지난 그리기에서 패널 안에 보였으면 1 입니다(아래 목록을 스크롤해도 머리 영역에 남아야 한다). */
        [[nodiscard]] bool tryGetSequencerRulerVisible( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const SequencerPanel* pPanel = findOpenSequencer( __func__ );
            if ( pPanel == nullptr )
                return false;
            outValue = pPanel->isRulerVisible() ? 1.0 : 0.0;
            return true;
        }
    } // namespace

    SW_AUTOMATION_WATCH( editorSequencerFrame, "Editor.SequencerFrame", "Current frame of the Sequencer panel's time bar (play, play reverse and scrubbing move it)", &tryGetSequencerFrame, Simulation );
    SW_AUTOMATION_WATCH( editorSequencerPlaying, "Editor.SequencerPlaying", "1 while the Sequencer panel's preview plays (not paused)", &tryGetSequencerPlaying, Simulation );
    SW_AUTOMATION_WATCH( editorSequencerReversed, "Editor.SequencerReversed", "1 while the Sequencer panel's preview plays backwards", &tryGetSequencerReversed, Simulation );
    SW_AUTOMATION_WATCH( editorSequencerRulerVisible, "Editor.SequencerRulerVisible", "1 when the Sequencer panel's time ruler was inside the panel on its last draw (it stays in the fixed header while the tracks scroll)",
                         &tryGetSequencerRulerVisible, Simulation );
    SW_AUTOMATION_WATCH( editorSequencerBindingCount, "Editor.SequencerBindingCount", "Bindings in the sequence open in the Sequencer panel", &tryGetSequencerBindingCount, Simulation );
    SW_AUTOMATION_WATCH( editorSequencerUnboundCount, "Editor.SequencerUnboundCount", "Bindings of the open sequence that the scene's Sequence Player does not bind to a live object",
                         &tryGetSequencerUnboundCount, Simulation );
    SW_AUTOMATION_WATCH( editorSequencerCutCount, "Editor.SequencerCutCount", "Camera cuts in the sequence open in the Sequencer panel", &tryGetSequencerCutCount, Simulation );
    SW_AUTOMATION_WATCH( editorSequencerSelectedKeyCount, "Editor.SequencerSelectedKeyCount", "Keys selected in the Sequencer panel's key strips", &tryGetSequencerSelectedKeyCount, Simulation );
    SW_AUTOMATION_WATCH( editorSequencerTrackIssueCount, "Editor.SequencerTrackIssueCount", "Key tracks with an error badge in the Sequencer panel (unknown binding, channel count, empty target path, keys outside the timeline)",
                         &tryGetSequencerTrackIssueCount, Simulation );
    SW_AUTOMATION_WATCH( editorSequencerSelectedTrack, "Editor.SequencerSelectedTrack", "Index of the key track selected in the Sequencer panel (-1: none)", &tryGetSequencerSelectedTrack, Simulation );
    SW_AUTOMATION_WATCH( editorSequencerViewFrameSpan, "Editor.SequencerViewFrameSpan", "Frames the Sequencer panel's key strips and cut lane show (the timeline length when fitted)",
                         &tryGetSequencerViewFrameSpan, Simulation );
    SW_AUTOMATION_WATCH( editorSequencerItemCount, "Editor.SequencerItemCount", "Span items (camera cuts included) in the sequence open in the Sequencer panel", &tryGetSequencerItemCount, Simulation );
    SW_AUTOMATION_WATCH( editorAnimationGraphLinkCount, "Editor.AnimationGraphLinkCount", "Transitions in the open animation graph document",
                         &tryGetAnimationGraphLinkCount, Simulation );
    SW_AUTOMATION_WATCH( editorAnimationGraphConditionCount, "Editor.AnimationGraphConditionCount", "Transitions with a condition in the open animation graph document",
                         &tryGetAnimationGraphConditionCount, Simulation );
    SW_AUTOMATION_WATCH( editorAnimationGraphLayerCount, "Editor.AnimationGraphLayerCount", "Layers in the open animation graph document",
                         &tryGetAnimationGraphLayerCount, Simulation );
    SW_AUTOMATION_WATCH( editorAnimationGraphBoneMaskCount, "Editor.AnimationGraphBoneMaskCount", "Bone masks in the open animation graph document",
                         &tryGetAnimationGraphBoneMaskCount, Simulation );
    SW_AUTOMATION_WATCH( editorAnimationGraphMaskEntryCount, "Editor.AnimationGraphMaskEntryCount", "Entries of every bone mask in the open animation graph document",
                         &tryGetAnimationGraphMaskEntryCount, Simulation );
    SW_AUTOMATION_WATCH( editorAnimationGraphBranchSectionCount, "Editor.AnimationGraphBranchSectionCount", "Montage sections with a branch in the open animation graph document",
                         &tryGetAnimationGraphBranchSectionCount, Simulation );
    SW_AUTOMATION_WATCH( editorAnimationGraphSectionStartMs, "Editor.AnimationGraphSectionStartMs", "Start (milliseconds) of the latest montage section in the open animation graph document",
                         &tryGetAnimationGraphSectionStartMs, Simulation );
    SW_AUTOMATION_WATCH( editorAnimationGraphMaskBoneRowCount, "Editor.AnimationGraphMaskBoneRowCount",
                         "Bones the Layers tab skeleton view laid out for the selected bone mask (0 without a skeleton)", &tryGetAnimationGraphMaskBoneRowCount, Simulation );
    SW_AUTOMATION_WATCH( editorAnimationGraphParameterCount, "Editor.AnimationGraphParameterCount", "Parameters the open animation graph document declares",
                         &tryGetAnimationGraphParameterCount, Simulation );
    SW_AUTOMATION_WATCH( editorAnimationGraphUndeclaredParameterUses, "Editor.AnimationGraphUndeclaredParameterUses",
                         "Fields in the open animation graph document that name a parameter the declarations lack or declare with another kind (the saved file would not load)",
                         &tryGetAnimationGraphUndeclaredParameterUses, Simulation );
    SW_AUTOMATION_WATCH( editorObjectPositionX, "Editor.ObjectPositionX", "Local position X of the object named by gv_editorWatchObject",
                         &tryGetObjectPositionX, Simulation );
    SW_AUTOMATION_WATCH( editorSequencerKeyFrameCount, "Editor.SequencerKeyFrameCount", "Key frames of the key track selected in the Sequencer panel",
                         &tryGetSequencerKeyFrameCount, Simulation );
} // namespace sw::editor
