#include "pch.h"

#include "Editor/Panels/Asset/Catalog/CatalogGraphPanel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/unordered_set.h"

#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorNodeGraphID.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>
#include <imgui-node-editor/imgui_node_editor.h>

namespace ed = ax::NodeEditor;

namespace sw::editor
{
    namespace
    {
        struct CatalogGraphPanelInternal
        {
            static constexpr float32 kCanvasLines = 18.0f; ///< 그래프 높이(줄 수)
        };
    } // namespace

    CatalogGraphPanel::CatalogGraphPanel( const CatalogPanelDesc& desc, const utf8* pNodeType )
        : CatalogDomainPanel( desc )
        , _nodeGraph{ &ed::SetCurrentEditor }
        , _graphModel{}
        , _pNodeType{ pNodeType }
    {
        _nodeGraph.setPinTypeColors( { SW_THEME_COLOR( "Base", "Text" ) } ); // 흐름 핀 한 종류
        _nodeGraph.setAutoLayout( true );
    }

    void CatalogGraphPanel::shutdown()
    {
        _nodeGraph.shutdown();
        CatalogDomainPanel::shutdown();
    }

    void CatalogGraphPanel::onDomainDocumentLoaded()
    {
        selectEntry( 0 );
    }

    void CatalogGraphPanel::selectEntry( uint32 entry )
    {
        _graphModel.selectEntry( entry );
        _nodeGraph.requestContentFit();
    }

    void CatalogGraphPanel::pressNode( uint32 node )
    {
        const optional<CatalogGraphLink> picked = _graphModel.pressNode( node );
        if ( picked.has_value() )
            reportEdit( addPickedLink( getSelectedEntry(), picked->_fromNode, picked->_fromOutput, picked->_toNode ) );
    }

    void CatalogGraphPanel::applyAddNode()
    {
        const optional<uint32> added = addNode( getSelectedEntry() );
        reportEdit( added.has_value() );
        if ( added.has_value() == false )
            return;
        _graphModel.selectNode( *added );
        _nodeGraph.requestContentFit();
    }

    void CatalogGraphPanel::applyRemoveNodes( const vector<uint32>& listNode )
    {
        const bool bRemoved = removeNodes( getSelectedEntry(), listNode );
        reportEdit( bRemoved );
        if ( bRemoved )
            _graphModel.selectNode( 0 ); // 번호가 밀렸다 — 첫 노드를 고른다
    }

