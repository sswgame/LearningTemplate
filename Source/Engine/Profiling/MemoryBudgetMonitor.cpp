/**
 * @file MemoryBudgetMonitor.cpp
 * @brief MemoryBudgetMonitor 구현입니다(예산 JSON · 프레임 검사 · 태그 표).
 */
#include "pch.h"

#include "Engine/Profiling/MemoryBudgetMonitor.h"

#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Config/EngineConfig.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        /** @brief 바이트를 KB 의 10 배로 바꿉니다(소수 한 자리를 정수로 찍기 위해). */
        [[maybe_unused]] constexpr uint64 toKilobytesX10( uint64 bytes )
        {
            return ( bytes * 10 ) / constant::memory::kBytesPerKilobyte;
        }
    } // namespace
} // namespace sw

namespace sw
{
    MemoryBudgetMonitor::MemoryBudgetMonitor()
        : _arrTagCounterSlot{}
        , _liveCounterSlot{ FrameProfilerSubsystem::kInvalidSlot }
    {
        _arrTagCounterSlot.fill( FrameProfilerSubsystem::kInvalidSlot );
    }

    void MemoryBudgetSettings::validate( ValidationContext& context ) const
    {
        array<uint8, kMemoryTagCount> arrListed{};
        for ( const auto& budget : _mapBudget )
        {
            const MemoryBudgetEntry&                 entry = budget.second;
            MemoryTag                                tag{ MemoryTag::Unknown };
            StringBuilder<constant::buffer::kMax128> detailBuilder;
            detailBuilder.appendFormat( "'%#'", budget.first );
            if ( MemoryProfiler::findMemoryTagByName( budget.first, tag ) == false )
            {
                context.addError( "MemoryBudgetSettings.Invalid", "_memoryBudget: a budget entry names an unknown memory tag (%#)", detailBuilder.view() );
                return;
            }
            if ( entry._megabytes <= 0.0 )
            {
                context.addError( "MemoryBudgetSettings.Invalid", "_memoryBudget: a budget entry's _megabytes must be a positive number (%#)", detailBuilder.view() );
                return;
            }
            uint8& listed = arrListed[static_cast<uint32>( tag )];
            if ( listed == SW_TRUE ) // 태그 이름은 대소문자를 무시하므로 표의 키가 달라도 같은 태그일 수 있다
            {
                context.addError( "MemoryBudgetSettings.Invalid", "_memoryBudget: a budget entry lists its tag twice (%#)", detailBuilder.view() );
                return;
            }
            listed = SW_TRUE;
        }
        return;
    }

    expected<void> MemoryBudgetMonitor::applyBudgetJSON( string_view jsonText, MemoryProfiler& profiler )
    {
        const expected<MemoryBudgetSettings> budget = ConfigSubsystem::parseConfig<MemoryBudgetSettings>( jsonText, "MemoryBudget" );
        if ( budget.has_value() == false )
            return unexpected( budget.error() );
        applyBudget( *budget, profiler );
        return {};
    }

    void MemoryBudgetMonitor::applyBudget( const MemoryBudgetSettings& budget, MemoryProfiler& profiler )
    {
        array<uint64, kMemoryTagCount> arrBudgetBytes{};
        for ( const auto& entry : budget._mapBudget )
        {
            MemoryTag tag{ MemoryTag::Unknown };
            if ( MemoryProfiler::findMemoryTagByName( entry.first, tag ) )
                arrBudgetBytes[static_cast<uint32>( tag )] = static_cast<uint64>( entry.second._megabytes * static_cast<float64>( constant::memory::kBytesPerMegabyte ) );
        }
        for ( uint32 tagIndex = 0; tagIndex < kMemoryTagCount; ++tagIndex )
        {
            profiler.setBudget( static_cast<MemoryTag>( tagIndex ), arrBudgetBytes[tagIndex] );
        }
    }

    void MemoryBudgetMonitor::applyEngineBudget()
    {
        MemoryProfiler* pProfiler = MemoryProfiler::getActive();
        if ( pProfiler == nullptr )
            return;
        applyBudget( engine::getSubsystem<EngineConfig>()._memoryBudget, *pProfiler );
    }

    void MemoryBudgetMonitor::onFrameEnd()
    {
        MemoryProfiler* pProfiler = MemoryProfiler::getActive();
        if ( pProfiler == nullptr )
            return;

        if ( pProfiler->isTrackingEnabled() == false )
            return;

        (void)pProfiler->reportExceededBudgets();
        addFrameProfilerCounters( *pProfiler );
    }

    void MemoryBudgetMonitor::addFrameProfilerCounters( const MemoryProfiler& profiler )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        if ( engine::isEveryEngineSubsystemBound() == false )
            return;
        FrameProfilerSubsystem& frameProfiler = engine::getSubsystem<FrameProfilerSubsystem>();
        if ( frameProfiler.isEnabled() == false )
            return;

        if ( _liveCounterSlot == FrameProfilerSubsystem::kInvalidSlot )
            _liveCounterSlot = frameProfiler.registerScope( "Mem.LiveKB" );
        frameProfiler.addCount( _liveCounterSlot, profiler.getLiveAllocatedBytes() / 1024 );

