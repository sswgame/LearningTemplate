#include "pch.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogGraphViewModel.h"

#include "Core/Container/unordered_map.h"

namespace sw::editor
{
    namespace
    {
        struct CatalogGraphViewModelInternal
        {
            static constexpr float32 kColumnSpacing = 260.0f; ///< 열마다 오른쪽으로 벌리는 간격(캔버스 좌표)
            static constexpr float32 kRowSpacing    = 120.0f; ///< 같은 열의 노드마다 아래로 벌리는 간격(캔버스 좌표)
        };
    } // namespace

    CatalogGraphViewModel::CatalogGraphViewModel()
        : _graph{}
        , _editState{}
        , _pickOutput{}
        , _selectedEntry{ 0 }
    {
        selectNode( 0 );
    }

    void CatalogGraphViewModel::selectEntry( const uint32 entry )
    {
        _selectedEntry = entry;
        selectNode( 0 );
    }

    void CatalogGraphViewModel::selectNode( const uint32 node )
    {
        _editState.selectOnNextFrame( makeNodeID( node ) );
        _pickOutput.reset();
    }

    optional<CatalogGraphLink> CatalogGraphViewModel::pressNode( const uint32 node )
    {
        if ( _pickOutput.has_value() == false )
        {
            selectNode( node );
            return nullopt;
        }
        const CatalogGraphLink link{ getSelectedNode(), *_pickOutput, node };
        selectNode( link._fromNode ); // 그래프에서 눌렀으면 캔버스의 고름이 옮겨졌다 — 잇기는 고름을 바꾸지 않는다
        if ( link._fromNode == link._toNode )
            return nullopt;
        return link;
    }

    void CatalogGraphViewModel::beginCanvasFrame( CatalogGraph&& graph )
    {
        _graph = std::move( graph );
        _editState.beginCanvasFrame();
    }

    vector<EditorGraphNodePlacement> CatalogGraphViewModel::computeLayout() const
    {
        using Internal = CatalogGraphViewModelInternal;
        vector<EditorGraphNodePlacement> listPlacement;
        listPlacement.reserve( _graph._listNode.size() );
        unordered_map<int32, uint32> mapColumnCount; // 열마다 지금까지 놓은 노드 수
        for ( uint32 node = 0; node < static_cast<uint32>( _graph._listNode.size() ); ++node )
        {
            const int32  column = _graph._listNode[node]._column;
            const uint32 row    = mapColumnCount[column]++;
            listPlacement.push_back( EditorGraphNodePlacement{
                makeNodeID( node ), float2{ static_cast<float32>( column ) * Internal::kColumnSpacing, static_cast<float32>( row ) * Internal::kRowSpacing }
            } );
        }
        return listPlacement;
    }

    optional<EditorGraphPinInfo> CatalogGraphViewModel::findPin( const uint32 pinID ) const
    {
        const uint32 node = toNode( kPinCode.decodeNodeID( pinID ) );
        const uint32 slot = kPinCode.decodeSlot( pinID );
        if ( node >= _graph._listNode.size() || slot > _graph._listNode[node]._listOutput.size() )
            return nullopt;
        return EditorGraphPinInfo{ 0, slot == 0 };
    }

    CatalogGraphLink CatalogGraphViewModel::makeLink( const uint32 fromPin, const uint32 toPin )
    {
        return CatalogGraphLink{ toNode( kPinCode.decodeNodeID( fromPin ) ), kPinCode.decodeSlot( fromPin ) - 1, toNode( kPinCode.decodeNodeID( toPin ) ) };
    }

    optional<uint32> CatalogGraphViewModel::findPressedNode( const uint32 canvasNodeID ) const
    {
        const uint32 node = toNode( canvasNodeID );
        if ( node >= _graph._listNode.size() || node == getSelectedNode() )
            return nullopt;
        return node;
    }

    vector<uint32> CatalogGraphViewModel::collectNodes( const vector<uint32>& listNodeID )
    {
        vector<uint32> listNode;
        listNode.reserve( listNodeID.size() );
        for ( const uint32 nodeID : listNodeID )
        {
            listNode.push_back( toNode( nodeID ) );
        }
        return listNode;
    }

    vector<CatalogGraphLink> CatalogGraphViewModel::collectLinks( const vector<uint32>& listLinkID ) const
    {
        vector<CatalogGraphLink> listLink;
        listLink.reserve( listLinkID.size() );
        for ( const uint32 linkID : listLinkID )
        {
            listLink.push_back( _graph._listLink[linkID - 1] ); // 캔버스는 이번 프레임에 그린 연결만 지우라고 한다
        }
        return listLink;
    }
} // namespace sw::editor
