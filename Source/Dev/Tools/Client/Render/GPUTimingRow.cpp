#include "pch.h"

#include "Dev/Tools/Client/Render/GPUTimingRow.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Diagnostics/Profiling/ProfileStatGroup.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUPassTimeline.h"

namespace sw
{
    namespace
    {
        /** @brief 그룹 @p group 의 첫 슬롯(@p pScopeName 을 주면 그 이름인 슬롯)의 마지막 프레임 시간입니다. 없으면 false 입니다. */
        [[nodiscard]] bool tryGetLastMilliseconds( const FrameProfilerSubsystem& profiler, const ProfileStatGroup& group, const utf8* pScopeName,
                                                   float64& outMilliseconds )
        {
            const uint32 scopeCount = profiler.getScopeCount();
            for ( uint32 slot = 0; slot < scopeCount; ++slot )
            {
                if ( profiler.findScopeGroup( slot ) != &group )
                    continue;
                if ( pScopeName != nullptr && StringUtil::equals( profiler.findScopeName( slot ), pScopeName ) == false )
                    continue;
                outMilliseconds = profiler.getLastFrameMilliseconds( slot );
                return true;
            }
            return false;
        }
    } // namespace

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
            row._milliseconds = profiler.getLastFrameMilliseconds( slot );
        }
        VectorUtil::sort( listRow, Descending<&GPUTimingRow::_milliseconds>{} );
        return listRow;
    }

    bool GPUTimingRow::tryGetMilliseconds( const FrameProfilerSubsystem& profiler, string_view passName, float64& outMilliseconds )
    {
        const string scopeName = GPUPassTimeline::makePassScopeName( passName );
        return tryGetLastMilliseconds( profiler, ProfileStatGroup::kGPUPass, scopeName.c_str(), outMilliseconds );
    }

    bool GPUTimingRow::tryGetFrameMilliseconds( const FrameProfilerSubsystem& profiler, float64& outMilliseconds )
    {
        return tryGetLastMilliseconds( profiler, ProfileStatGroup::kGPUFrame, nullptr, outMilliseconds );
    }
} // namespace sw
