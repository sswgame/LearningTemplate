/**
 * @file TestRenderGraphSnapshot.cpp
 * @brief 렌더 그래프 사본(`RenderGraphSnapshot`) 테스트 — 패스 수 · 레벨 · 전이 수 · 큐가 실행과 같고, 들인 자원의 처음 접근은 전이로 세지 않는다.
 */
#include "pch.h"

#include "Core/Base/expected.h"

#include "Engine/Rendering/Renderer/Graph/RenderGraphSnapshot.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Renderer/Graph/RenderGraphTestAccess.h"

namespace sw
{
    /** @struct RenderGraphSnapshotTestAccess @brief `RenderGraphSnapshot` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RenderGraphSnapshotTestAccess
    {
        static optional<uint32> findResource( const RenderGraphSnapshot& self, string_view name )
        {
            for ( uint32 index = 0; index < static_cast<uint32>( self._listResource.size() ); ++index )
            {
                if ( string_view{ self._listResource[index]._name } == name )
                    return index;
            }
            return nullopt;
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestRenderGraphSnapshot )

using namespace sw;

SW_TEST_CASE( RenderGraphSnapshotTest, PassesLevelsAndTransitionsMatchExecution )
{
    RenderGraph         graph;
    const hashed_string colorBuffer( "ColorBuffer" );
    graph.addPass( hashed_string( "PassA_Write" ), { RenderGraphRenderTarget{ colorBuffer } } );
    graph.addPass( hashed_string( "PassB_Read" ), { RenderGraphTextureSRV{ colorBuffer }, RenderGraphRenderTarget{ hashed_string( "BlurBuffer" ) } } );
    graph.addPass( hashed_string( "PassC_ReadSame" ), { RenderGraphTextureSRV{ colorBuffer }, RenderGraphRenderTarget{ hashed_string( "UIBuffer" ) } } );
    SW_REQUIRE_TRUE( graph.compile() );

    const RenderGraphSnapshot snapshot = RenderGraphSnapshot::capture( graph, "view" );
    SW_EXPECT_EQUAL( string( "view" ), snapshot._graphName );
    SW_REQUIRE_EQUAL( size_t( 3 ), snapshot._listPass.size() );
    SW_EXPECT_EQUAL( 2u, snapshot._levelCount );
    SW_EXPECT_EQUAL( 0u, snapshot._listPass[0]._level );
    SW_EXPECT_EQUAL( 1u, snapshot._listPass[1]._level );
    // 실행이 내는 전이와 같다(TestRenderGraph 의 RenderGraphInfersOnlyChangedBarriers): Color 쓰기 · 읽기, Blur · UI 쓰기 — 셋째 패스의 Color 읽기는 이미 그 상태다.
    SW_EXPECT_EQUAL( 4u, snapshot._transitionCount );
    SW_EXPECT_EQUAL( 1u, snapshot._listPass[0]._transitionCount );

    const optional<uint32> colorIndex = RenderGraphSnapshotTestAccess::findResource( snapshot, "ColorBuffer" );
    SW_REQUIRE_TRUE( colorIndex.has_value() );
    const RenderGraphSnapshot::Resource& color = snapshot._listResource[*colorIndex];
    SW_EXPECT_EQUAL( 0u, color._firstPass );
    SW_EXPECT_EQUAL( 2u, color._lastPass );
    SW_EXPECT_EQUAL( size_t( 1 ), snapshot._listPass[0]._listAccess.size() );
    SW_EXPECT_TRUE( snapshot._listPass[0]._listAccess[0]._access == RenderGraphAccess::RenderTarget );
    SW_EXPECT_FALSE( RenderGraphSnapshotTestAccess::findResource( snapshot, "Missing" ).has_value() );
}

SW_TEST_CASE( RenderGraphSnapshotTest, ImportedFirstAccessIsNotATransition )
{
    RenderGraph         graph;
    const hashed_string tiles( "Tiles" );
    // 들인 자원도 앞서 쓰는 패스 없는 읽기는 이번 프레임의 첫 쓰기를 읽는다(지난 값을 읽는 것은 Persistent 뿐, collectDependencyEdges). 그래서 Build 가 먼저 돈다.
    RenderGraphTestAccess::importResource( graph, tiles, RHIViewableType::Buffer, RenderGraphAccess::UnorderedAccess );
    graph.addPass( hashed_string( "Build" ), { RenderGraphBufferUAV{ tiles } } );
    graph.addPass( hashed_string( "Cull" ), { RenderGraphBufferSRV{ tiles } } );
    SW_REQUIRE_TRUE( graph.compile() );

    const RenderGraphSnapshot snapshot = RenderGraphSnapshot::capture( graph, "frame" );
    SW_REQUIRE_EQUAL( size_t( 2 ), snapshot._listPass.size() );
    SW_EXPECT_EQUAL( string( "Build" ), snapshot._listPass[0]._name );
    SW_EXPECT_EQUAL( 0u, snapshot._listPass[0]._transitionCount ); // 들인 처음 접근(UAV)과 같다
    SW_EXPECT_EQUAL( 1u, snapshot._listPass[1]._transitionCount ); // UAV → SRV
    const optional<uint32> tilesIndex = RenderGraphSnapshotTestAccess::findResource( snapshot, "Tiles" );
    SW_REQUIRE_TRUE( tilesIndex.has_value() );
    SW_EXPECT_TRUE( snapshot._listResource[*tilesIndex]._bImported != SW_FALSE );
    SW_EXPECT_TRUE( snapshot._listResource[*tilesIndex]._viewable == RHIViewableType::Buffer );
}

/**
 * @brief [RenderGraphSnapshotTest] 전이는 고른 실행 계획으로 센다 — 빠진 패스는 빠졌다고 적고 전이가 없으며, 꺼진 효과를 읽던 패스는 원본 읽기 전이를 받는다
 * @details 변이: 노드의 선언 접근으로 세면 빠진 블룸의 두 전이(장면 색 읽기 · 블룸 쓰기)가 들어가 합이 5 가 된다.
 */
SW_TEST_CASE( RenderGraphSnapshotTest, TransitionsFollowTheSelectedPlan )
{
    const hashed_string color( "SceneColor" );
    const hashed_string bloom( "BloomColor" );
    RenderGraph         graph;
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Lighting" ), { RenderGraphRenderTarget{ color } }, {}, RHIQueueType::Graphics, 0 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Bloom" ), { RenderGraphTextureSRV{ color }, RenderGraphRenderTarget{ bloom } }, {}, RHIQueueType::Graphics, 1 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Tonemap" ), { RenderGraphTextureSRV{ bloom }, RenderGraphRenderTarget{ hashed_string( "Swapchain" ) } }, {}, RHIQueueType::Graphics, 2 ) );
    SW_REQUIRE_TRUE( graph.compile() );
    graph.addPlan( {
                       0, 1, 0
    },
                   { { bloom, color } } );

