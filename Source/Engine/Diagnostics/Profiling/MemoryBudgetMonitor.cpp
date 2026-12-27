/**
 * @file MemoryBudgetMonitor.cpp
 * @brief MemoryBudgetMonitor 구현입니다(예산 적용 · 프레임 검사 · 태그 표).
 */
#include "pch.h"

#include "Engine/Diagnostics/Profiling/MemoryBudgetMonitor.h"

#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"

namespace sw
{
    namespace
    {
        [[maybe_unused]] constexpr int32 kMemoryTenthScale = 10; ///< 소수 첫째 자리까지 정수로 든다(X10)

        /** @brief 바이트를 KB 의 10 배로 바꿉니다(소수 한 자리를 정수로 찍기 위해). */
        [[maybe_unused]] constexpr uint64 toKilobytesX10( uint64 bytes )
        {
            return ( bytes * kMemoryTenthScale ) / constant::memory::kBytesPerKilobyte;
        }
    } // namespace

    MemoryBudgetMonitor::MemoryBudgetMonitor()
        : _tagCounterSlots{}
        , _liveCounterSlot{ FrameProfilerSubsystem::kInvalidSlot }
    {
        _tagCounterSlots.fill( FrameProfilerSubsystem::kInvalidSlot );
    }

    void MemoryBudgetMonitor::applyBudget( const MemoryBudgetSettings& budget, MemoryProfiler& profiler )
    {
        array<uint64, kMemoryTagCount> budgetBytes{};
        for ( const auto& entry : budget._budgetMap )
        {
            MemoryTag tag{ MemoryTag::Unknown };
            if ( tryGetMemoryTagByName( entry.first, tag ) )
                budgetBytes[static_cast<uint32>( tag )] = static_cast<uint64>( entry.second._megabytes * static_cast<float64>( constant::memory::kBytesPerMegabyte ) );
        }
        for ( uint32 tagIndex = 0; tagIndex < kMemoryTagCount; ++tagIndex )
        {
            profiler.setBudget( static_cast<MemoryTag>( tagIndex ), budgetBytes[tagIndex] );
        }
    }

    void MemoryBudgetMonitor::applyEngineBudget()
    {
        MemoryProfiler* pProfiler = engine::findSubsystem<MemoryProfiler>();
        if ( pProfiler == nullptr )
            return;
        applyBudget( engine::getSubsystem<EngineConfig>()._memoryBudget, *pProfiler );
    }

    void MemoryBudgetMonitor::onFrameEnd()
    {
        MemoryProfiler* pProfiler = engine::findSubsystem<MemoryProfiler>();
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
        frameProfiler.addCount( _liveCounterSlot, profiler.getLiveAllocatedBytes() / constant::memory::kBytesPerKilobyte );

        for ( uint32 tagIndex = 0; tagIndex < kMemoryTagCount; ++tagIndex )
        {
            const MemoryTag tag = static_cast<MemoryTag>( tagIndex );
            if ( profiler.getBudget( tag ) == 0 )
                continue;
            if ( _tagCounterSlots[tagIndex] == FrameProfilerSubsystem::kInvalidSlot )
            {
                StringBuilder<constant::buffer::kMax64> scopeName;
                scopeName.appendFormat( "Mem.%#KB", getMemoryTagName( tag ) );
                _tagCounterSlots[tagIndex] = frameProfiler.registerScope( scopeName.c_str() );
            }
            frameProfiler.addCount( _tagCounterSlots[tagIndex], profiler.getStats( tag )._currentAllocatedBytes / constant::memory::kBytesPerKilobyte );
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
                        totalX10 / kMemoryTenthScale, totalX10 % kMemoryTenthScale, liveCount );
        for ( const MemoryTag tag : profiler.makeTagOrderByLiveBytes() )
        {
            const MemoryProfileStats& stats  = profiler.getStats( tag );
            const uint64              bytes  = stats._currentAllocatedBytes;
            const uint64              budget = stats._budgetBytes;
            if ( bytes == 0 && budget == 0 )
                continue;
            const uint64 kilobytesX10 = toKilobytesX10( bytes );
            const uint64 peakX10      = toKilobytesX10( stats._peakAllocatedBytes );
            const uint64 sharePermill = liveBytes == 0 ? 0 : (bytes * constant::ratio::kPermille<uint64>) / liveBytes;
            if ( budget == 0 )
            {
                SW_LOG_INFO_ID( "MemoryBudget.KBBlocksPeakKB", "[Memory]   %#  %#.%# KB  %#.%#%%  %# blocks | peak %#.%# KB  %# blocks", getMemoryTagName( tag ), kilobytesX10 / kMemoryTenthScale, kilobytesX10 % kMemoryTenthScale,
                                sharePermill / kMemoryTenthScale, sharePermill % kMemoryTenthScale, stats._currentAllocationCount, peakX10 / kMemoryTenthScale, peakX10 % kMemoryTenthScale,
                                stats._peakAllocationCount );
                continue;
            }
            const uint64 usePermill = (bytes * constant::ratio::kPermille<uint64>) / budget;
            SW_LOG_INFO_ID( "MemoryBudget.KBBlocksPeakKB2", "[Memory]   %#  %#.%# KB  %#.%#%%  %# blocks | peak %#.%# KB  %# blocks | budget %# KB  %#.%#%%%#", getMemoryTagName( tag ),
                            kilobytesX10 / kMemoryTenthScale, kilobytesX10 % kMemoryTenthScale, sharePermill / kMemoryTenthScale, sharePermill % kMemoryTenthScale, stats._currentAllocationCount, peakX10 / kMemoryTenthScale,
                            peakX10 % kMemoryTenthScale, stats._peakAllocationCount, budget / constant::memory::kBytesPerKilobyte, usePermill / kMemoryTenthScale, usePermill % kMemoryTenthScale,
                            bytes > budget ? "  OVER" : "" );
        }

        const uint64 platformBytes = MemoryProfiler::getPlatformHeapBytes();
        const uint64 swBlockBytes  = Memory::isInCRTHeap() ? liveBytes + liveCount * Memory::getAllocationHeaderSize() : 0;
        if ( platformBytes > swBlockBytes )
        {
            const uint64 outsideX10 = toKilobytesX10( platformBytes - swBlockBytes );
            SW_LOG_INFO_ID( "MemoryBudget.OutsideSwAllocatorStd", "[Memory]   (outside the sw allocator — std::allocator · third-party · static init)  %#.%# KB", outsideX10 / kMemoryTenthScale, outsideX10 % kMemoryTenthScale );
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
            SW_LOG_INFO_ID( "MemoryBudget.OutsideSwAllocatorCumulative", "[Memory]   (outside the sw allocator, cumulative since start)  %#.%# KB in %# allocations", outsideX10 / kMemoryTenthScale, outsideX10 % kMemoryTenthScale, outsideCount );
        }
#endif
    }
} // namespace sw
