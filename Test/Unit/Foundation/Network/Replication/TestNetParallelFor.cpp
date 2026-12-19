/**
 * @file TestNetParallelFor.cpp
 * @brief 연결마다의 작업 슬롯(`NetParallelScratch`) — `prepare` 를 빠뜨린 `getCurrent` 는 배열 밖을 쓰지 않고 계약 위반으로 멈춘다.
 */
#include "pch.h"

#include "Foundation/Network/Replication/NetParallelFor.h"
#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestNetParallelFor )

using namespace sw;

#if defined( SW_DO_CHECKS )
/**
 * @brief [NetParallelForTest] `prepare` 없이 부른 `getCurrent` 는 계약 위반을 한 번 보고한다(가로채기가 있는 검사 구성에서만 프로세스 안에서 본다)
 * @details 위반은 모든 구성에서 멈춘다(`reportContractViolation`). 고치기 전의 `SW_ASSERT` 는 배포 · 벤치 구성(`SW_NO_CHECKS`)에서 사라져 널 슬롯 배열 밖을 썼다 —
 *          그 구성은 가로채기가 없어 이 프로세스 안에서 멈춤을 볼 수 없고, 여기서는 보고가 정확히 한 번 나는지만 본다.
 */
SW_TEST_CASE( NetParallelForTest, AcquireWithoutPrepareIsAContractViolation )
{
    SW_EXPECT_LOG( "Core.Assert" ); // 계약 위반 보고는 오류 줄 하나를 남긴다
    const NetParallelFor      parallel; // 매니저 없음 — 지금 스레드의 슬롯은 0
    NetParallelScratch<int32> scratch;  // `prepare` 를 빠뜨렸다
    test::ScopedAssertCapture assertCapture;
    (void)&scratch.getCurrent( parallel ); // 반환은 읽지 않는다(위반 뒤의 결과)
    SW_EXPECT_EQUAL( 1u, assertCapture.getCount() );
}
#endif

/** @brief [NetParallelForTest] `prepare` 뒤의 `getCurrent` 는 지금 스레드의 슬롯을 준다(매니저가 없으면 슬롯 하나) */
SW_TEST_CASE( NetParallelForTest, AcquireAfterPrepareReturnsTheCurrentSlot )
{
    const NetParallelFor      parallel;
    NetParallelScratch<int32> scratch;
    scratch.prepare( parallel );
    SW_REQUIRE_EQUAL( size_t{ 1 }, scratch.getSlots().size() );
    scratch.getCurrent( parallel ) = 7;
    SW_EXPECT_EQUAL( 7, scratch.getSlots()[0] );
}

SW_TEST_FILE_END()
