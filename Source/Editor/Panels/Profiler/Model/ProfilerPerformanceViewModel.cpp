#include "pch.h"

#include "Editor/Panels/Profiler/Model/ProfilerPerformanceViewModel.h"

#include "Core/Math/MathUtil.h"

namespace sw::editor
{
    ProfilerPerformanceViewModel::ProfilerPerformanceViewModel()
        : ProfilerPerformanceViewModel{ SystemMonotonicClock::get() }
    {
    }

    ProfilerPerformanceViewModel::ProfilerPerformanceViewModel( const IClock& clock )
        : _arrFrameTimeHistory{}
        , _historyOffset{ 0 }
        , _pClock{ &clock }
        , _lastSampleTime{ clock.now() }
        , _kindCountJob{}
        , _kindCounts{}
        , _bCatalogDirty{ SW_TRUE }
    {
    }

    ProfilerFrameTimeStats ProfilerPerformanceViewModel::sampleFrame()
    {
        const MonotonicNanoseconds now     = _pClock->now();
        const Duration             elapsed = now - _lastSampleTime;
        _lastSampleTime                    = now;

        ProfilerFrameTimeStats stats;
        // 탭을 그리지 않은 동안의 경과(다른 탭을 보다 돌아옴 · 창을 접음)는 프레임 하나가 아니다. 표본으로 넣으면 몇 분이 최대 · 평균 · 그래프를 덮었다.
        if ( elapsed <= kMaxSampleGap )
        {
            const float32 dt                     = elapsed.toSecondsFloat32();
            stats._currentMs                     = dt * constant::time::kMillisecondsPerSecond;
            stats._currentFPS                    = ( dt > 0.0f ) ? ( 1.0f / dt ) : 0.0f;
            _arrFrameTimeHistory[_historyOffset] = stats._currentMs;
            _historyOffset                       = ( _historyOffset + 1 ) % kHistoryCount;
        }

        // 창이 차기 전의 빈 칸은 표본이 아니다 — 창 크기로 나누면 처음 2 초 동안 평균이 작게, FPS 가 몇십 배로 보인다.
        stats._minMs = MathUtil::kMaxFloat;
        float32 sumMs{ 0.0f };
        uint32  sampleCount{ 0 };
        for ( const float32 value : _arrFrameTimeHistory )
        {
            if ( value <= 0.0f )
                continue;
            stats._minMs = MathUtil::min( stats._minMs, value );
            stats._maxMs = MathUtil::max( stats._maxMs, value );
            sumMs += value;
            ++sampleCount;
        }
        if ( sampleCount == 0 )
        {
            stats._minMs = 0.0f;
            return stats;
        }
        stats._averageMs  = sumMs / static_cast<float32>( sampleCount );
        stats._averageFPS = constant::time::kMillisecondsPerSecond / stats._averageMs;
        return stats;
    }

    void ProfilerPerformanceViewModel::pollCatalog()
    {
        EditorAssetKindCounts counts{};
        const EditorJobPoll   kindCountPoll = _kindCountJob.take( counts );
        if ( kindCountPoll == EditorJobPoll::Ready )
            _kindCounts = counts;
        if ( _bCatalogDirty == SW_TRUE && kindCountPoll != EditorJobPoll::Running )
        {
            _kindCountJob.request();
            _bCatalogDirty = SW_FALSE;
        }
    }
} // namespace sw::editor
