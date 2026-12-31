/**
 * @file AutomationFrameStats.h
 * @brief 시나리오 구간의 프레임 시간 기록 — 내장 벤치마크(`<BeginFrameStats/>` … `<EndFrameStats file="bench.json"/>`)입니다.
 * @details Source · id Tech 의 `timedemo` 와 게임 내장 벤치마크(정해진 카메라 경로 + 프레임 통계)의 자리다. 고정 프레임 시간으로 도는 시나리오도 실제로 걸린 벽시계 시간을 잰다.
 *          실행기가 프레임 끝마다 `onFrameEnd` 를 부르고, 기록은 시작 단계와 끝 단계 사이만 쌓인다. 결과 JSON 은 산출물 폴더에 쓴다(`resolveOutputPath`).
 *          가장 긴 프레임은 시간과 함께 그 프레임의 스코프 표를 싣는다 — 창 전체 보고(`FrameProfileReport::_listScope`)는 창의 모든 프레임을 섞어 어느 구간의 끊김인지 가르지 못한다.
 *          단계 문맥(`IAutomationStepContext::getFrameStats`)은 앞 선언만 보고 참조를 돌려준다. 두 단계는 개발 도구(`AutomationFrameStatsSteps.cpp`)가 등록하므로 배포가 짓지 않는 DevTools 에 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FrameProfilerSubsystem;

    /**
     * @struct FrameStatsScopeSample
     * @brief 프레임 하나에서 프로파일 스코프 하나가 쓴 시간과 호출 수입니다.
     * @details 이름은 프로파일러가 든 사본을 가리킨다(그 프로파일러보다 오래 들지 않는다). 보고의 줄 형식(`FrameProfileScopeSummary`)은 이름을 `string` 으로 들어 줄마다 할당하므로
     *          측정 창 안에서 도는 기록기는 이 값만 들고, JSON 으로 쓸 때 그 형식의 칸으로 낸다(`toJSON`).
     */
    struct FrameStatsScopeSample
    {
        const utf8* _pName{ nullptr };
        uint64      _nanos{ 0 };
        uint64      _calls{ 0 };           ///< 호출 수(카운터 스코프면 그 프레임의 합)
        uint64      _idleWorkerNanos{ 0 }; ///< 스코프가 열려 있는 동안 태스크 워커들이 놀던 시간의 합
    };

    /** @class AutomationFrameStats @brief 프레임 시간 기록기입니다. 게임 스레드에서만 쓴다. */
    REFLECT( DevReflect )
    class SW_DEV_TOOLS_API AutomationFrameStats
    {
    public:
        /** @struct Summary @brief 프레임 시간(밀리초) 묶음의 요약입니다. */
        struct Summary
        {
            uint32                        _frameCount{ 0 };
            float64                       _averageMilliseconds{ 0.0 };
            float64                       _minMilliseconds{ 0.0 };
            float64                       _maxMilliseconds{ 0.0 };
            float64                       _p50Milliseconds{ 0.0 };
            float64                       _p95Milliseconds{ 0.0 };
            float64                       _p99Milliseconds{ 0.0 };
            float64                       _averageFramesPerSecond{ 0.0 };
            vector<FrameStatsScopeSample> _listWorstFrameScope{}; ///< 가장 긴 프레임(`_maxMilliseconds`)에서 한 번 이상 불린 스코프. 그 프레임에 프로파일러가 꺼져 있었으면 빈다
            /** @brief 가장 긴 프레임들(큰 순, `FrameProfileReport::kWorstFrameCount` 개 — 프레임이 모자란 칸은 0)입니다. 끊김을 몇 번까지 허용하는 판정이 `_maxMilliseconds` 하나로는 세지 못한다. */
            vector<float64> _listWorstMilliseconds{};
        };

        REFLECT_BODY( DevReflect );
        AutomationFrameStats();

        /** @brief 이 프레임부터 기록합니다(앞 기록은 버린다). */
        void begin();
        /** @brief 기록을 멈추고 요약합니다. 기록 중이 아니었으면 false 입니다. */
        [[nodiscard]] bool end( Summary& outSummary );
        /** @brief 실행기가 프레임 끝마다 부릅니다 — 기록 중이면 앞 프레임 끝에서 지금까지의 시간을 쌓는다(`recordFrame`). 엔진 루프가 @p profiler 의 이 프레임을 접은 뒤다. */
        void onFrameEnd( const FrameProfilerSubsystem& profiler );

        /**
         * @brief 요약을 JSON 글로 씁니다(보고 · 비교 도구가 읽는다).
         * @details `worstFrameScopes` 의 줄은 창 전체 보고의 스코프 줄(`FrameProfileScopeSummary`)과 같은 칸이다. 프레임 하나의 값이라 시간 칸 다섯이 모두 그 프레임의 시간이다.
         */
        static string toJSON( const Summary& summary, string_view scenarioName );

    private:
        /**
         * @brief 길이 @p milliseconds 인 프레임 하나를 쌓습니다. 지금까지 가장 긴 프레임이면 @p profiler 가 마지막으로 접은 프레임의 스코프 값을 그 프레임의 표로 잡아 둔다.
         * @details 꺼진 프로파일러는 프레임을 접지 않아 앞서 켜져 있던 때의 값이 남아 있다 — 그때는 표를 비운다.
         */
        FUNCTION( TestCallable )
        void recordFrame( float64 milliseconds, const FrameProfilerSubsystem& profiler );
        /** @brief 프레임 시간(밀리초) 목록을 요약합니다(백분위는 가장 가까운 순위 — 정렬한 목록의 ceil(p × n) 번째). 빈 목록이면 모두 0 입니다. 스코프 표는 `end` 가 채운다. */
        FUNCTION( TestCallable )
        static Summary summarize( vector<float64> listMillisecond );

    private:
        vector<float64>               _listFrameMilliseconds;
        vector<FrameStatsScopeSample> _listWorstFrameScope; ///< 지금까지 가장 긴 프레임의 스코프 표
        MonotonicNanoseconds          _lastFrameEnd;
        size_t                        _worstFrameIndex; ///< `_listFrameMilliseconds` 에서 지금까지 가장 긴 프레임의 자리
        uint8                         _bRecording : 1;
    };
} // namespace sw