    const RenderGraphSnapshot snapshot = RenderGraphSnapshot::capture( graph, "view" );
    SW_REQUIRE_EQUAL( size_t( 3 ), snapshot._listPass.size() );
    SW_EXPECT_EQUAL( string( "Bloom" ), snapshot._listPass[1]._name );
    SW_EXPECT_TRUE( snapshot._listPass[1]._bSkipped != SW_FALSE );
    SW_EXPECT_EQUAL( 0u, snapshot._listPass[1]._transitionCount );
    // 장면 색 쓰기, 톤맵의 장면 색 읽기(블룸 대신) · 스왑체인 쓰기
    SW_EXPECT_EQUAL( 3u, snapshot._transitionCount );
    SW_EXPECT_EQUAL( 2u, snapshot._listPass[2]._transitionCount );
    const optional<uint32> colorIndex = RenderGraphSnapshotTestAccess::findResource( snapshot, "SceneColor" );
    SW_REQUIRE_TRUE( colorIndex.has_value() );
    bool bReadsSource = false; // 원본 이름으로 바뀐 읽기
    for ( const RenderGraphSnapshot::Pass::Access& access : snapshot._listPass[2]._listAccess )
    {
        bReadsSource = bReadsSource || access._resource == *colorIndex;
    }
    SW_EXPECT_TRUE( bReadsSource );
}

/**
 * @brief [RenderGraphSnapshotTest] 패스의 큐는 고른 실행 계획의 것이다 — 전체 계획에서만 그래픽스로 내려가는 비동기 패스는 읽는 그래픽스 패스가 빠진 계획에서 비동기로 보인다
 * @details 변이: 전체 계획의 큐를 읽으면 렌더 디버거가 컴퓨트 큐에서 도는 Simulate 에 async 를 표시하지 않는다.
 */
SW_TEST_CASE( RenderGraphSnapshotTest, QueuesFollowTheSelectedPlan )
{
    const hashed_string particles( "Particles" );
    RenderGraph         graph;
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Simulate" ), { RenderGraphBufferUAV{ particles } }, {}, RHIQueueType::AsyncCompute, 0 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Cull" ), { RenderGraphBufferSRV{ particles }, RenderGraphBufferUAV{ hashed_string( "CullResults" ) } }, {}, RHIQueueType::Graphics, 1 ) );
    graph.setAsyncComputeSupported( true );
    SW_REQUIRE_TRUE( graph.compile() );

    const RenderGraphSnapshot fullSnapshot = RenderGraphSnapshot::capture( graph, "frame" );
    SW_REQUIRE_EQUAL( size_t( 2 ), fullSnapshot._listPass.size() );
    SW_EXPECT_EQUAL( string( "Simulate" ), fullSnapshot._listPass[0]._name );
    SW_EXPECT_TRUE( fullSnapshot._listPass[0]._queue == RHIQueueType::Graphics );

    graph.addPlan( { 0, 1 }, {} );
    const RenderGraphSnapshot planSnapshot = RenderGraphSnapshot::capture( graph, "frame" );
    SW_REQUIRE_EQUAL( size_t( 2 ), planSnapshot._listPass.size() );
    SW_EXPECT_TRUE( planSnapshot._listPass[0]._queue == RHIQueueType::AsyncCompute );
    SW_EXPECT_TRUE( planSnapshot._listPass[1]._bSkipped != SW_FALSE );
    SW_EXPECT_TRUE( planSnapshot._listPass[1]._queue == RHIQueueType::Graphics );
}

SW_TEST_FILE_END()
