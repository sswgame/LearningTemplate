#include "pch.h"

#include "Dev/Tools/Module/HotReload/ModuleDependencyOrder.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Container/DependencyGraph.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/String/StringBuilder.h"

namespace sw
{
    void ModuleDependencyOrder::collectDependentClosure( const DependsOnMap& dependsOnMap, string_view root, vector<string>& outUniqueList )
    {
        unordered_set<string> visitedSet;
        for ( const string& existing : outUniqueList )
        {
            visitedSet.insert( existing );
        }

        // 의존되는 쪽 → 의존하는 쪽. 표를 한 번만 훑어 두고, 꺼낸 모듈마다 표 전체를 다시 훑지 않는다.
        DependsOnMap dependentMap;
        for ( const auto& [moduleName, dependsOnList] : dependsOnMap )
        {
            for ( const string& dep : dependsOnList )
            {
                dependentMap[dep].push_back( moduleName );
            }
        }

        vector<string> stacks;
        stacks.push_back( string( root ) );
        while ( stacks.empty() == false )
        {
            const string stackTop = stacks.back();
            stacks.pop_back();
            if ( visitedSet.insert( stackTop ).second == false )
                continue;
            if ( ContainerUtil::contains( dependsOnMap, stackTop ) == false )
                continue;
            outUniqueList.push_back( stackTop );
            const auto dependentsIt = dependentMap.find( stackTop );
            if ( dependentsIt != dependentMap.end() )
                stacks.insert( stacks.end(), dependentsIt->second.begin(), dependentsIt->second.end() );
        }
    }

    bool ModuleDependencyOrder::sortByDependency( const DependsOnMap& dependsOnMap, const vector<string>& moduleNames, vector<string>& outOrderedList )
    {
        outOrderedList.clear();
        // 고른 이름 가운데 표에 든 것만 중복 없이 노드가 된다. 정렬은 이름으로 동점을 깨므로 이 목록의 차례는 결과에 뜻이 없다.
        vector<string_view>                subgraphs;
        unordered_map<string_view, uint32> nodeIndexMap; // 노드 찾기가 선형이면 모듈 수의 제곱이다
        subgraphs.reserve( moduleNames.size() );
        for ( const string& name : moduleNames )
        {
            if ( ContainerUtil::contains( dependsOnMap, name ) && nodeIndexMap.emplace( string_view{ name }, static_cast<uint32>( subgraphs.size() ) ).second )
                subgraphs.push_back( string_view{ name } );
        }
        if ( subgraphs.empty() )
            return true;

        DependencyGraph graph{ static_cast<uint32>( subgraphs.size() ) };
        for ( uint32 nodeIndex = 0; nodeIndex < static_cast<uint32>( subgraphs.size() ); ++nodeIndex )
        {
            for ( const string& dependency : ContainerUtil::find( dependsOnMap, subgraphs[nodeIndex] )->second )
            {
                const auto dependencyIt = nodeIndexMap.find( string_view{ dependency } );
                if ( dependencyIt != nodeIndexMap.end() )
                    graph.addDependency( nodeIndex, dependencyIt->second );
            }
        }

        const DependencyOrder order = graph.sortByName( subgraphs );
        if ( order.isSorted() == false )
        {
            StringBuilder<constant::buffer::kMax512> cycleModules;
            for ( const uint32 nodeIndex : order._cycles )
            {
                if ( cycleModules.view().empty() == false )
                    cycleModules.append( " -> " );
                cycleModules.append( subgraphs[nodeIndex] );
            }
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.DependencyCycleModuleGraph", "Dependency cycle in module graph (%# of %# modules cannot be ordered): %#",
                             static_cast<uint32>( order._unsortedList.size() ), static_cast<uint32>( subgraphs.size() ), cycleModules.c_str() );
            return false;
        }

        outOrderedList.reserve( order._orders.size() );
        for ( const uint32 nodeIndex : order._orders )
        {
            outOrderedList.push_back( string{ subgraphs[nodeIndex] } );
        }
        return true;
    }
} // namespace sw
