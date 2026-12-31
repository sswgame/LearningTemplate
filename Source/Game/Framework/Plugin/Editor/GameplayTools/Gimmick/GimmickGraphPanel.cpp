#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/GimmickGraphPanel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/String/StringBuilder.h"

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

            static constexpr EditorTextExtent kInitialSize      = EditorTextExtent::ofText( 147.0f, 37.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            static constexpr const utf8*      kCanvasID         = "GimmickGraphCanvas";
            static constexpr float32          kSidePanelColumns = 49.0f; ///< 글자 칸 수
        };
    } // namespace

    GimmickGraphPanel::GimmickGraphPanel()
        : EditorPanel( EditorPanelOpenState::Closed, GimmickGraphPanelInternal::kInitialSize )
        , _model{ GameInstanceSubsystem::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry() }
        , _nodeGraph{ &ed::SetCurrentEditor }
        , _listIssue{}
        , _listDrawnWire{}
        , _uniqueLinkedPin{}
        , _formFrom{}
        , _formTo{}
        , _textDraft{}
    {
        _nodeGraph.setCommentsEnabled( true ); // 주석 상자는 컴포넌트에 실린다(`GimmickComponent` 의 주석 목록)
    }

    void GimmickGraphPanel::shutdown()
    {
        _nodeGraph.shutdown();
    }

    void GimmickGraphPanel::refreshIssues()
    {
        _model.collectNodeIssues( _listIssue );
        // 문제 목록은 여기서만 바뀐다(다시 읽기 · 커밋) — 캔버스는 넘겨 받은 목록을 쥐므로 프레임마다 걸러 복사하지 않는다.
        vector<EditorGraphNodeIssue> listNodeIssue;
        for ( const EditorGraphNodeIssue& issue : _listIssue )
        {
            if ( issue._nodeID != EditorGraphEditState::kNoNode ) // 회로 전체의 문제는 노드 위에 그리지 않는다
                listNodeIssue.push_back( issue );
        }
        _nodeGraph.setNodeIssues( std::move( listNodeIssue ) );
    }

    void GimmickGraphPanel::drawContent()
    {
        const GimmickSyncResult sync = _model.sync();
        if ( sync == GimmickSyncResult::NoCircuit )
        {
            _listIssue.clear();
            _nodeGraph.setNodeIssues( {} ); // 캔버스는 받은 목록을 그대로 쥔다 — 회로가 없어졌으면 문제 표시도 비운다
            drawEmptyState( SW_LOCKEY( "EdPlugin", "SelectAnObjectThatHasAGimmickComponent" ) );
            return;
        }
        if ( sync == GimmickSyncResult::Reloaded )
        {
            _formFrom = PortChoice{};
            _formTo   = PortChoice{};
            _nodeGraph.requestContentFit(); // 읽은 자리를 캔버스에 넣는다
            refreshIssues();
            if ( ImGui::IsWindowAppearing() )
            {
                drawPreparingContent(); // 창을 연 프레임에는 회로 읽기 · 검증까지 하고 캔버스의 첫 그리기는 다음 프레임이 한다. 열려 있던 창은 되돌리기에 깜박이지 않게 바로 그린다
                return;
            }
        }

        drawToolbar();
        ImGui::Separator();
        drawCanvasArea();
        ImGui::SameLine();
        drawSidePanel();
        // 이번 그리기에서 고친 일을 씬에 쓴다. 끄는 동안의 배치는 마우스를 놓을 때까지 모델이 미룬다.
        if ( _model.publishEditWhenReleased( ImGui::IsMouseDown( ImGuiMouseButton_Left ) ) )
            refreshIssues();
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
                        (void)_model.addNode( type._name, _model.computeNewNodePosition() );
                    EditorAutomationTags::recordFormat( "gimmick.type.%#", type._name.c_str() );
                }
            }
        }

        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "AutoLayout" ) } ) )
        {
            _model.autoLayout();
            _nodeGraph.requestContentFit(); // 새 자리를 캔버스에 넣는다
        }
        EditorAutomationTags::record( "gimmick.layout" );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "NodesWiresProblems", TextArgumentList().addText( "name", _model.getOwnerName().c_str() ).addInteger( "nodesCount", static_cast<int64>( _model.getNodeCount() ) ).addInteger( "wiresCount", static_cast<int64>( _model.getGraph()._listLink.size() + _model.getGraph()._listOrphanWire.size() ) ).addInteger( "issueCount", static_cast<int64>( _listIssue.size() ) ) ).c_str() );
        if ( _model.getStatus().empty() == false )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "| %s", _model.getStatus().c_str() );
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

        if ( _nodeGraph.beginCanvas( GimmickGraphPanelInternal::kCanvasID, "gimmickGraph" ) == false )
        {
            if ( _nodeGraph.hasContext() == false )
                ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "TheNodeEditorCouldNotBeCreated" ) );
            return;
        }

        _nodeGraph.beginModelGraph( _model ); // 주석 상자는 노드보다 먼저 그린다
        resolveWires();
        for ( uint32 nodeIndex = 0; nodeIndex < _model.getNodeCount(); ++nodeIndex )
        {
            _nodeGraph.placeModelNode( _model, nodeIndex );
            drawNode( _model.getGraph()._listNode[nodeIndex] );
        }
        for ( const DrawnWire& wire : _listDrawnWire )
        {
            const bool   bInvert = wire._bInvert == SW_TRUE;
            const ImVec4 color   = bInvert ? EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ) : ImVec4{ 1.0f, 1.0f, 1.0f, 1.0f };
            ed::Link( EditorNodeGraphID::toLinkID( wire._linkID ), EditorNodeGraphID::toPinID( wire._fromPin ), EditorNodeGraphID::toPinID( wire._toPin ), color, bInvert ? GimmickGraphPanelInternal::kInvertedWireThickness : 1.0f );
        }

        _nodeGraph.drawNodeIssues();

        handleCanvasInteractions();

        _nodeGraph.syncModelLayout( _model );
        _nodeGraph.followModelSelection( _model );
        _nodeGraph.finishCanvas( _model.getNodeCount() );
    }

    void GimmickGraphPanel::drawNode( const GimmickGraph::Node& node )
    {
        const GimmickNodeType* pType = _model.findType( node );
        _nodeGraph.beginNode( node._id );
        ImGui::TextColored( pType != nullptr ? EditorColorUtil::toImVec4( EditorThemeUtil::findEnumColor( pType->_category ) ) : EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", node._name.c_str() );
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
                    const uint32 pinID = GimmickGraphEditModel::makeInputPinID( node._id, static_cast<uint32>( portIndex ) );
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
                    const uint32 pinID = GimmickGraphEditModel::makeOutputPinID( node._id, static_cast<uint32>( portIndex ) );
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

    bool GimmickGraphPanel::tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const
    {
        bool bInput = false;
        if ( _model.tryDecodePin( pinID, bInput ) == false )
            return false;
        outInfo._type   = 0;
        outInfo._bInput = bInput;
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
        for ( const GimmickGraph::Wire& wire : _model.getGraph()._listLink )
        {
            const GimmickNodeType* pFromType = _model.findTypeByNodeID( wire._fromNode );
            const GimmickNodeType* pToType   = _model.findTypeByNodeID( wire._toNode );
            if ( pFromType == nullptr || pToType == nullptr )
                continue;
            const optional<uint32> outPort = pFromType->findOutput( hashed_string( wire._fromPort ) );
            const optional<uint32> inPort  = pToType->findInput( hashed_string( wire._toPort ) );
            if ( outPort.has_value() == false || inPort.has_value() == false )
                continue;
            DrawnWire drawn{};
            drawn._linkID  = wire._id;
            drawn._fromPin = GimmickGraphEditModel::makeOutputPinID( wire._fromNode, *outPort );
            drawn._toPin   = GimmickGraphEditModel::makeInputPinID( wire._toNode, *inPort );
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
            _model.connectPins( fromPin, toPin );

        // 빈 곳을 오른쪽 클릭하면 노드 검색 팝업이 열린다. 고른 노드는 오른쪽 클릭한 위치에 놓는다
        // 종류 목록은 팝업이 열린 프레임에만 모은다(닫힌 프레임마다 짓지 않는다).
        uint32 typeID{ 0 };
        float2 canvasPosition{};
        if ( _nodeGraph.drawAddNodePopup( SW_DELEGATE_FUNCTION( EditorNodeGraph::CollectNodeTypesDelegate, &GimmickGraphPanel::collectAddTypes ), typeID, canvasPosition ) )
        {
            const vector<GimmickNodeType*>& listRegistryType = GameInstanceSubsystem::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry().getTypes();
            if ( typeID < listRegistryType.size() )
                (void)_model.addNode( listRegistryType[typeID]->_name, canvasPosition );
        }

        // 잘라내기는 지우기 요청을 내므로 지우기 처리보다 먼저다. 노드를 지우면 그 노드에 닿은 배선도 모델이 같이 지운다.
        _nodeGraph.processEditCommands( _model.getClipboardType(), _model );
        _nodeGraph.applyModelRemovals( _model );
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
        const optional<uint32> nodeIndex = _model.findSelectedNodeIndex();
        if ( nodeIndex.has_value() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "ClickANodeToEditIt" ) );
            return;
        }
        const GimmickGraph::Node     node  = _model.getGraph()._listNode[*nodeIndex]; // 편집이 목록을 바꾸므로 사본으로 그린다
        const GimmickNodeType* const pType = _model.findType( node );
        EditorWidgets::drawSectionHeader( node._name.c_str(), node._type.c_str() );

        ImGui::TextUnformatted( "Id" );
        string newName;
        if ( EditorWidgets::drawCommittedText( "##gimmick.node.id", _textDraft, node._name.c_str(), newName ) )
        {
            (void)_model.renameNode( node._id, hashed_string( newName ) );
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
                    (void)_model.setNodeParam( node._id, paramInfo._name.c_str(), newValue );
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
        else if ( _model.tryGetObjectName( node._target, targetName ) )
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
            (void)_model.setNodeTargetToSelection( node._id );
        EditorAutomationTags::record( "gimmick.target.use" );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "ClearTarget" ) } ) && node._target.isValid() )
            (void)_model.setNodeTarget( node._id, GameObjectHandle{} );
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "DeleteNode" ) } ) )
        {
            _model.applyRemovals( {}, { node._id } );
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
                (void)_model.addWire( _formFrom._nodeID, _formFrom._port, _formTo._nodeID, _formTo._port );
                return;
            }
            EditorAutomationTags::record( "gimmick.wire.connect" );
        }

        uint32 removeWireID = 0;
        for ( const GimmickGraph::Wire& wire : _model.getGraph()._listLink )
        {
            // 모델이 노드를 지울 때 배선도 지우므로 두 끝은 늘 있다.
            const GimmickGraph::Node& fromNode = _model.getGraph()._listNode[_model.findNodeIndexByID( wire._fromNode ).value()];
            const GimmickGraph::Node& toNode   = _model.getGraph()._listNode[_model.findNodeIndexByID( wire._toNode ).value()];
            const ScopedEditorID      idScope( static_cast<int32>( wire._id ) );
            ImGui::Text( "%s.%s -> %s.%s", fromNode._name.c_str(), wire._fromPort.c_str(), toNode._name.c_str(), wire._toPort.c_str() );
            bool bInvert = wire._bInvert;
            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdPlugin", "Invert" ) ) );
            if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdPlugin", "Invert" ), &bInvert } ) )
                (void)_model.setWireInvert( wire._id, bInvert );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdPlugin", "Remove" ) } ) )
                removeWireID = wire._id;
        }
        if ( removeWireID != 0 )
            _model.applyRemovals( { removeWireID }, {} );
    }

    void GimmickGraphPanel::drawPortCombo( bool bOutput, PortChoice& inoutChoice )
    {
        const EditorThemeUtil::IconLabel label        = bOutput ? EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "From" ), "From##gimmickWireFrom" )
                                                                : EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "To" ), "To##gimmickWireTo" );
        const utf8*                      pPlaceholder = bOutput ? SW_LOCKEY( "EdPlugin", "OutputPortPlaceholder" ) : SW_LOCKEY( "EdPlugin", "InputPortPlaceholder" );
        const utf8*                      pMark        = bOutput ? "gimmick.wire.from" : "gimmick.wire.to";
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( label, inoutChoice._label.empty() ? pPlaceholder : inoutChoice._label.c_str() ) )
        {
            for ( const GimmickGraph::Node& node : _model.getGraph()._listNode )
            {
                const GimmickNodeType* pType = _model.findType( node );
                if ( pType == nullptr )
                    continue;
                for ( const hashed_string& port : bOutput ? pType->_listOutput : pType->_listInput )
                {
                    StringBuilder<constant::buffer::kMax128> labelBuilder;
                    labelBuilder.appendFormat( "%#.%#", node._name.c_str(), port.c_str() );
                    const string portLabel = labelBuilder.toString();
                    if ( EditorWidgets::drawSelectable( { portLabel.c_str(), portLabel == inoutChoice._label } ) )
                        inoutChoice = PortChoice{ portLabel, port.c_str(), node._id };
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
        if ( _model.getGraph()._listOrphanWire.empty() == false && EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdPlugin", "RemoveBrokenWires" ) } ) )
            _model.removeOrphanWires();
        EditorAutomationTags::record( "gimmick.wire.removeBroken" );
    }

    SW_EDITOR_PANEL( GimmickGraphPanel, "Gimmick Graph", "Opens the gimmick graph window", EditorPanelCategory::Gameplay, 1000, SW_EDITOR_ICON_NAME( "Trigger" ) );
} // namespace sw::editor
