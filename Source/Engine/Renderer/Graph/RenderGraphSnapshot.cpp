#include "pch.h"

#include "Engine/Renderer/Graph/RenderGraphSnapshot.h"

#include "Core/Container/unordered_map.h"

namespace sw
{
    RenderGraphSnapshot RenderGraphSnapshot::build( const RenderGraph& graph, string_view graphName )
    {
        RenderGraphSnapshot snapshot{};
        snapshot._graphName = string( graphName );

        const vector<vector<hashed_string>>& listLevel = graph.getExecutionLevels();
        unordered_map<hashed_string, uint32> mapPassLevel;
        for ( uint32 levelIndex = 0; levelIndex < static_cast<uint32>( listLevel.size() ); ++levelIndex )
        {
            for ( const hashed_string& passName : listLevel[levelIndex] )
            {
                mapPassLevel[passName] = levelIndex;
            }
        }
        snapshot._levelCount = static_cast<uint32>( listLevel.size() );

        // 자원 번호는 처음 쓰이는 차례다 — 수명 표(`getResourceLifetimes`)가 실행 순서로 채워 같은 차례다.
        unordered_map<hashed_string, uint32> mapResourceIndex;
        for ( const RenderGraphResourceLifetime& life : graph.getResourceLifetimes() )
        {
            RenderGraphSnapshotResource resource{};
            resource._name               = life._name.c_str();
            resource._firstPass          = static_cast<uint32>( life._firstPassIndex );
            resource._lastPass           = static_cast<uint32>( life._lastPassIndex );
            resource._kind               = life._kind;
            mapResourceIndex[life._name] = static_cast<uint32>( snapshot._listResource.size() );
            snapshot._listResource.push_back( std::move( resource ) );
        }

        for ( const RenderGraphResourceAccess& imported : graph.getImportedResources() )
        {
            const auto it = mapResourceIndex.find( imported._resource );
            if ( it != mapResourceIndex.end() )
                snapshot._listResource[it->second]._bImported = SW_TRUE;
        }

        // 실행과 같은 입력으로 센다: 고른 실행 계획(`selectPlan`)의 패스를 그 차례로, 계획의 접근(꺼진 효과의 읽기는 원본 이름)으로 돌린다.
        // 노드의 선언 접근으로 세면 뷰마다 빠진 패스 · 바뀐 이름의 전이가 들어가 실제와 어긋난다.
        struct PlannedPass
        {
            const vector<RenderGraphResourceAccess>* _pListAccess{ nullptr };
            uint32                                   _transitionCount{ 0 };
        };
        unordered_map<size_t, PlannedPass> mapPlanned;
        RenderGraphExecutionContext        context{};
        graph.beginExecution( context );
        if ( graph._listPlan.empty() == false )
        {
            for ( const vector<RenderGraph::PlanPass>& listLevelPass : graph._listPlan[graph._activePlanIndex]._listLevel )
            {
                for ( const RenderGraph::PlanPass& planPass : listLevelPass )
                {
                    const uint32 transitionsBefore = context._lastTransitionCount;
                    for ( const RenderGraphResourceAccess& access : planPass._listAccess )
                    {
                        (void)context.transitionTo( access._resource, access._access );
                    }
                    mapPlanned[planPass._nodeIndex] = PlannedPass{ &planPass._listAccess, context._lastTransitionCount - transitionsBefore };
                }
            }
        }

        const vector<hashed_string>&        listOrder     = graph.getExecutionOrder();
        const vector<RenderGraphQueueStep>& listQueueStep = graph.getQueueSteps();
        snapshot._listPass.reserve( listOrder.size() );
        for ( size_t orderIndex = 0; orderIndex < listOrder.size(); ++orderIndex )
        {
            const auto itNode = graph._mapNameToIndex.find( listOrder[orderIndex] );
            if ( itNode == graph._mapNameToIndex.end() )
                continue;
            const RenderGraphNode&  node = graph._listNode[itNode->second];
            RenderGraphSnapshotPass pass{};
            pass._name             = node._name.c_str();
            const auto itPassLevel = mapPassLevel.find( node._name );
            if ( itPassLevel != mapPassLevel.end() )
                pass._level = itPassLevel->second;
            if ( orderIndex < listQueueStep.size() )
            {
                pass._queue      = listQueueStep[orderIndex]._queue;
                pass._asyncBatch = listQueueStep[orderIndex]._batch;
            }
            // 계획에 없는 패스는 이번 실행에서 빠졌다. 선언한 접근만 보이고 전이는 없다.
            const auto                               itPlanned  = mapPlanned.find( itNode->second );
            const bool                               bPlanned   = itPlanned != mapPlanned.end();
            const vector<RenderGraphResourceAccess>& listAccess = bPlanned ? *itPlanned->second._pListAccess : node._listAccess;
            pass._bSkipped                                      = bPlanned ? SW_FALSE : SW_TRUE;
            pass._transitionCount                               = bPlanned ? itPlanned->second._transitionCount : 0u;
            for ( const RenderGraphResourceAccess& access : listAccess )
            {
                const auto it = mapResourceIndex.find( access._resource );
                if ( it == mapResourceIndex.end() )
                    continue;
                snapshot._listResource[it->second]._viewable = access._viewable;
                pass._listAccess.push_back( RenderGraphSnapshotAccess{ it->second, access._access } );
            }
            snapshot._transitionCount += pass._transitionCount;
            snapshot._listPass.push_back( std::move( pass ) );
        }
        return snapshot;
    }

    optional<uint32> RenderGraphSnapshot::findResource( string_view name ) const
    {
        for ( uint32 index = 0; index < static_cast<uint32>( _listResource.size() ); ++index )
        {
            if ( string_view{ _listResource[index]._name } == name )
                return index;
        }
        return nullopt;
    }
} // namespace sw
