/**
 * @file RigDebugPanel.cpp
 * @brief 리그 디버그 창 — 고른 오브젝트의 `PoseModifierComponent` 노드 목록(종류 · 대상 본 · 가중치 · 켜짐)을 보이고 가중치와 켜짐을 고치며, 노드를 더하고 빼고 노드 칸(대상 본)을 고칩니다.
 * @details 언리얼 Control Rig 의 디버그 보기와 Animation Blueprint 디버그, 유니티 Animation Rigging 의 Rig 가중치 · 제약 켜짐에 해당합니다.
 *          고친 값은 실행 중인 인스턴스의 노드 복제본에 들어가고, "Save to rig" 를 누르면 리그 에셋(`*.rig.xml`)의 노드 `weight` · `enabled` 에
 *          되써 넣는다(`RigSaveParams::writeToRigFile` — 다른 키는 그대로, 결과를 다시 읽어 규칙을 본다). 가중치 · 켜짐의 되돌리기는 씬 단계(`EditorTransaction::pushSceneStep`), 되쓰기의 되돌리기는 파일 단계(`pushAssetText`)다.
 *          노드 저작(더하기 · 빼기 · 칸 고치기)은 리그 파일을 바로 고치고 플레이 밖에서만 된다(다시 읽은 리그가 실행 중인 인스턴스를 새로 묶어 저장하지 않은 가중치 · 켜짐이 사라진다) — 창이 리그 파일을 유닛 스켈레톤에 묶어 줄을 보인다. 가중치 · 켜짐 · 기즈모는
 *          실행 중인 인스턴스의 값이라 플레이 중에만 고친다.
 *          고른 노드가 쓰는 본은 디버그 드로우 큐에 구와 이름으로 표시한다.
 *          대상 표에서 자기 유닛 대상(본 · 소켓)의 "Gizmo" 를 켜면 뷰포트 시각화 "Rig Target"(`RigTargetGizmoVisualizer`)이 그 대상에 기즈모를 놓고, 끌기를 놓으면 대상의
 *          `translation` · `rotation`(부모 본 · 소켓 공간)을 같은 되쓰기로 저장한다(파일 글 전후가 되돌리기 하나). 바깥 대상(다른 유닛 · 오브젝트)은 옮기지 않는다.
 *          읽기와 명령은 `RigDebugViewModel` 이 하고 이 창은 `RigDebugViewModel::State` 만 그린다(MVVM 계약).
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"

#include "Editor/Panels/Asset/Animation/Model/RigDebugViewModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorTextFieldDraft.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    /** @brief 리그 디버그 도구 창입니다. */
    class RigDebugPanel : public EditorPanel
    {
    private:
        /** @brief @p nodeIndex 번 노드 줄의 칸 @p pCell 에 표식을 남깁니다(시나리오가 켜짐 · 가중치를 고친다). */
        static void recordNodeMark( uint32 nodeIndex, const utf8* pCell )
        {
            EditorAutomationTags::recordFormat( "rigdebug.node.%#.%#", nodeIndex, pCell );
        }

        /// @brief 고르기 콤보(종류 · 본 · 대상)의 폭(글자 수)입니다 — 본 이름("upperarm.l")이 잘리지 않는다.
        static constexpr float32 kPickColumns = 18.0f;

        /**
         * @brief 이름 목록 @p listName 에서 하나를 고르는 콤보입니다. 고르면 @p outPicked 에 넣고 true 입니다. 폭은 부르는 쪽이 앞서 정합니다.
         * @details 표식은 콤보가 `<pMarkPrefix>.<pMarkName>`, 항목이 `<pMarkPrefix>.<pMarkName>.<이름>` 이다(시나리오가 콤보를 열고 항목을 누른다).
         */
        static bool drawNameCombo( const utf8* pID, const utf8* pMarkPrefix, const utf8* pMarkName, const utf8* pEmptyPreview, const vector<string>& listName, const string& current, string& outPicked )
        {
            const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( pID, current.empty() ? pEmptyPreview : current.c_str() );
            EditorAutomationTags::recordFormat( "%#.%#", pMarkPrefix, pMarkName );
            if ( combo.isOpen() == false )
                return false;
            bool bPicked = false;
            for ( const string& name : listName )
            {
                const bool bSelected = name == current;
                if ( EditorWidgets::drawSelectable( { name.c_str(), bSelected } ) )
                {
                    outPicked = name;
                    bPicked   = true;
                }
                EditorAutomationTags::recordFormat( "%#.%#.%#", pMarkPrefix, pMarkName, name.c_str() );
            }
            return bPicked;
        }

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelCollectionSubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "rig_debug";

        RigDebugPanel();
        ~RigDebugPanel() override = default;

        /** @brief 지난 그리기가 보인 노드 줄 수입니다(감시 값 `Editor.RigDebugRowCount` — 플레이 밖에서 창이 묶어 본 리그도 센다). */
        uint32 getShownNodeCount() const { return static_cast<uint32>( _viewState._listNode.size() ); }
        /** @brief 고른 노드가 쓰는 첫 본의 번호입니다(감시 값 `Editor.RigDebugSelectedNodeBone`). 고른 노드가 없거나 그 노드가 본을 쓰지 않으면 false 입니다. */
        [[nodiscard]] bool tryGetSelectedNodeBone( uint32& outBone ) const;

    protected:
        void drawContent() override;

    private:
        /** @brief 노드 표를 그립니다(이름 · 종류 · 본 · 가중치 · 이번 프레임 값 · 켜짐). @p tableFlags 는 ImGuiTableFlags 입니다. */
        void drawNodeTable( int32 tableFlags );
        /** @brief 노드 저작 칸을 그립니다 — 더하기 줄(종류 · 본 · 대상 고르기)과 고른 노드의 빼기 · 칸 표(본 · 대상은 고르기, 그 밖은 글). */
        void drawNodeAuthoring( int32 tableFlags );
        /** @brief 대상 표를 그립니다(이름 · 오프셋 · 기즈모). 자기 유닛 대상의 "Gizmo" 를 켜면 뷰포트 시각화가 그 대상에 기즈모를 놓습니다. */
        void drawTargetTable( int32 tableFlags );

    private:
        RigDebugViewModel        _viewModel;
        RigDebugViewModel::State _viewState;        ///< 프레임마다 `gather` 가 채운다
        EditorTextFieldDraft     _attributeDraft;   ///< 글 칸(노드 칸의 수 · 벡터 값)이 나눠 쓰는 초안
        string                   _addType;          ///< 더하기 줄에서 고른 노드 종류
        string                   _addBone;          ///< 더하기 줄에서 고른 본
        string                   _addTarget;        ///< 더하기 줄에서 고른 대상(대상을 받지 않는 종류면 비워 둔다)
        string                   _pickedValue;      ///< 이번 그리기에 칸에서 고르거나 확정한 값(재사용 버퍼)
        float32                  _weightBeforeEdit; ///< 가중치를 끌기 시작할 때의 값이다(되돌리기 기록용)
        uint8                    _bDrawMarkers : 1;
        [[maybe_unused]] uint8   _reserved     : 7;
    };

    SW_EDITOR_PANEL( RigDebugPanel, "Rig Debug", "Shows the control rig of the selected character while it runs", EditorPanelCategory::Animation, 350, SW_EDITOR_ICON_NAME( "Rig" ) );
    SW_AUTOMATION_PANEL_WATCH( editorRigDebugRowCount, "Editor.RigDebugRowCount", "Node rows the Rig Debug panel showed last (also outside play, where the panel binds the rig file itself)", RigDebugPanel,
                               &RigDebugPanel::getShownNodeCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorRigDebugSelectedNodeBone, "Editor.RigDebugSelectedNodeBone", "First bone index written by the node picked in the Rig Debug panel (fails while no node is picked)",
                               RigDebugPanel, &RigDebugPanel::tryGetSelectedNodeBone, Simulation );

    RigDebugPanel::RigDebugPanel()
        : EditorPanel( EditorPanelOpenState::Closed ) // 필요할 때 여는 도구라 닫힌 채 시작한다
        , _viewModel{}
        , _viewState{}
        , _attributeDraft{}
        , _addType{}
        , _addBone{}
        , _addTarget{}
        , _pickedValue{}
        , _weightBeforeEdit{ 0.0f }
        , _bDrawMarkers{ SW_TRUE }
        , _reserved{ 0 }
    {
    }

    bool RigDebugPanel::tryGetSelectedNodeBone( uint32& outBone ) const
    {
        const bool bNoNode = _viewState._selectedNode.has_value() == false || *_viewState._selectedNode >= _viewState._listNode.size();
        if ( bNoNode || _viewState._listNode[*_viewState._selectedNode]._listBoneIndex.empty() )
            return false;
        outBone = _viewState._listNode[*_viewState._selectedNode]._listBoneIndex[0];
        return true;
    }

    void RigDebugPanel::drawNodeTable( int32 tableFlags )
    {
        const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##rig_nodes", { { "Node" }, { "Type" }, { "Bones" }, { "Weight" }, { "Effective" }, { "On" } }, tableFlags );
        if ( table.isOpen() == false )
            return;
        for ( uint32 nodeIndex = 0; nodeIndex < static_cast<uint32>( _viewState._listNode.size() ); ++nodeIndex )
        {
            const RigDebugViewModel::State::NodeRow& node = _viewState._listNode[nodeIndex];
            const ScopedEditorID                     idScope( static_cast<int32>( nodeIndex ) );
            ImGui::TableNextRow();

            ImGui::TableNextColumn();
            const bool bSelected = _viewState._selectedNode == nodeIndex;
            if ( EditorWidgets::drawSelectable( { node._name.c_str(), bSelected } ) )
                _viewModel.toggleNodeSelection( nodeIndex );
            recordNodeMark( nodeIndex, "name" );

            ImGui::TableNextColumn();
            ImGui::TextUnformatted( node._typeName.c_str() );

            ImGui::TableNextColumn();
            ImGui::TextUnformatted( node._bonesText.c_str() );

            // 가중치 · 켜짐은 실행 중인 인스턴스의 값이다 — 플레이 밖(창이 리그 파일을 묶어 본 줄)에서는 고칠 인스턴스가 없어 막는다.
            const ScopedEditorChrome liveScope = EditorChrome::beginDisabled( _viewState._bLive == SW_FALSE );
            ImGui::TableNextColumn();
            float32 weight = node._weight;
            EditorWidth::fill().applyToNextItem();
            if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##weight" ), &weight, 0.0f, 1.0f, "%.2f" ) )
                _viewModel.setNodeWeight( nodeIndex, weight );
            if ( ImGui::IsItemActivated() )
                _weightBeforeEdit = node._weight;
            if ( ImGui::IsItemDeactivatedAfterEdit() )
                _viewModel.commitNodeWeight( nodeIndex, _weightBeforeEdit );
            recordNodeMark( nodeIndex, "weight" );

            ImGui::TableNextColumn();
            ImGui::Text( "%.2f", static_cast<float64>( node._effective ) );
            if ( node._weightSlot.empty() == false )
            {
                ImGui::SameLine();
                ImGui::TextDisabled( "[%s]", node._weightSlot.c_str() );
            }

            ImGui::TableNextColumn();
            bool bEnabled = node._bEnabled != SW_FALSE;
            if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##on", &bEnabled } ) )
                _viewModel.setNodeEnabled( nodeIndex, bEnabled );
            recordNodeMark( nodeIndex, "on" );
        }
    }

    void RigDebugPanel::drawNodeAuthoring( int32 tableFlags )
    {
        const bool bEditsAllowed = allowsSceneEdits();
        if ( bEditsAllowed == false )
            ImGui::TextDisabled( "%s", SW_LOCTEXT( "EditorRigDebug", "StopToEditNodes", "Stop play to add, remove or edit nodes - reloading the rig during play would drop unsaved weights" ) );
        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _viewState._bCanSave == SW_FALSE || bEditsAllowed == false );
        // 더하기 줄 — 종류와 본을 고르면 그 종류의 필수 칸을 고른 본(과 조상) · 대상으로 채운 노드를 리그 파일 끝에 더한다.
        // 콤보의 빈 칸 글이 이름표다(종류 · 본 · 대상). 틀이 없는 종류(키트 노드 · Jiggle)는 목록에 없다 — 리그 파일에 손으로 적는다.
        EditorChrome::setNextItemWidthColumns( kPickColumns );
        (void)drawNameCombo( "##rigAddType", "rigdebug", "addType", SW_LOCTEXT( "EditorRigDebug", "PickNodeType", "Node type" ), _viewState._listNodeType, _addType, _addType );
        EditorChrome::sameLineIfFits( EditorChrome::measureColumns( kPickColumns ) );
        EditorChrome::setNextItemWidthColumns( kPickColumns );
        (void)drawNameCombo( "##rigAddBone", "rigdebug", "addBone", SW_LOCTEXT( "EditorRigDebug", "PickBone", "Bone" ), _viewState._listBoneName, _addBone, _addBone );
        EditorChrome::sameLineIfFits( EditorChrome::measureColumns( kPickColumns ) );
        EditorChrome::setNextItemWidthColumns( kPickColumns );
        (void)drawNameCombo( "##rigAddTarget", "rigdebug", "addTarget", SW_LOCTEXT( "EditorRigDebug", "PickTarget", "Target" ), _viewState._listTargetName, _addTarget, _addTarget );
        {
            const bool                bPicked   = _addType.empty() == false && _addBone.empty() == false;
            EditorWidgets::ButtonDesc addButton = EditorWidgets::ButtonDesc::labeled(
                EditorButtonType::Text, SW_LOCTEXT( "EditorRigDebug", "AddNode", "Add node" ),
                SW_LOCTEXT( "EditorRigDebug", "AddNodeTip",
                            "Append a node of the picked type to the rig file (one undo step). Chain and IK types take the bone's parents as the rest of the chain; types that follow a target need one picked" ) );
            if ( bPicked == false )
                addButton._pDisabledReason = SW_LOCTEXT( "EditorRigDebug", "AddNodeNeedsPick", "Pick a node type and a bone first" );
            if ( EditorWidgets::drawInlineButton( addButton ) )
                _viewModel.addNode( _addType, _addBone, _addTarget );
            EditorAutomationTags::record( "rigdebug.addNode" );
        }

        const bool bNoNode = _viewState._selectedNode.has_value() == false || *_viewState._selectedNode >= _viewState._listNode.size();
        if ( bNoNode )
        {
            ImGui::TextDisabled( "%s", SW_LOCTEXT( "EditorRigDebug", "SelectNodeToEdit", "Select a node row to pick its bone, edit its fields or remove it" ) );
            return;
        }
        const uint32                             nodeIndex = *_viewState._selectedNode;
        const RigDebugViewModel::State::NodeRow& node      = _viewState._listNode[nodeIndex];
        ImGui::Text( "%s (%s)", node._name.c_str(), node._typeName.c_str() );
        {
            EditorWidgets::ButtonDesc removeButton = EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCTEXT( "EditorRigDebug", "RemoveNode", "Remove node" ),
                                                                                         SW_LOCTEXT( "EditorRigDebug", "RemoveNodeTip", "Remove the selected node from the rig file (one undo step)" ) );
            if ( _viewState._listNode.size() < 2 )
                removeButton._pDisabledReason = SW_LOCTEXT( "EditorRigDebug", "RemoveNodeNeedsTwo", "A rig keeps at least one node" );
            if ( EditorWidgets::drawInlineButton( removeButton ) )
                _viewModel.removeNode( nodeIndex );
            EditorAutomationTags::record( "rigdebug.removeNode" );
        }
        if ( _viewState._listAttribute.empty() )
        {
            ImGui::TextDisabled( "%s", SW_LOCTEXT( "EditorRigDebug", "NodeHasNoFields", "This node has no fields in this rig file (a variant inherits it from its base rig)" ) );
            return;
        }
        ImGui::TextDisabled( "%s", SW_LOCTEXT( "EditorRigDebug", "OnlyWrittenFields", "Only fields written in the rig file are listed - add optional fields in the file" ) );
        const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##rig_node_fields", { { "Field" }, { "Value" } }, tableFlags );
        if ( table.isOpen() == false )
            return;
        for ( uint32 fieldIndex = 0; fieldIndex < static_cast<uint32>( _viewState._listAttribute.size() ); ++fieldIndex )
        {
            const RigDebugAttributeRow& field = _viewState._listAttribute[fieldIndex];
            const ScopedEditorID        idScope( static_cast<int32>( fieldIndex ) );
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted( field._key.c_str() );
            ImGui::TableNextColumn();
            // 본 · 대상을 가리키는 칸은 목록에서 고르고(없는 이름을 적지 못한다) 그 밖의 값은 글로 고쳐 칸을 떠날 때 확정한다. 확정마다 되돌리기 한 단계다.
            const vector<string>* const pListName = _viewState.findAttributeNames( field );
            bool                        bEdited   = false;
            if ( pListName == nullptr )
            {
                bEdited = EditorWidgets::drawCommittedText( "##value", _attributeDraft, field._value, _pickedValue );
                EditorAutomationTags::recordFormat( "rigdebug.field.%#", field._key.c_str() );
            }
            else
            {
                EditorWidth::fill().applyToNextItem();
                bEdited = drawNameCombo( "##value", "rigdebug.field", field._key.c_str(), "", *pListName, field._value, _pickedValue );
            }
            if ( bEdited )
                _viewModel.setNodeAttribute( nodeIndex, field._key, _pickedValue );
        }
    }

    void RigDebugPanel::drawTargetTable( int32 tableFlags )
    {
        // 대상 — 자기 유닛 대상(본 · 소켓)을 고르면 뷰포트에 기즈모가 뜬다(시각화 "Rig Target"). 끌기를 놓으면 그 대상의 오프셋을 리그 파일에 되써 넣는다.
        const uint32 targetCount = static_cast<uint32>( _viewState._listTarget.size() );
        if ( targetCount > 0 )
        {
            if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##rig_targets", { { "Target" }, { "Translation" }, { "Gizmo" } }, tableFlags ) )
            {
                for ( uint32 targetIndex = 0; targetIndex < targetCount; ++targetIndex )
                {
                    const RigDebugViewModel::State::TargetRow& target = _viewState._listTarget[targetIndex];
                    const ScopedEditorID                       idScope( static_cast<int32>( targetIndex ) );
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted( target._name.c_str() );
                    ImGui::TableNextColumn();
                    ImGui::Text( "%.3f, %.3f, %.3f", static_cast<float64>( target._translation._x ), static_cast<float64>( target._translation._y ),
                                 static_cast<float64>( target._translation._z ) );
                    ImGui::TableNextColumn();
                    {
                        // 기즈모는 실행 중인 인스턴스의 대상에 놓인다(`RigTargetGizmoViewModel::gather`) — 플레이 밖에서는 막는다.
                        const bool               bCanMove      = target._bOwnUnit != SW_FALSE && _viewState._bCanSave != SW_FALSE && _viewState._bLive != SW_FALSE;
                        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bCanMove == false );
                        bool                     bEdit         = target._bGizmoOn != SW_FALSE;
                        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##gizmo", &bEdit } ) )
                            _viewModel.setTargetGizmo( targetIndex, bEdit );
                    }
                    if ( target._bOwnUnit == SW_FALSE )
                        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "TargetsOnOtherUnitsOrObjectsAre" ) );
                }
            }
        }
        EditorAutomationTags::record( "rigdebug.targets" );
        if ( _viewState._targetStatus.empty() == false )
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "Target", TextArgumentList().addText( "target", _viewState._targetStatus ) ).c_str() );
    }

    void RigDebugPanel::drawContent()
    {
        gatherViewState( _viewModel, _viewState );
        if ( _viewState._content == RigDebugContent::NoRig )
        {
            drawEmptyState( SW_LOCKEY( "EditorRigDebug", "SelectRig" ) );
            return;
        }
        if ( _viewState._content == RigDebugContent::RigNotReady )
        {
            drawEmptyState( SW_LOCKEY( "EditorRigDebug", "RigNotReady" ) );
            return;
        }

        bool bDrawMarkers = _bDrawMarkers == SW_TRUE;
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "BoneMarkers" ), &bDrawMarkers } ) )
            _bDrawMarkers = bDrawMarkers ? SW_TRUE : SW_FALSE;
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorRigDebug", "BoneMarkersTip" ) );
        {
            // "Save to rig" 는 실행 중인 인스턴스의 가중치 · 켜짐을 쓴다 — 플레이 밖에는 쓸 값이 없다.
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _viewState._bCanSave == SW_FALSE || _viewState._bLive == SW_FALSE );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "SaveToRig" ), SW_LOCKEY( "EdTip", "WriteTheWeightsAndOnOffOf" ) ) ) )
                _viewModel.saveToRig();
        }
        EditorAutomationTags::record( "rigdebug.save" );
        if ( _viewState._bLive == SW_FALSE )
            ImGui::TextDisabled( "%s", SW_LOCTEXT( "EditorRigDebug", "EditingRigFile", "Editing the rig file - play to tune weights, on/off and target offsets on the running rig" ) );

        const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;
        drawNodeTable( flags );
        drawNodeAuthoring( flags );
        drawTargetTable( flags );

        EditorWidgets::drawPanelStatus( _viewState._status.c_str() );
        if ( _bDrawMarkers == SW_TRUE )
            _viewModel.submitBoneMarkers( SW_THEME_COLOR( "Viewport", "Marker" ).toFloat4() );
    }
} // namespace sw::editor
