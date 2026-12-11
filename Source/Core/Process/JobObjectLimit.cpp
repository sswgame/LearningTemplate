#include "pch.h"

#include "Core/Process/JobObjectLimit.h"

#include "Core/Math/MathUtil.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/PlatformOSHeaders.h"
#endif

namespace sw
{
    optional<uint32> JobObjectLimit::findProcessorLimit( uint32 cpuRate, uint32 totalProcessorCount )
    {
        if ( cpuRate == 0 || cpuRate >= kFullCPURate || totalProcessorCount == 0 )
            return nullopt;
        const uint64 scaled = static_cast<uint64>( cpuRate ) * totalProcessorCount;
        return static_cast<uint32>( MathUtil::max( uint64{ 1 }, ( scaled + kFullCPURate - 1 ) / kFullCPURate ) );
    }

#if defined( SW_PLATFORM_WINDOWS )
    optional<uint64> JobObjectLimit::readMemoryLimit()
    {
        // 핸들 nullptr 는 이 프로세스가 든 Job 이다. Job 밖이면 실패하거나 한도 표지가 비어 있다.
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
        if ( QueryInformationJobObject( nullptr, JobObjectExtendedLimitInformation, &limit, sizeof( limit ), nullptr ) == FALSE )
            return nullopt;
        optional<uint64> smallest;
        const DWORD      flags = limit.BasicLimitInformation.LimitFlags;
        if ( ( flags & JOB_OBJECT_LIMIT_PROCESS_MEMORY ) != 0 && limit.ProcessMemoryLimit != 0 )
            smallest = static_cast<uint64>( limit.ProcessMemoryLimit );
        // Job 전체 한도도 이 프로세스 하나가 넘을 수 없다(.NET GC 도 둘 중 작은 쪽을 쓴다)
        if ( ( flags & JOB_OBJECT_LIMIT_JOB_MEMORY ) != 0 && limit.JobMemoryLimit != 0 )
        {
            const uint64 jobBytes = static_cast<uint64>( limit.JobMemoryLimit );
            smallest              = smallest.has_value() ? MathUtil::min( *smallest, jobBytes ) : jobBytes;
        }
        return smallest;
    }

    optional<uint32> JobObjectLimit::readProcessorLimit()
    {
        JOBOBJECT_CPU_RATE_CONTROL_INFORMATION rateControl{};
        if ( QueryInformationJobObject( nullptr, JobObjectCpuRateControlInformation, &rateControl, sizeof( rateControl ), nullptr ) == FALSE )
            return nullopt;
        // 무게 기반(WEIGHT_BASED)은 다른 Job 과 나눌 비중일 뿐 상한이 아니라 건너뛴다
        constexpr DWORD kHardCap    = JOB_OBJECT_CPU_RATE_CONTROL_ENABLE | JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP;
        constexpr DWORD kMinMaxRate = JOB_OBJECT_CPU_RATE_CONTROL_ENABLE | JOB_OBJECT_CPU_RATE_CONTROL_MIN_MAX_RATE;
        uint32          cpuRate     = 0;
        if ( ( rateControl.ControlFlags & kHardCap ) == kHardCap )
            cpuRate = rateControl.CpuRate;
        else if ( ( rateControl.ControlFlags & kMinMaxRate ) == kMinMaxRate )
            cpuRate = rateControl.MaxRate;
        // 비율은 프로세서 그룹을 모두 합친 기계 전체의 몫이다
        return findProcessorLimit( cpuRate, static_cast<uint32>( GetActiveProcessorCount( ALL_PROCESSOR_GROUPS ) ) );
    }
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
    // Job Object 가 없다(리눅스 · Android 의 같은 자리는 `ControlGroup` 이다)
    optional<uint64> JobObjectLimit::readMemoryLimit()
    {
        return nullopt;
    }

    optional<uint32> JobObjectLimit::readProcessorLimit()
    {
        return nullopt;
    }
#else
    #error "Unsupported platform"
#endif
} // namespace sw
