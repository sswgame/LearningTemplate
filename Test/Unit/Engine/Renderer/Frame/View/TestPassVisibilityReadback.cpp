// PassVisibilityReadbackTest — 되읽은 값은 그 요청 때 적은 값(배치 목록 · 프레임 · 뺀 종류)으로만 읽는다.
#include "pch.h"

#include "Engine/Renderer/Frame/View/PassVisibilityReadback.h"

#include "Core/Memory/Memory.h"

#include "Engine/Graphics/RHI/RHIDrawIndexedIndirectCommand.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    struct PassVisibilityReadbackTestAccess
    {
        /** @brief 요청 @p serial 이 배치 하나 · 후보 @p candidates 로 적혔다고 칸을 채웁니다. */
        static void writeMeta( PassVisibilityReadback& readback, uint64 serial, uint64 frameNumber, uint32 candidates )
        {
            PassVisibilityReadback::ReadbackMeta& meta = readback._arrMeta[serial % PassVisibilityReadback::kReadbackMetaCount];
            meta._serial                               = serial;
            meta._frameNumber                          = frameNumber;
            meta._batchCount                           = 1;
            meta._candidateInstances                   = candidates;
        }
        /** @brief 배치 하나의 인자(그린 인스턴스 @p instanceCount)를 되읽은 바이트로 고리를 거치지 않고 넘깁니다. */
        static void apply( PassVisibilityReadback& readback, uint64 serial, uint32 instanceCount )
        {
            RHIDrawIndexedIndirectCommand command{};
            command._instanceCount = instanceCount;
            vector<uint8> bytes( sizeof( command ) );
            Memory::copy( bytes.data(), &command, sizeof( command ) );
            readback.applyReadback( bytes, serial );
        }
        static constexpr uint32 kMetaCount = PassVisibilityReadback::kReadbackMetaCount;
    };
} // namespace sw

using namespace sw;

/**
 * @brief [PassVisibilityReadbackTest] 읽기가 칸 수보다 늦어 같은 칸을 뒤 요청이 덮었으면 앞 요청의 값은 버리고, 칸을 채운 요청의 값만 통계로 낸다
 * @details `poll` 이 고리에서 받은 뒤 부르는 `applyReadback` 을 그대로 부른다. 변이: `findMeta` 가 요청 번호를 맞춰 보지 않으면 앞 요청의 바이트를
 *          뒤 요청의 배치 목록 · 후보 수로 풀어 통계를 낸다(첫 단언이 진다).
 */
SW_TEST_CASE( PassVisibilityReadbackTest, LateReadbackDoesNotUseOverwrittenMeta )
{
    using Access = PassVisibilityReadbackTestAccess;
    PassVisibilityReadback readback;
    Access::writeMeta( readback, 3, 30, 7 );
    Access::writeMeta( readback, 3 + Access::kMetaCount, 40, 9 ); // 같은 칸을 뒤 요청이 덮었다
    Access::apply( readback, 3, 5 );
    SW_EXPECT_TRUE( readback.getCullStats()._bValid == SW_FALSE );

    Access::apply( readback, 3 + Access::kMetaCount, 5 );
    const PassVisibilityReadback::CullStats stats = readback.getCullStats();
    SW_EXPECT_TRUE( stats._bValid != SW_FALSE );
    SW_EXPECT_EQUAL( 5u, stats._visibleInstances );
    SW_EXPECT_EQUAL( 9u, stats._candidateInstances );
}
