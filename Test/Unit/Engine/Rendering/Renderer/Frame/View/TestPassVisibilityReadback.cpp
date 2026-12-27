// PassVisibilityReadbackTest — 되읽은 값은 그 요청 때 적은 값(배치 목록 · 프레임 · 뺀 종류)으로 읽는다. 덮인 메타를 거르는 일은 `AsyncBufferReadbackWithMeta` 테스트가 본다.
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/View/PassVisibilityReadback.h"

#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/Command/RHIDrawIndexedIndirectCommand.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPassVisibilityReadback )

using namespace sw;

/** @brief 되읽은 값 적용을 장치 없이 부르는 테스트 창구입니다(`applyReadback` 의 `FUNCTION( DevOnly )` 를 부른다). */
struct PassVisibilityReadbackTestAccess
{
    static constexpr const utf8* kApplyReadback = "applyReadback";

    /** @brief 배치 하나 · 후보 @p candidates 로 적은 요청의 인자(그린 인스턴스 @p instanceCount)를 고리를 거치지 않고 넘깁니다. */
    static void apply( PassVisibilityReadback& readback, uint64 frameNumber, uint32 candidates, uint32 instanceCount )
    {
        PassVisibilityReadback::ReadbackMeta meta{};
        meta._frameNumber        = frameNumber;
        meta._batchCount         = 1;
        meta._candidateInstances = candidates;
        RHIDrawIndexedIndirectCommand command{};
        command._instanceCount = instanceCount;
        vector<uint8> bytes( sizeof( command ) );
        Memory::copy( bytes.data(), &command, sizeof( command ) );
        apply( readback, bytes, meta );
    }

    static void apply( PassVisibilityReadback& readback, const vector<uint8>& bytes, const PassVisibilityReadback::ReadbackMeta& meta )
    {
        test::ReflectedMethod<void( const vector<uint8>&, const PassVisibilityReadback::ReadbackMeta& )>::call( readback, kApplyReadback, bytes, meta );
    }
};

/**
 * @brief [PassVisibilityReadbackTest] 되읽은 인자의 그린 수와 요청 때 적은 후보 수 · 배치 수로 통계를 낸다
 * @details `poll` 이 고리에서 받은 뒤 부르는 `applyReadback` 을 그대로 부른다. 변이: 후보 수를 메타가 아닌 곳에서 읽으면 후보 단언이 진다.
 */
SW_TEST_CASE( PassVisibilityReadbackTest, ReadbackStatsUseTheRequestMeta )
{
    using Access = PassVisibilityReadbackTestAccess;
    PassVisibilityReadback readback;
    SW_EXPECT_TRUE( readback.getCullStats()._bValid == SW_FALSE );

    Access::apply( readback, 40, 9, 5 );
    const RenderCullStats stats = readback.getCullStats();
    SW_EXPECT_TRUE( stats._bValid != SW_FALSE );
    SW_EXPECT_EQUAL( 5u, stats._visibleInstances );
    SW_EXPECT_EQUAL( 9u, stats._candidateInstances );
    SW_EXPECT_EQUAL( 1u, stats._batchCount );
}

/**
 * @brief [PassVisibilityReadbackTest] 그린 삼각형 수는 배치마다 (인덱스 수 / 3) × 그린 인스턴스 수의 합이다
 * @details 성능 보고의 `RT.Cull.visibleTriangles` 가 이 값이다. 변이: 3 으로 나누지 않거나 그린 수 대신 후보 수를 곱하면 진다.
 */
SW_TEST_CASE( PassVisibilityReadbackTest, VisibleTrianglesFollowTheDrawnInstances )
{
    using Access = PassVisibilityReadbackTestAccess;
    RHIDrawIndexedIndirectCommand arrCommand[2]{};
    arrCommand[0]._indexCountPerInstance = 36; // 큐브 — 삼각형 12
    arrCommand[0]._instanceCount         = 5;
    arrCommand[1]._indexCountPerInstance = 6;
    arrCommand[1]._instanceCount         = 3;
    vector<uint8> bytes( sizeof( arrCommand ) );
    Memory::copy( bytes.data(), arrCommand, sizeof( arrCommand ) );

    PassVisibilityReadback::ReadbackMeta meta{};
    meta._frameNumber        = 40;
    meta._batchCount         = 2;
    meta._candidateInstances = 20;

    PassVisibilityReadback readback;
    Access::apply( readback, bytes, meta );
    const RenderCullStats stats = readback.getCullStats();
    SW_EXPECT_EQUAL( 8u, stats._visibleInstances );
    SW_EXPECT_EQUAL( uint64{ 66 }, stats._visibleTriangles );
}

