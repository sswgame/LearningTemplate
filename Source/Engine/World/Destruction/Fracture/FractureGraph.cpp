#include "pch.h"

#include "Engine/World/Destruction/Fracture/FractureGraph.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/UnionFind.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct FractureGraphInternal
        {
            static constexpr float32 kMinNodeMass    = 1.0e-12f;
            static constexpr float32 kMinClusterMass = 1.0e-9f;

            static constexpr uint32 kKMeansIterations = 4;

            /** @brief 만드는 동안 쓰는 노드입니다. 잎이면 `_leaf` 가 이전 잎 번호입니다. */
            struct BuildNode
            {
                vector<uint32> _listChild;
                float3         _centroid{};
                float32        _volume{ 0.0f };
                uint32         _leaf{ constant::invalid_index::kUint32 };
            };

            /** @brief 자식들을 묶는 노드를 추가하고 그 번호를 반환합니다(부피 가중 중심). */
            static uint32 makeCluster( vector<BuildNode>& inoutListBuild, vector<uint32> listChild )
            {
                BuildNode cluster;
                float3    sum{};
                float32   weight = 0.0f;
                for ( const uint32 child : listChild )
                {
                    const float32 mass = MathUtil::max( inoutListBuild[child]._volume, kMinNodeMass );
                    sum += inoutListBuild[child]._centroid * mass;
                    weight += mass;
                    cluster._volume += inoutListBuild[child]._volume;
                }
                cluster._centroid  = sum / weight;
                cluster._listChild = std::move( listChild );
                inoutListBuild.push_back( std::move( cluster ) );
                return static_cast<uint32>( inoutListBuild.size() - 1 );
            }

            static void collectLeaves( const vector<BuildNode>& listBuild, uint32 node, vector<uint32>& outListLeaf )
            {
                const BuildNode& build = listBuild[node];
                if ( build._listChild.empty() )
                {
                    outListLeaf.push_back( build._leaf );
                    return;
                }
                for ( const uint32 child : build._listChild )
                {
                    collectLeaves( listBuild, child, outListLeaf );
                }
            }

            /** @brief 노드들을 @p clusterCount 개로 나눕니다(가장 먼 점 고르기와 k-평균). 결과는 묶음마다 노드 목록이며 빈 묶음은 없습니다. */
            static void partitionNodes( const vector<BuildNode>& listBuild, const vector<uint32>& listCurrent, uint32 clusterCount, vector<vector<uint32>>& outListGroup )
            {
                const uint32 count = static_cast<uint32>( listCurrent.size() );
                float3       weightedCenter{};
                float32      totalVolume = 0.0f;
                for ( const uint32 node : listCurrent )
                {
                    weightedCenter += listBuild[node]._centroid * listBuild[node]._volume;
                    totalVolume += listBuild[node]._volume;
                }
                weightedCenter = totalVolume > 0.0f ? weightedCenter / totalVolume : listBuild[listCurrent[0]]._centroid;

                // 가장 먼 점 고르기: 첫 시드는 무게 중심에 가장 가까운 노드다.
                vector<float3>  listSite;
                vector<float32> listNearest( count, MathUtil::kMaxFloat );
                uint32          first     = 0;
                float32         firstDist = MathUtil::kMaxFloat;
                for ( uint32 index = 0; index < count; ++index )
                {
                    const float32 distance = float3::getDistanceSquared( listBuild[listCurrent[index]]._centroid, weightedCenter );
                    if ( distance < firstDist )
                    {
                        firstDist = distance;
                        first     = index;
                    }
                }
                uint32 pick = first;
                while ( static_cast<uint32>( listSite.size() ) < clusterCount )
                {
                    const float3 site = listBuild[listCurrent[pick]]._centroid;
                    listSite.push_back( site );
                    float32 farthest = -1.0f;
                    for ( uint32 index = 0; index < count; ++index )
                    {
                        listNearest[index] = MathUtil::min( listNearest[index], float3::getDistanceSquared( listBuild[listCurrent[index]]._centroid, site ) );
                        if ( listNearest[index] > farthest )
                        {
                            farthest = listNearest[index];
                            pick     = index;
                        }
                    }
                    if ( farthest <= 0.0f )
                        break;
                }

                vector<uint32> listAssign( count, 0 );
                for ( uint32 iteration = 0; iteration < kKMeansIterations; ++iteration )
                {
                    for ( uint32 index = 0; index < count; ++index )
                    {
                        float32 best = MathUtil::kMaxFloat;
                        for ( uint32 site = 0; site < static_cast<uint32>( listSite.size() ); ++site )
                        {
                            const float32 distance = float3::getDistanceSquared( listBuild[listCurrent[index]]._centroid, listSite[site] );
                            if ( distance < best )
                            {
                                best              = distance;
                                listAssign[index] = site;
                            }
                        }
                    }
                    vector<float3>  listSum( listSite.size(), float3{} );
                    vector<float32> listWeight( listSite.size(), 0.0f );
                    for ( uint32 index = 0; index < count; ++index )
                    {
                        const BuildNode& build = listBuild[listCurrent[index]];
                        const float32    mass  = MathUtil::max( build._volume, kMinClusterMass );
                        listSum[listAssign[index]] += build._centroid * mass;
                        listWeight[listAssign[index]] += mass;
                    }
                    for ( size_t site = 0; site < listSite.size(); ++site )
                    {
                        if ( listWeight[site] > 0.0f )
                            listSite[site] = listSum[site] / listWeight[site];
                    }
                }

                outListGroup.assign( listSite.size(), vector<uint32>{} );
                for ( uint32 index = 0; index < count; ++index )
                {
                    outListGroup[listAssign[index]].push_back( listCurrent[index] );
                }
                VectorUtil::removeIf( outListGroup, []( const vector<uint32>& listGroup )
                { return listGroup.empty(); } );
            }

            /** @brief 묶음마다 연결로 이어진 덩어리로 다시 나눕니다. */
            static void splitDisconnected( const vector<BuildNode>& listBuild, const vector<FractureGraph::Link>& listLink, uint32 leafCount, vector<vector<uint32>>& inoutListGroup )
            {
                // 이전 잎에서 지금 노드 번호로 가는 매핑이다(current 안의 인덱스 대신 빌드 노드 번호를 쓴다).
                vector<uint32> listOwner( leafCount, constant::invalid_index::kUint32 );
                vector<uint32> listGroupIndex( listBuild.size(), constant::invalid_index::kUint32 );
                vector<uint32> listLeaf;
                for ( uint32 group = 0; group < static_cast<uint32>( inoutListGroup.size() ); ++group )
                {
                    for ( const uint32 node : inoutListGroup[group] )
                    {
                        listGroupIndex[node] = group;
                        listLeaf.clear();
                        collectLeaves( listBuild, node, listLeaf );
                        for ( const uint32 leaf : listLeaf )
                        {
                            listOwner[leaf] = node;
                        }
                    }
                }
                UnionFind ownerSets( static_cast<uint32>( listBuild.size() ) );
                for ( const FractureGraph::Link& link : listLink )
                {
                    const uint32 ownerA          = listOwner[link._leafA];
                    const uint32 ownerB          = listOwner[link._leafB];
                    const bool   bSkipLinkOwners = ownerA == constant::invalid_index::kUint32 || ownerB == constant::invalid_index::kUint32 || ownerA == ownerB;
                    if ( bSkipLinkOwners )
                        continue;
                    if ( listGroupIndex[ownerA] == listGroupIndex[ownerB] )
                        ownerSets.unite( ownerA, ownerB );
                }
                vector<vector<uint32>> listSplit;
                for ( const vector<uint32>& listGroup : inoutListGroup )
                {
                    vector<uint32>         listRootSeen;
                    vector<vector<uint32>> listPart;
                    for ( const uint32 node : listGroup )
                    {
                        const uint32 root = ownerSets.findRoot( node );
                        size_t       part = 0;
                        while ( part < listRootSeen.size() && listRootSeen[part] != root )
                        {
                            ++part;
                        }
                        if ( part == listRootSeen.size() )
                        {
                            listRootSeen.push_back( root );
                            listPart.push_back( vector<uint32>{} );
                        }
                        listPart[part].push_back( node );
                    }
                    for ( vector<uint32>& listPartNode : listPart )
                    {
                        listSplit.push_back( std::move( listPartNode ) );
                    }
                }
                inoutListGroup = std::move( listSplit );
            }

            /** @brief 깊이 우선 순서로 매긴 최종 노드 번호입니다. 잎은 잎 순서, 묶음은 자식이 먼저고 루트가 마지막입니다. */
            struct DepthFirstOrder
            {
                vector<uint32> _listFinalOf;      ///< 만드는 노드 번호에서 최종 노드 번호
                vector<uint32> _listClusterOrder; ///< 묶음의 뒤 순서(만드는 노드 번호)
            };

            /** @brief 아래 단계부터 노드를 묶어 올립니다. 연결로 이어진 덩어리끼리만 묶고, 루트 노드의 번호를 반환합니다. */
            static uint32 clusterLevels( vector<BuildNode>& inoutListBuild, const vector<FractureGraph::Link>& listLink, uint32 leafCount, vector_reference<const uint32> listLevelCount )
            {
                vector<uint32> listCurrent( leafCount );
                for ( uint32 leaf = 0; leaf < leafCount; ++leaf )
                {
                    listCurrent[leaf] = leaf;
                }

                for ( size_t level = listLevelCount.size(); level > 0; --level )
                {
                    const uint32 clusterCount = listLevelCount[level - 1];
                    if ( clusterCount <= 1 || clusterCount >= listCurrent.size() )
                        continue;
                    vector<vector<uint32>> listGroup;
                    partitionNodes( inoutListBuild, listCurrent, clusterCount, listGroup );
                    splitDisconnected( inoutListBuild, listLink, leafCount, listGroup );
                    vector<uint32> listNext;
                    for ( vector<uint32>& listGroupNode : listGroup )
                    {
                        if ( listGroupNode.size() == 1 )
                            listNext.push_back( listGroupNode[0] );
                        else
                            listNext.push_back( makeCluster( inoutListBuild, std::move( listGroupNode ) ) );
                    }
                    listCurrent = std::move( listNext );
                }
                return listCurrent.size() == 1 ? listCurrent[0] : makeCluster( inoutListBuild, listCurrent );
            }

            /** @brief 깊이 우선으로 잎 순서와 묶음의 뒤 순서(자식이 먼저, 루트가 마지막)를 함께 매깁니다. */
            static void orderDepthFirst( const vector<BuildNode>& listBuild, uint32 buildRoot, uint32 leafCount, vector<uint32>& outListLeafOrder, DepthFirstOrder& outOrder )
            {
                struct Frame
                {
                    uint32 _node;
                    uint32 _nextChild;
                };
                outOrder._listFinalOf.assign( listBuild.size(), constant::invalid_index::kUint32 );
                outOrder._listClusterOrder.clear();
                vector<Frame> listStack;
                listStack.push_back( Frame{ buildRoot, 0 } );
                while ( listStack.empty() == false )
                {
                    Frame&           frame = listStack.back();
                    const BuildNode& build = listBuild[frame._node];
                    if ( build._listChild.empty() )
                    {
                        outOrder._listFinalOf[frame._node] = static_cast<uint32>( outListLeafOrder.size() );
                        outListLeafOrder.push_back( build._leaf );
                        listStack.pop_back();
                        continue;
                    }
                    if ( frame._nextChild < build._listChild.size() )
                    {
                        const uint32 child = build._listChild[frame._nextChild];
                        ++frame._nextChild;
                        listStack.push_back( Frame{ child, 0 } );
                        continue;
                    }
                    outOrder._listClusterOrder.push_back( frame._node );
                    listStack.pop_back();
                }
                for ( uint32 order = 0; order < static_cast<uint32>( outOrder._listClusterOrder.size() ); ++order )
                {
                    outOrder._listFinalOf[outOrder._listClusterOrder[order]] = leafCount + order;
                }
            }

            /** @brief 잎 노드를 잎 순서로 놓고, 묶음 노드에 자식 · 부모 · 잎 구간 · 깊이를 채워 그래프를 만듭니다. */
            static FractureGraph assembleGraph( const vector<BuildNode>& listBuild, const vector<FractureGraph::Node>& listLeafNode, const DepthFirstOrder& order,
                                                const vector<uint32>& listLeafOrder, uint32 leafCount )
            {
                const uint32  nodeCount = leafCount + static_cast<uint32>( order._listClusterOrder.size() );
                FractureGraph result;
                result._leafCount = leafCount;
                result._listNode.assign( nodeCount, FractureGraph::Node{} );
                for ( uint32 leaf = 0; leaf < leafCount; ++leaf )
                {
                    FractureGraph::Node& node = result._listNode[leaf];
                    node                      = listLeafNode[listLeafOrder[leaf]];
                    node._firstLeaf           = leaf;
                    node._leafCount           = 1;
                    node._firstChild          = 0;
                    node._childCount          = 0;
                    node._parent              = FractureGraph::Node::kRootParent;
                }
                for ( const uint32 buildIndex : order._listClusterOrder )
                {
                    const BuildNode&     build = listBuild[buildIndex];
                    FractureGraph::Node& node  = result._listNode[order._listFinalOf[buildIndex]];
                    node._centroid             = build._centroid;
                    node._volume               = build._volume;
                    node._firstChild           = static_cast<uint32>( result._listChildNode.size() );
                    node._childCount           = static_cast<uint32>( build._listChild.size() );
                    for ( const uint32 child : build._listChild )
                    {
                        result._listChildNode.push_back( order._listFinalOf[child] );
                        result._listNode[order._listFinalOf[child]]._parent = static_cast<int32>( order._listFinalOf[buildIndex] );
                    }
                }
                // 잎 구간과 깊이를 채운다. 묶음은 자식 뒤에 있으므로 앞에서부터 구간을, 뒤에서부터 깊이를 채운다.
                for ( uint32 nodeIndex = leafCount; nodeIndex < nodeCount; ++nodeIndex )
                {
                    FractureGraph::Node& node   = result._listNode[nodeIndex];
                    uint32               first  = 0xFFFFFFFFu;
                    uint32               summed = 0;
                    for ( uint32 offset = 0; offset < node._childCount; ++offset )
                    {
                        const FractureGraph::Node& child = result._listNode[result._listChildNode[node._firstChild + offset]];
                        first                            = MathUtil::min( first, child._firstLeaf );
                        summed += child._leafCount;
                    }
                    node._firstLeaf = first;
                    node._leafCount = summed;
                }
                result._listNode[nodeCount - 1]._depth = 0;
                for ( uint32 nodeIndex = nodeCount; nodeIndex > 0; --nodeIndex )
                {
                    FractureGraph::Node& node = result._listNode[nodeIndex - 1];
                    if ( node._parent >= 0 )
                        node._depth = static_cast<uint8>( result._listNode[static_cast<uint32>( node._parent )]._depth + 1 ); // 레벨 수 상한(`FractureSettings::kMaxLevelCount`)이 넘침을 막고, 넘쳐도 `validate` 가 거절한다
                }
                return result;
            }
        };
    } // namespace

    vector_reference<const uint32> FractureGraph::getChildren( uint32 node ) const
    {
        if ( node >= _listNode.size() || _listNode[node]._childCount == 0 )
            return {};
        return vector_reference<const uint32>{ _listChildNode.data() + _listNode[node]._firstChild, _listNode[node]._childCount };
    }

    uint32 FractureGraph::getDepthCount() const
    {
        uint32 maxDepth = 0;
        for ( const Node& node : _listNode )
        {
            maxDepth = MathUtil::max( maxDepth, static_cast<uint32>( node._depth ) );
        }
        return _listNode.empty() ? 0u : maxDepth + 1;
    }

    void FractureGraph::validate( ValidationContext& context ) const
    {
        if ( _leafCount == 0 || _listNode.size() < _leafCount )
        {
            context.addError( "FractureGraph.Invalid", "no leaves" );
            return;
        }
        const uint32 root             = getRootNode();
        const bool   bInvalidRootNode = _listNode[root]._parent != Node::kRootParent || _listNode[root]._firstLeaf != 0 || _listNode[root]._leafCount != _leafCount;
        if ( bInvalidRootNode )
        {
            context.addError( "FractureGraph.Invalid", "root must hold every leaf" );
            return;
        }
        for ( uint32 nodeIndex = 0; nodeIndex < static_cast<uint32>( _listNode.size() ); ++nodeIndex )
        {
            const Node& node      = _listNode[nodeIndex];
            const bool  bLeafSlot = nodeIndex < _leafCount;
            if ( node._centroid.isFinite() == false || MathUtil::isFinite( node._volume ) == false )
            {
                context.addError( "FractureGraph.Invalid", "a node has a non-finite centroid or volume" );
                return;
            }
            if ( bLeafSlot != node.isLeaf() )
            {
                context.addError( "FractureGraph.Invalid", "leaves must be the first nodes" );
                return;
            }
            const bool bHoldsItself = node._firstLeaf == nodeIndex && node._leafCount == 1;
            if ( bLeafSlot && bHoldsItself == false )
            {
                context.addError( "FractureGraph.Invalid", "a leaf must hold itself" );
                return;
            }
            if ( ByteReader::isRangeInside( node._firstLeaf, node._leafCount, _leafCount ) == false )
            {
                context.addError( "FractureGraph.Invalid", "leaf range out of bounds" );
                return;
            }
            const bool bParentInvalid = node._parent < 0 || static_cast<uint32>( node._parent ) <= nodeIndex || static_cast<uint32>( node._parent ) >= _listNode.size();
            if ( nodeIndex != root && bParentInvalid )
            {
                context.addError( "FractureGraph.Invalid", "a parent must come after its child" );
                return;
            }
            // 깊이는 임계값 표의 인덱스다. uint8 이 돌아간(256 단계 넘은) 깊이도 부모 깊이 + 1 과 달라 여기서 걸린다.
            const uint32 expectedDepth = nodeIndex == root ? 0u : static_cast<uint32>( _listNode[static_cast<uint32>( node._parent )]._depth ) + 1u;
            if ( node._depth != expectedDepth )
            {
                context.addError( "FractureGraph.Invalid", "a node's depth must be its parent's depth + 1" );
                return;
            }
            if ( ByteReader::isRangeInside( node._firstChild, node._childCount, _listChildNode.size() ) == false )
            {
                context.addError( "FractureGraph.Invalid", "child range out of bounds" );
                return;
            }
            uint32 leafSum = 0;
            for ( uint32 offset = 0; offset < node._childCount; ++offset )
            {
                const uint32 child = _listChildNode[node._firstChild + offset];
                if ( child >= _listNode.size() || _listNode[child]._parent != static_cast<int32>( nodeIndex ) )
                {
                    context.addError( "FractureGraph.Invalid", "child does not point back at its parent" );
                    return;
                }
                if ( _listNode[child]._firstLeaf != node._firstLeaf + leafSum )
                {
                    context.addError( "FractureGraph.Invalid", "children must cover the leaf range in order" );
                    return;
                }
                leafSum += _listNode[child]._leafCount;
            }
            if ( node.isLeaf() == false && leafSum != node._leafCount )
            {
                context.addError( "FractureGraph.Invalid", "children must cover the whole leaf range" );
                return;
            }
        }
        for ( const Link& link : _listLink )
        {
            const bool bBadPair     = link._leafA >= link._leafB || link._leafB >= _leafCount;
            const bool bBadArea     = link._area < 0.0f || MathUtil::isFinite( link._area ) == false; // NaN 은 `< 0` 을 지나가 유한 검사가 막는다
            const bool bInvalidLink = bBadPair || bBadArea;
            if ( bInvalidLink )
            {
                context.addError( "FractureGraph.Invalid", "bad link" );
                return;
            }
        }
    }

    void FractureGraph::clear()
    {
        _listNode.clear();
        _listChildNode.clear();
        _listLink.clear();
        _leafCount = 0;
    }

    void FractureGraph::normalizeLinks( vector<Link>& inoutListLink )
    {
        for ( Link& link : inoutListLink )
        {
            if ( link._leafB < link._leafA )
            {
                const uint32 swapped = link._leafA;
                link._leafA          = link._leafB;
                link._leafB          = swapped;
            }
        }
        VectorUtil::sort( inoutListLink, []( const Link& lhs, const Link& rhs )
        {
            return lhs._leafA < rhs._leafA || ( lhs._leafA == rhs._leafA && lhs._leafB < rhs._leafB );
        } );
        vector<Link> listMerged;
        listMerged.reserve( inoutListLink.size() );
        for ( const Link& link : inoutListLink )
        {
            if ( link._leafA == link._leafB )
                continue;
            const bool bDuplicateLink = listMerged.empty() == false && listMerged.back()._leafA == link._leafA && listMerged.back()._leafB == link._leafB;
            if ( bDuplicateLink )
                listMerged.back()._area += link._area;
            else
                listMerged.push_back( link );
        }
        inoutListLink = std::move( listMerged );
    }

    void FractureGraph::populateHierarchy( FractureGraph& inoutGraph, vector_reference<const uint32> listLevelCount, vector<uint32>& outListLeafOrder )
    {
        using Internal         = FractureGraphInternal;
        const uint32 leafCount = inoutGraph._leafCount;
        outListLeafOrder.clear();
        if ( leafCount == 0 )
            return;

        vector<Internal::BuildNode> listBuild( leafCount );
        for ( uint32 leaf = 0; leaf < leafCount; ++leaf )
        {
            listBuild[leaf]._centroid = inoutGraph._listNode[leaf]._centroid;
            listBuild[leaf]._volume   = inoutGraph._listNode[leaf]._volume;
            listBuild[leaf]._leaf     = leaf;
        }
        const vector<Node> listLeafNode( inoutGraph._listNode.begin(), inoutGraph._listNode.begin() + static_cast<std::ptrdiff_t>( leafCount ) );

        const uint32              buildRoot = Internal::clusterLevels( listBuild, inoutGraph._listLink, leafCount, listLevelCount );
        Internal::DepthFirstOrder order;
        Internal::orderDepthFirst( listBuild, buildRoot, leafCount, outListLeafOrder, order );
        FractureGraph result = Internal::assembleGraph( listBuild, listLeafNode, order, outListLeafOrder, leafCount );

        vector<uint32> listNewOfOld( leafCount, 0 );
        for ( uint32 leaf = 0; leaf < leafCount; ++leaf )
        {
            listNewOfOld[outListLeafOrder[leaf]] = leaf;
        }
        result._listLink = inoutGraph._listLink;
        for ( Link& link : result._listLink )
        {
            link._leafA = listNewOfOld[link._leafA];
            link._leafB = listNewOfOld[link._leafB];
        }
        normalizeLinks( result._listLink );
        inoutGraph = std::move( result );
    }
} // namespace sw
