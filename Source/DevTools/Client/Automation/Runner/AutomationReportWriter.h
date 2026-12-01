/**
 * @file AutomationReportWriter.h
 * @brief 자동화 시나리오의 JSON 보고 경로 · 지표 줄을 가지고, 끝날 때 보고 파일을 씁니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Path/AbsolutePath.h"

#include "DevTools/Client/Automation/Runner/AutomationGoldenUtil.h"
#include "DevTools/Client/Automation/Scenario/AutomationTimeline.h"
#include "DevTools/DevToolsAPI.h"

#include "EngineDev/Automation/AutomationResult.h"

namespace sw
{
    class JSONWriter;

    /** @struct AutomationReportParams @brief 보고 한 편에 적을 실행 결과입니다(`AutomationReportWriter::write` 의 인자 묶음). */
    struct AutomationReportParams
    {
        string_view                           _scenarioName{};
        const utf8*                           _pResultName{ "" };
        int32                                 _exitCode{ 0 };
        uint32                                _frameCount{ 0 };
        const AutomationRunResult*            _pRunResult{ nullptr }; ///< 판정 값 하나 — 항목의 `failureKind` · `reason` · `step`(단계 자리)을 쓴다. 끝난 실행만 보고를 쓰므로 비지 않는다
        const vector<string>*                 _pListFailure{ nullptr };
        const vector<string>*                 _pListUpdatedGolden{ nullptr };   ///< `-scenario-update-golden` 이 쓴 골든(에셋 id) — 리뷰할 목록
        const vector<string>*                 _pListNearLimitGolden{ nullptr }; ///< 통과했지만 허용치에 가까운 골든의 비교 줄 — 기록 모드로 다시 뜰 목록
        const vector<AutomationGoldenSample>* _pListGoldenSample{ nullptr };    ///< 골든마다의 측정값과 상한(기록 모드가 아닌 실행) — 여러 보고를 모아 실행 사이 흔들림을 잰다
        const vector<string>*                 _pListUnhandledLog{ nullptr };    ///< 로그 게이트가 처리하지 않았다고 본 Warning · Error 줄
        const vector<string>*                 _pListAllowedLog{ nullptr };      ///< 허용 목록 항목이 맞은 로그 id(`scenario-logs --check` 가 낡은 항목을 세는 근거)
        const vector<string>*                 _pListMetric{ nullptr };          ///< 지표 값 줄(`darkFraction(0,0,1,0.12) park.ppm = 0.034`) — 판정(`AutomationEvaluator`)이 소유한다
        const vector<string>*                 _pListRecord{ nullptr };          ///< 기록 값 줄(`frame 300 Scene.TransformHash = 12345`, 결정성 대조) — 판정이 소유한다
        // --- 실행 환경: 이 보고만으로 어디서 어떻게 돌았고 어떻게 다시 돌리는지 알게 하는 칸입니다(없으면 빈 글 · 0) ---
        string_view               _backendName{};              ///< 끝날 때의 RHI 백엔드(`dx12` …). 헤드리스면 빔
        string_view               _gameName{};                 ///< 돌린 게임
        string_view               _startedAt{};                ///< 시나리오를 시작한 벽시계 지역 시각(`2026-10-26 14:03:11`). 얻지 못하면 빔
        int64                     _startedUnixMs{ 0 };         ///< 같은 시각의 유닉스 밀리초
        uint32                    _wallMilliseconds{ 0 };      ///< 시작부터 끝까지 벽시계로 지난 시간(밀리초)
        uint32                    _wallLimitMilliseconds{ 0 }; ///< 그 시나리오의 벽시계 상한(밀리초). 부하 시나리오는 0(자기 그물을 쓴다)
        string_view               _lastStep{};                 ///< 끝난 자리 한 줄(`시나리오 · 백엔드 · step N 단계 · f프레임`, `AutomationRunTitleInput::makeSummary`)
        string_view               _reproduce{};                ///< 같은 실행을 다시 띄우는 App 명령줄(`AutomationRunTitleInput::makeReproduceCommand`). 모르면 빔
        const AutomationTimeline* _pTimeline{ nullptr };       ///< 벽시계가 프레임 종류별로 어디에 쓰였는지(`timeline` 칸). nullptr 이면 칸을 쓰지 않는다
    };

    /** @struct AutomationReportRun @brief 시나리오 보고의 `run` 칸입니다. 실행기 보고와 행 감시 보고가 같은 칸을 쓰게 한 묶음이다(글은 빌려 쓴다 — 행 감시는 할당하지 않는다). */
    struct AutomationReportRun
    {
        string_view _backend{};
        string_view _game{};
        string_view _startedAt{};
        string_view _reproduce{};
        int64       _startedUnixMs{ 0 };
        int32       _exitCode{ 0 };
        uint32      _wallLimitMilliseconds{ 0 };
        bool        _bHang{ false }; ///< 행 감시가 쓴 보고다
    };
} // namespace sw

namespace sw
{
    /**
     * @class AutomationReportWriter
     * @brief 보고 경로를 들고 있다가 시나리오가 끝나면 JSON 보고를 씁니다(`AutomationRunner` 의 값 멤버).
     * @details 테스트 보고 공통 형식(`TestReportWriter`, 종류 Scenario)이다. `run` 은 `writeRun` 의 칸(backend · game · startedAt · startedAtUnixMs · exitCode ·
     *          wallLimitMilliseconds · reproduce · hang)이고, 항목은 이 시나리오 하나다. 항목의 공통 칸(`milliseconds` 는 벽시계 시간, `failureKind` 는 진 판정의 종류) 뒤에
     *          `step` · `frames` · `lastStep` · `timeline` · `updatedGoldens[]` · `nearLimitGoldens[]` · `goldenSamples[]`(객체 — `golden` · 세 측정값 · 세 상한) ·
     *          `unhandledLogs[]` · `allowedLogs[]` · `metrics[]` · `records[]` 를 덧붙인다. 경로가 비어 있으면 쓰지 않는다.
     *          키 이름은 `Config/Dev/AutomationReportKeys.json` 이 정본이다(C++ 은 생성 상수 `AutomationReportKey::k…`, 파이썬은 `ReportKey.…`).
     */
    class SW_DEVTOOLS_API AutomationReportWriter
    {
    public:
        AutomationReportWriter();

        /** @brief 보고를 쓸 경로입니다. 비우면 보고를 쓰지 않습니다. */
        void setReportPath( const AbsolutePath& reportPath ) { _reportPath = reportPath; }
        /** @brief 정한 보고 경로입니다(비면 보고를 쓰지 않는다). 행 감시가 정상 보고와 같은 자리에 쓰려고 읽는다. */
        const AbsolutePath& getReportPath() const { return _reportPath; }
        /** @brief 보고 파일을 씁니다. 경로가 비어 있으면 아무것도 하지 않고, 쓰지 못하면 경고를 남깁니다. */
        void write( const AutomationReportParams& params ) const;
        /** @brief 시나리오 보고의 `run` 칸을 씁니다(`TestReportWriter` 가 연 `run` 객체 안). 행 감시 보고도 부른다 — 할당하지 않는다. */
        static void writeRun( JSONWriter& writer, const AutomationReportRun& run );

    private:
        AbsolutePath _reportPath;
    };
} // namespace sw
