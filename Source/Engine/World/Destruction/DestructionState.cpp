#include "pch.h"

#include "Engine/World/Destruction/DestructionState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/expected.h"
#include "Core/Container/UnionFind.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/World/Destruction/DestructionDamageEvent.h"
#include "Engine/World/Destruction/Fracture/FractureGraph.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct DestructionStateInternal
        {
            static constexpr StateFormatDesc kFormat{ "SWDS" };
            static constexpr uint32          kNoActiveNode = constant::invalid_index::kUint32;

            /** @brief 0 또는 1 인 바이트 목록을 비트로 씁니다. */
            static void writeFlagBits( BitWriter& writer, const vector<uint8>& flags )
            {
                for ( const uint8 flag : flags )
                {
                    writer.writeBits( flag != 0 ? 1u : 0u, 1 );
                }
            }

            static void readFlagBits( BitReader& reader, vector<uint8>& outFlags, size_t count )
            {
                outFlags.assign( count, SW_FALSE );
                for ( size_t index = 0; index < count; ++index )
                {
                    outFlags[index] = reader.readBits( 1 ) != 0 ? SW_TRUE : SW_FALSE;
                }
            }

            /** @brief 0 이 아닌 값만 (앞 인덱스와의 차이, 비트 그대로) 형태로 씁니다. */
            static void writeSparseFloats( BitWriter& writer, const vector<float32>& values )
            {
                uint64 count = 0;
                for ( const float32 value : values )
                {
                    count += value != 0.0f ? 1u : 0u;
                }
                writer.writeVarUint( count );
                size_t previous = 0;
                for ( size_t index = 0; index < values.size(); ++index )
                {
                    if ( values[index] == 0.0f )
                        continue;
                    writer.writeVarUint( index - previous );
                    writer.writeFloat( values[index] );
                    previous = index;
                }
            }

            [[nodiscard]] static bool readSparseFloats( BitReader& reader, vector<float32>& outValues, size_t count )
            {
                outValues.assign( count, 0.0f );
                const uint64 valueCount = reader.readVarUint();
                if ( valueCount > count )
                    return false;
                uint64 index = 0;
                for ( uint64 entry = 0; entry < valueCount; ++entry )
                {
                    // 간격은 남은 칸 안이어야 한다 — 더해 보고 비교하면 큰 간격이 uint64 를 감아 앞 칸으로 돌아온다. 첫 칸 뒤의 간격 0 은 같은 칸을 두 번 쓴 것이다.
                    const uint64 step       = reader.readVarUint();
                    const bool   bValidStep = ( entry == 0 || step > 0 ) && step < static_cast<uint64>( count ) - index;
                    if ( bValidStep == false )
                        return false;
                    index += step;
                    float32 value{ 0.0f };
                    value = reader.readFiniteFloat();
                    if ( reader.hasFailed() )
                        return false;
                    outValues[static_cast<size_t>( index )] = value;
                }
                return reader.hasFailed() == false;
            }

            /** @brief 오름차순 목록에서 값의 인덱스를 반환합니다. 없으면 비어 있습니다. */
            static optional<uint32> findSorted( const vector<uint32>& sortedList, uint32 value )
            {
                const auto iter = std::lower_bound( sortedList.begin(), sortedList.end(), value );
                if ( iter == sortedList.end() || *iter != value )
                    return nullopt;
                return static_cast<uint32>( iter - sortedList.begin() );
            }

            /** @brief 노드와 그 노드에 이번 사건이 준 변형입니다. */
            struct NodeStrain
            {
                uint32  _node;
                float32 _strain;
            };

            /** @brief 노드 번호가 더 큰가 — 이 비교의 힙은 번호가 가장 작은 노드를 먼저 낸다(퍼지는 순서가 실행마다 같다). */
            static bool isLaterNode( const NodeStrain& lhs, const NodeStrain& rhs ) { return lhs._node > rhs._node; }

            /** @brief 노드가 포함한 잎들의 이번 변형 중 가장 큰 값입니다. */
            static float32 computeMaxStrain( const FractureNode& node, const vector<float32>& leafStrains )
            {
                float32 maxStrain = 0.0f;
                for ( uint32 leaf = node._firstLeaf; leaf < node.getLeafEnd(); ++leaf )
                {
                    maxStrain = MathUtil::max( maxStrain, leafStrains[leaf] );
                }
                return maxStrain;
            }
        };
    } // namespace

    DestructionState::DestructionState()
        : _pGraph{ nullptr }
        , _profile{}
        , _gravity{ 0.0f }
        , _initialAnchors{}
        , _nodeStrains{}
        , _nodeBrokenList{}
        , _leafActiveList{}
        , _leafGroups{}
        , _leafAnchoredList{}
        , _linkStrains{}
        , _linkLoads{}
        , _linkBrokenList{}
        , _leafLinkStarts{}
        , _leafLinkIndices{}
        , _groupList{}
        , _groupIDAllocator{}
        , _eventCount{ 0 }
        , _scratchStrains{}
    {
    }

    void DestructionState::initialize( const FractureGraph& graph, const DestructionProfile& profile, float32 gravity, vector_reference<const uint8> anchoredLeaves )
    {
        _pGraph  = &graph;
        _profile = profile;
        _gravity = gravity;
        _initialAnchors.assign( graph._leafCount, SW_FALSE );
        for ( size_t leaf = 0; leaf < anchoredLeaves.size() && leaf < graph._leafCount; ++leaf )
        {
            _initialAnchors[leaf] = anchoredLeaves[leaf] != 0 ? SW_TRUE : SW_FALSE;
        }

        // 잎에서 연결로 가는 테이블(CSR)을 만든다.
        _leafLinkStarts.assign( graph._leafCount + 1, 0 );
        for ( const FractureLink& link : graph._linkList )
        {
            ++_leafLinkStarts[link._leafA + 1];
            ++_leafLinkStarts[link._leafB + 1];
        }
        for ( uint32 leaf = 0; leaf < graph._leafCount; ++leaf )
        {
            _leafLinkStarts[leaf + 1] += _leafLinkStarts[leaf];
        }
        _leafLinkIndices.assign( graph._linkList.size() * 2, 0 );
        vector<uint32> cursors( _leafLinkStarts.begin(), _leafLinkStarts.end() - 1 );
        for ( uint32 link = 0; link < static_cast<uint32>( graph._linkList.size() ); ++link )
        {
            _leafLinkIndices[cursors[graph._linkList[link]._leafA]++] = link;
            _leafLinkIndices[cursors[graph._linkList[link]._leafB]++] = link;
        }
        reset();
    }

    void DestructionState::reset()
    {
        if ( _pGraph == nullptr )
            return;
        const FractureGraph& graph = *_pGraph;
        const uint32         root  = graph.getRootNode();
        _nodeStrains.assign( graph._nodes.size(), 0.0f );
        _nodeBrokenList.assign( graph._nodes.size(), SW_FALSE );
        _leafActiveList.assign( graph._leafCount, root );
        _leafGroups.assign( graph._leafCount, 1 );
        _leafAnchoredList = _initialAnchors;
        _linkStrains.assign( graph._linkList.size(), 0.0f );
        _linkLoads.assign( graph._linkList.size(), 0.0f );
        _linkBrokenList.assign( graph._linkList.size(), SW_FALSE );
        _groupList.clear();
        DestructionGroup group;
        group._nodes.push_back( root );
        group._id        = 1;
        group._parentID  = 0;
        group._leafCount = graph._leafCount;
        for ( const uint8 bAnchored : _leafAnchoredList )
        {
            group._bAnchored = ( group._bAnchored == SW_TRUE || bAnchored != SW_FALSE ) ? SW_TRUE : SW_FALSE;
        }
        _groupList.push_back( std::move( group ) );
        _groupIDAllocator.restore( 2 );
        _eventCount = 0;
    }

    vector_reference<const uint32> DestructionState::getLeafLinks( uint32 leaf ) const
    {
        return vector_reference<const uint32>{ _leafLinkIndices.data() + _leafLinkStarts[leaf], _leafLinkStarts[leaf + 1] - _leafLinkStarts[leaf] };
    }

    const DestructionGroup* DestructionState::findGroup( uint32 groupID ) const
    {
        const optional<uint32> index = findGroupIndex( groupID );
        return index.has_value() ? &_groupList[*index] : nullptr;
    }

    optional<uint32> DestructionState::findGroupIndex( uint32 groupID ) const
    {
        const auto found = VectorUtil::lowerBoundBy<&DestructionGroup::_id>( _groupList, groupID );
        if ( found == _groupList.end() || found->_id != groupID )
            return nullopt;
        return static_cast<uint32>( found - _groupList.begin() );
    }

    bool DestructionState::hasAnchoredLeaf( uint32 node ) const
    {
        const FractureNode& data = _pGraph->_nodes[node];
        for ( uint32 leaf = data._firstLeaf; leaf < data.getLeafEnd(); ++leaf )
        {
            if ( _leafAnchoredList[leaf] != SW_FALSE )
                return true;
        }
        return false;
    }

    void DestructionState::openNode( uint32 node, DestructionChange& outChange )
    {
        const FractureGraph& graph = *_pGraph;
        _nodeBrokenList[node]      = SW_TRUE;
        ++outChange._brokenNodeCount;
        for ( const uint32 child : graph.getChildren( node ) )
        {
            const FractureNode& childData = graph._nodes[child];
            for ( uint32 leaf = childData._firstLeaf; leaf < childData.getLeafEnd(); ++leaf )
            {
                _leafActiveList[leaf] = child;
            }
        }
        // 그 그룹의 노드 목록에서 갈라진 노드를 자식들로 바꾼다.
        const optional<uint32> groupIndex = findGroupIndex( _leafGroups[graph._nodes[node]._firstLeaf] );
        if ( groupIndex.has_value() == false )
            return;
        vector<uint32>& nodes = _groupList[*groupIndex]._nodes;
        const auto      iter  = std::lower_bound( nodes.begin(), nodes.end(), node );
        if ( iter != nodes.end() && *iter == node )
            nodes.erase( iter );
        for ( const uint32 child : graph.getChildren( node ) )
        {
            nodes.insert( std::lower_bound( nodes.begin(), nodes.end(), child ), child );
        }
    }

    void DestructionState::severLeaf( uint32 leaf, DestructionChange& outChange )
    {
        for ( const uint32 link : getLeafLinks( leaf ) )
        {
            if ( _linkBrokenList[link] != SW_FALSE )
                continue;
            _linkBrokenList[link] = SW_TRUE;
            ++outChange._brokenLinkCount;
        }
        _leafAnchoredList[leaf] = SW_FALSE;
        _nodeBrokenList[leaf]   = SW_TRUE; // 잎 노드 번호는 잎 번호와 같다
    }

    bool DestructionState::breakNode( uint32 node, DestructionChange& outChange )
    {
        if ( _pGraph == nullptr || node >= _pGraph->_nodes.size() )
            return false;
        const FractureNode& data    = _pGraph->_nodes[node];
        const bool          bActive = _leafActiveList[data._firstLeaf] == node;
        if ( data.isLeaf() || bActive == false )
            return false;
        vector<uint32> dirtyList{ _leafGroups[data._firstLeaf] };
        openNode( node, outChange );
        regroup( dirtyList, outChange );
        return true;
    }

    bool DestructionState::detachLeaf( uint32 leaf, DestructionChange& outChange )
    {
        if ( _pGraph == nullptr || leaf >= _pGraph->_leafCount )
            return false;
        vector<uint32> dirtyList{ _leafGroups[leaf] };
        // 그 잎이 활성이 될 때까지 위에서부터 가른다.
        while ( _leafActiveList[leaf] != leaf )
        {
            openNode( _leafActiveList[leaf], outChange );
        }
        severLeaf( leaf, outChange );
        regroup( dirtyList, outChange );
        return true;
    }

    bool DestructionState::breakLink( uint32 link, DestructionChange& outChange )
    {
        const bool bCannotBreakLink = _pGraph == nullptr || link >= _pGraph->_linkList.size() || _linkBrokenList[link] != SW_FALSE;
        if ( bCannotBreakLink )
            return false;
        const FractureLink& data = _pGraph->_linkList[link];
        if ( _leafActiveList[data._leafA] == _leafActiveList[data._leafB] )
            return false;
        _linkBrokenList[link] = SW_TRUE;
        ++outChange._brokenLinkCount;
        vector<uint32> dirtyList{ _leafGroups[data._leafA] };
        VectorUtil::addUnique( dirtyList, _leafGroups[data._leafB] );
        regroup( dirtyList, outChange );
        return true;
    }

    void DestructionState::splitComponents( const vector<uint32>& nodes, vector<vector<uint32>>& outComponents ) const
    {
        outComponents.clear();
        const FractureGraph& graph = *_pGraph;
        UnionFind            components( static_cast<uint32>( nodes.size() ) );
        for ( uint32 index = 0; index < static_cast<uint32>( nodes.size() ); ++index )
        {
            const FractureNode& data = graph._nodes[nodes[index]];
            for ( uint32 leaf = data._firstLeaf; leaf < data.getLeafEnd(); ++leaf )
            {
                for ( const uint32 link : getLeafLinks( leaf ) )
                {
                    if ( _linkBrokenList[link] != SW_FALSE )
                        continue;
                    const FractureLink&    linkData = graph._linkList[link];
                    const uint32           other    = linkData._leafA == leaf ? linkData._leafB : linkData._leafA;
                    const optional<uint32> otherAt  = DestructionStateInternal::findSorted( nodes, _leafActiveList[other] );
                    if ( otherAt.has_value() && *otherAt != index )
                        components.unite( index, *otherAt );
                }
            }
        }
        // 덩어리 순서는 가장 작은 노드 순이다(노드 목록이 오름차순이므로 루트가 가장 작은 인덱스다).
        vector<int32> componentsOfRoot( nodes.size(), constant::invalid_index::kInt32 );
        for ( uint32 index = 0; index < static_cast<uint32>( nodes.size() ); ++index )
        {
            const uint32 root = components.findRoot( index );
            if ( componentsOfRoot[root] < 0 )
            {
                componentsOfRoot[root] = static_cast<int32>( outComponents.size() );
                outComponents.push_back( vector<uint32>{} );
            }
            outComponents[static_cast<size_t>( componentsOfRoot[root] )].push_back( nodes[index] );
        }
    }

    void DestructionState::computeOverloadGraph( const vector<uint32>& nodes, OverloadGraph& outGraph ) const
    {
        const FractureGraph& graph     = *_pGraph;
        const uint32         nodeCount = static_cast<uint32>( nodes.size() );
        outGraph._neighbors.assign( nodeCount, vector<OverloadNeighbor>{} );
        outGraph._pairLinks.clear();
        outGraph._pairCapacities.clear();
        for ( uint32 index = 0; index < nodeCount; ++index )
        {
            const FractureNode& data = graph._nodes[nodes[index]];
            for ( uint32 leaf = data._firstLeaf; leaf < data.getLeafEnd(); ++leaf )
            {
                for ( const uint32 link : getLeafLinks( leaf ) )
                {
                    const FractureLink& linkData = graph._linkList[link];
                    if ( _linkBrokenList[link] != SW_FALSE || linkData._leafA != leaf )
                        continue;
                    const optional<uint32> otherAt = DestructionStateInternal::findSorted( nodes, _leafActiveList[linkData._leafB] );
                    if ( otherAt.has_value() == false || *otherAt == index )
                        continue;
                    const uint32 other = *otherAt;
                    uint32       pair  = constant::invalid_index::kUint32;
                    for ( const OverloadNeighbor& neighbor : outGraph._neighbors[index] )
                    {
                        if ( neighbor._other == other )
                            pair = neighbor._pairIndex;
                    }
                    if ( pair == constant::invalid_index::kUint32 )
                    {
                        pair = static_cast<uint32>( outGraph._pairLinks.size() );
                        outGraph._pairLinks.push_back( vector<uint32>{} );
                        outGraph._pairCapacities.push_back( 0.0f );
                        outGraph._neighbors[index].push_back( OverloadNeighbor{ other, 0.0f, pair } );
                        outGraph._neighbors[other].push_back( OverloadNeighbor{ index, 0.0f, pair } );
                    }
                    outGraph._pairLinks[pair].push_back( link );
                    outGraph._pairCapacities[pair] += linkData._area * _profile._link._supportStrength;
                }
            }
        }
        for ( vector<OverloadNeighbor>& list : outGraph._neighbors )
        {
            for ( OverloadNeighbor& neighbor : list )
            {
                neighbor._capacity = outGraph._pairCapacities[neighbor._pairIndex];
            }
            VectorUtil::sort( list, []( const OverloadNeighbor& lhs, const OverloadNeighbor& rhs )
            { return lhs._other < rhs._other; } );
        }
    }

    void DestructionState::measureAnchorDepth( const vector<uint32>& nodes, const OverloadGraph& graph, vector<uint32>& outDepths, vector<uint32>& outQueues ) const
    {
        const uint32 nodeCount = static_cast<uint32>( nodes.size() );
        outDepths.assign( nodeCount, constant::invalid_index::kUint32 );
        outQueues.clear();
        for ( uint32 index = 0; index < nodeCount; ++index )
        {
            if ( hasAnchoredLeaf( nodes[index] ) )
            {
                outDepths[index] = 0;
                outQueues.push_back( index );
            }
        }
        for ( size_t cursor = 0; cursor < outQueues.size(); ++cursor )
        {
            const uint32 current = outQueues[cursor];
            for ( const OverloadNeighbor& neighbor : graph._neighbors[current] )
            {
                if ( outDepths[neighbor._other] != constant::invalid_index::kUint32 )
                    continue;
                outDepths[neighbor._other] = outDepths[current] + 1;
                outQueues.push_back( neighbor._other );
            }
        }
    }

    bool DestructionState::spreadLoad( const vector<uint32>& nodes, const OverloadGraph& graph, const vector<uint32>& depths, const vector<uint32>& queues,
                                       DestructionChange& outChange )
    {
        const FractureGraph& fractureGraph = *_pGraph;
        vector<float32>      incomingList( nodes.size(), 0.0f );
        bool                 bBroke = false;
        for ( size_t order = queues.size(); order > 0; --order )
        {
            const uint32 current = queues[order - 1];
            if ( depths[current] == 0 )
                continue;
            const float32 load          = fractureGraph._nodes[nodes[current]]._volume * _profile._root._density * _gravity + incomingList[current];
            float32       totalCapacity = 0.0f;
            for ( const OverloadNeighbor& neighbor : graph._neighbors[current] )
            {
                if ( depths[neighbor._other] < depths[current] )
                    totalCapacity += neighbor._capacity;
            }
            if ( totalCapacity <= 0.0f )
                continue;
            for ( const OverloadNeighbor& neighbor : graph._neighbors[current] )
            {
                if ( depths[neighbor._other] >= depths[current] )
                    continue;
                const float32 share = load * neighbor._capacity / totalCapacity;
                incomingList[neighbor._other] += share;
                for ( const uint32 link : graph._pairLinks[neighbor._pairIndex] )
                {
                    _linkLoads[link] = share;
                }
                if ( share <= neighbor._capacity )
                    continue;
                for ( const uint32 link : graph._pairLinks[neighbor._pairIndex] )
                {
                    if ( _linkBrokenList[link] != SW_FALSE )
                        continue;
                    _linkBrokenList[link] = SW_TRUE;
                    ++outChange._brokenLinkCount;
                    ++outChange._overloadedLinkCount;
                }
                bBroke = true;
            }
        }
        return bBroke;
    }

    bool DestructionState::breakOverloadedLinks( const vector<uint32>& nodes, DestructionChange& outChange )
    {
        OverloadGraph graph;
        computeOverloadGraph( nodes, graph );
        vector<uint32> depths;
        vector<uint32> queues;
        measureAnchorDepth( nodes, graph, depths, queues );
        return spreadLoad( nodes, graph, depths, queues, outChange );
    }

    void DestructionState::regroup( vector<uint32>& inoutDirtyGroupIDs, DestructionChange& outChange )
    {
        VectorUtil::sort( inoutDirtyGroupIDs );
        vector<DestructionGroup> newGroups;
        for ( const uint32 groupID : inoutDirtyGroupIDs )
        {
            const optional<uint32> groupIndex = findGroupIndex( groupID );
            if ( groupIndex.has_value() == false )
                continue;
            const DestructionGroup old = _groupList[*groupIndex];
            vector<vector<uint32>> componentList;
            splitComponents( old._nodes, componentList );
            // 붙은 덩어리는 무게로 끊길 수 있다. 끊기면 다시 나누고 지지를 다시 계산한다. 나누기가 끊은 뒤에 오므로 상한에 닿은 회차의 끊김도 그룹에 반영된다.
            for ( uint32 pass = 0; pass < kMaxSupportPass; ++pass )
            {
                bool bBroke = false;
                for ( const vector<uint32>& componentNodes : componentList )
                {
                    bool bAnchored = false;
                    for ( const uint32 node : componentNodes )
                    {
                        bAnchored = bAnchored || hasAnchoredLeaf( node );
                    }
                    if ( bAnchored && breakOverloadedLinks( componentNodes, outChange ) )
                        bBroke = true;
                }
                if ( bBroke == false )
                    break;
                splitComponents( old._nodes, componentList );
            }

            vector<DestructionGroup> parts;
            for ( vector<uint32>& componentNodes : componentList )
            {
                DestructionGroup part;
                part._nodes    = std::move( componentNodes );
                part._parentID = old._id;
                for ( const uint32 node : part._nodes )
                {
                    part._leafCount += _pGraph->_nodes[node]._leafCount;
                    if ( hasAnchoredLeaf( node ) )
                        part._bAnchored = SW_TRUE;
                }
                parts.push_back( std::move( part ) );
            }
            // 한 덩어리 그대로면(묶음이 갈라졌을 뿐이면) 번호를 유지한다. 바디도 렌더링도 바뀌지 않는다.
            if ( parts.size() == 1 && parts[0]._bAnchored == old._bAnchored )
            {
                DestructionGroup& kept = _groupList[*groupIndex];
                kept._nodes            = std::move( parts[0]._nodes );
                continue;
            }
            outChange._removedGroups.push_back( old._id );
            VectorUtil::removeAt( _groupList, static_cast<size_t>( *groupIndex ) );
            for ( DestructionGroup& part : parts )
            {
                newGroups.push_back( std::move( part ) );
            }
        }
        for ( DestructionGroup& group : newGroups )
        {
            group._id = _groupIDAllocator.allocate();
            for ( const uint32 node : group._nodes )
            {
                const FractureNode& data = _pGraph->_nodes[node];
                for ( uint32 leaf = data._firstLeaf; leaf < data.getLeafEnd(); ++leaf )
                {
                    _leafGroups[leaf] = group._id;
                }
            }
            outChange._createdGroups.push_back( group._id );
            _groupList.push_back( std::move( group ) );
        }
    }

    float32 DestructionState::computeGroupMass( const DestructionGroup& group, float3& outCenter ) const
    {
        float32 volume = 0.0f;
        float3  moment{};
        for ( const uint32 node : group._nodes )
        {
            const FractureNode& data = _pGraph->_nodes[node];
            volume += data._volume;
            moment += data._centroid * data._volume;
        }
        outCenter = volume > 0.0f ? moment / volume : float3{};
        return volume * _profile._root._density;
    }

    uint64 DestructionState::computeStateHash() const
    {
        Hasher builder;
        builder.add( _gravity );
        for ( size_t node = 0; node < _nodeStrains.size(); ++node )
        {
            builder.add( _nodeStrains[node] );
            builder.add( _nodeBrokenList[node] );
        }
        for ( size_t link = 0; link < _linkStrains.size(); ++link )
        {
            builder.add( _linkStrains[link] );
            builder.add( _linkBrokenList[link] );
        }
        for ( const uint8 bAnchored : _leafAnchoredList )
        {
            builder.add( bAnchored );
        }
        builder.add( _eventCount );
        builder.add( _groupIDAllocator.getNextValue() ); // 스냅숏이 싣는 다음 그룹 번호다 — 어긋나면 다음 분리부터 그룹 id 가 갈린다
        for ( const DestructionGroup& group : _groupList )
        {
            builder.add( group._id );
            builder.add( group._bAnchored );
            builder.add( static_cast<uint32>( group._nodes.size() ) ); // 이웃 묶음의 마디와 경계가 섞이지 않게
            for ( const uint32 node : group._nodes )
            {
                builder.add( node );
            }
        }
        return builder.finish();
    }

    void DestructionState::writeSnapshot( vector<uint8>& outBytes ) const
    {
        using Internal = DestructionStateInternal;
        BitWriter writer;
        Internal::kFormat.write( writer );
        writer.writeFloat( _gravity );
        writer.writeVarUint( _nodeBrokenList.size() );
        writer.writeVarUint( _linkBrokenList.size() );
        writer.writeVarUint( _leafAnchoredList.size() );
        writer.writeVarUint( _eventCount );
        writer.writeVarUint( _groupIDAllocator.getNextValue() );
        Internal::writeFlagBits( writer, _nodeBrokenList );
        Internal::writeFlagBits( writer, _linkBrokenList );
        Internal::writeFlagBits( writer, _leafAnchoredList );
        Internal::writeSparseFloats( writer, _nodeStrains );
        Internal::writeSparseFloats( writer, _linkStrains );
        writer.writeVarUint( _groupList.size() );
        for ( const DestructionGroup& group : _groupList )
        {
            writer.writeVarUint( group._id );
            writer.writeVarUint( group._parentID );
            writer.writeBits( group._bAnchored == SW_TRUE ? 1u : 0u, 1 );
            writer.writeVarUint( group._nodes.size() );
            uint32 previous = 0;
            for ( const uint32 node : group._nodes )
            {
                writer.writeVarUint( node - previous ); // 활성 노드는 오름차순
                previous = node;
            }
        }
        outBytes = writer.releaseBytes();
    }

    bool DestructionState::readSnapshot( const uint8* pData, size_t size )
    {
        using Internal                = DestructionStateInternal;
        const bool bInvalidStateBytes = _pGraph == nullptr || pData == nullptr || size == 0 || size > static_cast<size_t>( MathUtil::kMaxInt32 );
        if ( bInvalidStateBytes )
            return false;
        const FractureGraph& graph = *_pGraph;
        BitReader            reader( pData, static_cast<int32>( size ) );
        if ( Internal::kFormat.check( reader ).has_value() == false )
            return false;
        // 중력이 다르면 같은 사건열이 다른 붕괴를 낸다. 받은 변형을 이 상태의 중력으로 이어 가면 해시가 곧 갈라진다.
        const float32 gravity = reader.readFiniteFloat();
        if ( reader.hasFailed() || gravity != _gravity )
            return false;
        const uint64 nodeCount           = reader.readVarUint();
        const uint64 linkCount           = reader.readVarUint();
        const uint64 leafCount           = reader.readVarUint();
        const bool   bGraphShapeMismatch = nodeCount != graph._nodes.size() || linkCount != graph._linkList.size() || leafCount != graph._leafCount;
        if ( bGraphShapeMismatch )
            return false;
        const uint32 eventCount  = reader.readVarUint<uint32>();
        const uint32 nextGroupID = reader.readVarUint<uint32>();
        if ( nextGroupID == 0 ) // 0 은 무효 번호라 다음 값이 될 수 없다
            return false;

        vector<uint8>   nodeBrokenList;
        vector<uint8>   linkBrokenList;
        vector<uint8>   leafAnchoredList;
        vector<float32> nodeStrains;
        vector<float32> linkStrains;
        Internal::readFlagBits( reader, nodeBrokenList, graph._nodes.size() );
        Internal::readFlagBits( reader, linkBrokenList, graph._linkList.size() );
        Internal::readFlagBits( reader, leafAnchoredList, graph._leafCount );
        const bool bNodeStrainRead = Internal::readSparseFloats( reader, nodeStrains, graph._nodes.size() );
        const bool bLinkStrainRead = Internal::readSparseFloats( reader, linkStrains, graph._linkList.size() );
        if ( bNodeStrainRead == false || bLinkStrainRead == false )
            return false;

        // 그룹: 활성 노드가 잎을 하나씩 정확히 덮어야 한다.
        const uint64 groupCount = reader.readVarUint();
        if ( groupCount == 0 || groupCount > graph._nodes.size() )
            return false;
        vector<DestructionGroup> groups;
        vector<uint32>           leafActiveList( graph._leafCount, Internal::kNoActiveNode );
        vector<uint32>           leafGroups( graph._leafCount, 0 );
        uint32                   previousGroupID = 0;
        for ( uint64 groupIndex = 0; groupIndex < groupCount; ++groupIndex )
        {
            DestructionGroup group;
            group._id                = reader.readVarUint<uint32>();
            group._parentID          = reader.readVarUint<uint32>();
            group._bAnchored         = reader.readBits( 1 ) != 0 ? SW_TRUE : SW_FALSE;
            const uint64 activeCount = reader.readVarUint();
            // 그룹 찾기는 번호 오름차순에 기대므로(`findGroupIndex`) 그 순서가 아니면 받지 않는다. 번호 0 도 여기서 걸린다.
            const bool bBadGroup = reader.hasFailed() || activeCount == 0 || activeCount > graph._nodes.size() || group._id <= previousGroupID || group._id >= nextGroupID;
            if ( bBadGroup )
                return false;
            previousGroupID = group._id;
            uint64 node     = 0;
            for ( uint64 entry = 0; entry < activeCount; ++entry )
            {
                // 활성 노드도 오름차순이다(`openNode` · `splitComponents` 의 이분 탐색). 더해 보고 비교하면 큰 간격이 uint64 를 감아 앞 노드로 돌아온다.
                const uint64 step       = reader.readVarUint();
                const bool   bValidStep = ( entry == 0 || step > 0 ) && step < static_cast<uint64>( graph._nodes.size() ) - node;
                if ( bValidStep == false || reader.hasFailed() )
                    return false;
                node += step;
                const FractureNode& data = graph._nodes[static_cast<size_t>( node )];
                for ( uint32 leaf = data._firstLeaf; leaf < data.getLeafEnd(); ++leaf )
                {
                    if ( leaf >= graph._leafCount || leafActiveList[leaf] != Internal::kNoActiveNode )
                        return false;
                    leafActiveList[leaf] = static_cast<uint32>( node );
                    leafGroups[leaf]     = group._id;
                }
                group._leafCount += data._leafCount;
                group._nodes.push_back( static_cast<uint32>( node ) );
            }
            groups.push_back( std::move( group ) );
        }
        if ( reader.hasFailed() )
            return false;
        for ( const uint32 active : leafActiveList )
        {
            if ( active == Internal::kNoActiveNode )
                return false;
        }

        _nodeBrokenList   = std::move( nodeBrokenList );
        _linkBrokenList   = std::move( linkBrokenList );
        _leafAnchoredList = std::move( leafAnchoredList );
        _nodeStrains      = std::move( nodeStrains );
        _linkStrains      = std::move( linkStrains );
        _linkLoads.assign( graph._linkList.size(), 0.0f );
        _leafActiveList = std::move( leafActiveList );
        _leafGroups     = std::move( leafGroups );
        _groupList      = std::move( groups );
        _groupIDAllocator.restore( nextGroupID );
        _eventCount = eventCount;
        return true;
    }

    bool DestructionState::applyDamage( const DestructionDamageEvent& event, DestructionChange& outChange )
    {
        using Internal = DestructionStateInternal;
        // NaN 변형은 `<= 0` 거름과 `after < threshold` 를 모두 지나 노드를 가르고 `_nodeStrains` 에 영구히 남는다.
        if ( _pGraph == nullptr || event.isFinite() == false )
            return false;
        const FractureGraph& graph = *_pGraph;
        ++_eventCount;
        vector<DestructionLeafStrain> leafStrains;
        DestructionDamageEvent::computeLeafStrain( graph, event, _leafGroups, leafStrains );
        if ( leafStrains.empty() )
            return false;
        _scratchStrains.assign( graph._leafCount, 0.0f );
        vector<uint32>        dirtyGroups; // 처음 닿은 순서 — 다시 묶는 순서가 실행마다 같다
        unordered_set<uint32> dirtyGroupSet;
        for ( const DestructionLeafStrain& entry : leafStrains )
        {
            _scratchStrains[entry._leaf] = entry._strain;
            const uint32 groupID         = _leafGroups[entry._leaf];
            if ( dirtyGroupSet.insert( groupID ).second )
                dirtyGroups.push_back( groupID );
        }
        const uint32 brokenNodeBefore = outChange._brokenNodeCount;
        const uint32 brokenLinkBefore = outChange._brokenLinkCount;

        // 활성 노드마다 그 잎들의 최대 변형을 노드 번호 순으로 쌓고, 갈라지면 넘친 비율만큼 자식에게 넘긴다.
        vector<Internal::NodeStrain>  queues; // 노드 번호가 가장 작은 것이 앞인 힙(`Internal::isLaterNode`)
        unordered_map<uint32, uint32> nodeToQueueIndex;
        for ( const DestructionLeafStrain& entry : leafStrains )
        {
            const uint32 node     = _leafActiveList[entry._leaf];
            const auto   inserted = nodeToQueueIndex.try_emplace( node, static_cast<uint32>( queues.size() ) );
            if ( inserted.second )
            {
                queues.push_back( Internal::NodeStrain{ node, entry._strain } );
                continue;
            }
            Internal::NodeStrain& queued = queues[inserted.first->second];
            queued._strain               = MathUtil::max( queued._strain, entry._strain );
        }
        std::make_heap( queues.begin(), queues.end(), &Internal::isLaterNode );
        while ( queues.empty() == false )
        {
            std::pop_heap( queues.begin(), queues.end(), &Internal::isLaterNode );
            const Internal::NodeStrain current = queues.back();
            queues.pop_back();
            const FractureNode& data      = graph._nodes[current._node];
            const float32       threshold = _profile.getStrainThreshold( data._depth );
            const float32       after     = _nodeStrains[current._node] + current._strain;
            _nodeStrains[current._node]   = after;
            if ( after < threshold || _nodeBrokenList[current._node] != SW_FALSE )
                continue;
            if ( data.isLeaf() )
            {
                ++outChange._brokenNodeCount;
                severLeaf( current._node, outChange );
                continue;
            }
            const float32 excess = MathUtil::clamp( ( after - threshold ) / current._strain, 0.0f, 1.0f );
            openNode( current._node, outChange );
            if ( excess <= 0.0f )
                continue;
            for ( const uint32 child : graph.getChildren( current._node ) )
            {
                const float32 childStrain = Internal::computeMaxStrain( graph._nodes[child], _scratchStrains ) * excess;
                if ( childStrain > 0.0f )
                {
                    queues.push_back( Internal::NodeStrain{ child, childStrain } );
                    std::push_heap( queues.begin(), queues.end(), &Internal::isLaterNode );
                }
            }
        }

        // 연결: 활성 노드가 서로 다른 두 잎 사이만, 두 잎 변형의 평균을 쌓는다(연결 번호 순으로 한 번씩).
        vector<uint32> touchedLinks;
        for ( const DestructionLeafStrain& entry : leafStrains )
        {
            for ( const uint32 link : getLeafLinks( entry._leaf ) )
            {
                touchedLinks.push_back( link );
            }
        }
        VectorUtil::sortUnique( touchedLinks );
        for ( const uint32 link : touchedLinks )
        {
            const FractureLink& data = graph._linkList[link];
            if ( _linkBrokenList[link] != SW_FALSE || _leafActiveList[data._leafA] == _leafActiveList[data._leafB] )
                continue;
            _linkStrains[link] += 0.5f * ( _scratchStrains[data._leafA] + _scratchStrains[data._leafB] );
            if ( _linkStrains[link] < data._area * _profile._link._strength )
                continue;
            _linkBrokenList[link] = SW_TRUE;
            ++outChange._brokenLinkCount;
            const uint32 otherGroup = _leafGroups[data._leafB];
            if ( dirtyGroupSet.insert( otherGroup ).second )
                dirtyGroups.push_back( otherGroup );
        }

        const bool bChanged = outChange._brokenNodeCount != brokenNodeBefore || outChange._brokenLinkCount != brokenLinkBefore;
        if ( bChanged )
            regroup( dirtyGroups, outChange );
        return bChanged;
    }
} // namespace sw
