#include "pch.h"

#include "Editor/Shell/Widget/Model/EditorNodeGraphRules.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Data/Asset/GraphCommentBox.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include <algorithm>

namespace sw::editor
{
    namespace
    {
        /** @brief @p inoutMin · @p inoutMax 를 노드 사각형 @p listRect 가 모두 들도록 넓힙니다. */
        void expandNodeBounds( const vector<EditorGraphNodeRect>& listRect, float2& inoutMin, float2& inoutMax )
        {
            for ( const EditorGraphNodeRect& rect : listRect )
            {
                inoutMin = float2{ MathUtil::min( inoutMin._x, rect._position._x ), MathUtil::min( inoutMin._y, rect._position._y ) };
                inoutMax = float2{ MathUtil::max( inoutMax._x, rect._position._x + rect._size._x ), MathUtil::max( inoutMax._y, rect._position._y + rect._size._y ) };
            }
        }
    } // namespace

    float2 EditorNodeGraphRules::findTopLeft( const vector<float2>& listPosition )
    {
        SW_ASSERT( listPosition.empty() == false );
        float2 corner = listPosition.front();
        for ( const float2& position : listPosition )
        {
            corner = float2{ MathUtil::min( corner._x, position._x ), MathUtil::min( corner._y, position._y ) };
        }
        return corner;
    }

    unordered_set<uint32> EditorNodeGraphRules::makeIDSet( const vector<uint32>& listID )
    {
        unordered_set<uint32> uniqueID;
        uniqueID.reserve( listID.size() );
        for ( const uint32 id : listID )
        {
            uniqueID.insert( id );
        }
        return uniqueID;
    }

    bool EditorNodeGraphRules::removeComments( vector<GraphCommentBox>& inoutListComment, const vector<uint32>& listCommentID )
    {
        const unordered_set<uint32> uniqueRemoved = makeIDSet( listCommentID );
        return VectorUtil::removeIf( inoutListComment, [&uniqueRemoved]( const GraphCommentBox& comment )
        { return ContainerUtil::contains( uniqueRemoved, comment._id ); } ) > 0;
    }

    void EditorNodeGraphRules::filterNodeTypes( const vector<EditorGraphNodeType>& listType, string_view filter, vector<uint32>& outListIndex )
    {
        outListIndex.clear();
        const EditorListFilter listFilter{ filter };
        // 그룹이 처음 나온 순서를 지키며 그룹마다 모은다(정렬하지 않는다 — 패널이 적은 순서가 곧 보일 순서다).
        vector<string_view> listCategory;
        for ( const EditorGraphNodeType& type : listType )
        {
            const string_view category = type._pCategory != nullptr ? string_view{ type._pCategory } : string_view{ "General" };
            VectorUtil::addUnique( listCategory, category );
        }
        for ( const string_view category : listCategory )
        {
            for ( size_t index = 0; index < listType.size(); ++index )
            {
                const EditorGraphNodeType& type         = listType[index];
                const string_view          typeCategory = type._pCategory != nullptr ? string_view{ type._pCategory } : string_view{ "General" };
                if ( typeCategory != category )
                    continue;
                const string_view name = type._pName != nullptr ? string_view{ type._pName } : string_view{};
                if ( listFilter.matchesAny( { name, typeCategory } ) )
                    outListIndex.push_back( static_cast<uint32>( index ) );
            }
        }
    }

    bool EditorNodeGraphRules::canConnect( uint32 pinA, const EditorGraphPinInfo& infoA, uint32 pinB, const EditorGraphPinInfo& infoB, uint32& outFromPin,
                                           uint32& outToPin, const utf8*& outReason )
    {
        outReason = nullptr;
        if ( pinA == pinB )
        {
            outReason = SW_LOCKEY( "EdCommon", "GraphLinkSelf" );
            return false;
        }
        if ( infoA._bInput == infoB._bInput )
        {
            outReason = infoA._bInput ? SW_LOCKEY( "EdCommon", "GraphLinkBothInputs" ) : SW_LOCKEY( "EdCommon", "GraphLinkBothOutputs" );
            return false;
        }
        const bool bTypeMatches = infoA._type == infoB._type || infoA._type == kWildcardPinType || infoB._type == kWildcardPinType;
        if ( bTypeMatches == false )
        {
            outReason = SW_LOCKEY( "EdCommon", "GraphLinkTypeMismatch" );
            return false;
        }
        outFromPin = infoA._bInput ? pinB : pinA;
        outToPin   = infoA._bInput ? pinA : pinB;
        return true;
    }

