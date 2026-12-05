#include "pch.h"

#include "Engine/Renderer/Frame/Timeline/GPUTimingRow.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/StringUtil.h"

#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Profiling/ProfileStatGroup.h"

namespace sw
{
    string GPUTimingRow::makePassScopeName( string_view passName )
    {
        // 앞머리는 보고 표에서 같은 이름의 CPU 구간과 눈으로 가르는 라벨이다. 무엇의 구간인지는 그룹(`ProfileStatGroup::kGPUPass`)이 든다.
        string scopeName{ "GPU." };
        scopeName += string{ passName };
        return scopeName;
    }

    vector<GPUTimingRow> GPUTimingRow::collect( const FrameProfilerSubsystem& profiler )
    {
        vector<GPUTimingRow> listRow;
        const uint32         scopeCount = profiler.getScopeCount();
        for ( uint32 slot = 0; slot < scopeCount; ++slot )
        {
            if ( profiler.findScopeGroup( slot ) != &ProfileStatGroup::kGPUPass )
                continue;
            GPUTimingRow& row = listRow.emplace_back();
            row._name         = profiler.findScopeName( slot );
            row._milliseconds = static_cast<float64>( profiler.getLastFrameNanos( slot ) ) / static_cast<float64>( constant::time::kNanosecondsPerMillisecond );
        }
        VectorUtil::sort( listRow, Descending<&GPUTimingRow::_milliseconds>{} );
        return listRow;
    }

    bool GPUTimingRow::findMilliseconds( const FrameProfilerSubsystem& profiler, string_view passName, float64& outMilliseconds )
    {
        const string scopeName  = makePassScopeName( passName );
        const uint32 scopeCount = profiler.getScopeCount();
        for ( uint32 slot = 0; slot < scopeCount; ++slot )
        {
            if ( profiler.findScopeGroup( slot ) != &ProfileStatGroup::kGPUPass || StringUtil::equals( profiler.findScopeName( slot ), scopeName.c_str() ) == false )
                continue;
            outMilliseconds = static_cast<float64>( profiler.getLastFrameNanos( slot ) ) / static_cast<float64>( constant::time::kNanosecondsPerMillisecond );
            return true;
        }
        return false;
    }

    bool GPUTimingRow::tryFindFrameMilliseconds( const FrameProfilerSubsystem& profiler, float64& outMilliseconds )
    {
        const uint32 scopeCount = profiler.getScopeCount();
        for ( uint32 slot = 0; slot < scopeCount; ++slot )
        {
            if ( profiler.findScopeGroup( slot ) != &ProfileStatGroup::kGPUFrame )
                continue;
            outMilliseconds = static_cast<float64>( profiler.getLastFrameNanos( slot ) ) / static_cast<float64>( constant::time::kNanosecondsPerMillisecond );
            return true;
        }
        return false;
    }
} // namespace sw
