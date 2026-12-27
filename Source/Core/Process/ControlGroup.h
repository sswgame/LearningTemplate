/**
 * @file ControlGroup.h
 * @brief 리눅스 컨트롤 그룹(cgroup v2 · v1)이 이 프로세스에 건 메모리 한도와 CPU 몫을 읽습니다. 사양 조사(`HardwareDetectionResult::detect`)와 워커 수(`Process::getUsableProcessorCount`)가 씁니다.
 * @details 컨테이너(도커 `--memory` · `--cpus`)와 Android 앱 프로세스는 기계 전체보다 작은 한도 안에서 돈다. `sysconf( _SC_PHYS_PAGES )` · 친화도 마스크는 그 한도를 보지 못한다.
 *          JVM(`UseContainerSupport`) · .NET 이 같은 파일을 같은 차례로 읽는다. 판정(`find*`)은 파일 읽기를 함수로 받아 플랫폼과 무관하고 단위 테스트가 가짜 파일로 부른다.
 *          디스크를 읽는 쪽(`read*`)은 리눅스 · Android 에만 있고, 플랫폼과 무관한 입구는 `Process::readMemoryLimit` · `getUsableProcessorCount` 다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"

namespace sw
{
    /** @brief 컨트롤 그룹 한도 판정입니다(모두 static). */
    struct SW_API ControlGroup
    {
        /** @brief 파일 하나를 통째로 읽는 함수입니다(`Process::readKernelFile` 꼴). `Read` 가 아니면 그 파일을 건너뛴다. */
        using ReadFileFunction = Delegate<ReadResult( string_view path, string& outText )>;

        /**
         * @brief `/proc/self/cgroup` 글 @p procSelfText 에서 메모리 컨트롤러의 그룹을 찾고, 그 그룹부터 마운트 뿌리까지 한도 파일을 읽어 가장 작은 값을 고릅니다.
         * @details v1 줄(`4:memory:/docker/id`, 컨트롤러는 쉼표로 묶일 수 있다)이 있으면 `/sys/fs/cgroup/memory/<그룹>/memory.limit_in_bytes`, 없으면 v2 줄
         *          (`0::/그룹`)의 `/sys/fs/cgroup/<그룹>/memory.max` 다. 두 판이 섞인 구성은 v2 줄이 함께 있어도 컨트롤러가 v1 에 붙어 있다.
         *          부모 그룹 한도도 이 프로세스에 걸려 위로 올라가며 본다. 도커 v1 은 호스트 쪽 경로(`/docker/<id>`)가 적히지만 컨테이너 안의 마운트 뿌리가
         *          곧 그 그룹이라, 없는 파일은 건너뛰고 뿌리에서 읽는다. `max` 는 한도 없음이다.
         * @return 가장 작은 한도(바이트)입니다. 하나도 못 읽으면 비어 있다. v1 의 "한도 없음" 은 아주 큰 수라 부르는 쪽이 물리 메모리와 작은 쪽을 고른다.
         */
        [[nodiscard]] static optional<uint64> findMemoryLimit( string_view procSelfText, const ReadFileFunction& readFile );

        /**
         * @brief @p procSelfText 에서 CPU 컨트롤러의 그룹을 찾고, 그 그룹부터 마운트 뿌리까지 몫 / 주기를 읽어 가장 작은 몫을 올림한 프로세서 수를 고릅니다(최소 1).
         * @details v1 은 `/sys/fs/cgroup/cpu/<그룹>/cpu.cfs_quota_us` · `cpu.cfs_period_us`(몫 -1 은 제한 없음), v2 는 `/sys/fs/cgroup/<그룹>/cpu.max`
         *          (`<몫> <주기>`, 몫 `max` 는 제한 없음)다. 그룹 찾기 · 위로 오르기는 `findMemoryLimit` 과 같다.
         * @return 몫이 걸린 그룹이 없으면 비어 있다. 친화도 수와 작은 쪽을 고르는 것은 부르는 쪽(`Process::getUsableProcessorCount`)이다.
         */
        [[nodiscard]] static optional<uint32> findProcessorLimit( string_view procSelfText, const ReadFileFunction& readFile );

#if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        // 다른 플랫폼의 부르는 쪽은 `Process::readMemoryLimit` · `getUsableProcessorCount` 를 부른다(빈 구현을 두지 않는다)
        /** @brief 이 프로세스의 `findMemoryLimit` 입니다. `/proc/self/cgroup` 을 못 읽으면 비어 있다. */
        [[nodiscard]] static optional<uint64> readMemoryLimit();
        /** @brief 이 프로세스의 `findProcessorLimit` 입니다. `/proc/self/cgroup` 을 못 읽으면 비어 있다. */
        [[nodiscard]] static optional<uint32> readProcessorLimit();
#endif
    };
} // namespace sw
