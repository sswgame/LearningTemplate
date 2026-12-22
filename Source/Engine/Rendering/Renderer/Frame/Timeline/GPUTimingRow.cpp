#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Timeline/GPUTimingRow.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/StringUtil.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Diagnostics/Profiling/ProfileStatGroup.h"

namespace sw
{
    namespace
    {
        struct GPUTimingRowInternal
        {
            /** @brief 슬롯 @p slot 의 마지막 프레임 시간(밀리초)을 @p outMilliseconds 에 적습니다. */
            static void readLastMilliseconds( const FrameProfilerSubsystem& profiler, uint32 slot, float64& outMilliseconds )
            {
                outMilliseconds = static_cast<float64>( profiler.getLastFrameNanos( slot ) ) / static_cast<float64>( constant::time::kNanosecondsPerMillisecond );
            }

            /** @brief 그룹 @p group 의 첫 슬롯(@p pScopeName 을 주면 그 이름인 슬롯)의 마지막 프레임 시간입니다. 없으면 false 입니다. */
            [[nodiscard]] static bool tryFindLastMilliseconds( const FrameProfilerSubsystem& profiler, const ProfileStatGroup& group, const utf8* pScopeName,
                                                               float64& outMilliseconds )
            {
                const uint32 scopeCount = profiler.getScopeCount();
                for ( uint32 slot = 0; slot < scopeCount; ++slot )
                {
                    if ( profiler.findScopeGroup( slot ) != &group )
                        continue;
                    if ( pScopeName != nullptr && StringUtil::equals( profiler.findScopeName( slot ), pScopeName ) == false )
                        continue;
                    readLastMilliseconds( profiler, slot, outMilliseconds );
                    return true;
                }
                return false;
            }
        };
    } // namespace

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
            GPUTimingRowInternal::readLastMilliseconds( profiler, slot, row._milliseconds );
        }
        VectorUtil::sort( listRow, Descending<&GPUTimingRow::_milliseconds>{} );
        return listRow;
    }

    bool GPUTimingRow::findMilliseconds( const FrameProfilerSubsystem& profiler, string_view passName, float64& outMilliseconds )
    {
        const string scopeName = makePassScopeName( passName );
        return GPUTimingRowInternal::tryFindLastMilliseconds( profiler, ProfileStatGroup::kGPUPass, scopeName.c_str(), outMilliseconds );
    }

    bool GPUTimingRow::tryFindFrameMilliseconds( const FrameProfilerSubsystem& profiler, float64& outMilliseconds )
    {
        return GPUTimingRowInternal::tryFindLastMilliseconds( profiler, ProfileStatGroup::kGPUFrame, nullptr, outMilliseconds );
    }
} // namespace sw
