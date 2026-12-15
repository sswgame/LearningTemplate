#include "pch.h"

#include "Core/Container/DependencyGraph.h"

#include "Core/Algorithm/VectorUtil.h"

#include <algorithm>
#include <functional>
#include <utility>

namespace sw
{
    namespace
    {
        struct DependencyGraphInternal
        {
            /** @brief 경로에서 @p node 가 처음 나온 자리부터 끝까지에 @p node 를 붙여 순환 경로로 담습니다. */
            static void takeCycle( const vector<uint32>& listPath, uint32 node, vector<uint32>& outListCycle )
            {
                size_t start = 0;
                while ( listPath[start] != node )
                {
                    ++start;
                }
                outListCycle.assign( listPath.begin() + static_cast<std::ptrdiff_t>( start ), listPath.end() );
                outListCycle.push_back( node );
            }

            /** @brief @p node 를 경로에 올립니다. @p listNextEdge 는 경로와 짝인 "다음에 볼 간선 번호" 스택입니다. */
            static void pushPath( uint32 node, vector<DepthFirstMark>& listState, vector<uint32>& listPath, vector<uint32>& listNextEdge )
            {
                listState[node] = DepthFirstMark::OnPath;
                listPath.push_back( node );
                listNextEdge.push_back( 0 );
            }

            /**
             * @brief 후보(@p listCandidateMask)만 따라 깊이 우선으로 내려가며 경로 위의 노드를 다시 만나면 순환을 담고 true 입니다.
             * @details 재귀 대신 명시적 스택으로 돈다. 사슬 길이만큼 호출 스택이 깊어지면 긴 데이터 사슬에서 스택이 넘친다.
             */
            static bool visitForCycle( uint32 root, const vector<vector<uint32>>& listDependency, const vector<uint8>& listCandidateMask, vector<DepthFirstMark>& listState,
                                       vector<uint32>& listPath, vector<uint32>& listNextEdge, vector<uint32>& outListCycle )
            {
                pushPath( root, listState, listPath, listNextEdge );
                while ( listPath.empty() == false )
                {
                    const uint32          node         = listPath.back();
                    const vector<uint32>& listOutgoing = listDependency[node];
                    if ( listNextEdge.back() == listOutgoing.size() )
                    {
                        listPath.pop_back();
                        listNextEdge.pop_back();
                        listState[node] = DepthFirstMark::Done;
                        continue;
                    }
                    const uint32 dependency = listOutgoing[listNextEdge.back()++];
                    if ( listCandidateMask[dependency] == SW_FALSE )
                        continue;
                    if ( listState[dependency] == DepthFirstMark::OnPath )
                    {
                        takeCycle( listPath, dependency, outListCycle );
                        return true;
                    }
                    if ( listState[dependency] == DepthFirstMark::Unvisited )
                        pushPath( dependency, listState, listPath, listNextEdge );
                }
                return false;
            }

