#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/GimmickGraphPanel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorNodeGraphID.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorNodeGraphRules.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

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
            static constexpr float32 kInvertedWireThickness = 3.0f;

            static constexpr EditorTextExtent kInitialSize = EditorTextExtent::ofText( 147.0f, 37.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            /// @brief 그래프 복사 버퍼의 종류 열쇠 — 다른 그래프에는 붙지 않는다.
            static constexpr string_view kClipboardType      = "GimmickGraph";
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

    GimmickGraphPanel::GimmickGraphPanel()
        : EditorPanel( EditorPanelOpenState::Closed, GimmickGraphPanelInternal::kInitialSize )
        , _model{ GameInstanceSubsystem::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry() }
        , _nodeGraph{ &ed::SetCurrentEditor }
        , _listIssue{}
        , _listDrawnWire{}
        , _uniqueLinkedPin{}
        , _session{}
        , _formFrom{}
        , _formTo{}
        , _textDraft{}
        , _statusText{}
        , _signature{ 0 }
        , _selectedNode{ 0 }
        , _bSeedComments{ SW_FALSE }
        , _bLayoutPending{ SW_FALSE }
    {
        _nodeGraph.setCommentsEnabled( true ); // 주석 상자는 컴포넌트에 실린다(`GimmickComponent` 의 주석 목록)
    }

    void GimmickGraphPanel::shutdown()
    {
        _nodeGraph.shutdown();
    }

    void GimmickGraphPanel::onReloaded( GimmickSyncResult sync, const hashed_string& selectedID )
    {
        // 자리는 컴포넌트에 실려 왔다 — 다음 그리기에서 캔버스에 넣는다(주석 상자도).
        for ( GimmickGraphNode& node : _model.getMutableNodes() )
        {
            node._bPlaced = false;
        }
        _bSeedComments  = SW_TRUE;
        _bLayoutPending = SW_FALSE; // 다시 읽은 내용이 커밋한 내용이다
        _signature      = _model.computeSignature();
        // 그래프 번호는 읽을 때마다 새로 매긴다. 번호로 두면 다른 회로 · 되돌린 회로의 엉뚱한 노드를 고른 채 보인다.
        const bool             bKeepSelection = sync != GimmickSyncResult::OwnerChanged && selectedID.empty() == false;
        const optional<uint32> selectedIndex  = bKeepSelection ? _model.findNodeIndexByID( selectedID ) : nullopt;
        _selectedNode                         = selectedIndex.has_value() ? _model.getNodes()[*selectedIndex]._graphID : 0;
        _formFrom                             = PortChoice{};
        _formTo                               = PortChoice{};
        refreshIssues();
    }

    void GimmickGraphPanel::refreshIssues()
    {
        _model.collectNodeIssues( _listIssue );
        // 문제 목록은 여기서만 바뀐다(다시 읽기 · 커밋) — 캔버스는 넘겨 받은 목록을 쥐므로 프레임마다 걸러 복사하지 않는다.
        vector<EditorGraphNodeIssue> listNodeIssue;
        for ( const EditorGraphNodeIssue& issue : _listIssue )
        {
            if ( issue._nodeID != GimmickGraphEditModel::kNoGraphID ) // 회로 전체의 문제는 노드 위에 그리지 않는다
                listNodeIssue.push_back( issue );
        }
        _nodeGraph.setNodeIssues( std::move( listNodeIssue ) );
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
            float2 position{};
            if ( node._bPlaced == false || _nodeGraph.tryGetDrawnNodePosition( node._graphID, position ) == false )
                continue; // 이 프레임에 더한 노드 — 캔버스가 아직 모른다
            if ( EditorSessionPolicy::hasNodeMoved( node._position._x, node._position._y, position._x, position._y ) )
            {
                node._position  = position;
                _bLayoutPending = SW_TRUE;
            }
        }
        if ( _nodeGraph.needsContentFit() == false && _nodeGraph.syncCommentLayout( _model.getMutableComments() ) )
            _bLayoutPending = SW_TRUE;
        // 구조 편집은 그 자리에서 커밋한다 — 남은 것은 배치(끌기 · 늘이기 · 자동 배치)다. 끄는 동안에는 쌓기만 하고, 뗀 뒤 서명이 커밋한 것과 다를 때만 커밋한다(프레임마다 직렬화하지 않는다).
        if ( _bLayoutPending == SW_FALSE || ImGui::IsMouseDown( ImGuiMouseButton_Left ) )
            return;
        _bLayoutPending = SW_FALSE;
        if ( _model.computeSignature() == _signature )
            return;
        commitEdit( "Move Gimmick Nodes" );
    }

    void GimmickGraphPanel::drawContent()
    {
        const optional<uint32>  selectedIndex = _model.findNodeIndex( _selectedNode );
        const hashed_string     selectedID    = selectedIndex.has_value() ? _model.getNodes()[*selectedIndex]._id : hashed_string{};
        const GimmickSyncResult sync          = _session.sync( _model, _signature );
        if ( sync == GimmickSyncResult::NoCircuit )
        {
            _model.clear();
            _listIssue.clear();
            _nodeGraph.setNodeIssues( {} ); // 캔버스는 받은 목록을 그대로 쥔다 — 회로가 없어졌으면 문제 표시도 비운다
            drawEmptyState( SW_LOCKEY( "EdPlugin", "SelectAnObjectThatHasAGimmickComponent" ) );
            return;
        }
        if ( sync != GimmickSyncResult::Unchanged )
            onReloaded( sync, selectedID );
        if ( sync == GimmickSyncResult::OwnerChanged )
            _nodeGraph.requestContentFit();

        drawToolbar();
        ImGui::Separator();
        drawCanvasArea();
        ImGui::SameLine();
        drawSidePanel();
    }

    void GimmickGraphPanel::drawToolbar()
    {
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "AddNode" ) } ) )
            EditorInputGUI::openPopup( "##gimmickAddNode" );
        EditorAutomationTags::record( "gimmick.addnode" );
        if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##gimmickAddNode" ) )
        {
            const GimmickNodeCategory arrCategory[] = { GimmickNodeCategory::Trigger, GimmickNodeCategory::Operator, GimmickNodeCategory::Actuator };
            for ( const GimmickNodeCategory category : arrCategory )
            {
                ImGui::TextDisabled( "%s", EnumNameCache::getEnumName( category ) );
                for ( const GimmickNodeType* pType : GameInstanceSubsystem::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry().getTypes() )
                {
                    const GimmickNodeType& type = *pType;
                    if ( type._category != category )
                        continue;
                    if ( EditorWidgets::drawSelectable( { type._name.c_str() } ) )
                    {
                        const float2 position = _model.computeNewNodePosition();
                        editAddNode( type._name, &position );
                    }
                    EditorAutomationTags::recordFormat( "gimmick.type.%#", type._name.c_str() );
                }
            }
        }

        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "AutoLayout" ) } ) )
        {
            _model.autoLayout();
            _bLayoutPending = SW_TRUE; // 새 자리는 다음 그리기에서 캔버스로 들어가고 커밋은 그 뒤 `commitLayoutWhenReleased` 가 한다
        }
        EditorAutomationTags::record( "gimmick.layout" );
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
        const float32             sideWidth = EditorChrome::measureColumns( GimmickGraphPanelInternal::kSidePanelColumns );
        EditorChrome::SectionDesc canvasDesc{};
        canvasDesc._pID                = "GimmickCanvasRegion";
        canvasDesc._childSize          = EditorSize{ EditorWidth::measured( ImGui::GetContentRegionAvail().x - sideWidth - ImGui::GetStyle().ItemSpacing.x ), EditorHeight::inherit() };
        canvasDesc._flags              = EditorSectionFlags::NoScrollbar | EditorSectionFlags::NoScrollWithMouse;
        const ScopedEditorChild canvas = EditorChrome::beginSection( canvasDesc );

        if ( _nodeGraph.beginCanvas( GimmickGraphPanelInternal::kCanvasID, GimmickGraphPanelInternal::kCanvasSettingsFile, "gimmickGraph" ) == false )
        {
            if ( _nodeGraph.hasContext() == false )
                ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "TheNodeEditorCouldNotBeCreated" ) );
            return;
        }

        drawComments();
        resolveWires();
        for ( GimmickGraphNode& node : _model.getMutableNodes() )
        {
            drawNode( node );
            if ( node._bPlaced == false )
            {
                ed::SetNodePosition( EditorNodeGraphID::toNodeID( node._graphID ), ImVec2{ node._position._x, node._position._y } );
                node._bPlaced = true;
            }
        }
        for ( const DrawnWire& wire : _listDrawnWire )
        {
            const bool   bInvert = wire._bInvert == SW_TRUE;
            const ImVec4 color   = bInvert ? EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ) : ImVec4{ 1.0f, 1.0f, 1.0f, 1.0f };
            ed::Link( EditorNodeGraphID::toLinkID( wire._graphID ), EditorNodeGraphID::toPinID( wire._fromPin ), EditorNodeGraphID::toPinID( wire._toPin ), color, bInvert ? GimmickGraphPanelInternal::kInvertedWireThickness : 1.0f );
        }

        _nodeGraph.drawNodeIssues();

        handleCanvasInteractions();

        (void)_nodeGraph.tryGetSelectedNode( _selectedNode ); // 아무것도 안 고르면 앞의 선택을 둔다

        commitLayoutWhenReleased();
        _nodeGraph.finishCanvas( static_cast<uint32>( _model.getNodes().size() ) );
    }

    void GimmickGraphPanel::drawNode( const GimmickGraphNode& node )
    {
        const GimmickNodeType* pType = _model.findType( node );
        _nodeGraph.beginNode( node._graphID );
        ImGui::TextColored( pType != nullptr ? EditorColorUtil::toImVec4( EditorThemeUtil::findEnumColor( pType->_category ) ) : EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", node._id.c_str() );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", node._type.c_str() );
        if ( pType == nullptr )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", SW_LOCKEY( "EdPlugin", "UnknownNodeType" ) );
        }
        else
        {
            {
                const ScopedEditorChrome groupScope = EditorChrome::beginGroup();
                for ( size_t portIndex = 0; portIndex < pType->_listInput.size(); ++portIndex )
                {
                    const uint32 pinID = GimmickGraphPanelInternal::makeInputPin( node._graphID, static_cast<uint32>( portIndex ) );
                    _nodeGraph.beginPin( pinID, EditorPinType::Input );
                    _nodeGraph.drawPinIcon( 0, ContainerUtil::contains( _uniqueLinkedPin, pinID ) );
                    ImGui::SameLine();
                    ImGui::TextUnformatted( pType->_listInput[portIndex].c_str() );
                    _nodeGraph.endPin();
                }
            }
            ImGui::SameLine();
            {
                const ScopedEditorChrome groupScope = EditorChrome::beginGroup();
                for ( size_t portIndex = 0; portIndex < pType->_listOutput.size(); ++portIndex )
                {
                    const uint32 pinID = GimmickGraphPanelInternal::makeOutputPin( node._graphID, static_cast<uint32>( portIndex ) );
                    _nodeGraph.beginPin( pinID, EditorPinType::Output );
                    ImGui::TextUnformatted( pType->_listOutput[portIndex].c_str() );
                    ImGui::SameLine();
                    _nodeGraph.drawPinIcon( 0, ContainerUtil::contains( _uniqueLinkedPin, pinID ) );
                    _nodeGraph.endPin();
                }
            }
        }
        _nodeGraph.endNode();
    }

    const hashed_string* GimmickGraphPanel::findPinPort( uint32 pinID ) const
    {
        const GimmickNodeType* pType = _model.findTypeByGraphID( GimmickGraphPanelInternal::decodeNode( pinID ) );
        if ( pType == nullptr )
            return nullptr;
        const vector<hashed_string>& listPort = GimmickGraphPanelInternal::isOutputPin( pinID ) ? pType->_listOutput : pType->_listInput;
        const size_t                 port     = static_cast<size_t>( GimmickGraphPanelInternal::decodePort( pinID ) );
        return port < listPort.size() ? &listPort[port] : nullptr;
    }

    bool GimmickGraphPanel::tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const
    {
        if ( findPinPort( pinID ) == nullptr )
            return false;
        outInfo._type   = 0;
        outInfo._bInput = GimmickGraphPanelInternal::isOutputPin( pinID ) == false;
        return true;
    }

    void GimmickGraphPanel::collectAddTypes( vector<EditorGraphNodeType>& outListType )
    {
        const vector<GimmickNodeType*>& listRegistryType = GameInstanceSubsystem::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry().getTypes();
        outListType.clear();
        for ( size_t typeIndex = 0; typeIndex < listRegistryType.size(); ++typeIndex )
        {
            outListType.push_back( EditorGraphNodeType{ listRegistryType[typeIndex]->_name.c_str(), EnumNameCache::getEnumName( listRegistryType[typeIndex]->_category ), static_cast<uint32>( typeIndex ) } );
        }
    }

    void GimmickGraphPanel::resolveWires()
    {
        _listDrawnWire.clear();
        _uniqueLinkedPin.clear();
        for ( const GimmickGraphEditModel::Wire& wire : _model.getWires() )
        {
            const GimmickNodeType* pFromType = _model.findTypeByGraphID( wire._fromNode );
            const GimmickNodeType* pToType   = _model.findTypeByGraphID( wire._toNode );
            if ( pFromType == nullptr || pToType == nullptr )
                continue;
            const optional<uint32> outPort = pFromType->findOutput( hashed_string( wire._fromPort ) );
            const optional<uint32> inPort  = pToType->findInput( hashed_string( wire._toPort ) );
            if ( outPort.has_value() == false || inPort.has_value() == false )
                continue;
            DrawnWire drawn{};
            drawn._graphID = wire._graphID;
            drawn._fromPin = GimmickGraphPanelInternal::makeOutputPin( wire._fromNode, static_cast<uint32>( *outPort ) );
            drawn._toPin   = GimmickGraphPanelInternal::makeInputPin( wire._toNode, static_cast<uint32>( *inPort ) );
            drawn._bInvert = wire._bInvert ? SW_TRUE : SW_FALSE;
            _uniqueLinkedPin.insert( drawn._fromPin );
            _uniqueLinkedPin.insert( drawn._toPin );
            _listDrawnWire.push_back( drawn );
        }
    }

    void GimmickGraphPanel::handleCanvasInteractions()
    {
        // 새 링크: 방향과 타입 판정, 거절 표시는 프레임워크(`EditorNodeGraph::queryNewLink`)가 한다
        uint32 fromPin{ 0 };
        uint32 toPin{ 0 };
        if ( _nodeGraph.queryNewLink( SW_DELEGATE_METHOD( Delegate<bool( uint32, EditorGraphPinInfo& )>, &GimmickGraphPanel::tryGetGraphPin, this ), fromPin, toPin ) )
        {
            const hashed_string* pFromPort = findPinPort( fromPin );
            const hashed_string* pToPort   = findPinPort( toPin );
            if ( pFromPort != nullptr && pToPort != nullptr )
                editConnect( GimmickGraphPanelInternal::decodeNode( fromPin ), pFromPort->c_str(), GimmickGraphPanelInternal::decodeNode( toPin ), pToPort->c_str() );
        }

        // 빈 곳을 오른쪽 클릭하면 노드 검색 팝업이 열린다. 고른 노드는 오른쪽 클릭한 위치에 놓는다
        // 종류 목록은 팝업이 열린 프레임에만 모은다(닫힌 프레임마다 짓지 않는다).
        uint32 typeID{ 0 };
        float2 canvasPosition{};
        if ( _nodeGraph.drawAddNodePopup( SW_DELEGATE_FUNCTION( EditorNodeGraph::CollectNodeTypesDelegate, &GimmickGraphPanel::collectAddTypes ), typeID, canvasPosition ) )
        {
            const vector<GimmickNodeType*>& listRegistryType = GameInstanceSubsystem::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry().getTypes();
            if ( typeID < listRegistryType.size() )
                editAddNode( listRegistryType[typeID]->_name, &canvasPosition );
        }

        handleEditCommands();

        // 삭제: 노드를 지우면 그 노드에 닿은 배선도 모델이 같이 지운다
        EditorGraphRemoval removal;
        _nodeGraph.collectRemovals( removal );
        if ( removal.isEmpty() == false )
            editRemove( removal );
    }

    void GimmickGraphPanel::drawSidePanel()
    {
        EditorChrome::SectionDesc sideDesc{};
        sideDesc._pID                = "GimmickSidePanel";
        sideDesc._flags              = EditorSectionFlags::Border;
        const ScopedEditorChild side = EditorChrome::beginSection( sideDesc );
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
        const GimmickNodeType* pType = _model.findType( node );
        EditorWidgets::drawSectionHeader( node._id.c_str(), node._type.c_str() );

        ImGui::TextUnformatted( "Id" );
        string newID;
        if ( EditorWidgets::drawCommittedText( "##gimmick.node.id", _textDraft, node._id.c_str(), newID ) )
        {
            editRename( node._graphID, newID );
            return;
        }
        EditorAutomationTags::record( "gimmick.node.id" );

        if ( pType != nullptr )
        {
            for ( const GimmickParamInfo& paramInfo : pType->_listParam )
            {
                ImGui::TextUnformatted( paramInfo._name.c_str() );
                if ( ImGui::IsItemHovered() )
                    EditorWidgets::showTooltip( SW_LOCKEYFORMAT( "EdPluginFormat", "ParamDefault", TextArgumentList().addText( "hasDefault", paramInfo._defaultText.empty() ? "no" : "yes" ).addText( "value", paramInfo._defaultText ) ).c_str() );
                string                                   newValue;
                const string                             current = GimmickGraphEditModel::readParam( node._params, paramInfo );
                StringBuilder<constant::buffer::kMax128> paramID;
                paramID.appendFormat( "##gimmick.param.%#", paramInfo._name.c_str() );
                if ( EditorWidgets::drawCommittedText( paramID.c_str(), _textDraft, current, newValue ) )
                {
                    editSetParam( node._graphID, paramInfo._name.c_str(), newValue );
                    return;
                }
                EditorAutomationTags::recordFormat( "gimmick.param.%#", paramInfo._name.c_str() );
            }
        }

        ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "TargetObject" ) );
        string targetName;
        if ( node._target.isValid() == false )
        {
            ImGui::TextDisabled( "(the object that owns this circuit)" );
        }
        else if ( _session.tryGetObjectName( node._target, targetName ) )
        {
            ImGui::Text( "%s", targetName.c_str() );
        }
        else
        {
            StringBuilder<constant::buffer::kMax64> missing;
            missing.appendFormat( "(missing object #%#)", node._target.objectID() );
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", missing.c_str() );
        }
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "UseSelectedObject" ) } ) )
        {
            const GameObjectHandle selected = _session.findFirstSelectedObject(); // 회로와 같은 선택 — 대상은 회로와 같은 씬에 있어야 한다
            if ( selected.isValid() )
            {
                editSetTarget( node._graphID, selected );
                return;
            }
            _statusText = SW_LOCKEY( "EdPlugin", "SelectAnObjectInTheHierarchyFirst" );
        }
        EditorAutomationTags::record( "gimmick.target.use" );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "ClearTarget" ) } ) && node._target.isValid() )
        {
            editSetTarget( node._graphID, GameObjectHandle{} );
            return;
        }
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "DeleteNode" ) } ) )
        {
            EditorGraphRemoval removal;
            removal._listNodeID.push_back( node._graphID );
            editRemove( removal );
            return;
        }
        EditorAutomationTags::record( "gimmick.node.delete" );
    }

    void GimmickGraphPanel::drawWireSection()
    {
        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdPluginWidget", "Wires" ) );

        // 캔버스에서 핀을 끌어 이어도 되고, 아래 폼으로 이을 수도 있다
        drawPortCombo( true, _formFrom );
        drawPortCombo( false, _formTo );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _formFrom._label.empty() || _formTo._label.empty() );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Connect" ) } ) )
            {
                editConnect( _formFrom._nodeGraphID, _formFrom._port, _formTo._nodeGraphID, _formTo._port );
                return;
            }
            EditorAutomationTags::record( "gimmick.wire.connect" );
        }

        uint32 removeWireID = 0;
        for ( const GimmickGraphEditModel::Wire& wire : _model.getWires() )
        {
            // 모델이 노드를 지울 때 배선도 지우므로 두 끝은 늘 있다.
            uint32 fromIndex = 0;
            uint32 toIndex   = 0;
            _model.findWireEnds( wire, fromIndex, toIndex );
            const ScopedEditorID idScope( static_cast<int32>( wire._graphID ) );
            ImGui::Text( "%s.%s -> %s.%s", _model.getNodes()[fromIndex]._id.c_str(), wire._fromPort.c_str(), _model.getNodes()[toIndex]._id.c_str(), wire._toPort.c_str() );
            bool bInvert = wire._bInvert;
            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdPlugin", "Invert" ) ) );
            if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdPlugin", "Invert" ), &bInvert } ) )
            {
                editSetInvert( wire._graphID, bInvert );
                return;
            }
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdPlugin", "Remove" ) } ) )
                removeWireID = wire._graphID;
        }
        if ( removeWireID != 0 )
        {
            EditorGraphRemoval removal;
            removal._listLinkID.push_back( removeWireID );
            editRemove( removal );
        }
    }

    void GimmickGraphPanel::drawPortCombo( bool bOutput, PortChoice& inoutChoice )
    {
        const EditorThemeUtil::IconLabel label        = bOutput ? EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "From" ), "From##gimmickWireFrom" )
                                                                : EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "To" ), "To##gimmickWireTo" );
        const utf8*                      pPlaceholder = bOutput ? SW_LOCKEY( "EdPlugin", "OutputPortPlaceholder" ) : SW_LOCKEY( "EdPlugin", "InputPortPlaceholder" );
        const utf8*                      pMark        = bOutput ? "gimmick.wire.from" : "gimmick.wire.to";
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( label, inoutChoice._label.empty() ? pPlaceholder : inoutChoice._label.c_str() ) )
        {
            for ( const GimmickGraphNode& node : _model.getNodes() )
            {
                const GimmickNodeType* pType = _model.findType( node );
                if ( pType == nullptr )
                    continue;
                for ( const hashed_string& port : bOutput ? pType->_listOutput : pType->_listInput )
                {
                    StringBuilder<constant::buffer::kMax128> labelBuilder;
                    labelBuilder.appendFormat( "%#.%#", node._id.c_str(), port.c_str() );
                    const string portLabel = labelBuilder.toString();
                    if ( EditorWidgets::drawSelectable( { portLabel.c_str(), portLabel == inoutChoice._label } ) )
                        inoutChoice = PortChoice{ portLabel, port.c_str(), node._graphID };
                    EditorAutomationTags::recordFormat( "%#.%#", pMark, portLabel );
                }
            }
        }
        EditorAutomationTags::record( pMark );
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
        if ( _model.getOrphanWires().empty() == false && EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdPlugin", "RemoveBrokenWires" ) } ) )
            editRemoveOrphanWires();
        EditorAutomationTags::record( "gimmick.wire.removeBroken" );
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

            optional<Fragment> copyFragment( vector<uint32>& inoutListNodeID ) const
            {
                optional<Fragment> fragment{ Fragment{} };
                for ( const uint32 graphID : inoutListNodeID )
                {
                    if ( _panel._model.findNodeIndex( graphID ).has_value() )
                        fragment->push_back( graphID ); // 주석 상자는 노드가 아니다
                }
                if ( fragment->empty() )
                    fragment.reset();
                return fragment;
            }
            string writeFragment( const Fragment& fragment ) const
            {
                StringBuilder<constant::buffer::kMax256> text;
                for ( const uint32 graphID : fragment )
                {
                    text.appendFormat( text.size() == 0 ? "%#" : ",%#", graphID );
                }
                return text.toString();
            }
            optional<Fragment> readFragment( string_view text ) const
            {
                optional<Fragment> fragment{ Fragment{} };
                vector<int32>      listID; // 글 목록은 부호 있는 정수로 읽는다(`parseIntList`). 음수는 없는 번호라 건너뛴다
                if ( StringUtil::parseIntList( text, ",", listID ) == false )
                {
                    fragment.reset();
                    return fragment;
                }
                for ( const int32 parsedID : listID )
                {
                    const uint32 graphID = parsedID > 0 ? static_cast<uint32>( parsedID ) : GimmickGraphEditModel::kNoGraphID;
                    if ( _panel._model.findNodeIndex( graphID ).has_value() )
                        fragment->push_back( graphID ); // 복사한 뒤 지운 노드는 뺀다
                }
                return fragment;
            }
            vector<float2> collectFragmentPositions( const Fragment& fragment ) const
            {
                vector<float2> listPosition;
                for ( const uint32 graphID : fragment )
                {
                    listPosition.push_back( _panel._model.getNodes()[_panel._model.findNodeIndex( graphID ).value()]._position ); // 담을 때 남은 노드만 골랐다
                }
                return listPosition;
            }
            void insertFragment( const Fragment& fragment, EditorGraphEditCommand /*command*/, const float2& offset ) { _panel.editDuplicate( fragment, offset ); }
        };
        ClipboardPolicy policy{ *this };
        _nodeGraph.processEditCommands( GimmickGraphPanelInternal::kClipboardType, policy );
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

    void GimmickGraphPanel::editAddNode( const hashed_string& type, const float2* pPosition )
    {
        const expected<uint32> graphID = _model.addNode( type );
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
        bChanged = EditorNodeGraphRules::removeComments( _model.getMutableComments(), removal._listCommentID ) || bChanged;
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
            _statusText = StringUtil::toString( wireID.error() );
            return;
        }
        commitEdit( "Add Gimmick Wire" );
    }

    void GimmickGraphPanel::editRename( uint32 nodeID, const string& newID )
    {
        const expected<void> renamed = _model.renameNode( nodeID, hashed_string( newID ) );
        if ( renamed.has_value() == false )
        {
            _statusText = StringUtil::toString( renamed.error() );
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

    SW_EDITOR_PANEL( GimmickGraphPanel, GimmickGraphPanel::kPanelID, EditorPanelCategory::Custom, Extension );
} // namespace sw::editor