    void CatalogGraphPanel::drawCatalogList()
    {
        const uint32     entryCount = getEntryCount();
        const uint32     selected   = getSelectedEntry();
        const bool       bHasEntry  = selected < entryCount;
        optional<uint32> pickedEntry;
        EditorWidth::fill().applyToNextItem();
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##catalogGraph.entry", bHasEntry ? getEntryID( selected ).c_str() : "" ) )
        {
            for ( uint32 entry = 0; entry < entryCount; ++entry )
            {
                if ( EditorWidgets::drawSelectable( { getEntryID( entry ).c_str(), entry == selected } ) )
                    pickedEntry = entry;
                EditorAutomationTags::recordFormat( "%#.entry.%#", getMarkPrefix(), getEntryID( entry ) );
            }
        }
        EditorAutomationTags::recordFormat( "%#.entry", getMarkPrefix() );

        optional<uint32> pressed;
        if ( const ScopedEditorChild listScope = EditorWidgets::beginChild( "##catalogGraph.list", EditorSize{ EditorWidth::inherit(), EditorHeight::fillLeaving( ImGui::GetFrameHeightWithSpacing() ) } ) )
        {
            const uint32 nodeCount = bHasEntry ? getNodeCount( selected ) : 0;
            for ( uint32 node = 0; node < nodeCount; ++node )
            {
                const ScopedEditorID idScope( static_cast<int32>( node ) );
                const string&        id = getNodeID( selected, node );
                if ( EditorWidgets::drawSelectable( { id.c_str(), node == getSelectedNode() } ) )
                    pressed = node;
                EditorAutomationTags::recordFormat( "%#.node.%#", getMarkPrefix(), id );
            }
        }
        if ( pickedEntry.has_value() )
            selectEntry( *pickedEntry );
        else if ( pressed.has_value() )
            pressNode( *pressed );
        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bHasEntry == false );
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, getAddNodeLabel() } ) )
            applyAddNode();
        EditorAutomationTags::recordFormat( "%#.addNode", getMarkPrefix() );
    }

    void CatalogGraphPanel::drawCatalogEditor()
    {
        if ( drawLoadFailure() )
            return;
        // 편집 명령은 행을 다시 지어 주소를 바꾼다 — 구역마다 노드를 번호로 다시 찾는다.
        if ( getSelectedEntry() < getEntryCount() )
            drawGraph();
        const ScopedEditorChild detail = EditorWidgets::beginChild( "##catalogGraph.detail", EditorSize::inherit() );
        if ( hasSelectedNode() == false )
        {
            EditorWidgets::drawEmptyHint( getSelectHint() );
            return;
        }
        ImGui::TextUnformatted( getNodeID( getSelectedEntry(), getSelectedNode() ).c_str() );
        const bool bRemove = EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Remove" ) } );
        EditorAutomationTags::recordFormat( "%#.removeNode", getMarkPrefix() );
        if ( bRemove )
        {
            applyRemoveNodes( { getSelectedNode() } );
            return;
        }
        if ( _graphModel.isPicking() )
            EditorWidgets::drawEmptyHint( getPickHint() );
        drawNodeDetail( getSelectedEntry(), getSelectedNode() );
    }

    void CatalogGraphPanel::drawGraph()
    {
        using Internal = CatalogGraphPanelInternal;
        optional<uint32>           pressed;
        optional<CatalogGraphLink> newLink;
        bool                       bAdd{ false };
        EditorGraphRemoval         removal;
        {
            EditorChrome::SectionDesc canvasDesc{};
            canvasDesc._pID                = "##catalogGraph.canvas";
            canvasDesc._childSize          = EditorSize{ EditorWidth::fill(), EditorHeight::lines( Internal::kCanvasLines ) };
            canvasDesc._flags              = EditorSectionFlags::NoScrollbar | EditorSectionFlags::NoScrollWithMouse;
            const ScopedEditorChild canvas = EditorChrome::beginSection( canvasDesc );
            // 노드 자리를 저장할 것이 없으므로 캔버스 상태 파일을 두지 않는다
            if ( _nodeGraph.beginCanvas( "CatalogGraphCanvas", nullptr, getMarkPrefix() ) == false )
                return;
            _graphModel.beginCanvasFrame( makeGraph( getSelectedEntry() ) );
            _nodeGraph.placeLaidOutNodes( _graphModel.getEditState(), _graphModel.computeLayout() );
            drawNodes();

            uint32 fromPin{ 0 };
            uint32 toPin{ 0 };
            if ( _nodeGraph.queryNewLink( SW_DELEGATE_METHOD( Delegate<bool( uint32, EditorGraphPinInfo& )>, &CatalogGraphPanel::tryGetPin, this ), fromPin, toPin ) )
                newLink = CatalogGraphViewModel::makeLink( fromPin, toPin );
            // 핀을 빈 곳에 놓거나 빈 곳을 오른쪽 클릭하면 노드를 더한다. 핀에서 끌었으면 새 노드가 다음 프레임에 그 핀과 이어진다(`queryNewLink`).
            uint32 typeID{ 0 };
            float2 canvasPosition{};
            bAdd = _nodeGraph.drawAddNodePopup( SW_DELEGATE_METHOD( EditorNodeGraph::CollectNodeTypesDelegate, &CatalogGraphPanel::collectAddTypes, this ), typeID, canvasPosition );
            _nodeGraph.collectRemovals( removal );

            uint32 canvasNodeID{ 0 };
            if ( _nodeGraph.tryGetSelectedNode( canvasNodeID ) )
                pressed = _graphModel.findPressedNode( canvasNodeID );
            _nodeGraph.finishCanvas( static_cast<uint32>( _graphModel.getGraph()._listNode.size() ) );
        }

        if ( removal._listNodeID.empty() == false )
            applyRemoveNodes( CatalogGraphViewModel::collectNodes( removal._listNodeID ) ); // 노드에 딸린 연결은 노드 빼기가 함께 고친다
        else if ( removal._listLinkID.empty() == false )
            reportEdit( removeLinks( getSelectedEntry(), _graphModel.collectLinks( removal._listLinkID ) ) );
        else if ( newLink.has_value() )
            reportEdit( addLink( getSelectedEntry(), *newLink ) );
        else if ( bAdd )
            applyAddNode();
        else if ( pressed.has_value() )
            pressNode( *pressed );
    }

    void CatalogGraphPanel::drawNodes()
    {
        using GraphModel            = CatalogGraphViewModel;
        const CatalogGraph&   graph = _graphModel.getGraph();
        unordered_set<uint32> uniqueLinkedPin;
        for ( const CatalogGraphLink& link : graph._listLink )
        {
            uniqueLinkedPin.insert( GraphModel::makeOutputPinID( link._fromNode, link._fromOutput ) );
            uniqueLinkedPin.insert( GraphModel::makeInputPinID( link._toNode ) );
        }
        for ( uint32 node = 0; node < static_cast<uint32>( graph._listNode.size() ); ++node )
        {
            const CatalogGraphNode& row = graph._listNode[node];
            _nodeGraph.beginNode( GraphModel::makeNodeID( node ) );
            _nodeGraph.beginPin( GraphModel::makeInputPinID( node ), EditorPinType::Input );
            _nodeGraph.drawPinIcon( 0, ContainerUtil::contains( uniqueLinkedPin, GraphModel::makeInputPinID( node ) ) );
            _nodeGraph.endPin();
            ImGui::SameLine();
            ImGui::TextUnformatted( row._title.c_str() );
            for ( const string& note : row._listNote )
            {
                ImGui::TextDisabled( "%s", note.c_str() );
            }
            for ( uint32 output = 0; output < static_cast<uint32>( row._listOutput.size() ); ++output )
            {
                const uint32 pinID = GraphModel::makeOutputPinID( node, output );
                _nodeGraph.beginPin( pinID, EditorPinType::Output );
                if ( row._listOutput[output].empty() == false )
                {
                    ImGui::TextUnformatted( row._listOutput[output].c_str() );
                    ImGui::SameLine();
                }
                _nodeGraph.drawPinIcon( 0, ContainerUtil::contains( uniqueLinkedPin, pinID ) );
                _nodeGraph.endPin();
            }
            _nodeGraph.endNode();
        }
        for ( uint32 index = 0; index < static_cast<uint32>( graph._listLink.size() ); ++index )
        {
            const CatalogGraphLink& link = graph._listLink[index];
            ed::Link( EditorNodeGraphID::toLinkID( GraphModel::makeLinkID( index ) ), EditorNodeGraphID::toPinID( GraphModel::makeOutputPinID( link._fromNode, link._fromOutput ) ),
                      EditorNodeGraphID::toPinID( GraphModel::makeInputPinID( link._toNode ) ) );
        }
    }

    bool CatalogGraphPanel::tryGetPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const
    {
        const optional<EditorGraphPinInfo> pin = _graphModel.findPin( pinID );
        if ( pin.has_value() )
            outInfo = *pin;
        return pin.has_value();
    }

    void CatalogGraphPanel::collectAddTypes( vector<EditorGraphNodeType>& outListType )
    {
        outListType.clear();
        outListType.push_back( EditorGraphNodeType{ _pNodeType, nullptr, 0 } );
    }
} // namespace sw::editor
