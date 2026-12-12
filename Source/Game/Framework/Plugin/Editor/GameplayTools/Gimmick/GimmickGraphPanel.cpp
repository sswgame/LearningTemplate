#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/GimmickGraphPanel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorNodeGraphID.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorDisplayNameUtil.h"
#include "Editor/Common/Widgets/Model/EditorNodeGraphRules.h"
#include "Editor/Common/Workspace/Play/EditorSessionPolicy.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeRegistry.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>
#include <imgui-node-editor/imgui_node_editor.h>

namespace ed = ax::NodeEditor;

namespace sw::editor
{
    namespace
    {
        struct GimmickGraphPanelInternal
        {
            static constexpr EditorPanelSize kInitialSize = EditorPanelSize::ofText( 147.0f, 37.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            /// @brief 그래프 복사 버퍼의 종류 열쇠 — 다른 그래프에는 붙지 않는다.
            static constexpr string_view kClipboardKind      = "GimmickGraph";
            static constexpr const utf8* kCanvasID           = "GimmickGraphCanvas";
            static constexpr const utf8* kCanvasSettingsFile = "GimmickGraphCanvas.json";
            static constexpr float32     kSidePanelColumns   = 49.0f; ///< 글자 칸 수

            // 핀 번호 = 노드 그래프 번호 × 64 + (출력이면 32) + 포트 번호. 포트는 종류마다 최대 32 개다(`GimmickGraphEditModel::kMaxPortCount`).
            static constexpr uint32 kPinsPerNode   = 2 * GimmickGraphEditModel::kMaxPortCount;
            static constexpr uint32 kOutputPinBase = GimmickGraphEditModel::kMaxPortCount;

            static uint32 makeInputPin( uint32 nodeID, uint32 port ) { return nodeID * kPinsPerNode + port; }
            static uint32 makeOutputPin( uint32 nodeID, uint32 port ) { return nodeID * kPinsPerNode + kOutputPinBase + port; }
            static uint32 decodeNode( uint32 pinID ) { return pinID / kPinsPerNode; }
            static bool   isOutputPin( uint32 pinID ) { return pinID % kPinsPerNode >= kOutputPinBase; }
            static uint32 decodePort( uint32 pinID ) { return pinID % kOutputPinBase; }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    GimmickGraphPanel::GimmickGraphPanel()
        : EditorPanel( EditorPanelOpenState::Closed, GimmickGraphPanelInternal::kInitialSize )
        , _model{ game::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry() }
        , _nodeGraph{}
        , _listIssue{}
        , _session{}
        , _formFrom{}
        , _formTo{}
        , _editText{}
        , _statusText{}
        , _signature{ 0 }
        , _editID{ 0 }
        , _selectedNode{ 0 }
        , _bSeedComments{ SW_FALSE }
    {
        _nodeGraph.setCommentsEnabled( true ); // 주석 상자는 컴포넌트에 실린다(`GimmickComponent` 의 주석 목록)
    }

    void GimmickGraphPanel::shutdown()
    {
        _nodeGraph.shutdown();
    }

    void GimmickGraphPanel::onReloaded( GimmickSync sync, const hashed_string& selectedID, bool bLoadFailed )
    {
        if ( bLoadFailed )
            _statusText = SW_LOCKEY( "EdPlugin", "CouldNotReadTheCircuitProperties" );
        // 자리는 컴포넌트에 실려 왔다 — 다음 그리기에서 캔버스에 넣는다(주석 상자도).
        for ( GimmickGraphNode& node : _model.getMutableNodes() )
        {
            node._bPlaced = false;
        }
        _bSeedComments = SW_TRUE;
        _signature     = _model.computeSignature();
        // 그래프 번호는 읽을 때마다 새로 매긴다. 번호로 두면 다른 회로 · 되돌린 회로의 엉뚱한 노드를 고른 채 보인다.
        const bool             bKeepSelection = sync != GimmickSync::OwnerChanged && selectedID.empty() == false;
        const optional<uint32> selectedIndex  = bKeepSelection ? _model.findNodeIndexByID( selectedID ) : nullopt;
        _selectedNode                         = selectedIndex.has_value() ? _model.getNodes()[*selectedIndex]._graphID : 0;
        _formFrom                             = PortChoice{};
        _formTo                               = PortChoice{};
        refreshIssues();
    }

    void GimmickGraphPanel::refreshIssues()
    {
        _model.collectNodeIssues( _listIssue );
    }

    void GimmickGraphPanel::drawComments()
    {
        // 컴포넌트는 커밋 전까지 그대로라 "고치기 전" 스냅숏은 커밋할 때 찍어도 된다.
        vector<GraphCommentBox>& listComment = _model.getMutableComments();
        const bool               bRenamed    = _nodeGraph.drawComments( listComment, _bSeedComments || _nodeGraph.needsContentFit() );
        _bSeedComments                       = SW_FALSE;
        if ( bRenamed )
            commitEdit( "Rename Gimmick Comment" );
        if ( _nodeGraph.addRequestedComment( listComment ) )
            commitEdit( "Add Gimmick Comment" );
    }

    void GimmickGraphPanel::commitLayoutWhenReleased()
    {
        // 캔버스 좌표의 반올림을 옮김으로 읽지 않는다(문서 그래프 패널과 같은 문턱).
        for ( GimmickGraphNode& node : _model.getMutableNodes() )
        {
            if ( node._bPlaced == false )
                continue;
            const ImVec2 position = ed::GetNodePosition( EditorNodeGraphID::toNodeID( node._graphID ) );
            if ( EditorSessionPolicy::hasNodeMoved( node._position._x, node._position._y, position.x, position.y ) )
                node._position = float2{ position.x, position.y };
        }
        if ( _nodeGraph.needsContentFit() == false )
            (void)_nodeGraph.syncCommentLayout( _model.getMutableComments() ); // 바뀐 것은 아래 서명 비교가 본다
        // 구조 편집은 그 자리에서 커밋한다 — 커밋한 서명과 다르면 남은 것은 배치(끌기 · 늘이기 · 자동 배치)다. 끄는 동안에는 쌓기만 한다.
        if ( ImGui::IsMouseDown( ImGuiMouseButton_Left ) || _model.computeSignature() == _signature )
            return;
        commitEdit( "Move Gimmick Nodes" );
    }

    void GimmickGraphPanel::drawContent()
    {
        bool                   bLoadFailed   = false;
        const optional<uint32> selectedIndex = _model.findNodeIndex( _selectedNode );
        const hashed_string    selectedID    = selectedIndex.has_value() ? _model.getNodes()[*selectedIndex]._id : hashed_string{};
        const GimmickSync      sync          = _session.sync( _model, _signature, bLoadFailed );
        if ( sync == GimmickSync::NoCircuit )
        {
            _model.clear();
            _listIssue.clear();
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "SelectAnObjectThatHasAGimmickComponent" ) );
            return;
        }
        if ( sync != GimmickSync::Unchanged )
            onReloaded( sync, selectedID, bLoadFailed );
        if ( sync == GimmickSync::OwnerChanged )
            _nodeGraph.requestContentFit();

