/**
 * @file ProfilerPerformanceViewModel.h
 * @brief 프로파일러 패널 Performance 탭의 상태입니다 — 벽시계 프레임 시간 기록과 그 통계, 에셋 종류별 개수 잡(ImGui 없음).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Time/IClock.h"

#include "Editor/Base/Commands/Asset/EditorAssetIndexJob.h"

namespace sw::editor
{
    /**
     * @class ProfilerPerformanceViewModel
     * @brief 최근 120 프레임의 벽시계 프레임 시간과 에셋 종류별 개수를 가집니다.
     * @details ImGui 경과는 엔진 경과(자동화에서는 고정 프레임 시간)라 프레임 비용을 재려면 벽시계를 따로 읽는다. 시계는 받는다 — 운영은 실제 단조 시계,
     *          테스트는 `ManualClock` 을 밀어 잠들지 않고 경과를 정한다.
     */
    class ProfilerPerformanceViewModel
    {
    public:
        /** @brief 프레임 시간 기록의 통계입니다(ms). 기록이 없으면 최소는 `MathUtil::kMaxFloat` 입니다. */
        struct FrameTimeStats
        {
            float32 _currentMs{ 0.0f };
            float32 _currentFPS{ 0.0f };
            float32 _averageMs{ 0.0f };
            float32 _averageFPS{ 0.0f };
            float32 _minMs{ 0.0f };
            float32 _maxMs{ 0.0f };
        };

        /** @brief 기록하는 프레임 수입니다. */
        static constexpr uint32 kHistoryCount = 120;
        /** @brief 표본으로 넣는 경과의 상한입니다. 더 길면 탭을 그리지 않은 동안이라 기준 시각만 옮기고 넣지 않는다(이번 값은 0 이다). */
        static constexpr Duration kMaxSampleGap = Duration::fromSeconds( 1 );

        /** @brief 실제 단조 시계로 잽니다. */
        ProfilerPerformanceViewModel();
        /** @brief @p clock 으로 잽니다. 시계는 빌려 쓰므로 이 객체보다 오래 살아야 합니다. */
        explicit ProfilerPerformanceViewModel( ClockReference clock );

        /** @brief 지난 호출 뒤의 벽시계 경과를 한 칸 기록하고 통계를 돌려줍니다. Performance 탭을 그릴 때마다 부릅니다. 경과가 `kMaxSampleGap` 을 넘으면 기록하지 않습니다. */
        FrameTimeStats sampleFrame();
        /** @brief 프레임 시간(ms)을 오래된 것부터 새것 순서로 담은 링입니다. 담은 수가 표본 수입니다(그래프가 읽는다). */
        const RingBuffer<float32, kRingDynamicCapacity>& getHistory() const { return _ringFrameTime; }

        /** @brief 카탈로그 잡의 결과를 받고, 다시 셀 차례면 잡을 띄웁니다. 카탈로그 구역을 그릴 때 부릅니다. */
        void pollCatalog();
        /** @brief 다음 `pollCatalog` 에서 에셋을 다시 셉니다. */
        void requestCatalogScan() { _bCatalogDirty = SW_TRUE; }
        /** @brief 마지막으로 센 종류별 개수입니다. */
        const EditorAssetTypeCounts& getTypeCounts() const { return _typeCounts; }

    private:
        RingBuffer<float32, kRingDynamicCapacity> _ringFrameTime;
        ClockReference                            _clock;          ///< 프레임 비용을 재는 시계
        MonotonicNanoseconds                      _lastSampleTime; ///< 성능 탭을 마지막으로 그린 시각(`_clock`)
        EditorAssetTypeCountJob                   _typeCountJob;
        EditorAssetTypeCounts                     _typeCounts;
        uint8                                     _bCatalogDirty : 1;
    };
} // namespace sw::editor
