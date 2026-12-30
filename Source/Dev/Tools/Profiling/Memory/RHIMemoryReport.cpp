#include "pch.h"

#include "Dev/Tools/Profiling/Memory/RHIMemoryReport.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/FormatString.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct RHIMemoryReportInternal
        {
            /** @brief 바이트를 보고 단위(MB)로 바꿉니다. */
            static constexpr float64 toMegabytes( uint64 bytes ) { return static_cast<float64>( bytes ) / static_cast<float64>( constant::memory::kBytesPerMegabyte ); }

            /** @brief 아는 값은 "12.3 MB", 모르는 값은 "unknown" 으로 적습니다. */
            static void formatMegabytes( uint64 bytes, bool bKnown, utf8* pOut, uint32 capacity )
            {
                if ( bKnown == false )
                {
                    formatstring( pOut, capacity, "unknown" );
                    return;
                }
                formatstring( pOut, capacity, "%.1f MB", toMegabytes( bytes ) );
            }
        };
    } // namespace

    void RHIMemoryReport::logTypeTable( const RHIMemoryTracker& tracker, const utf8* pBackendName )
    {
        const RHIMemorySummary summary = tracker.makeSummary();

        SW_LOG_INFO_ID( "RHIMemoryTracker.GPUMemoryTypeLive", "[Profile] GPU memory by type (live, %# · %# size)  %.1f MB in %# resources  + %# of unknown size", pBackendName,
                        EnumNameCache::getEnumName( summary._sizeBasis ), RHIMemoryReportInternal::toMegabytes( summary._trackedBytes ), summary._liveCount, summary._unknownSizeCount );
        for ( const RHIMemoryType type : makeTypeOrderByLiveBytes( tracker ) )
        {
            const RHIMemoryTypeStats stats = tracker.getStats( type );
            if ( stats._liveBytes == 0 && stats._unknownSizeCount == 0 )
                continue;
            const float64 sharePercent = summary._trackedBytes == 0 ? 0.0 : static_cast<float64>( stats._liveBytes ) * constant::ratio::kPercent<float64> / static_cast<float64>( summary._trackedBytes );
            SW_LOG_INFO_ID( "RHIMemoryTracker.MBResourcesUnknownSize", "[Profile]   %#  %.1f MB  %.1f%%  %# resources  + %# of unknown size", EnumNameCache::getEnumName( type ), RHIMemoryReportInternal::toMegabytes( stats._liveBytes ),
                            sharePercent, stats._liveCount, stats._unknownSizeCount );
        }

        const RHIMemoryBudget& budget = summary._budget;
        utf8                   arrUsage[constant::buffer::kMax32]{};
        utf8                   arrBudget[constant::buffer::kMax32]{};
        utf8                   arrAvailable[constant::buffer::kMax32]{};
        RHIMemoryReportInternal::formatMegabytes( budget._usageBytes, budget._bUsageKnown != SW_FALSE, arrUsage, constant::buffer::kMax32 );
        RHIMemoryReportInternal::formatMegabytes( budget._budgetBytes, budget._bBudgetKnown != SW_FALSE, arrBudget, constant::buffer::kMax32 );
        RHIMemoryReportInternal::formatMegabytes( budget._availableBytes, budget._bAvailableKnown != SW_FALSE, arrAvailable, constant::buffer::kMax32 );
        const utf8* pScope = "";
        if ( budget._bUsageKnown != SW_FALSE )
            pScope = budget._scope == RHIMemoryScope::Process ? " (this process)" : " (whole device, including other processes)";
        SW_LOG_INFO_ID( "RHIMemoryTracker.DriverUsageBudgetAvailable", "[Profile]   driver: usage %#%#  budget %#  available %#", arrUsage, pScope, arrBudget, arrAvailable );
        if ( summary._bOutsideKnown == SW_FALSE )
        {
            SW_LOG_INFO_ID( "RHIMemoryTracker.OutsideTrackerSwapChain", "[Profile]   (outside the tracker - swap chain, driver internals, device resources not in the tracker)  unknown - no driver usage for this process" );
            return;
        }
        // 음수가 나온다(할당자가 잡은 값보다 리소스 크기 합이 크다) — `toMegabytes` 는 부호 없는 값을 받는다
        SW_LOG_INFO_ID( "RHIMemoryTracker.OutsideTrackerSwapChain2", "[Profile]   (outside the tracker - swap chain, driver internals, device resources not in the tracker)  %.1f MB",
                        static_cast<float64>( summary._outsideBytes ) / static_cast<float64>( constant::memory::kBytesPerMegabyte ) );
    }

    array<RHIMemoryType, kEnumCount<RHIMemoryType>> RHIMemoryReport::makeTypeOrderByLiveBytes( const RHIMemoryTracker& tracker )
    {
        // 정렬하는 동안 다른 스레드가 값을 바꿔도 비교가 흔들리지 않게 한 번 읽어 둔다.
        array<uint64, kEnumCount<RHIMemoryType>>        arrLiveBytes{};
        array<RHIMemoryType, kEnumCount<RHIMemoryType>> arrType{};
        for ( uint32 typeIndex = 0; typeIndex < kEnumCount<RHIMemoryType>; ++typeIndex )
        {
            arrType[typeIndex]      = static_cast<RHIMemoryType>( typeIndex );
            arrLiveBytes[typeIndex] = tracker.getStats( arrType[typeIndex] )._liveBytes;
        }
        VectorUtil::sort<SortStability::Stable>( arrType, [&arrLiveBytes]( RHIMemoryType lhs, RHIMemoryType rhs )
        { return arrLiveBytes[static_cast<uint32>( lhs )] > arrLiveBytes[static_cast<uint32>( rhs )]; } );
        return arrType;
    }
} // namespace sw
