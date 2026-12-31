/**
 * @file FrameProfileReport.h
 * @brief 프레임 프로파일 한 회분(`-gv_profileFrames` · `-gv_profileSeconds`)의 기계 판독 보고입니다(`-gv_profileReportPath=<경로>` 가 JSON 으로 쓴다).
 * @details 로그 표(`[Profile] …`)는 사람이 읽는 것이라 회귀 스크립트가 글을 긁어야 했다. 같은 값을 칸 이름이 붙은 JSON 한 벌로 남기고,
 *          기준선과 견줄 때 같은 조건인지 가릴 메타데이터(빌드 · 플랫폼 · 타깃 · RHI · 씬)를 같이 적는다. 언리얼 `-csvprofile` 의 CSV 와 같은 자리다.
 *          판정(예산 · 기준선 비교)은 이 파일을 읽는 쪽의 일이다 — 기기 편차가 큰 시간보다 할당 수 · 히치 수 같은 안정된 카운터부터 본다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 프로파일 구간 하나의 측정 창 요약입니다(`FrameProfilerSubsystem::report` 표의 한 줄과 같은 값). */
    REFLECT()
    struct SW_API FrameProfileScopeSummary
    {
        REFLECT_BODY();

        PROPERTY()
        string _name;
        PROPERTY()
        int64 _sampledFrames{ 0 }; ///< 이 구간이 한 번이라도 돈 프레임 수. 아래 값은 모두 그 프레임만의 값이라, 창의 프레임 수(`FrameProfileReport::_frames`)보다 훨씬 적으면 매 프레임 비용이 아니라 드문 끊김이다
        PROPERTY()
        int64 _avgMicro{ 0 };
        PROPERTY()
        int64 _p50Micro{ 0 };
        PROPERTY()
        int64 _p99Micro{ 0 };
        PROPERTY()
        int64 _minMicro{ 0 };
        PROPERTY()
        int64 _maxMicro{ 0 };
        PROPERTY()
        int64 _callsPerFrameX10{ 0 }; ///< 프레임당 호출 수(카운터 구간이면 프레임당 합) × 10
        PROPERTY()
        int64 _idleWorkersX10{ 0 }; ///< 이 구간이 열려 있는 동안 놀던 평균 태스크 워커 수 × 10(`TaskSubsystem::getWorkerIdleNanos`). GPU · 카운터 구간은 0
    };

    /**
     * @struct FrameStatsScopeSample
     * @brief 프레임 하나에서 프로파일 스코프 하나가 쓴 시간과 호출 수입니다(`FrameProfilerSubsystem::collectLastFrameScopes`).
     * @details 이름은 프로파일러가 든 사본을 가리킨다(그 프로파일러보다 오래 들지 않는다). 보고의 줄 형식(`FrameProfileScopeSummary`)은 이름을 `string` 으로 들어 줄마다 할당하므로
     *          측정 창 안에서 도는 기록기는 이 값만 들고, 창이 닫힌 뒤 줄로 낸다(`FrameProfilerSubsystem::fillFrameScopeSummary`).
     */
    struct FrameStatsScopeSample
    {
        const utf8* _pName{ nullptr };
        uint64      _nanos{ 0 };
        uint64      _calls{ 0 };           ///< 호출 수(카운터 스코프면 그 프레임의 합)
        uint64      _idleWorkerNanos{ 0 }; ///< 스코프가 열려 있는 동안 태스크 워커들이 놀던 시간의 합
    };

    /**
     * @brief 메모리 태그 하나의 측정 창 값입니다(`MemoryProfiler::getStats` 의 최고치와 예산).
     * @details 기울기는 창을 10 회차로 나눠 회차마다 살아 있는 양의 최솟값을 잡고 첫 회차를 버린 뒤 맞춘 직선이다(`LeakCurveCriteria::evaluate`) — 양 끝 두 점만 보면 프레임 안에서 오르내리는 몫에 흔들린다.
     */
    REFLECT()
    struct SW_API FrameProfileMemoryTag
    {
        REFLECT_BODY();

        PROPERTY()
        string _name; ///< 태그 이름(`Memory::getMemoryTagName`, 예산 표 `_memoryBudget` 의 키)
        PROPERTY()
        int64 _peakBytes{ 0 }; ///< 측정 창에서 본 살아 있는 바이트의 최고치(창 시작에서 최고치를 되돌린다)
        PROPERTY()
        int64 _budgetBytes{ 0 }; ///< 엔진 설정 예산(바이트). 0 이면 예산이 없다
        PROPERTY()
        int64 _liveBytesFirst{ 0 }; ///< 첫 회차에서 살아 있는 바이트의 최솟값
        PROPERTY()
        int64 _liveBytesLast{ 0 }; ///< 끝 회차에서 살아 있는 바이트의 최솟값
        PROPERTY()
        int64 _slopeBytesPerRound{ 0 }; ///< 회차마다 늘어난 바이트(측정 프레임이 회차 수보다 적으면 0)
        PROPERTY()
        int64 _slopeBlocksPerRound{ 0 }; ///< 회차마다 늘어난 블록 수
    };

    /** @brief 히치 문턱 하나와 그보다 긴 프레임 수입니다. 문턱의 정본은 재는 쪽(`FrameProfileSessionSubsystem::kArrHitchThresholdMicro`)이고 보고는 그 값을 함께 싣는다. */
    REFLECT()
    struct SW_API FrameProfileHitchCount
    {
        REFLECT_BODY();

        PROPERTY()
        int64 _thresholdMicro{ 0 };
        PROPERTY()
        int64 _frameCount{ 0 }; ///< 프레임 간격이 문턱보다 긴 프레임 수
    };

    /** @brief 측정 한 회분의 보고 본문입니다. 출시 전이라 칸이 바뀌어도 판은 0 이다(읽는 스크립트는 칸 이름으로 읽고 없는 칸은 오류로 멈춘다). */
    REFLECT()
    struct SW_API FrameProfileReport
    {
        REFLECT_BODY();

        /** @brief 보고 판입니다. */
        static constexpr uint32 kSchemaVersion = 0;
        /**
         * @brief 계측 정의의 판입니다. 같은 실행의 값이 달라지게 재는 법을 바꾸면 올린다 — 할당이 붙는 메모리 태그, 세는 할당의 범위, 스코프 시간 · 호출을 세는 자리.
         * @details 예산 표(`LoadBudgets.json` 의 `_measuredOn`)가 잰 판을 적어 두고, 판이 다른 보고는 `load-budget check` 가 줄마다 견주지 않고 한 줄로 알린다.
         */
        static constexpr uint32 kInstrumentationVersion = 1;
        /** @brief 기록 하나가 싣는 가장 긴 프레임 수입니다. 측정 창(`_listWorstFrameMicro`)과 시나리오 구간 기록(`AutomationFrameStats::Summary::_listWorstMilliseconds`)이 같은 수를 싣고, 읽는 쪽은 이보다 적은 끊김만 셀 수 있다. */
        static constexpr uint32 kWorstFrameCount = 5;

        PROPERTY()
        uint32 _schemaVersion{ kSchemaVersion };
        PROPERTY()
        uint32 _instrumentationVersion{ kInstrumentationVersion };
        PROPERTY()
        string _build; ///< `build::kConfigName`
        PROPERTY()
        string _platform; ///< `build::kPlatformName`
        PROPERTY()
        string _target; ///< `build::kTargetName`
        PROPERTY()
        string _rhiBackend; ///< 디바이스 이름. 렌더러 없는 실행은 빈 값
        PROPERTY()
        string _scene; ///< 보고 순간의 활성 씬(원본 경로 또는 이름)
        PROPERTY()
        uint32 _scale{ 0 }; ///< 부하 시나리오의 규모(`-scenario-scale`). 부하 시나리오가 아니면 0
        PROPERTY()
        bool _bMemoryBaseline{ false }; ///< 할당 추적이 창보다 먼저(`-memory-tracking`) 켜져 있었다. false 면 태그 값은 창 안에서 잡은 몫뿐이라 예산과 견줄 수 없다
        PROPERTY()
        int64 _warmupFrames{ 0 };
        PROPERTY()
        int64 _frames{ 0 };
        PROPERTY()
        int64 _elapsedMicro{ 0 }; ///< 측정 창의 벽시계
        PROPERTY()
        int64 _microPerFrame{ 0 };
        PROPERTY()
        vector<int64> _listWorstFrameMicro; ///< 가장 긴 프레임 간격(큰 순)
        PROPERTY()
        vector<FrameProfileHitchCount> _listHitchCount; ///< 히치 문턱마다(작은 문턱부터)
        PROPERTY()
        int64 _pacingMedianMicro{ 0 };
        PROPERTY()
        int64 _pacingOverOneAndHalf{ 0 };
        PROPERTY()
        int64 _pacingOverTwoAndHalf{ 0 };
        PROPERTY()
        int64 _p95FrameMicro{ 0 }; ///< 프레임 간격의 p95(히스토그램 칸의 가운데 값, 칸 너비 100 us)
        PROPERTY()
        int64 _peakResidentBytes{ 0 }; ///< 프로세스가 뜬 뒤 물리 메모리 최고치(`ProcessMetrics`). 운영체제가 답하지 못하면 0
        PROPERTY()
        int64 _allocationCount{ 0 }; ///< 측정 창의 sw 할당 수(메모리 프로파일러가 없으면 0 — `_allocationTracked` 로 가른다)
        PROPERTY()
        int64 _allocationsPerFrameX10{ 0 };
        PROPERTY()
        int64 _allocationTracked{ 0 }; ///< 할당을 셌으면 1(0 인 할당 수가 "없음" 인지 "안 셈" 인지 가른다)
        PROPERTY()
        vector<FrameProfileMemoryTag> _listMemoryTag; ///< 모든 메모리 태그와 `GPU` 한 줄(할당을 세지 않았으면 빈다)
        PROPERTY()
        vector<int64> _listWorkerBusyMicro; ///< 측정 창에서 워커마다 일한 시간(번호 = 워커 번호). `_elapsedMicro` 로 나누면 바쁜 비율이고 나머지가 유휴다
        PROPERTY()
        vector<FrameProfileScopeSummary> _listScope;
        PROPERTY()
        vector<FrameProfileScopeSummary> _listWorstFrameScope; ///< 가장 긴 프레임(`_listWorstFrameMicro` 첫 칸)에서 한 번 이상 불린 구간. 시간 칸 다섯이 모두 그 프레임의 값이다

        /** @brief JSON 으로 씁니다(부모 폴더를 만든다). 쓰지 못하면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool saveToFile( const AbsolutePath& absPath ) const;
    };
} // namespace sw
