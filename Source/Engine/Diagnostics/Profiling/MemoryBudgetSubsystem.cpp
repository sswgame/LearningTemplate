#include "pch.h"

#include "Engine/Diagnostics/Profiling/MemoryBudgetSubsystem.h"

#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Subsystem/ContentRootSubsystem.h"
#include "Engine/System/Subsystem/CrashHandlerSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 바이트를 보고 단위(KB)로 바꿉니다. */
        [[maybe_unused]] constexpr float64 toKilobytes( uint64 bytes )
        {
            return static_cast<float64>( bytes ) / static_cast<float64>( constant::memory::kBytesPerKilobyte );
        }

        /** @brief @p part 가 @p whole 에서 차지하는 백분율입니다(@p whole 이 0 이면 0). */
        [[maybe_unused]] constexpr float64 toPercent( uint64 part, uint64 whole )
        {
            return whole == 0 ? 0.0 : static_cast<float64>( part ) * constant::ratio::kPercent<float64> / static_cast<float64>( whole );
        }
    } // namespace

    MemoryBudgetSubsystem::MemoryBudgetSubsystem( const CrashHandlerSubsystem& crashHandler )
        : _crashHandler{ crashHandler }
        , _arrTagCounterSlot{}
        , _liveCounterSlot{ FrameProfilerSubsystem::kInvalidSlot }
        , _bBudgetApplied{ SW_FALSE }
    {
        _arrTagCounterSlot.fill( FrameProfilerSubsystem::kInvalidSlot );
    }

    span<const utf8* const> MemoryBudgetSubsystem::getSubsystemDependencies() const
    {
        // 예산 표는 게임 프로젝트 폴더에 있다 — 콘텐츠 루트 · 게임을 정하는 단계 뒤에 선다.
        static constexpr const utf8* kArrDependency[] = { ContentRootSubsystem::kSubsystemName };
        return kArrDependency;
    }

    void MemoryBudgetSubsystem::onFrameEnd()
    {
        MemoryProfiler* const pProfiler = engine::EngineScopeUtil::findSubsystem<MemoryProfiler>();
        if ( pProfiler == nullptr )
            return;
        if ( _bBudgetApplied == SW_FALSE )
        {
            _bBudgetApplied = SW_TRUE;
            if ( _crashHandler.isCrashReporterProcess() == false )
                applyBudget( engine::EngineScopeUtil::getSubsystem<EngineConfig>()._memoryBudget, *pProfiler );
        }
        if ( pProfiler->isTrackingEnabled() == false )
            return;
        (void)pProfiler->reportExceededBudgets();
        addFrameProfilerCounters( *pProfiler );
    }

    void MemoryBudgetSubsystem::logMemoryReport( [[maybe_unused]] const MemoryProfiler& profiler, [[maybe_unused]] const utf8* pTitle )
    {
        // 보고는 Info 로그로만 나간다. 그것이 사라지는 구성에는 본문도 두지 않는다.
#if SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_INFO )
        const uint64 liveBytes = profiler.getLiveAllocatedBytes();
        const uint64 liveCount = profiler.getLiveAllocationCount();
        SW_LOG_INFO_ID( "MemoryBudget.TagLiveSwAllocator", "[Memory] %# — by tag (live, sw allocator)  %.1f KB in %# blocks   [live KB  share  blocks | peak KB  peak blocks | budget KB  use%%]", pTitle,
                        toKilobytes( liveBytes ), liveCount );
        for ( const MemoryTag tag : profiler.makeTagOrderByLiveBytes() )
        {
            const MemoryProfileStats& stats  = profiler.getStats( tag );
            const uint64              bytes  = stats._currentAllocatedBytes;
            const uint64              budget = stats._budgetBytes;
            if ( bytes == 0 && budget == 0 )
                continue;
            if ( budget == 0 )
            {
                SW_LOG_INFO_ID( "MemoryBudget.KBBlocksPeakKB", "[Memory]   %#  %.1f KB  %.1f%%  %# blocks | peak %.1f KB  %# blocks", Memory::getMemoryTagName( tag ), toKilobytes( bytes ), toPercent( bytes, liveBytes ),
                                stats._currentAllocationCount, toKilobytes( stats._peakAllocatedBytes ), stats._peakAllocationCount );
                continue;
            }
            SW_LOG_INFO_ID( "MemoryBudget.KBBlocksPeakKB2", "[Memory]   %#  %.1f KB  %.1f%%  %# blocks | peak %.1f KB  %# blocks | budget %# KB  %.1f%%%#", Memory::getMemoryTagName( tag ), toKilobytes( bytes ),
                            toPercent( bytes, liveBytes ), stats._currentAllocationCount, toKilobytes( stats._peakAllocatedBytes ), stats._peakAllocationCount, budget / constant::memory::kBytesPerKilobyte,
                            toPercent( bytes, budget ), bytes > budget ? "  OVER" : "" );
        }

        const uint64 platformBytes = MemoryProfiler::getPlatformHeapBytes();
        const uint64 swBlockBytes  = Memory::isInCRTHeap() ? liveBytes + liveCount * Memory::getAllocationHeaderSize() : 0;
        if ( platformBytes > swBlockBytes )
            SW_LOG_INFO_ID( "MemoryBudget.OutsideSwAllocatorStd", "[Memory]   (outside the sw allocator — std::allocator · third-party · static init)  %.1f KB", toKilobytes( platformBytes - swBlockBytes ) );

        uint64 platformTotalBytes{ 0 };
        uint64 platformRequestCount{ 0 };
        if ( MemoryProfiler::tryGetPlatformHeapTotals( platformTotalBytes, platformRequestCount ) )
        {
            // 힙 백엔드가 crt 면 sw 블록도 CRT 에서 온다(헤더 포함). 그때 추적을 켜기 전(기동 맨 앞)의 sw 할당은 밖 몫으로 세인다 — 근사다.
            const uint64 swCount      = Memory::isInCRTHeap() ? profiler.getTotalAllocationCount() : 0;
            const uint64 swBytes      = Memory::isInCRTHeap() ? profiler.getTotalAllocatedBytes() + swCount * Memory::getAllocationHeaderSize() : 0;
            const uint64 outsideCount = platformRequestCount > swCount ? platformRequestCount - swCount : 0;
            SW_LOG_INFO_ID( "MemoryBudget.OutsideSwAllocatorCumulative", "[Memory]   (outside the sw allocator, cumulative since start)  %.1f KB in %# allocations",
                            toKilobytes( platformTotalBytes > swBytes ? platformTotalBytes - swBytes : 0 ), outsideCount );
        }
#endif
    }

    void MemoryBudgetSubsystem::addFrameProfilerCounters( const MemoryProfiler& profiler )
    {
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return;
        FrameProfilerSubsystem& frameProfiler = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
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
            if ( _arrTagCounterSlot[tagIndex] == FrameProfilerSubsystem::kInvalidSlot )
            {
                StringBuilder<constant::buffer::kMax64> scopeName;
                scopeName.appendFormat( "Mem.%#KB", Memory::getMemoryTagName( tag ) );
                _arrTagCounterSlot[tagIndex] = frameProfiler.registerScope( scopeName.c_str() );
            }
            frameProfiler.addCount( _arrTagCounterSlot[tagIndex], profiler.getStats( tag )._currentAllocatedBytes / constant::memory::kBytesPerKilobyte );
        }
    }

    void MemoryBudgetSubsystem::applyBudget( const MemoryBudgetSettings& budget, MemoryProfiler& profiler )
    {
        array<uint64, kMemoryTagCount> arrBudgetBytes{};
        for ( const auto& entry : budget._mapBudget )
        {
            MemoryTag tag{ MemoryTag::Unknown };
            if ( Memory::tryGetMemoryTagByName( entry.first, tag ) )
                arrBudgetBytes[static_cast<uint32>( tag )] = static_cast<uint64>( entry.second._megabytes * static_cast<float64>( constant::memory::kBytesPerMegabyte ) );
        }
        for ( uint32 tagIndex = 0; tagIndex < kMemoryTagCount; ++tagIndex )
        {
            profiler.setBudget( static_cast<MemoryTag>( tagIndex ), arrBudgetBytes[tagIndex] );
        }
    }
} // namespace sw
