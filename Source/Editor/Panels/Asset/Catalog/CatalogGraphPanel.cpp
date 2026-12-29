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
            static constexpr float32 kCanvasLines   = 18.0f;  ///< 그래프 높이(줄 수)
            static constexpr float32 kColumnSpacing = 260.0f; ///< 열마다 오른쪽으로 벌리는 간격(캔버스 좌표)
            static constexpr float32 kRowSpacing    = 120.0f; ///< 같은 열의 노드마다 아래로 벌리는 간격(캔버스 좌표)
            static constexpr uint32  kPinStride     = 1024;   ///< 노드 하나가 쓰는 핀 번호 수. 첫 번호가 들어오는 핀, 나머지가 나가는 핀이다

            // 노드 id 0 은 캔버스가 "없음" 으로 쓴다
            static uint32 toNodeID( uint32 node ) { return node + 1; }
            static uint32 toInputPin( uint32 node ) { return toNodeID( node ) * kPinStride; }
            static uint32 toOutputPin( uint32 node, uint32 output ) { return toInputPin( node ) + 1 + output; }
            static uint32 toNode( uint32 pinID ) { return pinID / kPinStride - 1; }
            static uint32 toOutput( uint32 pinID ) { return pinID % kPinStride - 1; }
            static bool   isInputPin( uint32 pinID ) { return pinID % kPinStride == 0; }
        };
    } // namespace

    CatalogGraphPanel::CatalogGraphPanel( const CatalogPanelDesc& desc, const utf8* pNodeType )
        : CatalogDomainPanel( desc )
        , _nodeGraph{ &ed::SetCurrentEditor }
        , _listNode{}
        , _listLink{}
        , _pNodeType{ pNodeType }
        , _pickOutput{}
        , _selectedEntry{ 0 }
        , _selectedNode{ 0 }
        , _bSelectPending{ SW_TRUE }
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
        _selectedEntry = entry;
        selectNode( 0 );
        _nodeGraph.requestContentFit();
    }

    void CatalogGraphPanel::selectNode( uint32 node )
    {
        _selectedNode   = node;
        _bSelectPending = SW_TRUE;
        _pickOutput.reset();
    }

    void CatalogGraphPanel::pressNode( uint32 node )
    {
        if ( _pickOutput.has_value() == false )
        {
            selectNode( node ); // 보기만 바꾼다 — 기록하지 않는다
            return;
        }
        const uint32 output = *_pickOutput;
        selectNode( _selectedNode ); // 그래프에서 눌렀으면 캔버스의 고름이 옮겨졌다 — 잇기는 고름을 바꾸지 않는다
        if ( node != _selectedNode )
            reportEdit( addPickedLink( _selectedEntry, _selectedNode, output, node ) );
    }

    void CatalogGraphPanel::applyAddNode()
    {
        const optional<uint32> added = addNode( _selectedEntry );
        reportEdit( added.has_value() );
        if ( added.has_value() == false )
            return;
        selectNode( *added );
        _nodeGraph.requestContentFit();
    }

    void CatalogGraphPanel::applyRemoveNodes( const vector<uint32>& listNode )
    {
        const bool bRemoved = removeNodes( _selectedEntry, listNode );
        reportEdit( bRemoved );
        if ( bRemoved )
            selectNode( 0 ); // 번호가 밀렸다 — 첫 노드를 고른다
    }

    void CatalogGraphPanel::drawCatalogList()
    {
        const uint32     entryCount = getEntryCount();
        const bool       bHasEntry  = _selectedEntry < entryCount;
        optional<uint32> pickedEntry;
        EditorWidth::fill().applyToNextItem();
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##catalogGraph.entry", bHasEntry ? getEntryID( _selectedEntry ).c_str() : "" ) )
        {
            for ( uint32 entry = 0; entry < entryCount; ++entry )
            {
                if ( EditorWidgets::drawSelectable( { getEntryID( entry ).c_str(), entry == _selectedEntry } ) )
                    pickedEntry = entry;
                EditorAutomationTags::recordFormat( "%#.entry.%#", getMarkPrefix(), getEntryID( entry ) );
            }
        }
        EditorAutomationTags::recordFormat( "%#.entry", getMarkPrefix() );

        optional<uint32> pressed;
        if ( const ScopedEditorChild listScope = EditorWidgets::beginChild( "##catalogGraph.list", EditorSize{ EditorWidth::inherit(), EditorHeight::fillLeaving( ImGui::GetFrameHeightWithSpacing() ) } ) )
        {
            const uint32 nodeCount = bHasEntry ? getNodeCount( _selectedEntry ) : 0;
            for ( uint32 node = 0; node < nodeCount; ++node )
            {
                const ScopedEditorID idScope( static_cast<int32>( node ) );
                const string&        id = getNodeID( _selectedEntry, node );
                if ( EditorWidgets::drawSelectable( { id.c_str(), node == _selectedNode } ) )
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
        if ( _selectedEntry < getEntryCount() )
            drawGraph();
        const ScopedEditorChild detail = EditorWidgets::beginChild( "##catalogGraph.detail", EditorSize::inherit() );
        if ( hasSelectedNode() == false )
        {
            EditorWidgets::drawEmptyHint( getSelectHint() );
            return;
        }
        ImGui::TextUnformatted( getNodeID( _selectedEntry, _selectedNode ).c_str() );
        const bool bRemove = EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Remove" ) } );
        EditorAutomationTags::recordFormat( "%#.removeNode", getMarkPrefix() );
        if ( bRemove )
        {
            applyRemoveNodes( { _selectedNode } );
            return;
        }
        if ( _pickOutput.has_value() )
            EditorWidgets::drawEmptyHint( getPickHint() );
        drawNodeDetail( _selectedEntry, _selectedNode );
    }

    void CatalogGraphPanel::drawGraph()
    {
        using Internal = CatalogGraphPanelInternal;
        _listNode.clear();
        _listLink.clear();
        collectGraph( _selectedEntry, _listNode, _listLink );
        const uint32               nodeCount = static_cast<uint32>( _listNode.size() );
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
            drawNodes();
            if ( _bSelectPending == SW_TRUE )
            {
                if ( _selectedNode < nodeCount )
                    ed::SelectNode( EditorNodeGraphID::toNodeID( Internal::toNodeID( _selectedNode ) ), false );
                _bSelectPending = SW_FALSE;
            }

            uint32 fromPin{ 0 };
            uint32 toPin{ 0 };
            if ( _nodeGraph.queryNewLink( SW_DELEGATE_METHOD( Delegate<bool( uint32, EditorGraphPinInfo& )>, &CatalogGraphPanel::tryGetPin, this ), fromPin, toPin ) )
                newLink = CatalogGraphLink{ Internal::toNode( fromPin ), Internal::toOutput( fromPin ), Internal::toNode( toPin ) };
            // 핀을 빈 곳에 놓거나 빈 곳을 오른쪽 클릭하면 노드를 더한다. 핀에서 끌었으면 새 노드가 다음 프레임에 그 핀과 이어진다(`queryNewLink`).
            uint32 typeID{ 0 };
            float2 canvasPosition{};
            bAdd = _nodeGraph.drawAddNodePopup( SW_DELEGATE_METHOD( EditorNodeGraph::CollectNodeTypesDelegate, &CatalogGraphPanel::collectAddTypes, this ), typeID, canvasPosition );
            _nodeGraph.collectRemovals( removal );

            uint32     nodeID{ 0 };
            const bool bSelected = _nodeGraph.tryGetSelectedNode( nodeID ) && nodeID <= nodeCount;
            if ( bSelected && nodeID != Internal::toNodeID( _selectedNode ) )
                pressed = nodeID - 1;
            _nodeGraph.finishCanvas( nodeCount );
        }

        if ( removal._listNodeID.empty() == false )
        {
            // 노드에 딸린 연결은 노드 빼기가 함께 고친다
            vector<uint32> listNode;
            for ( const uint32 nodeID : removal._listNodeID )
            {
                listNode.push_back( nodeID - 1 );
            }
            applyRemoveNodes( listNode );
        }
        else if ( removal._listLinkID.empty() == false )
        {
            vector<CatalogGraphLink> listLink;
            for ( const uint32 linkID : removal._listLinkID )
            {
                listLink.push_back( _listLink[linkID - 1] );
            }
            reportEdit( removeLinks( _selectedEntry, listLink ) );
        }
        else if ( newLink.has_value() )
        {
            reportEdit( addLink( _selectedEntry, *newLink ) );
        }
        else if ( bAdd )
        {
            applyAddNode();
        }
        else if ( pressed.has_value() )
        {
            pressNode( *pressed );
        }
    }

    void CatalogGraphPanel::drawNodes()
    {
        using Internal = CatalogGraphPanelInternal;
        unordered_set<uint32> uniqueLinkedPin;
        for ( const CatalogGraphLink& link : _listLink )
        {
            uniqueLinkedPin.insert( Internal::toOutputPin( link._fromNode, link._fromOutput ) );
            uniqueLinkedPin.insert( Internal::toInputPin( link._toNode ) );
        }
        for ( uint32 node = 0; node < static_cast<uint32>( _listNode.size() ); ++node )
        {
            const CatalogGraphNode& row  = _listNode[node];
            uint32                  slot = 0; // 같은 열에서 앞에 놓인 노드 수
            for ( uint32 before = 0; before < node; ++before )
            {
                if ( _listNode[before]._column == row._column )
                    ++slot;
            }
            ed::SetNodePosition( EditorNodeGraphID::toNodeID( Internal::toNodeID( node ) ), ImVec2{ static_cast<float32>( row._column ) * Internal::kColumnSpacing, static_cast<float32>( slot ) * Internal::kRowSpacing } );
            _nodeGraph.beginNode( Internal::toNodeID( node ) );
            _nodeGraph.beginPin( Internal::toInputPin( node ), EditorPinType::Input );
            _nodeGraph.drawPinIcon( 0, ContainerUtil::contains( uniqueLinkedPin, Internal::toInputPin( node ) ) );
            _nodeGraph.endPin();
            ImGui::SameLine();
            ImGui::TextUnformatted( row._title.c_str() );
            for ( const string& note : row._listNote )
            {
                ImGui::TextDisabled( "%s", note.c_str() );
            }
            for ( uint32 output = 0; output < static_cast<uint32>( row._listOutput.size() ); ++output )
            {
                const uint32 pinID = Internal::toOutputPin( node, output );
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
        for ( size_t index = 0; index < _listLink.size(); ++index )
        {
            const CatalogGraphLink& link = _listLink[index];
            ed::Link( EditorNodeGraphID::toLinkID( static_cast<uint32>( index + 1 ) ), EditorNodeGraphID::toPinID( Internal::toOutputPin( link._fromNode, link._fromOutput ) ),
                      EditorNodeGraphID::toPinID( Internal::toInputPin( link._toNode ) ) );
        }
    }

    bool CatalogGraphPanel::tryGetPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const
    {
        using Internal = CatalogGraphPanelInternal;
        if ( pinID < Internal::toInputPin( 0 ) || Internal::toNode( pinID ) >= _listNode.size() )
            return false;
        outInfo._type   = 0;
        outInfo._bInput = Internal::isInputPin( pinID );
        return outInfo._bInput || Internal::toOutput( pinID ) < _listNode[Internal::toNode( pinID )]._listOutput.size();
    }

    void CatalogGraphPanel::collectAddTypes( vector<EditorGraphNodeType>& outListType )
    {
        outListType.clear();
        outListType.push_back( EditorGraphNodeType{ _pNodeType, nullptr, 0 } );
    }
} // namespace sw::editor
