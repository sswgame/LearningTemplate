// JobObjectLimit — Job Object CPU 속도 제한(기계 전체 주기의 1/100 퍼센트)을 프로세서 수로 바꾸는 판정(가짜 값이라 어느 플랫폼에서도 돈다).
#include "pch.h"

#include "Core/Process/JobObjectLimit.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct JobObjectLimitTestAccess @brief `JobObjectLimit` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct JobObjectLimitTestAccess
    {
        static optional<uint32> findProcessorLimit( uint32 cpuRate, uint32 totalProcessorCount ) { return JobObjectLimit::findProcessorLimit( cpuRate, totalProcessorCount ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestJobObjectLimit )

using namespace sw;

/**
 * @brief [JobObjectLimitTest] 비율은 기계 전체의 몫이라 프로세서 수를 곱해 올림한다(16 코어에서 5000 은 8, 1 은 1)
 * @details 5001 은 8.0016 개라 9 다. 64 코어 × 9999 처럼 큰 곱도 넘치지 않는다.
 */
SW_TEST_CASE( JobObjectLimitTest, ProcessorRateScalesWithMachineAndRoundsUp )
{
    const optional<uint32> half = JobObjectLimitTestAccess::findProcessorLimit( 5000, 16 );
    SW_EXPECT_TRUE( half.has_value() && *half == 8u );
    const optional<uint32> overHalf = JobObjectLimitTestAccess::findProcessorLimit( 5001, 16 );
    SW_EXPECT_TRUE( overHalf.has_value() && *overHalf == 9u );
    const optional<uint32> smallest = JobObjectLimitTestAccess::findProcessorLimit( 1, 16 );
    SW_EXPECT_TRUE( smallest.has_value() && *smallest == 1u );
    const optional<uint32> large = JobObjectLimitTestAccess::findProcessorLimit( 9999, 4096 );
    SW_EXPECT_TRUE( large.has_value() && *large == 4096u );
}

/** @brief [JobObjectLimitTest] 비율 0(제한 없음) · 기계 전체 이상 · 프로세서 수 0 은 한도 없음이다 */
SW_TEST_CASE( JobObjectLimitTest, ProcessorNoRateOrFullRateMeansNoLimit )
{
    SW_EXPECT_FALSE( JobObjectLimitTestAccess::findProcessorLimit( 0, 16 ).has_value() );
    SW_EXPECT_FALSE( JobObjectLimitTestAccess::findProcessorLimit( JobObjectLimit::kFullCPURate, 16 ).has_value() );
    SW_EXPECT_FALSE( JobObjectLimitTestAccess::findProcessorLimit( 20000, 16 ).has_value() );
    SW_EXPECT_FALSE( JobObjectLimitTestAccess::findProcessorLimit( 5000, 0 ).has_value() );
}

SW_TEST_FILE_END()