    void EditorNodeGraphRules::collectUnreachableNodes( const vector<uint32>& listNode, const vector<uint32>& listStartNode, const vector<GraphEdge>& listEdge,
                                                        vector<EditorGraphNodeIssue>& outListIssue )
    {
        outListIssue.clear();
        // 시작 노드에서 링크 방향으로 너비 우선 탐색한다. 들어오는 링크가 있어도 시작에서 이어지지 않는 섬(끊긴 순환)은 도달하지 못한다.
        // 나가는 링크 표와 도달 집합을 먼저 지어 노드 · 링크 수에 비례하게 돈다(노드마다 링크 전체를 훑으면 노드 × 링크다).
        unordered_map<uint32, vector<uint32>> mapOutgoing;
        mapOutgoing.reserve( listEdge.size() );
        for ( const GraphEdge& edge : listEdge )
        {
            mapOutgoing[edge._fromNode].push_back( edge._toNode );
        }
        unordered_set<uint32> uniqueReached;
        uniqueReached.reserve( listNode.size() + listStartNode.size() );
        vector<uint32> listQueue;
        listQueue.reserve( listNode.size() );
        for ( const uint32 startNode : listStartNode )
        {
            if ( uniqueReached.insert( startNode ).second )
                listQueue.push_back( startNode );
        }
        for ( size_t cursor = 0; cursor < listQueue.size(); ++cursor )
        {
            const auto itOutgoing = mapOutgoing.find( listQueue[cursor] );
            if ( itOutgoing == mapOutgoing.end() )
                continue;
            for ( const uint32 toNode : itOutgoing->second )
            {
                if ( uniqueReached.insert( toNode ).second )
                    listQueue.push_back( toNode );
            }
        }
        for ( const uint32 nodeID : listNode )
        {
            if ( ContainerUtil::contains( uniqueReached, nodeID ) )
                continue;
            EditorGraphNodeIssue issue{};
            issue._nodeID  = nodeID;
            issue._message = SW_LOCKEY( "EdCommon", "GraphNodeUnreachable" );
            outListIssue.push_back( std::move( issue ) );
        }
    }

    void EditorGraphNodeIDTable::reset()
    {
        _listName.clear();
        _listID.clear();
        _nextID = 1;
    }

    void EditorGraphNodeIDTable::rebuild( const vector<string_view>& listName )
    {
        vector<string> listOldName = std::move( _listName );
        vector<uint32> listOldID   = std::move( _listID );
        _listName.assign( listName.begin(), listName.end() );
        _listID.assign( listName.size(), 0 );
        // 이름 → 옛 id 더미. 옛 순서 역순으로 쌓아 `pop_back` 이 같은 이름의 가장 앞 id 를 주고, 받은 id 는 빠져 같은 이름이 둘이어도 한 번만 준다.
        // 노드 수 × 옛 노드 수 문자열 비교를 노드 수에 비례하는 조회로 바꾼다.
        unordered_map<string_view, vector<uint32>> mapOldID;
        mapOldID.reserve( listOldName.size() );
        for ( size_t oldIndex = listOldName.size(); oldIndex > 0; --oldIndex )
        {
            if ( listOldID[oldIndex - 1] != 0 )
                mapOldID[string_view{ listOldName[oldIndex - 1] }].push_back( listOldID[oldIndex - 1] );
        }
        for ( size_t nodeIndex = 0; nodeIndex < listName.size(); ++nodeIndex )
        {
            const auto itOld = mapOldID.find( listName[nodeIndex] );
            if ( itOld != mapOldID.end() && itOld->second.empty() == false )
            {
                _listID[nodeIndex] = itOld->second.back();
                itOld->second.pop_back();
            }
            if ( _listID[nodeIndex] == 0 )
                _listID[nodeIndex] = _nextID++;
        }
    }