/**
 * @brief [PassVisibilityReadbackTest] 빠진 수를 요청한 동안 시점마다 자기 슬롯 구간의 그린 수 · 빠진 수가 나오고, 주 시점의 통계는 슬롯 0 의 값이다
 * @details 슬롯마다 배치 둘 + 통계 원소 하나. 변이: 슬롯 밑수를 곱하지 않으면 캐스케이드 줄이 주 시점 값이 되어 진다.
 */
SW_TEST_CASE( PassVisibilityReadbackTest, EveryCulledViewReportsItsOwnCounts )
{
    using Access                            = PassVisibilityReadbackTestAccess;
    static constexpr uint32 kArgsPerSlot    = 3;
    static constexpr uint32 kCascadeSlot    = 2;
    const auto              makeInstances   = []( uint32 count )
    {
        RHIDrawIndexedIndirectCommand command{};
        command._instanceCount = count;
        return command;
    };
    const auto makeCulled = []( uint32 frustumCulled, uint32 occluded )
    {
        RHIDrawIndexedIndirectCommand command{};
        command._indexCountPerInstance = frustumCulled;
        command._instanceCount         = occluded;
        return command;
    };
    vector<RHIDrawIndexedIndirectCommand> listCommand( kArgsPerSlot * ( kCascadeSlot + 1 ) );
    listCommand[0]                                   = makeInstances( 5 );
    listCommand[1]                                   = makeInstances( 1 );
    listCommand[2]                                   = makeCulled( 3, 2 );
    listCommand[kCascadeSlot * kArgsPerSlot]         = makeInstances( 7 );
    listCommand[kCascadeSlot * kArgsPerSlot + 1]     = makeInstances( 0 );
    listCommand[kCascadeSlot * kArgsPerSlot + 2]     = makeCulled( 4, 0 );
    vector<uint8> bytes( listCommand.size() * sizeof( RHIDrawIndexedIndirectCommand ) );
    Memory::copy( bytes.data(), listCommand.data(), bytes.size() );

    PassVisibilityReadback::ReadbackMeta meta{};
    meta._frameNumber        = 40;
    meta._batchCount         = 2;
    meta._candidateInstances = 11;
    meta._statsArgumentIndex = 2;
    meta._argsPerSlot        = kArgsPerSlot;
    meta._listView.push_back( PassVisibilityReadback::CullViewSlot{ 0, RenderCullViewKind::SceneView, 0 } );
    meta._listView.push_back( PassVisibilityReadback::CullViewSlot{ kCascadeSlot, RenderCullViewKind::SunCascade, 1 } );

    PassVisibilityReadback      readback;
    vector<RenderViewCullStats> listView;
    Access::apply( readback, bytes, meta );
    readback.copyViewCullStats( listView );
    SW_EXPECT_TRUE( listView.empty() ); // 아무도 요청하지 않았다 — 늦게 온 값을 남기지 않는다

    readback.requestCullReasons();
    readback.poll();
    Access::apply( readback, bytes, meta );
    readback.copyViewCullStats( listView );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listView.size() );
    SW_EXPECT_EQUAL( 6u, listView[0]._visibleInstances );
    SW_EXPECT_EQUAL( 3u, listView[0]._frustumCulled );
    SW_EXPECT_EQUAL( 2u, listView[0]._occluded );
    SW_EXPECT_TRUE( listView[1]._kind == RenderCullViewKind::SunCascade );
    SW_EXPECT_EQUAL( 1u, listView[1]._index );
    SW_EXPECT_EQUAL( 7u, listView[1]._visibleInstances );
    SW_EXPECT_EQUAL( 4u, listView[1]._frustumCulled );
    SW_EXPECT_EQUAL( 0u, listView[1]._occluded );

    const RenderCullStats stats = readback.getCullStats();
    SW_EXPECT_TRUE( stats._bCullReasonsValid != SW_FALSE );
    SW_EXPECT_EQUAL( 6u, stats._visibleInstances );
    SW_EXPECT_EQUAL( 3u, stats._frustumCulled );
    SW_EXPECT_EQUAL( 2u, stats._occluded );
}

SW_TEST_FILE_END()
