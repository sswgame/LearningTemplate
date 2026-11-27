#include "pch.h"

#include "GameFramework/Plugin/Editor/GameplayTools/LogicCircuit/LogicCircuitGraphPanel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorNodeGraphID.h"
#include "Editor/Common/Widgets/EditorNodeGraphRules.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/SelfTest/EditorSelfTestInput.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"
#include "Engine/Reflection/EnumNameCache.h"

#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

#include <imgui.h>
#include <imgui-node-editor/imgui_node_editor.h>

namespace ed = ax::NodeEditor;

namespace sw::editor
{
    namespace
    {
        struct LogicCircuitGraphPanelInternal
        {
            /// @brief 그래프 복사 버퍼의 종류 열쇠 — 다른 그래프에는 붙지 않는다.
            static constexpr string_view kClipboardKind      = "LogicCircuitGraph";
            static constexpr const utf8* kCanvasID           = "LogicCircuitGraphCanvas";
            static constexpr const utf8* kCanvasSettingsFile = "LogicCircuitGraphCanvas.json";
            static constexpr float32     kSidePanelWidth     = 340.0f; ///< 96 DPI 기준입니다

            // 핀 번호 = 노드 그래프 번호 × 64 + (출력이면 32) + 포트 번호. 포트는 종류마다 최대 32 개다(`LogicCircuitGraphEditModel::kMaxPortCount`).
            static constexpr int32 kPinsPerNode   = 2 * LogicCircuitGraphEditModel::kMaxPortCount;
            static constexpr int32 kOutputPinBase = LogicCircuitGraphEditModel::kMaxPortCount;

            static int32 makeInputPin( int32 nodeID, int32 port ) { return nodeID * kPinsPerNode + port; }
            static int32 makeOutputPin( int32 nodeID, int32 port ) { return nodeID * kPinsPerNode + kOutputPinBase + port; }
            static int32 decodeNode( int32 pinID ) { return pinID / kPinsPerNode; }
            static bool  isOutputPin( int32 pinID ) { return pinID % kPinsPerNode >= kOutputPinBase; }
            static int32 decodePort( int32 pinID ) { return pinID % kOutputPinBase; }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    LogicCircuitGraphPanel::LogicCircuitGraphPanel()
        : EditorPanel( false )
        , _model{ game::getSubsystem<LogicCircuitNodeRegistrySubsystem>().getRegistry() }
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
        _nodeGraph.setCommentsEnabled( true ); // 주석 상자는 컴포넌트에 실린다(`LogicCircuitComponent` 의 주석 목록)
    }

    void LogicCircuitGraphPanel::shutdown()
    {
        _nodeGraph.shutdown();
    }

    void LogicCircuitGraphPanel::onReloaded( bool bLoadFailed )
    {
        if ( bLoadFailed )
            _statusText = "Could not read the circuit properties";
        // 자리는 컴포넌트에 실려 왔다 — 다음 그리기에서 캔버스에 넣는다(주석 상자도).
        for ( LogicCircuitGraphNode& node : _model.getMutableNodes() )
        {
            node._bPlaced = false;
        }
        _bSeedComments = SW_TRUE;
        _signature     = _model.computeSignature();
        if ( _model.findNodeIndex( _selectedNode ).has_value() == false )
            _selectedNode = 0;
        _formFrom = PortChoice{};
        _formTo   = PortChoice{};
        refreshIssues();
    }

    void LogicCircuitGraphPanel::refreshIssues()
    {
        _model.collectIssues( _listIssue );
    }

    void LogicCircuitGraphPanel::drawComments()
    {
        // 컴포넌트는 커밋 전까지 그대로라 "고치기 전" 스냅숏은 커밋할 때 찍어도 된다.
        vector<GraphCommentBox>& listComment = _model.getMutableComments();
        const bool               bRenamed    = _nodeGraph.drawComments( listComment, _bSeedComments || _nodeGraph.needsContentFit() );
        _bSeedComments                       = SW_FALSE;
        if ( bRenamed )
            commitEdit( "Rename Logic Circuit Comment" );
        if ( _nodeGraph.addRequestedComment( listComment ) )
            commitEdit( "Add Logic Circuit Comment" );
    }

    void LogicCircuitGraphPanel::commitLayoutWhenReleased()
    {
        // 캔버스 좌표의 반올림을 옮김으로 읽지 않는다(문서 그래프 패널과 같은 문턱).
        for ( LogicCircuitGraphNode& node : _model.getMutableNodes() )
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
        commitEdit( "Move Logic Circuit Nodes" );
    }

