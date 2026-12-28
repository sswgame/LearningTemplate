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
            static void takeCycle( const vector<uint32>& paths, uint32 node, vector<uint32>& outCycles )
            {
                size_t start = 0;
                while ( paths[start] != node )
                {
                    ++start;
                }
                outCycles.assign( paths.begin() + static_cast<std::ptrdiff_t>( start ), paths.end() );
                outCycles.push_back( node );
            }

            /** @brief @p node 를 경로에 올립니다. @p nextEdges 는 경로와 짝인 "다음에 볼 간선 번호" 스택입니다. */
            static void pushPath( uint32 node, vector<DepthFirstMark>& states, vector<uint32>& paths, vector<uint32>& nextEdges )
            {
                states[node] = DepthFirstMark::OnPath;
                paths.push_back( node );
                nextEdges.push_back( 0 );
            }

            /**
             * @brief @p root 에서 깊이 우선으로 내려갑니다. 경로 위의 노드를 다시 만나면 @p outCycles 에 순환을 담고 false 입니다. 이미 방문한 @p root 면 바로 true 입니다.
             * @details 재귀 대신 명시적 스택으로 돈다. 사슬 길이만큼 호출 스택이 깊어지면 긴 데이터 사슬에서 스택이 넘친다.
             *          @p pCandidateMask 가 있으면 켜진 노드만 따라가고(순환 찾기), @p pOutOrders 가 있으면 다 내려간 노드를 후위로 담는다(의존을 간선을 더한 차례로 먼저).
             */
            static bool visitDepthFirst( uint32 root, const vector<vector<uint32>>& dependencies, const vector<uint8>* pCandidateMask, vector<DepthFirstMark>& states,
                                         vector<uint32>& paths, vector<uint32>& nextEdges, vector<uint32>* pOutOrders, vector<uint32>& outCycles )
            {
                if ( states[root] != DepthFirstMark::Unvisited )
                    return true;
                pushPath( root, states, paths, nextEdges );
                while ( paths.empty() == false )
                {
                    const uint32          node         = paths.back();
                    const vector<uint32>& outgoingList = dependencies[node];
                    if ( nextEdges.back() == outgoingList.size() )
                    {
                        paths.pop_back();
                        nextEdges.pop_back();
                        states[node] = DepthFirstMark::Done;
                        if ( pOutOrders != nullptr )
                            pOutOrders->push_back( node );
                        continue;
                    }
                    const uint32 dependency = outgoingList[nextEdges.back()++];
                    if ( pCandidateMask != nullptr && ( *pCandidateMask )[dependency] == SW_FALSE )
                        continue;
                    if ( states[dependency] == DepthFirstMark::OnPath )
                    {
                        takeCycle( paths, dependency, outCycles );
                        return false;
                    }
                    if ( states[dependency] == DepthFirstMark::Unvisited )
                        pushPath( dependency, states, paths, nextEdges );
                }
                return true;
            }
        };
    } // namespace

    DependencyGraph::DependencyGraph( uint32 nodeCount )
        : _dependencies{}
    {
        _dependencies.resize( nodeCount );
    }

    void DependencyGraph::addDependency( uint32 node, uint32 dependency )
    {
        SW_ASSERT( node < _dependencies.size() && dependency < _dependencies.size() && "DependencyGraph: node index out of range" );
        _dependencies[node].push_back( dependency );
    }

    uint32 DependencyGraph::getNodeCount() const
    {
        return static_cast<uint32>( _dependencies.size() );
    }

    const vector<uint32>& DependencyGraph::getDependencies( uint32 node ) const
    {
        return _dependencies[node];
    }

    DependencyOrder DependencyGraph::sortInDataOrder() const
    {
        vector<uint32> ranks( _dependencies.size(), 0 );
        for ( uint32 nodeIndex = 0; nodeIndex < getNodeCount(); ++nodeIndex )
        {
            ranks[nodeIndex] = nodeIndex;
        }
        return sortByRank( ranks );
    }

    DependencyOrder DependencyGraph::sortByName( const vector<string_view>& names ) const
    {
        SW_ASSERT( names.size() == _dependencies.size() && "DependencyGraph::sortByName: one name per node" );
        // 이름 순서를 번호로 한 번 바꿔 두면 데이터 순서 정렬과 같은 Kahn 이다. 같은 이름은 안정 정렬이라 번호가 작은 쪽이 앞이다.
        vector<uint32> byNameList( _dependencies.size(), 0 );
        for ( uint32 nodeIndex = 0; nodeIndex < getNodeCount(); ++nodeIndex )
        {
            byNameList[nodeIndex] = nodeIndex;
        }
        VectorUtil::sort<SortStability::Stable>( byNameList, [&names]( uint32 left, uint32 right )
        { return names[left] < names[right]; } );
        vector<uint32> ranks( _dependencies.size(), 0 );
        for ( uint32 rank = 0; rank < getNodeCount(); ++rank )
        {
            ranks[byNameList[rank]] = rank;
        }
        return sortByRank( ranks );
    }

    DependencyOrder DependencyGraph::sortDepthFirst( const vector<uint32>& roots ) const
    {
        DependencyOrder        order;
        vector<DepthFirstMark> states( _dependencies.size(), DepthFirstMark::Unvisited );
        vector<uint32>         paths;
        vector<uint32>         nextEdges;
        for ( const uint32 root : roots )
        {
            SW_ASSERT( root < _dependencies.size() && "DependencyGraph::sortDepthFirst: root out of range" );
            if ( DependencyGraphInternal::visitDepthFirst( root, _dependencies, nullptr, states, paths, nextEdges, &order._orders, order._cycles ) == false )
            {
                order._orders.clear();
                return order;
            }
        }
        return order;
    }

    vector<uint32> DependencyGraph::findCycle( const vector<uint32>& candidates ) const
    {
        vector<uint32> cycles;
        vector<uint8>  candidateMasks( _dependencies.size(), SW_FALSE );
        for ( const uint32 node : candidates )
        {
            SW_ASSERT( node < _dependencies.size() && "DependencyGraph::findCycle: candidate out of range" );
            candidateMasks[node] = SW_TRUE;
        }
        vector<DepthFirstMark> states( _dependencies.size(), DepthFirstMark::Unvisited );
        vector<uint32>         paths;
        vector<uint32>         nextEdges;
        for ( const uint32 node : candidates )
        {
            if ( DependencyGraphInternal::visitDepthFirst( node, _dependencies, &candidateMasks, states, paths, nextEdges, nullptr, cycles ) == false )
                break;
        }
        return cycles;
    }

    DependencyOrder DependencyGraph::sortByRank( const vector<uint32>& ranks ) const
    {
        const uint32    nodeCount = getNodeCount();
        DependencyOrder order;
        order._orders.reserve( nodeCount );

        vector<uint32>         remainingList( nodeCount, 0 );
        vector<vector<uint32>> dependentList( nodeCount );
        for ( uint32 nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex )
        {
            remainingList[nodeIndex] = static_cast<uint32>( _dependencies[nodeIndex].size() );
            for ( const uint32 dependency : _dependencies[nodeIndex] )
            {
                dependentList[dependency].push_back( nodeIndex );
            }
        }
        vector<uint8> emittedList( nodeCount, SW_FALSE );

        // 준비된 노드의 최소 힙 — (순위, 번호)로 줄 세워 순위가 같으면 번호가 작은 쪽이 먼저다.
        using ReadyNode = pair<uint32, uint32>;
        vector<ReadyNode> readyList;
        for ( uint32 nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex )
        {
            if ( remainingList[nodeIndex] == 0 )
                readyList.push_back( ReadyNode{ ranks[nodeIndex], nodeIndex } );
        }
        std::make_heap( readyList.begin(), readyList.end(), std::greater<ReadyNode>{} );

        while ( readyList.empty() == false )
        {
            std::pop_heap( readyList.begin(), readyList.end(), std::greater<ReadyNode>{} );
            const uint32 readyIndex = readyList.back().second;
            readyList.pop_back();

            emittedList[readyIndex] = SW_TRUE;
            order._orders.push_back( readyIndex );
            for ( const uint32 dependent : dependentList[readyIndex] )
            {
                if ( --remainingList[dependent] != 0 )
                    continue;
                readyList.push_back( ReadyNode{ ranks[dependent], dependent } );
                std::push_heap( readyList.begin(), readyList.end(), std::greater<ReadyNode>{} );
            }
        }

        if ( order._orders.size() < nodeCount )
        {
            for ( uint32 nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex )
            {
                if ( emittedList[nodeIndex] == SW_FALSE )
                    order._unsortedList.push_back( nodeIndex );
            }
            order._cycles = findCycle( order._unsortedList );
        }
        return order;
    }
} // namespace sw
