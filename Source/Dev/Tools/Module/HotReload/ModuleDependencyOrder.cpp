#include "pch.h"

#include "Dev/Tools/Module/HotReload/ModuleDependencyOrder.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Container/DependencyGraph.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/String/StringBuilder.h"

namespace sw
{
    void ModuleDependencyOrder::collectDependentClosure( const DependsOnMap& mapDependsOn, string_view root, vector<string>& outListUnique )
    {
        unordered_set<string> uniqueVisited;
        for ( const string& existing : outListUnique )
        {
            uniqueVisited.insert( existing );
        }

        // 의존되는 쪽 → 의존하는 쪽. 표를 한 번만 훑어 두고, 꺼낸 모듈마다 표 전체를 다시 훑지 않는다.
        DependsOnMap mapDependent;
        for ( const auto& [moduleName, listDependsOn] : mapDependsOn )
        {
            for ( const string& dep : listDependsOn )
            {
                mapDependent[dep].push_back( moduleName );
            }
        }

        vector<string> listStack;
        listStack.push_back( string( root ) );
        while ( listStack.empty() == false )
        {
            const string stackTop = listStack.back();
            listStack.pop_back();
            if ( uniqueVisited.insert( stackTop ).second == false )
                continue;
            if ( ContainerUtil::contains( mapDependsOn, stackTop ) == false )
                continue;
            outListUnique.push_back( stackTop );
            const auto dependentsIt = mapDependent.find( stackTop );
            if ( dependentsIt != mapDependent.end() )
                listStack.insert( listStack.end(), dependentsIt->second.begin(), dependentsIt->second.end() );
        }
    }

    bool ModuleDependencyOrder::sortByDependency( const DependsOnMap& mapDependsOn, const vector<string>& listModuleName, vector<string>& outListOrdered )
    {
        outListOrdered.clear();
        // 고른 이름 가운데 표에 든 것만 중복 없이 노드가 된다. 정렬은 이름으로 동점을 깨므로 이 목록의 차례는 결과에 뜻이 없다.
        vector<string_view>                listSubgraph;
        unordered_map<string_view, uint32> mapNodeIndex; // 노드 찾기가 선형이면 모듈 수의 제곱이다
        listSubgraph.reserve( listModuleName.size() );
        for ( const string& name : listModuleName )
        {
            if ( ContainerUtil::contains( mapDependsOn, name ) && mapNodeIndex.emplace( string_view{ name }, static_cast<uint32>( listSubgraph.size() ) ).second )
                listSubgraph.push_back( string_view{ name } );
        }
        if ( listSubgraph.empty() )
            return true;

        DependencyGraph graph{ static_cast<uint32>( listSubgraph.size() ) };
        for ( uint32 nodeIndex = 0; nodeIndex < static_cast<uint32>( listSubgraph.size() ); ++nodeIndex )
        {
            for ( const string& dependency : ContainerUtil::find( mapDependsOn, listSubgraph[nodeIndex] )->second )
            {
                const auto dependencyIt = mapNodeIndex.find( string_view{ dependency } );
                if ( dependencyIt != mapNodeIndex.end() )
                    graph.addDependency( nodeIndex, dependencyIt->second );
            }
        }

        const DependencyGraph::Order order = graph.sortByName( listSubgraph );
        if ( order.isSorted() == false )
        {
            StringBuilder<constant::buffer::kMax512> cycleModules;
            for ( const uint32 nodeIndex : order._listCycle )
            {
                if ( cycleModules.view().empty() == false )
                    cycleModules.append( " -> " );
                cycleModules.append( listSubgraph[nodeIndex] );
            }
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.DependencyCycleModuleGraph", "Dependency cycle in module graph (%# of %# modules cannot be ordered): %#",
                             static_cast<uint32>( order._listUnsorted.size() ), static_cast<uint32>( listSubgraph.size() ), cycleModules.c_str() );
            return false;
        }

        outListOrdered.reserve( order._listOrder.size() );
        for ( const uint32 nodeIndex : order._listOrder )
        {
            outListOrdered.push_back( string{ listSubgraph[nodeIndex] } );
        }
        return true;
    }
} // namespace sw