        drawToolbar();
        ImGui::Separator();
        drawCanvasArea();
        ImGui::SameLine();
        drawSidePanel();
    }

    void GimmickGraphPanel::drawToolbar()
    {
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "AddNode" ) } ) )
            EditorInputGUI::openPopup( "##gimmickAddNode" );
        EditorAutomationMarks::record( "gimmick.addnode" );
        if ( const EditorPopupScope popupScope = EditorInputGUI::beginPopup( "##gimmickAddNode" ) )
        {
            const GimmickNodeCategory arrCategory[] = { GimmickNodeCategory::Trigger, GimmickNodeCategory::Operator, GimmickNodeCategory::Actuator };
            for ( const GimmickNodeCategory category : arrCategory )
            {
                ImGui::TextDisabled( "%s", getEnumName( category ) );
                for ( const GimmickNodeKind* pKind : game::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry().getKinds() )
                {
                    const GimmickNodeKind& kind = *pKind;
                    if ( kind._category != category )
                        continue;
                    if ( EditorWidgets::drawSelectable( { kind._name.c_str() } ) )
                    {
                        const float2 position = _model.computeNewNodePosition();
                        editAddNode( kind._name, &position );
                    }
                    if ( EditorAutomationMarks::isEnabled() )
                        EditorAutomationMarks::recordFormat( "gimmick.kind.%#", kind._name.c_str() );
                }
            }
        }

        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdPlugin", "AutoLayout" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "AutoLayout" ) } ) )
            _model.autoLayout();
        EditorAutomationMarks::record( "gimmick.layout" );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "NodesWiresProblems", TextArgumentList().addText( "name", _session.getOwnerName().c_str() ).addInteger( "nodesCount", static_cast<int64>( _model.getNodes().size() ) ).addInteger( "wiresCount", static_cast<int64>( _model.getWires().size() + _model.getOrphanWires().size() ) ).addInteger( "issueCount", static_cast<int64>( _listIssue.size() ) ) ).c_str() );
        if ( _statusText.empty() == false )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "| %s", _statusText.c_str() );
        }
    }

    void GimmickGraphPanel::drawCanvasArea()
    {
        const float32     sideWidth = EditorChrome::measureColumns( GimmickGraphPanelInternal::kSidePanelColumns );
        EditorSectionDesc canvasDesc{};
        canvasDesc._pID               = "GimmickCanvasRegion";
        canvasDesc._childSize         = EditorSize{ EditorWidth::measured( ImGui::GetContentRegionAvail().x - sideWidth - ImGui::GetStyle().ItemSpacing.x ), EditorHeight::inherit() };
        canvasDesc._flags             = EditorSectionFlags::NoScrollbar | EditorSectionFlags::NoScrollWithMouse;
        const EditorChildScope canvas = EditorChrome::beginSection( canvasDesc );

        // 확장 모듈은 imgui-node-editor 를 자기 사본으로 링크하므로, 캔버스를 연 뒤 이 사본에도 지금 편집기를 건다(`EditorGraphDocumentPanel::beginGraphCanvas` 와 같다).
        if ( _nodeGraph.beginCanvas( GimmickGraphPanelInternal::kCanvasID, GimmickGraphPanelInternal::kCanvasSettingsFile, "gimmickGraph" ) == false )
        {
            if ( _nodeGraph.hasContext() == false )
                ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "TheNodeEditorCouldNotBeCreated" ) );
            return;
        }
        ed::SetCurrentEditor( _nodeGraph.getContext() );

        drawComments();
        for ( GimmickGraphNode& node : _model.getMutableNodes() )
        {
            drawNode( node );
            if ( node._bPlaced == false )
            {
                ed::SetNodePosition( EditorNodeGraphID::toNodeID( node._graphID ), ImVec2{ node._position._x, node._position._y } );
                node._bPlaced = true;
            }
        }
        for ( const GimmickGraphWire& wire : _model.getWires() )
        {
            // 모델이 노드를 지울 때 배선도 지우므로 두 끝은 늘 있다.
            const GimmickNodeKind* pFromKind = _model.findKind( _model.getNodes()[_model.findNodeIndex( wire._fromNode ).value()] );
            const GimmickNodeKind* pToKind   = _model.findKind( _model.getNodes()[_model.findNodeIndex( wire._toNode ).value()] );
            if ( pFromKind == nullptr || pToKind == nullptr )
                continue;
            const optional<uint32> outPort = pFromKind->findOutput( hashed_string( wire._fromPort ) );
            const optional<uint32> inPort  = pToKind->findInput( hashed_string( wire._toPort ) );
            if ( outPort.has_value() == false || inPort.has_value() == false )
                continue;
            const ImVec4 color = wire._bInvert ? EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ) : ImVec4{ 1.0f, 1.0f, 1.0f, 1.0f };
            ed::Link( EditorNodeGraphID::toLinkID( wire._graphID ), EditorNodeGraphID::toPinID( GimmickGraphPanelInternal::makeOutputPin( wire._fromNode, static_cast<uint32>( *outPort ) ) ),
                      EditorNodeGraphID::toPinID( GimmickGraphPanelInternal::makeInputPin( wire._toNode, static_cast<uint32>( *inPort ) ) ), color, wire._bInvert ? 3.0f : 1.0f );
        }

        vector<EditorGraphNodeIssue> listNodeIssue;
        for ( const EditorGraphNodeIssue& issue : _listIssue )
        {
            if ( issue._nodeID != GimmickGraphEditModel::kNoGraphID ) // 회로 전체의 문제는 노드 위에 그리지 않는다
                listNodeIssue.push_back( issue );
        }
        _nodeGraph.setNodeIssues( std::move( listNodeIssue ) );
        _nodeGraph.drawNodeIssues();

        handleCanvasInteractions();

        (void)_nodeGraph.findSelectedNode( _selectedNode ); // 아무것도 안 고르면 앞의 선택을 둔다

        commitLayoutWhenReleased();
        _nodeGraph.finishCanvas( static_cast<uint32>( _model.getNodes().size() ) );
        ed::SetCurrentEditor( nullptr );
    }

    void GimmickGraphPanel::drawNode( const GimmickGraphNode& node )
    {
        const GimmickNodeKind* pKind = _model.findKind( node );
        _nodeGraph.beginNode( node._graphID );
        ImGui::TextColored( pKind != nullptr ? EditorColorUtil::toImVec4( EditorThemeUtil::findEnumColor( pKind->_category ) ) : EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", node._id.c_str() );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", node._kind.c_str() );
        if ( pKind == nullptr )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", SW_LOCKEY( "EdPlugin", "UnknownNodeKind" ) );
        }
        else
        {
            {
                const EditorChromeScope groupScope = EditorChrome::beginGroup();
                for ( size_t portIndex = 0; portIndex < pKind->_listInput.size(); ++portIndex )
                {
                    const uint32 pinID = GimmickGraphPanelInternal::makeInputPin( node._graphID, static_cast<uint32>( portIndex ) );
                    _nodeGraph.beginPin( pinID, EditorPinKind::Input );
                    _nodeGraph.drawPinIcon( 0, isPinLinked( pinID ) );
                    ImGui::SameLine();
                    ImGui::TextUnformatted( pKind->_listInput[portIndex].c_str() );
                    _nodeGraph.endPin();
                }
            }
            ImGui::SameLine();
            {
                const EditorChromeScope groupScope = EditorChrome::beginGroup();
                for ( size_t portIndex = 0; portIndex < pKind->_listOutput.size(); ++portIndex )
                {
                    const uint32 pinID = GimmickGraphPanelInternal::makeOutputPin( node._graphID, static_cast<uint32>( portIndex ) );
                    _nodeGraph.beginPin( pinID, EditorPinKind::Output );
                    ImGui::TextUnformatted( pKind->_listOutput[portIndex].c_str() );
                    ImGui::SameLine();
                    _nodeGraph.drawPinIcon( 0, isPinLinked( pinID ) );
                    _nodeGraph.endPin();
                }
            }
        }
        _nodeGraph.endNode();
    }

    bool GimmickGraphPanel::findGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const
    {
        const optional<uint32> nodeIndex = _model.findNodeIndex( GimmickGraphPanelInternal::decodeNode( pinID ) );
        if ( nodeIndex.has_value() == false )
            return false;
        const GimmickNodeKind* pKind = _model.findKind( _model.getNodes()[*nodeIndex] );
        if ( pKind == nullptr )
            return false;
        const bool   bOutput = GimmickGraphPanelInternal::isOutputPin( pinID );
        const size_t port    = static_cast<size_t>( GimmickGraphPanelInternal::decodePort( pinID ) );
        if ( port >= ( bOutput ? pKind->_listOutput.size() : pKind->_listInput.size() ) )
            return false;
        outInfo._type   = 0;
        outInfo._bInput = bOutput == false;
        return true;
    }

    bool GimmickGraphPanel::isPinLinked( uint32 pinID ) const
    {
        const uint32 nodeID = GimmickGraphPanelInternal::decodeNode( pinID );
        const uint32 port   = GimmickGraphPanelInternal::decodePort( pinID );
        for ( const GimmickGraphWire& wire : _model.getWires() )
        {
            const bool   bOutput  = GimmickGraphPanelInternal::isOutputPin( pinID );
            const uint32 wireNode = bOutput ? wire._fromNode : wire._toNode;
            if ( wireNode != nodeID )
                continue;
            const optional<uint32> nodeIndex = _model.findNodeIndex( nodeID );
            const GimmickNodeKind* pKind     = nodeIndex.has_value() ? _model.findKind( _model.getNodes()[*nodeIndex] ) : nullptr;
            if ( pKind == nullptr )
                continue;
            const optional<uint32> wirePort = bOutput ? pKind->findOutput( hashed_string( wire._fromPort ) ) : pKind->findInput( hashed_string( wire._toPort ) );
            if ( wirePort.has_value() && static_cast<uint32>( *wirePort ) == port )
                return true;
        }
        return false;
    }

    void GimmickGraphPanel::handleCanvasInteractions()
    {
        // 새 링크: 방향과 타입 판정, 거절 표시는 프레임워크(`EditorNodeGraph::queryNewLink`)가 한다
        uint32 fromPin{ 0 };
        uint32 toPin{ 0 };
        if ( _nodeGraph.queryNewLink( SW_DELEGATE_METHOD( Delegate<bool( uint32, EditorGraphPinInfo& )>, &GimmickGraphPanel::findGraphPin, this ), fromPin, toPin ) )
        {
            const uint32           fromNode  = GimmickGraphPanelInternal::decodeNode( fromPin );
            const uint32           toNode    = GimmickGraphPanelInternal::decodeNode( toPin );
            const optional<uint32> fromIndex = _model.findNodeIndex( fromNode );
            const optional<uint32> toIndex   = _model.findNodeIndex( toNode );
            const GimmickNodeKind* pFromKind = fromIndex.has_value() ? _model.findKind( _model.getNodes()[*fromIndex] ) : nullptr;
            const GimmickNodeKind* pToKind   = toIndex.has_value() ? _model.findKind( _model.getNodes()[*toIndex] ) : nullptr;
            if ( pFromKind != nullptr && pToKind != nullptr )
            {
                const size_t fromPort = static_cast<size_t>( GimmickGraphPanelInternal::decodePort( fromPin ) );
                const size_t toPort   = static_cast<size_t>( GimmickGraphPanelInternal::decodePort( toPin ) );
                if ( fromPort < pFromKind->_listOutput.size() && toPort < pToKind->_listInput.size() )
                    editConnect( fromNode, pFromKind->_listOutput[fromPort].c_str(), toNode, pToKind->_listInput[toPort].c_str() );
            }
        }

        // 빈 곳을 오른쪽 클릭하면 노드 검색 팝업이 열린다. 고른 노드는 오른쪽 클릭한 위치에 놓는다
        vector<EditorGraphNodeKind>     listKind;
        const vector<GimmickNodeKind*>& listRegistryKind = game::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry().getKinds();
        for ( size_t kindIndex = 0; kindIndex < listRegistryKind.size(); ++kindIndex )
        {
            listKind.push_back( EditorGraphNodeKind{ listRegistryKind[kindIndex]->_name.c_str(), getEnumName( listRegistryKind[kindIndex]->_category ),
                                                     static_cast<uint32>( kindIndex ) } );
        }
        uint32 kindID{ 0 };
        float2 canvasPosition{};
        if ( _nodeGraph.drawAddNodePopup( listKind, kindID, canvasPosition ) && kindID < listRegistryKind.size() )
            editAddNode( listRegistryKind[kindID]->_name, &canvasPosition );

        handleEditCommands();

        // 삭제: 노드를 지우면 그 노드에 닿은 배선도 모델이 같이 지운다
        EditorGraphRemoval removal;
        _nodeGraph.collectRemovals( removal );
        if ( removal.isEmpty() == false )
            editRemove( removal );
    }

    bool GimmickGraphPanel::drawCommittedText( const utf8* pID, const string& current, string& outText, const utf8* /*pHint*/ )
    {
        bool bCommitted{};
        {
            const EditorIDScope idScope( pID );
            const ImGuiID       fieldID  = ImGui::GetID( "##field" );
            const bool          bEditing = _editID == fieldID;
            string              display  = bEditing ? _editText : current;
            const bool          bChanged = EditorWidgets::drawTextField( "##field", display, EditorWidth::fill() );
            if ( bChanged )
            {
                _editID   = fieldID;
                _editText = display;
            }
            bCommitted = false;
            if ( ImGui::IsItemDeactivatedAfterEdit() )
            {
                outText    = _editText;
                bCommitted = _editText != current;
                _editID    = 0;
            }
            else if ( ImGui::IsItemDeactivated() && bEditing )
            {
                _editID = 0;
            }
        }
        return bCommitted;
    }

    void GimmickGraphPanel::drawSidePanel()
    {
        EditorSectionDesc sideDesc{};
        sideDesc._pID               = "GimmickSidePanel";
        sideDesc._flags             = EditorSectionFlags::Border;
        const EditorChildScope side = EditorChrome::beginSection( sideDesc );
        drawNodeInspector();
        ImGui::Separator();
        drawWireSection();
        ImGui::Separator();
        drawIssueSection();
    }

    void GimmickGraphPanel::drawNodeInspector()
    {
        const optional<uint32> nodeIndex = _model.findNodeIndex( _selectedNode );
        if ( nodeIndex.has_value() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "ClickANodeToEditIt" ) );
            return;
        }
        const GimmickGraphNode node  = _model.getNodes()[*nodeIndex]; // 편집이 목록을 바꾸므로 사본으로 그린다
        const GimmickNodeKind* pKind = _model.findKind( node );
        EditorWidgets::drawSectionHeader( node._id.c_str(), node._kind.c_str() );

        ImGui::TextUnformatted( "Id" );
        string newID;
        if ( drawCommittedText( "gimmick.node.id", string( node._id.c_str() ), newID ) )
        {
            editRename( node._graphID, newID );
            return;
        }
        EditorAutomationMarks::record( "gimmick.node.id" );

        if ( pKind != nullptr )
        {
            for ( const GimmickParamInfo& paramInfo : pKind->_listParam )
            {
                ImGui::TextUnformatted( paramInfo._name.c_str() );
                if ( ImGui::IsItemHovered() )
                    EditorWidgets::showTooltip( SW_LOCKEYFORMAT( "EdPluginFormat", "ParamDefault", TextArgumentList().addText( "hasDefault", paramInfo._defaultText.empty() ? "no" : "yes" ).addText( "value", paramInfo._defaultText ) ).c_str() );
                string                                   newValue;
                const string                             current = GimmickGraphEditModel::readParam( node._params, paramInfo._name.c_str() );
                StringBuilder<constant::buffer::kMax128> paramID;
                paramID.appendFormat( "gimmick.param.%#", paramInfo._name.c_str() );
                if ( drawCommittedText( paramID.c_str(), current, newValue ) )
                {
                    editSetParam( node._graphID, paramInfo._name.c_str(), newValue );
                    return;
                }
                if ( EditorAutomationMarks::isEnabled() )
                    EditorAutomationMarks::recordFormat( "gimmick.param.%#", paramInfo._name.c_str() );
            }
        }

        ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "TargetObject" ) );
        string targetName;
        if ( node._target.isValid() == false )
        {
            ImGui::TextDisabled( "(the object that owns this circuit)" );
        }
        else if ( _session.findObjectName( node._target, targetName ) )
        {
            ImGui::Text( "%s", targetName.c_str() );
        }
        else
        {
            StringBuilder<constant::buffer::kMax64> missing;
            missing.appendFormat( "(missing object #%#)", node._target.objectID() );
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", missing.c_str() );
        }
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "UseSelectedObject" ) } ) )
        {
            const GameObjectHandle selected = _session.findFirstSelectedObject(); // 회로와 같은 선택 — 대상은 회로와 같은 씬에 있어야 한다
            if ( selected.isValid() )
            {
                editSetTarget( node._graphID, selected );
                return;
            }
            _statusText = SW_LOCKEY( "EdPlugin", "SelectAnObjectInTheHierarchyFirst" );
        }
        EditorAutomationMarks::record( "gimmick.target.use" );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdPlugin", "ClearTarget" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "ClearTarget" ) } ) && node._target.isValid() )
        {
            editSetTarget( node._graphID, GameObjectHandle{} );
            return;
        }
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "DeleteNode" ) } ) )
        {
            EditorGraphRemoval removal;
            removal._listNodeID.push_back( node._graphID );
            editRemove( removal );
            return;
        }
        EditorAutomationMarks::record( "gimmick.node.delete" );
    }

    void GimmickGraphPanel::drawWireSection()
    {
        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdPluginWidget", "Wires" ) );

        // 캔버스에서 핀을 끌어 이어도 되고, 아래 폼으로 이을 수도 있다
        if ( const EditorMenuScope combo = EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "From" ), "From##gimmickWireFrom" ), _formFrom._label.empty() ? SW_LOCKEY( "EdPlugin", "OutputPortPlaceholder" ) : _formFrom._label.c_str() ) )
        {
            for ( const GimmickGraphNode& node : _model.getNodes() )
            {
                const GimmickNodeKind* pKind = _model.findKind( node );
                if ( pKind == nullptr )
                    continue;
                for ( const hashed_string& port : pKind->_listOutput )
                {
                    StringBuilder<constant::buffer::kMax128> labelBuilder;
                    labelBuilder.appendFormat( "%#.%#", node._id.c_str(), port.c_str() );
                    const string label( labelBuilder.view() );
                    if ( EditorWidgets::drawSelectable( { label.c_str(), label == _formFrom._label } ) )
                        _formFrom = PortChoice{ label, port.c_str(), node._graphID };
                    if ( EditorAutomationMarks::isEnabled() )
                        EditorAutomationMarks::recordFormat( "gimmick.wire.from.%#", label );
                }
            }
        }
        EditorAutomationMarks::record( "gimmick.wire.from" );
        if ( const EditorMenuScope combo = EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "To" ), "To##gimmickWireTo" ), _formTo._label.empty() ? SW_LOCKEY( "EdPlugin", "InputPortPlaceholder" ) : _formTo._label.c_str() ) )
        {
            for ( const GimmickGraphNode& node : _model.getNodes() )
            {
                const GimmickNodeKind* pKind = _model.findKind( node );
                if ( pKind == nullptr )
                    continue;
                for ( const hashed_string& port : pKind->_listInput )
                {
                    StringBuilder<constant::buffer::kMax128> labelBuilder;
                    labelBuilder.appendFormat( "%#.%#", node._id.c_str(), port.c_str() );
                    const string label( labelBuilder.view() );
                    if ( EditorWidgets::drawSelectable( { label.c_str(), label == _formTo._label } ) )
                        _formTo = PortChoice{ label, port.c_str(), node._graphID };
                    if ( EditorAutomationMarks::isEnabled() )
                        EditorAutomationMarks::recordFormat( "gimmick.wire.to.%#", label );
                }
            }
        }
        EditorAutomationMarks::record( "gimmick.wire.to" );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _formFrom._label.empty() || _formTo._label.empty() );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "Connect" ) } ) )
            {
                editConnect( _formFrom._nodeGraphID, _formFrom._port, _formTo._nodeGraphID, _formTo._port );
                return;
            }
            EditorAutomationMarks::record( "gimmick.wire.connect" );
        }

        uint32 removeWireID = 0;
        for ( const GimmickGraphWire& wire : _model.getWires() )
        {
            // 모델이 노드를 지울 때 배선도 지우므로 두 끝은 늘 있다.
            const uint32        fromIndex = _model.findNodeIndex( wire._fromNode ).value();
            const uint32        toIndex   = _model.findNodeIndex( wire._toNode ).value();
            const EditorIDScope idScope( static_cast<int32>( wire._graphID ) );
            ImGui::Text( "%s.%s -> %s.%s", _model.getNodes()[fromIndex]._id.c_str(), wire._fromPort.c_str(), _model.getNodes()[toIndex]._id.c_str(), wire._toPort.c_str() );
            bool bInvert = wire._bInvert;
            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdPlugin", "Invert" ) ) );
            if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdPlugin", "Invert" ), &bInvert } ) )
            {
                editSetInvert( wire._graphID, bInvert );
                return;
            }
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdPlugin", "Remove" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdPlugin", "Remove" ) } ) )
                removeWireID = wire._graphID;
        }
        if ( removeWireID != 0 )
        {
            EditorGraphRemoval removal;
            removal._listLinkID.push_back( removeWireID );
            editRemove( removal );
        }
    }

    void GimmickGraphPanel::drawIssueSection()
    {
        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdPluginWidget", "Problems" ) );
        if ( _listIssue.empty() )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Success" ) ), "%s", SW_LOCKEY( "EdPlugin", "TheCircuitIsValid" ) );
            return;
        }
        for ( const EditorGraphNodeIssue& issue : _listIssue )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", issue._message.c_str() );
        }
        // 가리키는 노드가 없는 배선은 저장 내용에 남아 있다 - 지우면 저장 내용이 바뀌므로 편집(Undo 가능)으로 다룬다
        if ( _model.getOrphanWires().empty() == false && EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdPlugin", "RemoveBrokenWires" ) } ) )
            editRemoveOrphanWires();
        EditorAutomationMarks::record( "gimmick.wire.removeBroken" );
    }

    void GimmickGraphPanel::commitEdit( const utf8* pLabel )
    {
        if ( _session.commit( _model, pLabel ) == false )
        {
            _statusText = SW_LOCKEY( "EdPlugin", "CouldNotWriteTheCircuitProperties" );
            return;
        }
        _signature  = _model.computeSignature();
        _statusText = pLabel;
        refreshIssues();
        SW_LOG_INFO_ID( "GimmickGraph.Edited", "Logic circuit graph %#", pLabel );
    }

    void GimmickGraphPanel::handleEditCommands()
    {
        // 복사 버퍼에는 노드 번호를 둔다. 붙여 넣기는 같은 회로에 남은 그 노드를 복제한다. 잘라내기의 지우기는 handleCanvasInteractions 의 지우기 처리가 같은 프레임에 받는다.
        struct ClipboardPolicy
        {
            using Fragment = vector<uint32>;

            GimmickGraphPanel& _panel;

            bool copyFragment( vector<uint32>& inoutListNodeID, Fragment& outFragment ) const
            {
                for ( const uint32 graphID : inoutListNodeID )
                {
                    if ( _panel._model.findNodeIndex( graphID ).has_value() )
                        outFragment.push_back( graphID ); // 주석 상자는 노드가 아니다
                }
                return outFragment.empty() == false;
            }
            string writeFragment( const Fragment& fragment ) const
            {
                StringBuilder<constant::buffer::kMax256> text;
                for ( const uint32 graphID : fragment )
                {
                    text.appendFormat( text.size() == 0 ? "%#" : ",%#", graphID );
                }
                return string( text.view() );
            }
            bool readFragment( string_view text, Fragment& outFragment ) const
            {
                vector<int32> listID; // 글 목록은 부호 있는 정수로 읽는다(`parseIntList`). 음수는 없는 번호라 건너뛴다
                if ( StringUtil::parseIntList( text, ",", listID ) == false )
                    return false;
                for ( const int32 parsedID : listID )
                {
                    const uint32 graphID = parsedID > 0 ? static_cast<uint32>( parsedID ) : GimmickGraphEditModel::kNoGraphID;
                    if ( _panel._model.findNodeIndex( graphID ).has_value() )
                        outFragment.push_back( graphID ); // 복사한 뒤 지운 노드는 뺀다
                }
                return true;
            }
            void collectFragmentPositions( const Fragment& fragment, vector<float2>& outListPosition ) const
            {
                for ( const uint32 graphID : fragment )
                {
                    outListPosition.push_back( _panel._model.getNodes()[_panel._model.findNodeIndex( graphID ).value()]._position ); // 담을 때 남은 노드만 골랐다
                }
            }
            void insertFragment( Fragment&& fragment, EditorGraphEditCommand /*command*/, const float2& offset ) { _panel.editDuplicate( fragment, offset ); }
        };
        ClipboardPolicy policy{ *this };
        _nodeGraph.processEditCommands( GimmickGraphPanelInternal::kClipboardKind, policy );
    }

    void GimmickGraphPanel::editDuplicate( const vector<uint32>& listNode, const float2& offset )
    {
        if ( listNode.empty() )
            return;
        const vector<uint32> listNew = _model.duplicateNodes( listNode, offset );
        if ( listNew.empty() )
            return;
        _selectedNode = listNew.back();
        commitEdit( "Duplicate Gimmick Nodes" );
    }

    void GimmickGraphPanel::editAddNode( const hashed_string& kind, const float2* pPosition )
    {
        const expected<uint32> graphID = _model.addNode( kind );
        if ( graphID.has_value() == false )
            return;
        const optional<uint32> index = _model.findNodeIndex( *graphID );
        if ( index.has_value() && pPosition != nullptr )
        {
            GimmickGraphNode& node = _model.getMutableNodes()[*index];
            node._position         = *pPosition;
            node._bPlaced          = false;
        }
        _selectedNode = *graphID;
        commitEdit( "Add Gimmick Node" );
    }

    void GimmickGraphPanel::editRemove( const EditorGraphRemoval& removal )
    {
        bool bChanged{ false };
        for ( const uint32 wireID : removal._listLinkID )
        {
            bChanged = _model.removeWire( wireID ) || bChanged;
        }
        bChanged = EditorNodeGraph::removeComments( _model.getMutableComments(), removal._listCommentID ) || bChanged;
        for ( const uint32 nodeID : removal._listNodeID )
        {
            bChanged = _model.removeNode( nodeID ) || bChanged;
            if ( _selectedNode == nodeID )
                _selectedNode = 0;
        }
        if ( bChanged )
            commitEdit( removal._listNodeID.empty() && removal._listCommentID.empty() ? "Remove Gimmick Wire" : "Remove Gimmick Node" );
    }

    void GimmickGraphPanel::editRemoveOrphanWires()
    {
        if ( _model.removeOrphanWires() > 0 )
            commitEdit( "Remove Broken Gimmick Wires" );
    }

    void GimmickGraphPanel::editConnect( uint32 fromNode, string_view fromPort, uint32 toNode, string_view toPort )
    {
        const expected<uint32> wireID = _model.addWire( fromNode, fromPort, toNode, toPort );
        if ( wireID.has_value() == false )
        {
            _statusText = EditorDisplayNameUtil::makeStatusText( wireID.error() );
            return;
        }
        commitEdit( "Add Gimmick Wire" );
    }

    void GimmickGraphPanel::editRename( uint32 nodeID, const string& newID )
    {
        const expected<void> renamed = _model.renameNode( nodeID, hashed_string( newID ) );
        if ( renamed.has_value() == false )
        {
            _statusText = EditorDisplayNameUtil::makeStatusText( renamed.error() );
            return;
        }
        commitEdit( "Rename Gimmick Node" );
    }

    void GimmickGraphPanel::editSetParam( uint32 nodeID, string_view name, string_view value )
    {
        if ( _model.setNodeParam( nodeID, name, value ) == false )
            return;
        commitEdit( "Edit Gimmick Parameter" );
    }

    void GimmickGraphPanel::editSetTarget( uint32 nodeID, GameObjectHandle target )
    {
        if ( _model.setNodeTarget( nodeID, target ) == false )
            return;
        commitEdit( "Set Gimmick Target" );
    }

    void GimmickGraphPanel::editSetInvert( uint32 wireID, bool bInvert )
    {
        if ( _model.setWireInvert( wireID, bInvert ) == false )
            return;
        commitEdit( "Invert Gimmick Wire" );
    }

    SW_EDITOR_PANEL( GimmickGraphPanel, GimmickGraphPanel::kPanelID, EditorPanelCategory::Custom, 9300 );
} // namespace sw::editor