            /** @brief 후위 정렬의 방문입니다. 의존을 간선을 더한 차례로 먼저 담고 자기를 담는다. 순환이면 경로를 담고 false 입니다(명시적 스택, `visitForCycle` 과 같다). */
            static bool visitForOrder( uint32 root, const vector<vector<uint32>>& listDependency, vector<DepthFirstMark>& listState, vector<uint32>& listPath, vector<uint32>& listNextEdge,
                                       DependencyOrder& outOrder )
            {
                if ( listState[root] == DepthFirstMark::Done )
                    return true;
                pushPath( root, listState, listPath, listNextEdge );
                while ( listPath.empty() == false )
                {
                    const uint32          node         = listPath.back();
                    const vector<uint32>& listOutgoing = listDependency[node];
                    if ( listNextEdge.back() == listOutgoing.size() )
                    {
                        listPath.pop_back();
                        listNextEdge.pop_back();
                        listState[node] = DepthFirstMark::Done;
                        outOrder._listOrder.push_back( node );
                        continue;
                    }
                    const uint32 dependency = listOutgoing[listNextEdge.back()++];
                    if ( listState[dependency] == DepthFirstMark::Done )
                        continue;
                    if ( listState[dependency] == DepthFirstMark::OnPath )
                    {
                        takeCycle( listPath, dependency, outOrder._listCycle );
                        return false;
                    }
                    pushPath( dependency, listState, listPath, listNextEdge );
                }
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    DependencyGraph::DependencyGraph( uint32 nodeCount )
        : _listDependency( nodeCount )
    {
    }

    void DependencyGraph::addDependency( uint32 node, uint32 dependency )
    {
        SW_ASSERT( node < _listDependency.size() && dependency < _listDependency.size() && "DependencyGraph: node index out of range" );
        _listDependency[node].push_back( dependency );
    }

    uint32 DependencyGraph::getNodeCount() const
    {
        return static_cast<uint32>( _listDependency.size() );
    }

    const vector<uint32>& DependencyGraph::getDependencies( uint32 node ) const
    {
        return _listDependency[node];
    }

    DependencyOrder DependencyGraph::sortInDataOrder() const
    {
        vector<uint32> listRank( _listDependency.size(), 0 );
        for ( uint32 nodeIndex = 0; nodeIndex < getNodeCount(); ++nodeIndex )
        {
            listRank[nodeIndex] = nodeIndex;
        }
        return sortByRank( listRank );
    }

    DependencyOrder DependencyGraph::sortByName( const vector<string_view>& listName ) const
    {
        SW_ASSERT( listName.size() == _listDependency.size() && "DependencyGraph::sortByName: one name per node" );
        // 이름 순서를 번호로 한 번 바꿔 두면 데이터 순서 정렬과 같은 Kahn 이다. 같은 이름은 안정 정렬이라 번호가 작은 쪽이 앞이다.
        vector<uint32> listByName( _listDependency.size(), 0 );
        for ( uint32 nodeIndex = 0; nodeIndex < getNodeCount(); ++nodeIndex )
        {
            listByName[nodeIndex] = nodeIndex;
        }
        VectorUtil::sort<SortStability::Stable>( listByName, [&listName]( uint32 left, uint32 right )
        { return listName[left] < listName[right]; } );
        vector<uint32> listRank( _listDependency.size(), 0 );
        for ( uint32 rank = 0; rank < getNodeCount(); ++rank )
        {
            listRank[listByName[rank]] = rank;
        }
        return sortByRank( listRank );
    }

    DependencyOrder DependencyGraph::sortDepthFirst( const vector<uint32>& listRoot ) const
    {
        DependencyOrder        order;
        vector<DepthFirstMark> listState( _listDependency.size(), DepthFirstMark::Unvisited );
        vector<uint32>         listPath;
        vector<uint32>         listNextEdge;
        for ( const uint32 root : listRoot )
        {
            SW_ASSERT( root < _listDependency.size() && "DependencyGraph::sortDepthFirst: root out of range" );
            if ( DependencyGraphInternal::visitForOrder( root, _listDependency, listState, listPath, listNextEdge, order ) == false )
            {
                order._listOrder.clear();
                return order;
            }
        }
        return order;
    }

    vector<uint32> DependencyGraph::findCycle( const vector<uint32>& listCandidate ) const
    {
        vector<uint32> listCycle;
        vector<uint8>  listCandidateMask( _listDependency.size(), SW_FALSE );
        for ( const uint32 node : listCandidate )
        {
            SW_ASSERT( node < _listDependency.size() && "DependencyGraph::findCycle: candidate out of range" );
            listCandidateMask[node] = SW_TRUE;
        }
        vector<DepthFirstMark> listState( _listDependency.size(), DepthFirstMark::Unvisited );
        vector<uint32>         listPath;
        vector<uint32>         listNextEdge;
        for ( const uint32 node : listCandidate )
        {
            const bool bCycleFoundFromNode = listState[node] == DepthFirstMark::Unvisited &&
                                             DependencyGraphInternal::visitForCycle( node, _listDependency, listCandidateMask, listState, listPath, listNextEdge, listCycle );
            if ( bCycleFoundFromNode )
                break;
        }
        return listCycle;
    }

    DependencyOrder DependencyGraph::sortByRank( const vector<uint32>& listRank ) const
    {
        const uint32    nodeCount = getNodeCount();
        DependencyOrder order;
        order._listOrder.reserve( nodeCount );

        vector<uint32>         listRemaining( nodeCount, 0 );
        vector<vector<uint32>> listDependent( nodeCount );
        for ( uint32 nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex )
        {
            listRemaining[nodeIndex] = static_cast<uint32>( _listDependency[nodeIndex].size() );
            for ( const uint32 dependency : _listDependency[nodeIndex] )
            {
                listDependent[dependency].push_back( nodeIndex );
            }
        }
        vector<uint8> listEmitted( nodeCount, SW_FALSE );

        // 준비된 노드의 최소 힙 — (순위, 번호)로 줄 세워 순위가 같으면 번호가 작은 쪽이 먼저다.
        using ReadyNode = std::pair<uint32, uint32>;
        vector<ReadyNode> listReady;
        for ( uint32 nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex )
        {
            if ( listRemaining[nodeIndex] == 0 )
                listReady.push_back( ReadyNode{ listRank[nodeIndex], nodeIndex } );
        }
        std::make_heap( listReady.begin(), listReady.end(), std::greater<ReadyNode>{} );

        while ( listReady.empty() == false )
        {
            std::pop_heap( listReady.begin(), listReady.end(), std::greater<ReadyNode>{} );
            const uint32 readyIndex = listReady.back().second;
            listReady.pop_back();

            listEmitted[readyIndex] = SW_TRUE;
            order._listOrder.push_back( readyIndex );
            for ( const uint32 dependent : listDependent[readyIndex] )
            {
                if ( --listRemaining[dependent] != 0 )
                    continue;
                listReady.push_back( ReadyNode{ listRank[dependent], dependent } );
                std::push_heap( listReady.begin(), listReady.end(), std::greater<ReadyNode>{} );
            }
        }

        if ( order._listOrder.size() < nodeCount )
        {
            for ( uint32 nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex )
            {
                if ( listEmitted[nodeIndex] == SW_FALSE )
                    order._listUnsorted.push_back( nodeIndex );
            }
            order._listCycle = findCycle( order._listUnsorted );
        }
        return order;
    }
} // namespace sw
