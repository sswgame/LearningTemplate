#include "pch.h"

#include "Engine/Rendering/Renderer/Graph/RenderGraphSnapshot.h"

#include "Core/Container/unordered_map.h"

namespace sw
{
    RenderGraphSnapshot RenderGraphSnapshot::capture( const RenderGraph& graph, string_view graphName )
    {
        RenderGraphSnapshot snapshot{};
        snapshot._graphName = string( graphName );

        const vector<vector<hashed_string>>& levels = graph.getExecutionLevels();
        unordered_map<hashed_string, uint32> passLevelMap;
        for ( uint32 levelIndex = 0; levelIndex < static_cast<uint32>( levels.size() ); ++levelIndex )
        {
            for ( const hashed_string& passName : levels[levelIndex] )
            {
                passLevelMap[passName] = levelIndex;
            }
        }
        snapshot._levelCount = static_cast<uint32>( levels.size() );

        // 자원 번호는 처음 쓰이는 차례다 — 수명 표(`getResourceLifetimes`)가 실행 순서로 채워 같은 차례다.
        unordered_map<hashed_string, uint32> resourceIndexMap;
        for ( const RenderGraphResourceLifetime& life : graph.getResourceLifetimes() )
        {
            RenderGraphSnapshotResource resource{};
            resource._name               = life._name.c_str();
            resource._firstPass          = static_cast<uint32>( life._firstPassIndex );
            resource._lastPass           = static_cast<uint32>( life._lastPassIndex );
            resource._type               = life._type;
            resourceIndexMap[life._name] = static_cast<uint32>( snapshot._resources.size() );
            snapshot._resources.push_back( std::move( resource ) );
        }

        for ( const RenderGraphResourceAccess& imported : graph.getImportedResources() )
        {
            const auto it = resourceIndexMap.find( imported._resource );
            if ( it != resourceIndexMap.end() )
                snapshot._resources[it->second]._bImported = SW_TRUE;
        }

        // 실행과 같은 입력으로 센다: 고른 실행 계획(`selectPlan`)의 패스를 그 차례로, 계획의 접근(꺼진 효과의 읽기는 원본 이름)으로 돌린다.
        // 노드의 선언 접근으로 세면 뷰마다 빠진 패스 · 바뀐 이름의 전이가 들어가 실제와 어긋난다.
        struct PlannedPass
        {
            const vector<RenderGraphResourceAccess>* _pAccesses{ nullptr };
            uint32                                   _transitionCount{ 0 };
            RHIQueueType                             _queue{ RHIQueueType::Graphics };
        };
        unordered_map<hashed_string, PlannedPass> plannedMap;
        RenderGraphExecutionContext               context{};
        graph.beginExecution( context );
        graph.forEachActivePlanPass( [&context, &plannedMap]( const RenderGraphNode& node, const vector<RenderGraphResourceAccess>& accesses, RHIQueueType queue )
        {
            const uint32 transitionsBefore = context._lastTransitionCount;
            for ( const RenderGraphResourceAccess& access : accesses )
            {
                (void)context.transitionTo( access._resource, access._access );
            }
            plannedMap[node._name] = PlannedPass{ &accesses, context._lastTransitionCount - transitionsBefore, queue };
        } );

        const vector<hashed_string>& orders = graph.getExecutionOrder();
        snapshot._passList.reserve( orders.size() );
        for ( const hashed_string& passName : orders )
        {
            const RenderGraphNode* const pNode = graph.findNode( passName );
            if ( pNode == nullptr )
                continue;
            const RenderGraphNode&  node = *pNode;
            RenderGraphSnapshotPass pass{};
            pass._name             = node._name.c_str();
            const auto itPassLevel = passLevelMap.find( node._name );
            if ( itPassLevel != passLevelMap.end() )
                pass._level = itPassLevel->second;
            // 계획에 없는 패스는 이번 실행에서 빠졌다. 선언한 접근만 보이고 전이 · 큐는 없다(그래픽스로 둔다).
            const auto                               itPlanned = plannedMap.find( node._name );
            const bool                               bPlanned  = itPlanned != plannedMap.end();
            const vector<RenderGraphResourceAccess>& accesses  = bPlanned ? *itPlanned->second._pAccesses : node._accesses;
            pass._bSkipped                                     = bPlanned ? SW_FALSE : SW_TRUE;
            pass._transitionCount                              = bPlanned ? itPlanned->second._transitionCount : 0u;
            pass._queue                                        = bPlanned ? itPlanned->second._queue : RHIQueueType::Graphics;
            for ( const RenderGraphResourceAccess& access : accesses )
            {
                const auto it = resourceIndexMap.find( access._resource );
                if ( it == resourceIndexMap.end() )
                    continue;
                snapshot._resources[it->second]._viewable = access._viewable;
                pass._accesses.push_back( RenderGraphSnapshotAccess{ it->second, access._access } );
            }
            snapshot._transitionCount += pass._transitionCount;
            snapshot._passList.push_back( std::move( pass ) );
        }
        return snapshot;
    }

    optional<uint32> RenderGraphSnapshot::findResource( string_view name ) const
    {
        for ( uint32 index = 0; index < static_cast<uint32>( _resources.size() ); ++index )
        {
            if ( string_view{ _resources[index]._name } == name )
                return index;
        }
        return nullopt;
    }
} // namespace sw
