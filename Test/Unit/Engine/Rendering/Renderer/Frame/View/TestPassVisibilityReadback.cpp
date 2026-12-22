// PassVisibilityReadbackTest — 되읽은 값은 그 요청 때 적은 값(배치 목록 · 프레임 · 뺀 종류)으로 읽는다. 덮인 메타를 거르는 일은 `AsyncBufferReadbackWithMeta` 테스트가 본다.
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/View/PassVisibilityReadback.h"

#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/RHIDrawIndexedIndirectCommand.h"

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

SW_TEST_FILE_END()