    void EditorGraphNodeIDTable::rename( string_view oldName, string_view newName )
    {
        for ( string& name : _listName )
        {
            if ( name == oldName )
            {
                name = string( newName );
                return;
            }
        }
    }

    uint32 EditorGraphNodeIDTable::getID( uint32 nodeIndex ) const
    {
        SW_ASSERT( nodeIndex < _listID.size() ); // 모델이 노드 목록을 바꿀 때마다 `rebuild` 한다
        return _listID[nodeIndex];
    }

    optional<uint32> EditorGraphNodeIDTable::findIndex( uint32 nodeID ) const
    {
        if ( nodeID == 0 )
            return nullopt;
        return VectorUtil::findIndex<uint32>( _listID, nodeID );
    }

    bool EditorNodeGraphRules::alignNodes( vector<EditorGraphNodeRect>& inoutListRect, EditorGraphAlign align )
    {
        const bool bDistribute = align == EditorGraphAlign::DistributeHorizontal || align == EditorGraphAlign::DistributeVertical;
        if ( inoutListRect.size() < ( bDistribute ? 3u : 2u ) || align == EditorGraphAlign::Count )
            return false;
        float2 boundsMin = inoutListRect[0]._position;
        float2 boundsMax = inoutListRect[0]._position + inoutListRect[0]._size;
        expandNodeBounds( inoutListRect, boundsMin, boundsMax );
        const float2 center = ( boundsMin + boundsMax ) * 0.5f;
        if ( bDistribute == false )
        {
            for ( EditorGraphNodeRect& rect : inoutListRect )
            {
                if ( align == EditorGraphAlign::Left )
                    rect._position._x = boundsMin._x;
                else if ( align == EditorGraphAlign::Top )
                    rect._position._y = boundsMin._y;
                else if ( align == EditorGraphAlign::CenterHorizontal )
                    rect._position._x = center._x - rect._size._x * 0.5f;
                else
                    rect._position._y = center._y - rect._size._y * 0.5f;
            }
            return true;
        }
        // 나누기: 축 위 순서로 줄 세우고 양 끝을 둔 채 빈칸을 고르게 나눈다.
        const bool     bHorizontal = align == EditorGraphAlign::DistributeHorizontal;
        vector<uint32> listOrder;
        float32        totalSize = 0.0f;
        for ( uint32 index = 0; index < static_cast<uint32>( inoutListRect.size() ); ++index )
        {
            listOrder.push_back( index );
            totalSize += bHorizontal ? inoutListRect[index]._size._x : inoutListRect[index]._size._y;
        }
        VectorUtil::sort( listOrder, [&inoutListRect, bHorizontal]( uint32 a, uint32 b )
        { return bHorizontal ? inoutListRect[a]._position._x < inoutListRect[b]._position._x : inoutListRect[a]._position._y < inoutListRect[b]._position._y; } );
        const float32 span   = bHorizontal ? boundsMax._x - boundsMin._x : boundsMax._y - boundsMin._y;
        const float32 gap    = ( span - totalSize ) / static_cast<float32>( listOrder.size() - 1 );
        float32       cursor = bHorizontal ? boundsMin._x : boundsMin._y;
        for ( const uint32 index : listOrder )
        {
            EditorGraphNodeRect& rect = inoutListRect[index];
            if ( bHorizontal )
                rect._position._x = cursor;
            else
                rect._position._y = cursor;
            cursor += ( bHorizontal ? rect._size._x : rect._size._y ) + gap;
        }
        return true;
    }

