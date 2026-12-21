#include "pch.h"

#include "Dev/Tools/ModuleReload/HotReload/ModuleDependencyOrder.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/DependencyGraph.h"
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
        DependsOnMap mapDependents;
        for ( const auto& [moduleName, listDependsOn] : mapDependsOn )
        {
            for ( const string& dep : listDependsOn )
            {
                mapDependents[dep].push_back( moduleName );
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
            if ( mapDependsOn.find( stackTop ) == mapDependsOn.end() )
                continue;
            outListUnique.push_back( stackTop );
            const auto dependentsIt = mapDependents.find( stackTop );
            if ( dependentsIt != mapDependents.end() )
                listStack.insert( listStack.end(), dependentsIt->second.begin(), dependentsIt->second.end() );
        }
    }

    bool ModuleDependencyOrder::sortByDependency( const DependsOnMap& mapDependsOn, const vector<string>& listModuleName, vector<string>& outListOrdered )
    {
        outListOrdered.clear();
        // 고른 이름 가운데 표에 든 것만 중복 없이 노드가 된다. 정렬은 이름으로 동점을 깨므로 이 목록의 차례는 결과에 뜻이 없다.
        vector<string_view> listSubgraph;
        listSubgraph.reserve( listModuleName.size() );
        for ( const string& name : listModuleName )
        {
            if ( ContainerUtil::contains( mapDependsOn, name ) )
                VectorUtil::addUnique( listSubgraph, string_view{ name } );
        }
        if ( listSubgraph.empty() )
            return true;

        DependencyGraph graph{ static_cast<uint32>( listSubgraph.size() ) };
        for ( uint32 nodeIndex = 0; nodeIndex < static_cast<uint32>( listSubgraph.size() ); ++nodeIndex )
        {
            for ( const string& dependency : mapDependsOn.find( string{ listSubgraph[nodeIndex] } )->second )
            {
                const optional<size_t> dependencyIndex = VectorUtil::findIndex( listSubgraph, string_view{ dependency } );
                if ( dependencyIndex.has_value() )
                    graph.addDependency( nodeIndex, static_cast<uint32>( *dependencyIndex ) );
            }
        }

        const DependencyOrder order = graph.sortByName( listSubgraph );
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
