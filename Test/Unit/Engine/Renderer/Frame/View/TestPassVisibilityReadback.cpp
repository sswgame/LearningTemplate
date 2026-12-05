// PassVisibilityReadbackTest — 되읽은 값은 그 요청 때 적은 값(배치 목록 · 프레임 · 뺀 종류)으로만 읽는다.
#include "pch.h"

#include "Engine/Renderer/Frame/View/PassVisibilityReadback.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    struct PassVisibilityReadbackTestAccess
    {
        static void writeMeta( PassVisibilityReadback& readback, uint64 serial, uint64 frameNumber )
        {
            PassVisibilityReadback::ReadbackMeta& meta = readback._arrMeta[serial % PassVisibilityReadback::kReadbackMetaCount];
            meta._serial                               = serial;
            meta._frameNumber                          = frameNumber;
        }
        static bool hasMeta( const PassVisibilityReadback& readback, uint64 serial ) { return readback.findMeta( serial ) != nullptr; }
        static constexpr uint32 kMetaCount = PassVisibilityReadback::kReadbackMetaCount;
    };
} // namespace sw

using namespace sw;

/**
 * @brief [PassVisibilityReadbackTest] 읽기가 칸 수보다 늦어 같은 칸을 뒤 요청이 덮었으면 앞 요청의 값을 찾지 못한다
 * @details 변이: 요청 번호를 맞춰 보지 않으면 앞 요청의 바이트를 뒤 요청의 배치 목록으로 해석한다(둘째 단언이 진다).
 */
SW_TEST_CASE( PassVisibilityReadbackTest, LateReadbackDoesNotUseOverwrittenMeta )
{
    using Access = PassVisibilityReadbackTestAccess;
    PassVisibilityReadback readback;
    Access::writeMeta( readback, 3, 30 );
    SW_EXPECT_TRUE( Access::hasMeta( readback, 3 ) );
    Access::writeMeta( readback, 3 + Access::kMetaCount, 40 ); // 같은 칸을 뒤 요청이 덮었다
    SW_EXPECT_FALSE( Access::hasMeta( readback, 3 ) );
    SW_EXPECT_TRUE( Access::hasMeta( readback, 3 + Access::kMetaCount ) );
    SW_EXPECT_EQUAL( 0u, readback.getCullStats()._batchCount ); // 되읽기 전 통계는 빈 한 벌이다
}
