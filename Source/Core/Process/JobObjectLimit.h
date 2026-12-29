/**
 * @file JobObjectLimit.h
 * @brief Windows Job Object 가 이 프로세스에 건 메모리 한도와 CPU 속도 제한을 읽습니다. 사양 조사(`HardwareDetectionResult::detect`)와 워커 수(`Process::getUsableProcessorCount`)가 씁니다.
 * @details 리눅스 컨트롤 그룹(`ControlGroup`)과 같은 자리다. 부하 검증의 하드웨어 흉내 · 컨테이너 · 작업 스케줄러가 Job Object 로 메모리와 CPU 를 묶는다.
 *          .NET 6 은 `Environment.ProcessorCount` 와 GC 힙 한도에서 같은 값을 같은 식으로 읽고, 언리얼 `NumberOfCores` 는 하드웨어 코어 수라 읽지 않는다.
 *          비율을 프로세서 수로 바꾸는 판정(`findProcessorLimit`)은 플랫폼과 무관해 단위 테스트가 가짜 값으로 부른다. 읽는 쪽(`read*`)은 Windows 에만 있고, 플랫폼과 무관한 입구는 `Process::readMemoryLimit` · `getUsableProcessorCount` 다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"

namespace sw
{
    /** @brief Job Object 한도 판정입니다(모두 static). */
    struct SW_API JobObjectLimit
    {
        /** @brief CPU 속도 제한의 100 % 값입니다(`CpuRate` · `MaxRate` 단위는 기계 전체 주기의 1/100 퍼센트). */
        static constexpr uint32 kFullCPURate = 10000;

#if defined( SW_PLATFORM_WINDOWS )
        // 다른 플랫폼의 부르는 쪽은 `Process::readMemoryLimit` · `getUsableProcessorCount` 를 부른다(빈 구현을 두지 않는다)
        /** @brief 이 프로세스가 든 Job 의 메모리 한도(바이트)입니다. 프로세스 한도와 Job 전체 한도 중 작은 쪽이고, 한도가 없으면 비어 있다. */
        [[nodiscard]] static optional<uint64> readMemoryLimit();
        /** @brief 이 프로세스가 든 Job 의 CPU 속도 제한(하드 캡 또는 최대 비율)을 `findProcessorLimit` 으로 센 값입니다. 제한이 없으면 비어 있다. */
        [[nodiscard]] static optional<uint32> readProcessorLimit();
#endif

    private:
        friend struct JobObjectLimitTestAccess; ///< 테스트만 비공개 멤버를 본다

        /**
         * @brief 기계 전체 주기에 대한 CPU 속도 제한 @p cpuRate 가 프로세서 @p totalProcessorCount 개 중 몇 개 몫인지 올림해 셉니다(최소 1).
         * @details 비율은 코어 하나의 몫이 아니고 기계 전체의 몫이다. 16 코어에서 5000 은 8 개다.
         * @return 제한이 없거나(0) 기계 전체 이상이면 비어 있다. 친화도 수와 작은 쪽을 고르는 것은 부르는 쪽이다.
         */
        [[nodiscard]] static optional<uint32> findProcessorLimit( uint32 cpuRate, uint32 totalProcessorCount );
    };
} // namespace sw
