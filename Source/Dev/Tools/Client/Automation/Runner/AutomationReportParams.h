/**
 * @file AutomationReportParams.h
 * @brief 자동화 시나리오의 JSON 보고 한 편에 적을 실행 결과와 그 쓰기입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationGoldenUtil.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AbsolutePath;
    class AutomationRunResult;
    class AutomationTimeline;
    class JSONWriter;

    /**
     * @struct AutomationRecord
     * @brief `<Record>` 하나입니다(보고 `records[]` 의 객체 `{ frame, watch, value, measured }`). 부모(`AutomationPerBackend::findRecordMismatches`) · 스크립트가 칸으로 읽는다.
     */
    REFLECT()
    struct AutomationRecord
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _watch{}; ///< 감시 값과 대상(`Object.X(Player)`)
        PROPERTY()
        string _value{}; ///< 값 글(`AutomationStepArgsUtil::makeValueText`). 빌 수 있다
        PROPERTY( Required )
        uint32 _frame{ 0 };
        PROPERTY( Required )
        bool _bMeasured{ false }; ///< 측정값(시간 · 메모리, `AutomationWatchRegistration::_bMeasured`)이라 백엔드 대조는 이름만 본다

        bool operator==( const AutomationRecord& other ) const
        {
            return _frame == other._frame && _watch == other._watch && _value == other._value && _bMeasured == other._bMeasured;
        }
    };

    /**
     * @struct AutomationReportParams
     * @brief 보고 한 편에 적을 실행 결과입니다. 시나리오가 끝나면 `write` 가 JSON 보고를 쓴다(보고 경로는 `AutomationRunner` 가 든다).
     * @details 테스트 보고 공통 형식(`TestReportWriter`, 종류 Scenario)이다. `run` 은 `AutomationReportRun::write` 의 칸(backend · game · startedAt · startedAtUnixMs · exitCode ·
     *          wallLimitMilliseconds · reproduce · hang)이고, 항목은 이 시나리오 하나다. 항목의 공통 칸(`milliseconds` 는 벽시계 시간, `failureType` 는 진 판정의 종류) 뒤에
     *          `step` · `frames` · `lastStep` · `outputFolder` · `timeline` · `updatedGoldens[]` · `nearLimitGoldens[]` · `goldenSamples[]`(객체 — `golden` · 세 측정값 · 세 상한) ·
     *          `unhandledLogs[]` · `allowedLogs[]` · `metrics[]` · `records[]` 를 덧붙인다.
     *          키 이름은 `Config/Dev/AutomationReportKeys.json` 이 정본이다(C++ 은 생성 상수 `AutomationReportKey::k…`, 파이썬은 `ReportKey.…`).
     */
    struct SW_DEV_TOOLS_API AutomationReportParams
    {
        string_view                           _scenarioName{};
        const utf8*                           _pResultName{ "" };
        int32                                 _exitCode{ 0 };
        uint32                                _frameCount{ 0 };
        const AutomationRunResult*            _pRunResult{ nullptr }; ///< 판정 값 하나 — 항목의 `failureType` · `reason` · `step`(단계 자리)을 쓴다. 끝난 실행만 보고를 쓰므로 비지 않는다
        const vector<string>*                 _pListFailure{ nullptr };
        const vector<string>*                 _pListUpdatedGolden{ nullptr };   ///< `-scenario-update-golden` 이 쓴 골든(에셋 id) — 리뷰할 목록
        const vector<string>*                 _pListNearLimitGolden{ nullptr }; ///< 통과했지만 허용치에 가까운 골든의 비교 줄 — 기록 모드로 다시 뜰 목록
        const vector<AutomationGoldenSample>* _pListGoldenSample{ nullptr };    ///< 골든마다의 측정값과 상한(기록 모드가 아닌 실행) — 여러 보고를 모아 실행 사이 흔들림을 잰다
        const vector<string>*                 _pListUnhandledLog{ nullptr };    ///< 로그 게이트가 처리하지 않았다고 본 Warning · Error 줄
        const vector<string>*                 _pListAllowedLog{ nullptr };      ///< 허용 목록 항목이 맞은 로그 id(`scenario-logs --check` 가 낡은 항목을 세는 근거)
        const vector<string>*                 _pListMetric{ nullptr };          ///< 지표 값 줄(`darkFraction(0,0,1,0.12) park.ppm = 0.034`) — 판정(`AutomationEvaluator`)이 소유한다
        const vector<AutomationRecord>*       _pListRecord{ nullptr };          ///< 기록 값(`<Record>`, 결정성 대조) — 판정이 소유한다
        // --- 실행 환경: 이 보고만으로 어디서 어떻게 돌았고 어떻게 다시 돌리는지 알게 하는 칸입니다(없으면 빈 글 · 0) ---
        string_view               _backendName{};              ///< 끝날 때의 RHI 백엔드(`dx12` …). 헤드리스면 빔
        string_view               _gameName{};                 ///< 돌린 게임
        string_view               _startedAt{};                ///< 시나리오를 시작한 벽시계 지역 시각(`2026-10-26 14:03:11`). 얻지 못하면 빔
        int64                     _startedUnixMs{ 0 };         ///< 같은 시각의 유닉스 밀리초
        uint32                    _wallMilliseconds{ 0 };      ///< 시작부터 끝까지 벽시계로 지난 시간(밀리초)
        uint32                    _wallLimitMilliseconds{ 0 }; ///< 그 시나리오의 벽시계 상한(밀리초). 부하 시나리오는 0(자기 그물을 쓴다)
        string_view               _lastStep{};                 ///< 끝난 자리 한 줄(`시나리오 · 백엔드 · step N 단계 · f프레임`, `AutomationRunTitleInput::makeSummary`)
        string_view               _reproduce{};                ///< 같은 실행을 다시 띄우는 App 명령줄(`AutomationRunTitleInput::makeReproduceCommand`). 모르면 빔
        string_view               _outputFolder{};             ///< 이 실행이 사진 · 산출물을 쓴 폴더(`Automation/<이름>/<pid>`). 스크립트가 폴더를 시각 · 개수로 짐작하지 않고 이 칸을 읽는다. 행 감시 보고는 빔
        const AutomationTimeline* _pTimeline{ nullptr };       ///< 벽시계가 프레임 종류별로 어디에 쓰였는지(`timeline` 칸). nullptr 이면 칸을 쓰지 않는다

        /** @brief 보고 파일 @p reportPath 를 씁니다. 경로가 비어 있으면 아무것도 하지 않고, 쓰지 못하면 경고를 남깁니다. */
        void write( const AbsolutePath& reportPath ) const;
        /**
         * @brief 항목의 공통 칸 뒤 꼬리(`step` · `frames` · `lastStep` · `timeline` · 목록 칸)를 씁니다. 보고 형식에 칸을 더하면 여기 한 곳이다.
         * @details 행 감시 보고도 부른다 — 목록 포인터가 nullptr 이면 할당 없이 `[]` 를 쓴다.
         */
        void writeItemTail( JSONWriter& writer, string_view stepLocation ) const;
    };

    /** @struct AutomationReportRun @brief 시나리오 보고의 `run` 칸입니다. 실행기 보고와 행 감시 보고가 같은 칸을 쓰게 한 묶음이다(글은 빌려 쓴다 — 행 감시는 할당하지 않는다). */
    struct SW_DEV_TOOLS_API AutomationReportRun
    {
        string_view _backend{};
        string_view _game{};
        string_view _startedAt{};
        string_view _reproduce{};
        int64       _startedUnixMs{ 0 };
        int32       _exitCode{ 0 };
        uint32      _wallLimitMilliseconds{ 0 };
        bool        _bHang{ false }; ///< 행 감시가 쓴 보고다

        /** @brief `run` 칸을 씁니다(`TestReportWriter` 가 연 `run` 객체 안). 할당하지 않는다. */
        void write( JSONWriter& writer ) const;
    };

    /**
     * @struct AutomationStageReport
     * @brief 자식이 쓴 단계 보고 하나(`AutomationReportParams::write`)에서 부모(`AutomationPerBackend`)가 보는 값입니다 — `run.exitCode` 와 항목 하나의 이름 · 실패 종류 · 까닭 · 기록.
     */
    struct SW_DEV_TOOLS_API AutomationStageReport
    {
        string                   _name{};
        string                   _type{}; ///< 실패 종류 이름(통과 · 건너뜀이면 빈 글)
        string                   _reason{};
        vector<AutomationRecord> _listRecord{}; ///< 항목의 `records[]`(적은 순서)
        int32                    _exitCode{ 0 };

        /**
         * @brief 보고 파일 @p reportPath 를 읽습니다. 파일이 없거나 형식이 다르면 그 까닭입니다.
         * @details 종류(`type`)가 Scenario 가 아니거나 항목이 하나가 아니거나 칸이 빠졌으면 옛 앱이 쓴 보고다. 읽은 척하지 않고 다시 돌리라고 알린다. 부모가 보지 않는 칸은 넘긴다.
         */
        [[nodiscard]] static expected<AutomationStageReport> load( const AbsolutePath& reportPath );
    };
} // namespace sw