    bool EditorNodeGraphRules::fitMinimap( const vector<EditorGraphNodeRect>& listRect, const float2& viewMin, const float2& viewMax, const float2& mapSize,
                                           GraphMinimapTransform& outTransform )
    {
        if ( mapSize._x <= 0.0f || mapSize._y <= 0.0f )
            return false;
        float2 boundsMin = viewMin;
        float2 boundsMax = viewMax;
        expandNodeBounds( listRect, boundsMin, boundsMax );
        const float2 extent = boundsMax - boundsMin;
        if ( extent._x <= 0.0f || extent._y <= 0.0f )
            return false;
        outTransform._scale        = MathUtil::min( mapSize._x / extent._x, mapSize._y / extent._y );
        outTransform._canvasOrigin = boundsMin;
        outTransform._mapOffset    = ( mapSize - extent * outTransform._scale ) * 0.5f; // 남는 쪽은 가운데로
        return true;
    }

    float2 EditorNodeGraphRules::canvasToMinimap( const GraphMinimapTransform& transform, const float2& canvasPoint )
    {
        return ( canvasPoint - transform._canvasOrigin ) * transform._scale + transform._mapOffset;
    }

    float2 EditorNodeGraphRules::minimapToCanvas( const GraphMinimapTransform& transform, const float2& mapPoint )
    {
        if ( transform._scale <= 0.0f )
            return transform._canvasOrigin;
        return ( mapPoint - transform._mapOffset ) * ( 1.0f / transform._scale ) + transform._canvasOrigin;
    }

    vector<uint32> EditorNodeGraphRules::collectEditTargets( const vector<EditorGraphNodeRect>& listRect, const unordered_set<uint32>& uniqueSelected, uint32 commentNodeIDBase )
    {
        vector<EditorGraphNodeRect> listSelectedComment;
        for ( const EditorGraphNodeRect& rect : listRect )
        {
            if ( rect._nodeID > commentNodeIDBase && ContainerUtil::contains( uniqueSelected, rect._nodeID ) )
                listSelectedComment.push_back( rect );
        }
        vector<uint32> listTarget;
        for ( const EditorGraphNodeRect& rect : listRect )
        {
            if ( rect._nodeID > commentNodeIDBase )
                continue;
            const bool bInsideComment = ContainerUtil::containsIf( listSelectedComment, [&rect]( const EditorGraphNodeRect& comment )
            {
                const bool bInsideX = rect._position._x >= comment._position._x && rect._position._x + rect._size._x <= comment._position._x + comment._size._x;
                const bool bInsideY = rect._position._y >= comment._position._y && rect._position._y + rect._size._y <= comment._position._y + comment._size._y;
                return bInsideX && bInsideY;
            } );
            if ( bInsideComment || ContainerUtil::contains( uniqueSelected, rect._nodeID ) )
                listTarget.push_back( rect._nodeID );
        }
        return listTarget;
    }

    optional<uint32> EditorNodeGraphRules::findAssetNodeType( const vector<EditorGraphAssetNodeRule>& listRule, string_view assetPath )
    {
        if ( assetPath.empty() )
            return {};
        for ( const EditorGraphAssetNodeRule& rule : listRule )
        {
            if ( rule._pExtension != nullptr && PathUtil::hasExtension( assetPath, rule._pExtension ) )
                return rule._typeID;
        }
        return {};
    }

    optional<uint32> EditorNodeGraphRules::findNearestNode( const vector<EditorGraphNodeRect>& listRect, const float2& canvasPoint )
    {
        optional<uint32> nearestID;
        float32          nearestDist = 0.0f;
        for ( const EditorGraphNodeRect& rect : listRect )
        {
            const float2  delta = rect._position + rect._size * 0.5f - canvasPoint;
            const float32 dist  = delta._x * delta._x + delta._y * delta._y;
            if ( nearestID.has_value() && dist >= nearestDist )
                continue;
            nearestID   = rect._nodeID;
            nearestDist = dist;
        }
        return nearestID;
    }
} // namespace sw::editor
