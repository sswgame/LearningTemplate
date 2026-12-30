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