    void LogicCircuitGraphPanel::drawContent()
    {
        bool                   bLoadFailed = false;
        const LogicCircuitSync sync        = _session.sync( _model, _signature, bLoadFailed );
        if ( sync == LogicCircuitSync::NoCircuit )
        {
            _model.clear();
            _listIssue.clear();
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "SelectAnObjectThatHasALogicCircuit" ) );
            return;
        }
        if ( sync != LogicCircuitSync::Unchanged )
            onReloaded( bLoadFailed );
        if ( sync == LogicCircuitSync::OwnerChanged )
            _nodeGraph.requestContentFit();

        drawToolbar();
        ImGui::Separator();
        drawCanvasArea();
        ImGui::SameLine();
        drawSidePanel();
    }

    void LogicCircuitGraphPanel::drawToolbar()
    {
        if ( ImGui::Button( SW_LOCKEY( "EdPlugin", "AddNode" ) ) )
            EditorInputGUI::openPopup( "##logicCircuitAddNode" );
        EditorSelfTestMarks::record( "logicCircuit.addnode" );
        if ( ImGui::BeginPopup( "##logicCircuitAddNode" ) )
        {
            const LogicCircuitNodeCategory arrCategory[] = { LogicCircuitNodeCategory::Sensor, LogicCircuitNodeCategory::Operator, LogicCircuitNodeCategory::Actuator };
            for ( const LogicCircuitNodeCategory category : arrCategory )
            {
                ImGui::TextDisabled( "%s", getEnumName( category ) );
                for ( const LogicCircuitNodeKind& kind : game::getSubsystem<LogicCircuitNodeRegistrySubsystem>().getRegistry().getKinds() )
                {
                    if ( kind._category != category )
                        continue;
                    if ( ImGui::Selectable( kind._name.c_str() ) )
                    {
                        const float2 position = _model.computeNewNodePosition();
                        editAddNode( kind._name, &position );
                    }
                    if ( EditorSelfTestMarks::isEnabled() )
                        EditorSelfTestMarks::recordFormat( "logicCircuit.kind.%#", kind._name.c_str() );
                }
            }
            ImGui::EndPopup();
        }

        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdPlugin", "AutoLayout" ) ) );
        if ( ImGui::Button( SW_LOCKEY( "EdPlugin", "AutoLayout" ) ) )
            _model.autoLayout();
        EditorSelfTestMarks::record( "logicCircuit.layout" );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "NodesWiresProblems", TextArgumentList().addText( "name", _session.getOwnerName().c_str() ).addInteger( "nodesCount", static_cast<int64>( _model.getNodes().size() ) ).addInteger( "wiresCount", static_cast<int64>( _model.getWires().size() + _model.getOrphanWires().size() ) ).addInteger( "issueCount", static_cast<int64>( _listIssue.size() ) ) ).c_str() );
        if ( _statusText.empty() == false )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "| %s", _statusText.c_str() );
        }
    }

    void LogicCircuitGraphPanel::drawCanvasArea()
    {
        const float32     sideWidth = LogicCircuitGraphPanelInternal::kSidePanelWidth * EditorThemeUtil::getDPIScale();
        EditorSectionDesc canvasDesc{};
        canvasDesc._pID       = "LogicCircuitCanvasRegion";
        canvasDesc._kind      = EditorSectionKind::Child;
        canvasDesc._childSize = float2{ ImGui::GetContentRegionAvail().x - sideWidth - ImGui::GetStyle().ItemSpacing.x, 0.0f };
        canvasDesc._flags     = EditorSectionFlags::NoScrollbar | EditorSectionFlags::NoScrollWithMouse;
        EditorChrome::beginSection( canvasDesc );

        // 확장 모듈은 imgui-node-editor 를 자기 사본으로 링크하므로, 캔버스를 연 뒤 이 사본에도 지금 편집기를 건다(`EditorGraphDocumentPanel::beginGraphCanvas` 와 같다).
        if ( _nodeGraph.beginCanvas( LogicCircuitGraphPanelInternal::kCanvasID, LogicCircuitGraphPanelInternal::kCanvasSettingsFile, "logicCircuitGraph" ) == false )
        {
            if ( _nodeGraph.hasContext() == false )
                ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "TheNodeEditorCouldNotBeCreated" ) );
            EditorChrome::endSection();
            return;
        }
        ed::SetCurrentEditor( _nodeGraph.getContext() );

        drawComments();
        for ( LogicCircuitGraphNode& node : _model.getMutableNodes() )
        {
            drawNode( node );
            if ( node._bPlaced == false )
            {
                ed::SetNodePosition( EditorNodeGraphID::toNodeID( node._graphID ), ImVec2{ node._position._x, node._position._y } );
                node._bPlaced = true;
            }
        }
        for ( const LogicCircuitGraphWire& wire : _model.getWires() )
        {
            // 모델이 노드를 지울 때 배선도 지우므로 두 끝은 늘 있다.
            const LogicCircuitNodeKind* pFromKind = _model.findKind( _model.getNodes()[_model.findNodeIndex( wire._fromNode ).value()] );
            const LogicCircuitNodeKind* pToKind   = _model.findKind( _model.getNodes()[_model.findNodeIndex( wire._toNode ).value()] );
            if ( pFromKind == nullptr || pToKind == nullptr )
                continue;
            const optional<uint32> outPort = pFromKind->findOutput( hashed_string( wire._fromPort ) );
            const optional<uint32> inPort  = pToKind->findInput( hashed_string( wire._toPort ) );
            if ( outPort.has_value() == false || inPort.has_value() == false )
                continue;
            const ImVec4 color = wire._bInvert ? EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ) : ImVec4{ 1.0f, 1.0f, 1.0f, 1.0f };
            ed::Link( EditorNodeGraphID::toLinkID( wire._graphID ), EditorNodeGraphID::toPinID( LogicCircuitGraphPanelInternal::makeOutputPin( wire._fromNode, static_cast<int32>( *outPort ) ) ),
                      EditorNodeGraphID::toPinID( LogicCircuitGraphPanelInternal::makeInputPin( wire._toNode, static_cast<int32>( *inPort ) ) ), color, wire._bInvert ? 3.0f : 1.0f );
        }

        vector<EditorGraphNodeIssue> listNodeIssue;
        for ( const LogicCircuitGraphIssue& issue : _listIssue )
        {
            if ( issue._nodeGraphID == LogicCircuitGraphEditModel::kNoGraphID )
                continue;
            EditorGraphNodeIssue nodeIssue;
            nodeIssue._nodeID  = issue._nodeGraphID;
            nodeIssue._message = issue._message;
            listNodeIssue.push_back( std::move( nodeIssue ) );
        }
        _nodeGraph.setNodeIssues( std::move( listNodeIssue ) );
        _nodeGraph.drawNodeIssues();

        handleCanvasInteractions();

        (void)_nodeGraph.findSelectedNode( _selectedNode ); // 아무것도 안 고르면 앞의 선택을 둔다

        commitLayoutWhenReleased();
        _nodeGraph.finishCanvas( static_cast<uint32>( _model.getNodes().size() ) );
        ed::SetCurrentEditor( nullptr );
        EditorChrome::endSection();
    }

    void LogicCircuitGraphPanel::drawNode( const LogicCircuitGraphNode& node )
    {
        const LogicCircuitNodeKind* pKind = _model.findKind( node );
        _nodeGraph.beginNode( node._graphID );
        ImGui::TextColored( pKind != nullptr ? EditorColorUtil::toImVec4( EditorThemeUtil::findEnumColor( pKind->_category ) ) : EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", node._id.c_str() );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", node._kind.c_str() );
        if ( pKind == nullptr )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "Unknown node kind" );
        }
        else
        {
            ImGui::BeginGroup();
            for ( size_t portIndex = 0; portIndex < pKind->_listInput.size(); ++portIndex )
            {
                const int32 pinID = LogicCircuitGraphPanelInternal::makeInputPin( node._graphID, static_cast<int32>( portIndex ) );
                _nodeGraph.beginPin( pinID, true );
                _nodeGraph.drawPinIcon( 0, isPinLinked( pinID ) );
                ImGui::SameLine();
                ImGui::TextUnformatted( pKind->_listInput[portIndex].c_str() );
                _nodeGraph.endPin();
            }
            ImGui::EndGroup();
            ImGui::SameLine();
            ImGui::BeginGroup();
            for ( size_t portIndex = 0; portIndex < pKind->_listOutput.size(); ++portIndex )
            {
                const int32 pinID = LogicCircuitGraphPanelInternal::makeOutputPin( node._graphID, static_cast<int32>( portIndex ) );
                _nodeGraph.beginPin( pinID, false );
                ImGui::TextUnformatted( pKind->_listOutput[portIndex].c_str() );
                ImGui::SameLine();
                _nodeGraph.drawPinIcon( 0, isPinLinked( pinID ) );
                _nodeGraph.endPin();
            }
            ImGui::EndGroup();
        }
        _nodeGraph.endNode();
    }

    bool LogicCircuitGraphPanel::findGraphPin( int32 pinID, EditorGraphPinInfo& outInfo ) const
    {
        const optional<uint32> nodeIndex = _model.findNodeIndex( LogicCircuitGraphPanelInternal::decodeNode( pinID ) );
        if ( nodeIndex.has_value() == false )
            return false;
        const LogicCircuitNodeKind* pKind = _model.findKind( _model.getNodes()[*nodeIndex] );
        if ( pKind == nullptr )
            return false;
        const bool   bOutput = LogicCircuitGraphPanelInternal::isOutputPin( pinID );
        const size_t port    = static_cast<size_t>( LogicCircuitGraphPanelInternal::decodePort( pinID ) );
        if ( port >= ( bOutput ? pKind->_listOutput.size() : pKind->_listInput.size() ) )
            return false;
        outInfo._type   = 0;
        outInfo._bInput = bOutput == false;
        return true;
    }

    bool LogicCircuitGraphPanel::isPinLinked( int32 pinID ) const
    {
        const int32 nodeID = LogicCircuitGraphPanelInternal::decodeNode( pinID );
        const int32 port   = LogicCircuitGraphPanelInternal::decodePort( pinID );
        for ( const LogicCircuitGraphWire& wire : _model.getWires() )
        {
            const bool  bOutput  = LogicCircuitGraphPanelInternal::isOutputPin( pinID );
            const int32 wireNode = bOutput ? wire._fromNode : wire._toNode;
            if ( wireNode != nodeID )
                continue;
            const optional<uint32>      nodeIndex = _model.findNodeIndex( nodeID );
            const LogicCircuitNodeKind* pKind     = nodeIndex.has_value() ? _model.findKind( _model.getNodes()[*nodeIndex] ) : nullptr;
            if ( pKind == nullptr )
                continue;
            const optional<uint32> wirePort = bOutput ? pKind->findOutput( hashed_string( wire._fromPort ) ) : pKind->findInput( hashed_string( wire._toPort ) );
            if ( wirePort.has_value() && static_cast<int32>( *wirePort ) == port )
                return true;
        }
        return false;
    }

    void LogicCircuitGraphPanel::handleCanvasInteractions()
    {
        // 새 링크: 방향과 타입 판정, 거절 표시는 프레임워크(`EditorNodeGraph::queryNewLink`)가 한다
        int32 fromPin{ 0 };
        int32 toPin{ 0 };
        if ( _nodeGraph.queryNewLink( SW_DELEGATE_METHOD( Delegate<bool( int32, EditorGraphPinInfo& )>, &LogicCircuitGraphPanel::findGraphPin, this ), fromPin, toPin ) )
        {
            const int32                 fromNode  = LogicCircuitGraphPanelInternal::decodeNode( fromPin );
            const int32                 toNode    = LogicCircuitGraphPanelInternal::decodeNode( toPin );
            const optional<uint32>      fromIndex = _model.findNodeIndex( fromNode );
            const optional<uint32>      toIndex   = _model.findNodeIndex( toNode );
            const LogicCircuitNodeKind* pFromKind = fromIndex.has_value() ? _model.findKind( _model.getNodes()[*fromIndex] ) : nullptr;
            const LogicCircuitNodeKind* pToKind   = toIndex.has_value() ? _model.findKind( _model.getNodes()[*toIndex] ) : nullptr;
            if ( pFromKind != nullptr && pToKind != nullptr )
            {
                const size_t fromPort = static_cast<size_t>( LogicCircuitGraphPanelInternal::decodePort( fromPin ) );
                const size_t toPort   = static_cast<size_t>( LogicCircuitGraphPanelInternal::decodePort( toPin ) );
                if ( fromPort < pFromKind->_listOutput.size() && toPort < pToKind->_listInput.size() )
                    editConnect( fromNode, pFromKind->_listOutput[fromPort].c_str(), toNode, pToKind->_listInput[toPort].c_str() );
            }
        }

        // 빈 곳을 오른쪽 클릭하면 노드 검색 팝업이 열린다. 고른 노드는 오른쪽 클릭한 위치에 놓는다
        vector<EditorGraphNodeKind>         listKind;
        const vector<LogicCircuitNodeKind>& listRegistryKind = game::getSubsystem<LogicCircuitNodeRegistrySubsystem>().getRegistry().getKinds();
        for ( size_t kindIndex = 0; kindIndex < listRegistryKind.size(); ++kindIndex )
        {
            listKind.push_back( EditorGraphNodeKind{ listRegistryKind[kindIndex]._name.c_str(), getEnumName( listRegistryKind[kindIndex]._category ),
                                                     static_cast<uint32>( kindIndex ) } );
        }
        uint32 kindID{ 0 };
        float2 canvasPosition{};
        if ( _nodeGraph.drawAddNodePopup( listKind, kindID, canvasPosition ) && kindID < listRegistryKind.size() )
            editAddNode( listRegistryKind[kindID]._name, &canvasPosition );

        handleEditCommands();

        // 삭제: 노드를 지우면 그 노드에 닿은 배선도 모델이 같이 지운다
        EditorGraphRemoval removal;
        _nodeGraph.collectRemovals( removal );
        if ( removal.isEmpty() == false )
            editRemove( removal );
    }

    bool LogicCircuitGraphPanel::drawCommittedText( const utf8* pID, const string& current, string& outText, const utf8* /*pHint*/ )
    {
        ImGui::PushID( pID );
        const ImGuiID fieldID  = ImGui::GetID( "##field" );
        const bool    bEditing = _editID == fieldID;
        string        display  = bEditing ? _editText : current;
        const bool    bChanged = EditorWidgets::drawTextField( "##field", display, -1.0f );
        if ( bChanged )
        {
            _editID   = fieldID;
            _editText = display;
        }
        bool bCommitted = false;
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
        ImGui::PopID();
        return bCommitted;
    }

    void LogicCircuitGraphPanel::drawSidePanel()
    {
        EditorSectionDesc sideDesc{};
        sideDesc._pID   = "LogicCircuitSidePanel";
        sideDesc._kind  = EditorSectionKind::Child;
        sideDesc._flags = EditorSectionFlags::Border;
        EditorChrome::beginSection( sideDesc );
        drawNodeInspector();
        ImGui::Separator();
        drawWireSection();
        ImGui::Separator();
        drawIssueSection();
        EditorChrome::endSection();
    }

    void LogicCircuitGraphPanel::drawNodeInspector()
    {
        const optional<uint32> nodeIndex = _model.findNodeIndex( _selectedNode );
        if ( nodeIndex.has_value() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "ClickANodeToEditIt" ) );
            return;
        }
        const LogicCircuitGraphNode node  = _model.getNodes()[*nodeIndex]; // 편집이 목록을 바꾸므로 사본으로 그린다
        const LogicCircuitNodeKind* pKind = _model.findKind( node );
        EditorWidgets::drawSectionHeader( node._id.c_str(), node._kind.c_str() );

        ImGui::TextUnformatted( "Id" );
        string newID;
        if ( drawCommittedText( "logicCircuit.node.id", string( node._id.c_str() ), newID ) )
        {
            editRename( node._graphID, newID );
            return;
        }
        EditorSelfTestMarks::record( "logicCircuit.node.id" );

        if ( pKind != nullptr )
        {
            for ( const LogicCircuitParamInfo& paramInfo : pKind->_listParam )
            {
                ImGui::TextUnformatted( paramInfo._name.c_str() );
                if ( ImGui::IsItemHovered() )
                    ImGui::SetTooltip( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "ParamDefault", TextArgumentList().addText( "hasDefault", paramInfo._defaultText.empty() ? "no" : "yes" ).addText( "value", paramInfo._defaultText ) ).c_str() );
                string                                  newValue;
                const string                            current = LogicCircuitGraphEditModel::readParam( node._params, paramInfo._name.c_str() );
                fixed_string<constant::buffer::kMax128> paramID;
                formatstring( paramID.data(), paramID.capacity(), "logicCircuit.param.%#", paramInfo._name.c_str() );
                if ( drawCommittedText( paramID.c_str(), current, newValue ) )
                {
                    editSetParam( node._graphID, paramInfo._name.c_str(), newValue );
                    return;
                }
                if ( EditorSelfTestMarks::isEnabled() )
                    EditorSelfTestMarks::recordFormat( "logicCircuit.param.%#", paramInfo._name.c_str() );
            }
        }

        ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "TargetObject" ) );
        string targetName;
        if ( node._target.isValid() == false )
            ImGui::TextDisabled( "(the object that owns this circuit)" );
        else if ( _session.findObjectName( node._target, targetName ) )
            ImGui::Text( "%s", targetName.c_str() );
        else
        {
            StringBuilder<constant::buffer::kMax64> missing;
            missing.appendFormat( "(missing object #%#)", node._target.objectID() );
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", missing.c_str() );
        }
        if ( ImGui::Button( SW_LOCKEY( "EdPlugin", "UseSelectedObject" ) ) )
        {
            const GameObjectHandle selected = _session.findFirstSelectedObject(); // 회로와 같은 선택 — 대상은 회로와 같은 씬에 있어야 한다
            if ( selected.isValid() )
            {
                editSetTarget( node._graphID, selected );
                return;
            }
            _statusText = "Select an object in the Hierarchy first";
        }
        EditorSelfTestMarks::record( "logicCircuit.target.use" );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdPlugin", "ClearTarget" ) ) );
        if ( ImGui::Button( SW_LOCKEY( "EdPlugin", "ClearTarget" ) ) && node._target.isValid() )
        {
            editSetTarget( node._graphID, GameObjectHandle{} );
            return;
        }
        if ( ImGui::Button( SW_LOCKEY( "EdPlugin", "DeleteNode" ) ) )
        {
            EditorGraphRemoval removal;
            removal._listNodeID.push_back( node._graphID );
            editRemove( removal );
            return;
        }
        EditorSelfTestMarks::record( "logicCircuit.node.delete" );
    }

    void LogicCircuitGraphPanel::drawWireSection()
    {
        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdPluginWidget", "Wires" ) );

        // 캔버스에서 핀을 끌어 이어도 되고, 아래 폼으로 이을 수도 있다
        if ( EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "From" ), "From##logicCircuitWireFrom" ), _formFrom._label.empty() ? "(output)" : _formFrom._label.c_str() ) )
        {
            for ( const LogicCircuitGraphNode& node : _model.getNodes() )
            {
                const LogicCircuitNodeKind* pKind = _model.findKind( node );
                if ( pKind == nullptr )
                    continue;
                for ( const hashed_string& port : pKind->_listOutput )
                {
                    StringBuilder<constant::buffer::kMax128> labelBuilder;
                    labelBuilder.appendFormat( "%#.%#", node._id.c_str(), port.c_str() );
                    const string label( labelBuilder.view() );
                    if ( ImGui::Selectable( label.c_str(), label == _formFrom._label ) )
                        _formFrom = PortChoice{ label, port.c_str(), node._graphID };
                    if ( EditorSelfTestMarks::isEnabled() )
                        EditorSelfTestMarks::recordFormat( "logicCircuit.wire.from.%#", label );
                }
            }
            ImGui::EndCombo();
        }
        EditorSelfTestMarks::record( "logicCircuit.wire.from" );
        if ( EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "To" ), "To##logicCircuitWireTo" ), _formTo._label.empty() ? "(input)" : _formTo._label.c_str() ) )
        {
            for ( const LogicCircuitGraphNode& node : _model.getNodes() )
            {
                const LogicCircuitNodeKind* pKind = _model.findKind( node );
                if ( pKind == nullptr )
                    continue;
                for ( const hashed_string& port : pKind->_listInput )
                {
                    StringBuilder<constant::buffer::kMax128> labelBuilder;
                    labelBuilder.appendFormat( "%#.%#", node._id.c_str(), port.c_str() );
                    const string label( labelBuilder.view() );
                    if ( ImGui::Selectable( label.c_str(), label == _formTo._label ) )
                        _formTo = PortChoice{ label, port.c_str(), node._graphID };
                    if ( EditorSelfTestMarks::isEnabled() )
                        EditorSelfTestMarks::recordFormat( "logicCircuit.wire.to.%#", label );
                }
            }
            ImGui::EndCombo();
        }
        EditorSelfTestMarks::record( "logicCircuit.wire.to" );
        ImGui::BeginDisabled( _formFrom._label.empty() || _formTo._label.empty() );
        if ( ImGui::Button( SW_LOCKEY( "EdPlugin", "Connect" ) ) )
        {
            editConnect( _formFrom._nodeGraphID, _formFrom._port, _formTo._nodeGraphID, _formTo._port );
            ImGui::EndDisabled();
            return;
        }
        EditorSelfTestMarks::record( "logicCircuit.wire.connect" );
        ImGui::EndDisabled();

        int32 removeWireID = 0;
        for ( const LogicCircuitGraphWire& wire : _model.getWires() )
        {
            // 모델이 노드를 지울 때 배선도 지우므로 두 끝은 늘 있다.
            const uint32 fromIndex = _model.findNodeIndex( wire._fromNode ).value();
            const uint32 toIndex   = _model.findNodeIndex( wire._toNode ).value();
            ImGui::PushID( wire._graphID );
            ImGui::Text( "%s.%s -> %s.%s", _model.getNodes()[fromIndex]._id.c_str(), wire._fromPort.c_str(), _model.getNodes()[toIndex]._id.c_str(), wire._toPort.c_str() );
            bool bInvert = wire._bInvert;
            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdPlugin", "Invert" ) ) );
            if ( ImGui::Checkbox( SW_LOCKEY( "EdPlugin", "Invert" ), &bInvert ) )
            {
                ImGui::PopID();
                editSetInvert( wire._graphID, bInvert );
                return;
            }
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdPlugin", "Remove" ) ) );
            if ( ImGui::SmallButton( SW_LOCKEY( "EdPlugin", "Remove" ) ) )
                removeWireID = wire._graphID;
            ImGui::PopID();
        }
        if ( removeWireID != 0 )
        {
            EditorGraphRemoval removal;
            removal._listLinkID.push_back( removeWireID );
            editRemove( removal );
        }
    }

    void LogicCircuitGraphPanel::drawIssueSection()
    {
        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdPluginWidget", "Problems" ) );
        if ( _listIssue.empty() )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Success" ) ), "The circuit is valid" );
            return;
        }
        for ( const LogicCircuitGraphIssue& issue : _listIssue )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", issue._message.c_str() );
        }
        // 가리키는 노드가 없는 배선은 저장 내용에 남아 있다 - 지우면 저장 내용이 바뀌므로 편집(Undo 가능)으로 다룬다
        if ( _model.getOrphanWires().empty() == false && ImGui::SmallButton( SW_LOCKEY( "EdPlugin", "RemoveBrokenWires" ) ) )
            editRemoveOrphanWires();
        EditorSelfTestMarks::record( "logicCircuit.wire.removeBroken" );
    }

    void LogicCircuitGraphPanel::commitEdit( const utf8* pLabel )
    {
        if ( _session.commit( _model, pLabel ) == false )
        {
            _statusText = "Could not write the circuit properties";
            return;
        }
        _signature  = _model.computeSignature();
        _statusText = pLabel;
        refreshIssues();
        SW_LOG_INFO_ID( "LogicCircuitGraph.Edited", "Logic circuit graph %#", pLabel );
    }

    void LogicCircuitGraphPanel::handleEditCommands()
    {
        vector<int32>                listNode;
        float2                       pastePosition{};
        const EditorGraphEditCommand command = _nodeGraph.queryEditCommand( listNode, pastePosition );
        if ( command == EditorGraphEditCommand::None )
            return;
        if ( command == EditorGraphEditCommand::Duplicate )
        {
            editDuplicate( listNode, float2{ EditorNodeGraph::kDuplicateOffset, EditorNodeGraph::kDuplicateOffset } );
            return;
        }
        if ( command == EditorGraphEditCommand::Paste )
        {
            string text;
            if ( EditorNodeGraph::readClipboard( LogicCircuitGraphPanelInternal::kClipboardKind, text ) == false )
                return;
            // 복사한 노드 번호를 읽어 지금 회로에 남은 것만 붙인다 — 조각의 왼쪽 위가 마우스 자리에 온다.
            vector<int32> listID;
            vector<int32> listCopied;
            bool          bCorner = false;
            float2        corner{};
            if ( StringUtil::parseIntList( text, ",", listID ) == false )
                return; // 이 패널이 쓴 번호 목록이다 — 읽지 못하면 붙일 것이 없다
            for ( const int32 graphID : listID )
            {
                const optional<uint32> index = _model.findNodeIndex( graphID );
                if ( index.has_value() == false )
                    continue; // 복사한 뒤 지운 노드
                const float2& position = _model.getNodes()[*index]._position;
                corner                 = bCorner ? float2{ MathUtil::min( corner._x, position._x ), MathUtil::min( corner._y, position._y ) } : position;
                bCorner                = true;
                listCopied.push_back( graphID );
            }
            if ( listCopied.empty() == false )
                editDuplicate( listCopied, pastePosition - corner );
            return;
        }
        StringBuilder<constant::buffer::kMax256> text;
        for ( const int32 graphID : listNode )
        {
            text.appendFormat( text.size() == 0 ? "%#" : ",%#", graphID );
        }
        EditorNodeGraph::storeClipboard( LogicCircuitGraphPanelInternal::kClipboardKind, string( text.view() ) );
        if ( command != EditorGraphEditCommand::Cut )
            return;
        EditorGraphRemoval removal;
        for ( const int32 graphID : listNode )
        {
            if ( EditorNodeGraph::isCommentNode( graphID ) )
                removal._listCommentID.push_back( graphID - EditorNodeGraph::kCommentNodeIDBase );
            else
                removal._listNodeID.push_back( graphID );
        }
        editRemove( removal );
    }

    void LogicCircuitGraphPanel::editDuplicate( const vector<int32>& listNode, const float2& offset )
    {
        if ( listNode.empty() )
            return;
        const vector<int32> listNew = _model.duplicateNodes( listNode, offset );
        if ( listNew.empty() )
            return;
        _selectedNode = listNew.back();
        commitEdit( "Duplicate Logic Circuit Nodes" );
    }

    void LogicCircuitGraphPanel::editAddNode( const hashed_string& kind, const float2* pPosition )
    {
        const expected<int32> graphID = _model.addNode( kind );
        if ( graphID.has_value() == false )
            return;
        const optional<uint32> index = _model.findNodeIndex( *graphID );
        if ( index.has_value() && pPosition != nullptr )
        {
            LogicCircuitGraphNode& node = _model.getMutableNodes()[*index];
            node._position              = *pPosition;
            node._bPlaced               = false;
        }
        _selectedNode = *graphID;
        commitEdit( "Add Logic Circuit Node" );
    }

    void LogicCircuitGraphPanel::editRemove( const EditorGraphRemoval& removal )
    {
        bool bChanged{ false };
        for ( const int32 wireID : removal._listLinkID )
        {
            bChanged = _model.removeWire( wireID ) || bChanged;
        }
        bChanged = EditorNodeGraph::removeComments( _model.getMutableComments(), removal._listCommentID ) || bChanged;
        for ( const int32 nodeID : removal._listNodeID )
        {
            bChanged = _model.removeNode( nodeID ) || bChanged;
            if ( _selectedNode == nodeID )
                _selectedNode = 0;
        }
        if ( bChanged )
            commitEdit( removal._listNodeID.empty() && removal._listCommentID.empty() ? "Remove Logic Circuit Wire" : "Remove Logic Circuit Node" );
    }

    void LogicCircuitGraphPanel::editRemoveOrphanWires()
    {
        if ( _model.removeOrphanWires() > 0 )
            commitEdit( "Remove Broken Logic Circuit Wires" );
    }

    void LogicCircuitGraphPanel::editConnect( int32 fromNode, string_view fromPort, int32 toNode, string_view toPort )
    {
        if ( const expected<int32> wireID = _model.addWire( fromNode, fromPort, toNode, toPort ); wireID.has_value() == false )
        {
            _statusText = EditorWidgets::makeStatusText( wireID.error() );
            return;
        }
        commitEdit( "Add Logic Circuit Wire" );
    }

    void LogicCircuitGraphPanel::editRename( int32 nodeID, const string& newID )
    {
        if ( const expected<void> renamed = _model.renameNode( nodeID, hashed_string( newID ) ); renamed.has_value() == false )
        {
            _statusText = EditorWidgets::makeStatusText( renamed.error() );
            return;
        }
        commitEdit( "Rename Logic Circuit Node" );
    }

    void LogicCircuitGraphPanel::editSetParam( int32 nodeID, string_view name, string_view value )
    {
        if ( _model.setNodeParam( nodeID, name, value ) == false )
            return;
        commitEdit( "Edit Logic Circuit Parameter" );
    }

    void LogicCircuitGraphPanel::editSetTarget( int32 nodeID, GameObjectHandle target )
    {
        if ( _model.setNodeTarget( nodeID, target ) == false )
            return;
        commitEdit( "Set Logic Circuit Target" );
    }

    void LogicCircuitGraphPanel::editSetInvert( int32 wireID, bool bInvert )
    {
        if ( _model.setWireInvert( wireID, bInvert ) == false )
            return;
        commitEdit( "Invert Logic Circuit Wire" );
    }

    SW_EDITOR_PANEL( LogicCircuitGraphPanel, LogicCircuitGraphPanel::kPanelID, EditorPanelCategory::Custom, 9300 );
} // namespace sw::editor