        for ( uint32 tagIndex = 0; tagIndex < kMemoryTagCount; ++tagIndex )
        {
            const MemoryTag tag = static_cast<MemoryTag>( tagIndex );
            if ( profiler.getBudget( tag ) == 0 )
                continue;
            if ( _arrTagCounterSlot[tagIndex] == FrameProfilerSubsystem::kInvalidSlot )
            {
                fixed_string<constant::buffer::kMax64> scopeName;
                formatstring( scopeName.data(), scopeName.capacity(), "Mem.%#KB", MemoryProfiler::getMemoryTagName( tag ) );
                _arrTagCounterSlot[tagIndex] = frameProfiler.registerScope( scopeName.c_str() );
            }
            frameProfiler.addCount( _arrTagCounterSlot[tagIndex], profiler.getStats( tag )._currentAllocatedBytes / 1024 );
        }
    }

    void MemoryBudgetMonitor::logMemoryReport( [[maybe_unused]] const MemoryProfiler& profiler, [[maybe_unused]] const utf8* pTitle )
    {
        // 보고는 Info 로그로만 나간다. 그것이 사라지는 구성에는 본문도 두지 않는다.
#if SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_INFO )
        const uint64 liveBytes = profiler.getLiveAllocatedBytes();
        const uint64 liveCount = profiler.getLiveAllocationCount();
        const uint64 totalX10  = toKilobytesX10( liveBytes );
        SW_LOG_INFO_ID( "MemoryBudget.TagLiveSwAllocator", "[Memory] %# — by tag (live, sw allocator)  %#.%# KB in %# blocks   [live KB  share  blocks | peak KB  peak blocks | budget KB  use%%]", pTitle,
                        totalX10 / 10, totalX10 % 10, liveCount );
        for ( const MemoryTag tag : profiler.makeTagOrderByLiveBytes() )
        {
            const MemoryProfileStats& stats  = profiler.getStats( tag );
            const uint64              bytes  = stats._currentAllocatedBytes;
            const uint64              budget = stats._budgetBytes;
            if ( bytes == 0 && budget == 0 )
                continue;
            const uint64 kbX10        = toKilobytesX10( bytes );
            const uint64 peakX10      = toKilobytesX10( stats._peakAllocatedBytes );
            const uint64 sharePermill = liveBytes == 0 ? 0 : (bytes * constant::ratio::kPermille<uint64>) / liveBytes;
            if ( budget == 0 )
            {
                SW_LOG_INFO_ID( "MemoryBudget.KBBlocksPeakKB", "[Memory]   %#  %#.%# KB  %#.%#%%  %# blocks | peak %#.%# KB  %# blocks", MemoryProfiler::getMemoryTagName( tag ), kbX10 / 10, kbX10 % 10,
                                sharePermill / 10, sharePermill % 10, stats._currentAllocationCount, peakX10 / 10, peakX10 % 10,
                                stats._peakAllocationCount );
                continue;
            }
            const uint64 usePermill = (bytes * constant::ratio::kPermille<uint64>) / budget;
            SW_LOG_INFO_ID( "MemoryBudget.KBBlocksPeakKB2", "[Memory]   %#  %#.%# KB  %#.%#%%  %# blocks | peak %#.%# KB  %# blocks | budget %# KB  %#.%#%%%#", MemoryProfiler::getMemoryTagName( tag ),
                            kbX10 / 10, kbX10 % 10, sharePermill / 10, sharePermill % 10, stats._currentAllocationCount, peakX10 / 10,
                            peakX10 % 10, stats._peakAllocationCount, budget / 1024, usePermill / 10, usePermill % 10,
                            bytes > budget ? "  OVER" : "" );
        }

        const uint64 platformBytes = MemoryProfiler::getPlatformHeapBytes();
        const uint64 swBlockBytes  = Memory::isInCRTHeap() ? liveBytes + liveCount * Memory::getAllocationHeaderSize() : 0;
        if ( platformBytes > swBlockBytes )
        {
            const uint64 outsideX10 = toKilobytesX10( platformBytes - swBlockBytes );
            SW_LOG_INFO_ID( "MemoryBudget.OutsideSwAllocatorStd", "[Memory]   (outside the sw allocator — std::allocator · third-party · static init)  %#.%# KB", outsideX10 / 10, outsideX10 % 10 );
        }

        uint64 platformTotalBytes{ 0 };
        uint64 platformRequestCount{ 0 };
        if ( MemoryProfiler::getPlatformHeapTotals( platformTotalBytes, platformRequestCount ) )
        {
            // 힙 백엔드가 crt 면 sw 블록도 CRT 에서 온다(헤더 포함). 그때 추적을 켜기 전(기동 맨 앞)의 sw 할당은 밖 몫으로 세인다 — 근사다.
            const uint64 swCount      = Memory::isInCRTHeap() ? profiler.getTotalAllocationCount() : 0;
            const uint64 swBytes      = Memory::isInCRTHeap() ? profiler.getTotalAllocatedBytes() + swCount * Memory::getAllocationHeaderSize() : 0;
            const uint64 outsideCount = platformRequestCount > swCount ? platformRequestCount - swCount : 0;
            const uint64 outsideX10   = toKilobytesX10( platformTotalBytes > swBytes ? platformTotalBytes - swBytes : 0 );
            SW_LOG_INFO_ID( "MemoryBudget.OutsideSwAllocatorCumulative", "[Memory]   (outside the sw allocator, cumulative since start)  %#.%# KB in %# allocations", outsideX10 / 10, outsideX10 % 10, outsideCount );
        }
#endif
    }
} // namespace sw
