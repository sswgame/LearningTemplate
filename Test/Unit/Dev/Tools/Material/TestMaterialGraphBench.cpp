/**
 * @file TestMaterialGraphBench.cpp
 * @brief 머티리얼 그래프 컴파일(노드 10 · 100 · 1000)과 같은 그래프를 다시 쿠킹할 때(생성물이 그대로라 쓰지 않는 길)의 비용입니다. 시간 문턱은 두지 않고 값을 로그(`MaterialGraphBenchTest.*`)로 남긴다.
 * @details 재는 법: Release 에서 `App --test --test-run-disabled --test-filter=MaterialGraphBenchTest.*` 5 번, 줄마다 중앙값.
 *          그래프는 상수 하나에서 `Add` 를 이어 출력에 닿는 사슬이다 — 노드마다 링크 하나라 이름으로 노드를 찾는 횟수(`MaterialGraphDef::findNodeIndex`)가 노드 수만큼 는다.
 *          컴파일 시간이 노드 수의 제곱으로 늘면 그 찾기를 이름 표로 바꿀 근거다.
 */
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Material/MaterialGraphCompileResult.h"
#include "Dev/Tools/Material/MaterialGraphDef.h"
#include "Dev/Tools/Material/MaterialGraphNodeLibrary.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Material/MaterialGraphCookerTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestMaterialGraphBench )

using namespace sw;

namespace
{
    struct MaterialGraphBenchInternal
    {
        static string makeNodeName( uint32 index )
        {
            StringBuilder<constant::buffer::kMax64> name;
            name.appendFormat( "N%#", index );
            return name.toString();
        }

        /** @brief 노드 @p nodeCount 개의 사슬입니다: 상수 → `Add`(앞 노드 + 0.01) … → 출력. */
        static MaterialGraphDef makeChain( uint32 nodeCount )
        {
            MaterialGraphDef graph;
            graph._listNode.resize( nodeCount );
            for ( uint32 index = 0; index < nodeCount; ++index )
            {
                MaterialGraphNodeDef& node   = graph._listNode[index];
                const bool            bFirst = index == 0;
                const bool            bLast  = index + 1 == nodeCount;
                node._name                   = makeNodeName( index );
                node._type                   = "Add";
                if ( bFirst )
                    node._type = "Constant";
                if ( bLast )
                    node._type = "Output";
                if ( bFirst == false )
                {
                    MaterialGraphLink link;
                    link._pin      = bLast ? "BaseColor" : "A";
                    link._fromNode = makeNodeName( index - 1 );
                    link._fromPin  = "Out";
                    node._listLink.push_back( std::move( link ) );
                }
                if ( bLast == false )
                {
                    MaterialGraphValue value;
                    value._name  = bFirst ? "Value" : "B";
                    value._value = bFirst ? "0.5" : "0.01";
                    node._listValue.push_back( std::move( value ) );
                }
            }
            return graph;
        }

        /** @brief 사슬 그래프를 컴파일한 시간을 로그로 남깁니다. 컴파일이 통과했으면 true 입니다. */
        static bool measureCompile( uint32 nodeCount )
        {
            const MaterialGraphDef     graph = makeChain( nodeCount );
            MaterialGraphCompileResult result;
            const MaterialGraphNodeLibrary types;
            const Stopwatch            watch;
            const bool                 bCompiled = MaterialGraphCompileResult::compile( graph, types, "bench/materials/chain.materialgraph.xml", result );
            SW_LOG_INFO_ID( "MaterialGraphBenchTest.CompileCost", "%# nodes: compile %# us (hlsl %# bytes, issues %#)", nodeCount, watch.getElapsed().toMicroseconds(), result._hlsl.size(),
                            result._listIssue.size() );
            return bCompiled;
        }

        /**
         * @brief 사슬 그래프를 작업 도메인에 쓰고 두 번 쿠킹한 시간을 로그로 남깁니다 — 첫 번은 생성물을 쓰고, 둘째는 바이트가 같아 쓰지 않는다.
         * @return 첫 쿠킹이 썼고 둘째가 쓰지 않았으면 true 입니다.
         */
        static bool measureCook( const test::ScopedScratchDomain& domain, uint32 nodeCount )
        {
            StringBuilder<constant::buffer::kMax64> fileName;
            fileName.appendFormat( "materials/chain_%#.materialgraph.xml", nodeCount );
            if ( FileUtil::writeFile( domain.makeDiskPath( fileName.view() ), makeChain( nodeCount ).saveToString() ).has_value() == false )
                return false;
            const string                  graphID    = test::ScopedScratchDomain::makeID( fileName.view() ).str();
            const AssetPaths&             assetPaths = engine::EngineScopeUtil::getSubsystem<AssetPaths>();
            const MaterialGraphNodeLibrary types;
            unordered_map<string, string> mapFirstStemOwner;
            uint32                        firstWrittenCount = 0;
            const Stopwatch               firstWatch;
            const bool                    bFirstCooked = MaterialGraphCookerTestAccess::cookGraph( assetPaths, types, graphID, WriteMode::Apply, mapFirstStemOwner, &firstWrittenCount );
            const int64                   firstMicros  = firstWatch.getElapsed().toMicroseconds();
            unordered_map<string, string> mapSecondStemOwner; // 갱신 한 번마다 새 표다 — 같은 표를 쓰면 줄기가 이미 잡혀 있다
            uint32                        secondWrittenCount = 0;
            const Stopwatch               secondWatch;
            const bool                    bSecondCooked = MaterialGraphCookerTestAccess::cookGraph( assetPaths, types, graphID, WriteMode::Apply, mapSecondStemOwner, &secondWrittenCount );
            SW_LOG_INFO_ID( "MaterialGraphBenchTest.CookCost", "%# nodes: first cook %# us (written %#) / unchanged cook %# us (written %#)", nodeCount, firstMicros, firstWrittenCount,
                            secondWatch.getElapsed().toMicroseconds(), secondWrittenCount );
            return bFirstCooked && bSecondCooked && firstWrittenCount > 0 && secondWrittenCount == 0;
        }
    };
} // namespace

/** @brief [MaterialGraphBenchTest] 노드 10 · 100 · 1000 사슬 그래프의 컴파일 비용입니다. */
SW_TEST_CASE( MaterialGraphBenchTest, CompileCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = MaterialGraphBenchInternal;
    SW_EXPECT_TRUE( Internal::measureCompile( 10 ) );
    SW_EXPECT_TRUE( Internal::measureCompile( 100 ) );
    SW_EXPECT_TRUE( Internal::measureCompile( 1000 ) );
}

/** @brief [MaterialGraphBenchTest] 같은 그래프를 다시 쿠킹하는 비용입니다(읽기 · 컴파일 · 디스크 글과 견주기까지 하고 쓰지 않는다). */
SW_TEST_CASE( MaterialGraphBenchTest, UnchangedCookCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = MaterialGraphBenchInternal;
    const test::ScopedScratchDomain domain;
    (void)domain.makeDiskFolder( "materials" );
    (void)domain.makeDiskFolder( "shaders/material_graph" );
    SW_EXPECT_TRUE( Internal::measureCook( domain, 10 ) );
    SW_EXPECT_TRUE( Internal::measureCook( domain, 100 ) );
    SW_EXPECT_TRUE( Internal::measureCook( domain, 1000 ) );
}

SW_TEST_FILE_END()
