/**
 * @file AutomationScenarioChain.h
 * @brief 시나리오를 한 프로세스에서 차례로 돌리는 순서입니다(`-scenario=a.scenario.xml,b.scenario.xml`). 어느 단계를 돌릴지, 언제 멈출지, 단계 보고 경로를 정합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationResult.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @brief 이미 통과한 단계 표(줄마다 `-scenario=` 의 경로 하나) 파일을 가리키는 환경 변수입니다. 묶음 검증의 gpu-release 가 같은 커밋에서 changed 가 통과시킨 시나리오를 적어 건다.
     * @details ctest 항목의 명령줄은 실행 중에 바꿀 수 없어 환경으로 준다. ctest, 백엔드별 부모, 자식이 모두 물려받는다(`AutomationScenarioChain::applyPassedStageFile`).
     */
    inline constexpr const utf8* kScenarioSkipFileVariable = "SW_SCENARIO_SKIP_FILE";

    /** @brief 체인이 진 단계 뒤에 멈출지 이어 돌릴지입니다(`-scenario-keep-going`, make `--keep-going` · ctest `--stop-on-failure` 의 자리). 명령줄 경계에서 한 번 정한다. */
    ENUM()
    enum class ScenarioFailurePolicy : uint8
    {
        StopAtFailure = 0, ///< 첫 실패에서 멈춘다(기본)
        KeepGoing,         ///< 실패해도 다음 단계를 돌려 한 번에 모든 실패를 모은다
    };

    /**
     * @class AutomationScenarioChain
     * @brief 시나리오 목록과 지금 단계를 들고, 한 단계가 끝날 때마다 이어 갈지 정합니다. 실행은 `Engine` 가 단계마다 `AutomationRunner` 를 새로 만들어 합니다.
     * @details 기본은 첫 실패에서 멈춘다. `keepGoing` 이면 실패해도 다음 단계를 돌려 한 번에 모든 실패를 모은다(에디터 시나리오 묶음처럼 단계가 서로 독립일 때) — 건너뜀(`Skipped`)은 이 기계에서
     *          못 도는 것이라 그때는 멈춘다. 앞 단계가 만든 상태(씬, 올라온 모듈, 백엔드)는 다음 단계가 이어받는다 — 프로세스가 하나이기 때문이다. 단계마다 시나리오 프레임은 0 부터 다시 센다(시작 조건이
     *          그 단계에서 다시 참이 되는 프레임이 0). 멈추면 나머지는 돌리지 않고, 프로세스의 결과는 처음으로 통과하지 못한 단계의 결과다.
     *          `CloseWindow` 로 끝나는 단계는 마지막이어야 한다(창이 닫히면 루프가 끝난다). 게임 스레드에서만 쓴다.
     *          `keepGoing` 이어도 같은 대기 실패(종류 + 반복 열쇠 `AutomationRunResult::getRepeatKey`)가 `repeatedFailureLimit` 번 나오면 멈춘다(`RepeatedFailure`) — 같은 대기가 단계마다
     *          시한까지 기다리며 지던 체인(Hub 체인 74 분)의 상한이 한도 × 정지 시한이 된다. 남은 단계는 돌지 않은 것으로 남고 `--from-stage` 로 잇는다.
     */
    class SW_DEV_TOOLS_API AutomationScenarioChain
    {
    public:
        AutomationScenarioChain();

        /** @brief `a,b,c` 를 경로 목록으로 가릅니다. 각 경로의 앞뒤 공백을 떼고 빈 항목은 버립니다. */
        static vector<string> splitList( string_view text );
        /** @brief 단계 @p stageIndex(0 부터)의 보고 경로입니다. 단계가 하나면 @p reportPath 그대로이고, 여럿이면 확장자 앞에 `.<번호>`(1 부터)를 붙입니다. 빈 경로는 빈 채로 둡니다. */
        static AbsolutePath makeStageReportPath( const AbsolutePath& reportPath, size_t stageIndex, size_t stageCount );
        /**
         * @brief @p listPath 에서 @p listPassed 에 든 단계를 뺍니다(철자 그대로 견준다). 뺀 경로는 @p outListRemoved 에 체인 순서로 둡니다.
         * @details 첫 단계는 늘 남긴다. 첫 게임은 명령줄(`<Launch>` 값)로 그 단계에 맞춰 서고 단계 사이 재시작을 거치지 않기 때문이다. 둘째부터는 단계마다 게임을 다시 세우고
         *          남은 상태를 실패로 잡으므로(`AutomationSessionSubsystem::startStage`, `StageStateLeak`) 앞 단계에 기대는 단계가 없어 빼도 뒤 단계가 같게 돈다.
         *          남은 목록을 다시 걸러도 같은 목록이 나온다. 백엔드별 부모가 거른 목록을 자식이 환경을 물려받아 또 거르기 때문에 필요한 성질이다.
         */
        static vector<string> removePassedStages( const vector<string>& listPath, const vector<string>& listPassed, vector<string>& outListRemoved );
        /**
         * @brief 환경 변수 `kScenarioSkipFileVariable` 이 가리키는 표의 단계를 @p scenarioList(`a,b,c`)에서 뺀 목록입니다. 변수가 없으면 그대로입니다.
         *        뺀 단계마다 `[Scenario] chain stage skipped - already passed: <경로>` 를 남긴다. 표를 읽지 못하면 오류다(빼지 않고 다 도는 폴백은 없다).
         */
        [[nodiscard]] static expected<string> applyPassedStageFile( string_view scenarioList );

        /**
         * @brief 목록으로 시작합니다. 빈 목록이면 끝난 것으로 봅니다. @p failurePolicy 가 `KeepGoing` 이면 실패한 단계 뒤에도 다음 단계를 돌립니다.
         * @param repeatedFailureLimit 같은 대기 실패가 이만큼 나오면 체인을 멈춘다(`Config/Dev/DevConfig.json:_scenarioRun` 의 `_repeatedFailureLimit`, 1 이상)
         */
        void begin( vector<string> listPath, ScenarioFailurePolicy failurePolicy, uint32 repeatedFailureLimit );
        /** @brief 지금 단계의 시나리오를 바로 뒤에 @p count 번 더 끼웁니다 — 부하 시나리오가 규모마다 한 단계를 쓴다. 끝난 체인이면 아무것도 하지 않습니다. */
        void repeatCurrentStage( size_t count );

        /** @brief 아직 돌릴 단계가 있습니다(시작했고 끝나지 않았다). */
        bool   isActive() const { return _bBegun && _bFinished == false; }
        size_t getStageCount() const { return _listPath.size(); }
        /** @brief 지금 단계 번호(0 부터)입니다. */
        size_t getStageIndex() const { return _stageIndex; }
        /** @brief 지금 단계의 시나리오 경로입니다(끝났으면 빈 글). */
        const string& getCurrentPath() const;
        /** @brief 시나리오가 둘 이상이면 true 입니다(요약과 보고 이름이 단계를 말한다). */
        bool isChain() const { return _listPath.size() > 1; }

        /**
         * @brief 지금 단계(@p scenarioName)가 판정 @p runResult 로 끝났음을 알립니다. 진 단계는 체인 끝 표(`describeFailedStages`)에 남는다.
         * @return 다음 단계로 넘어갔으면 true(통과했거나 `keepGoing` 이 실패를 넘겼고 단계가 남았다). 아니면 false 이고 체인이 끝난다.
         */
        [[nodiscard]] bool onStageEnded( const AutomationRunResult& runResult, string_view scenarioName );
        /**
         * @brief 창이 닫혀 지금 단계(@p scenarioName)가 @p runResult 로 끝났고 루프도 끝남을 알립니다. 체인은 늘 여기서 끝나고 결과는 `getFinalResult` 다.
         * @details 앞 단계의 실패가 마지막 단계의 통과에 덮이지 않는다. 돌릴 단계가 남았으면 체인은 끝까지 가지 못했으므로 진 단계가 없어도 `Failed` 다.
         * @return 돌릴 단계가 남은 채 닫혔으면 true(그 수는 `getSkippedStageCount`)
         */
        [[nodiscard]] bool onWindowClosed( const AutomationRunResult& runResult, string_view scenarioName );
        /** @brief 체인의 최종 결과입니다. 끝나기 전에는 `Running`, 전부 통과했으면 `Passed`, 아니면 처음으로 통과하지 못한 단계의 결과입니다. */
        AutomationResult getFinalResult() const { return _finalResult; }
        /** @brief 통과하지 못해 멈춰서 돌리지 않은 단계 수입니다. */
        size_t getSkippedStageCount() const { return _skippedStageCount; }
        /** @brief 통과하지 못한 단계 수입니다(`keepGoing` 이 아니면 많아야 하나). 건너뜀은 세지 않습니다(`keepGoing` 일 때). */
        size_t getFailedStageCount() const { return _failedStageCount; }
        /** @brief `keepGoing` 이 건너뛰고 이어 간 단계(건너뜀으로 끝난 것) 수입니다. */
        size_t getSkippedResultCount() const { return _skippedResultCount; }
        /**
         * @brief 단계 하나의 끝을 한 줄로 적습니다(`chain stage 2/3 Failed (shooter3d.reload): Assertion - <까닭> - 1 later stage(s) skipped`). `[Scenario]` 로그 줄 뒤에 붙습니다.
         * @details 앞머리(`chain stage i/n <결과> (<이름>)`)는 그대로다 — `linux_verify.py` 의 정규식이 읽는다. 진 단계 · 건너뛴 단계는 `: ` 뒤에 판정 값 한 줄(`AutomationRunResult::describe`)이 붙는다.
         * @param stageIndex 방금 끝난 단계 번호
         */
        string describeStageEnd( size_t stageIndex, const AutomationRunResult& runResult, string_view scenarioName ) const;
        /** @brief 체인 끝 표 — 진 단계마다 `<번호>/<수> <이름>: <종류> - <까닭>` 한 줄(체인 순서)입니다. 반복 실패로 멈췄으면 마지막 줄이 `RepeatedFailure - …` 입니다. */
        const vector<string>& describeFailedStages() const { return _listFailedStageLine; }
        /** @brief 반복 실패로 멈췄으면 그 한 줄(`RepeatedFailure - WaitStalled Screenshot RenderTemporalAccumulation x3`)입니다. 아니면 빈 글입니다. */
        const string& getRepeatedFailureLine() const { return _repeatedFailureLine; }

    private:
        /** @brief 진 단계의 반복 열쇠 하나와 나온 수입니다. */
        struct RepeatCount
        {
            string _key{};
            uint32 _count{ 0 };
        };

        /** @brief 진 판정 @p runResult 의 반복 열쇠를 세고, 한도에 닿았으면 true 입니다(열쇠가 없는 실패는 세지 않는다). */
        [[nodiscard]] bool recordRepeat( const AutomationRunResult& runResult );

    private:
        vector<string>        _listPath;
        vector<string>        _listFailedStageLine; ///< 진 단계의 끝 표 줄(`describeFailedStages`)
        vector<RepeatCount>   _listRepeatCount;     ///< 대기 실패의 열쇠별 수(한 체인에 몇 개뿐이라 선형으로 찾는다)
        string                _repeatedFailureLine; ///< 반복 실패로 멈춘 까닭(`getRepeatedFailureLine`)
        uint32                _repeatedFailureLimit;
        size_t                _stageIndex;
        size_t                _skippedStageCount;
        size_t                _failedStageCount;
        size_t                _skippedResultCount;
        AutomationResult      _firstNonPassResult; ///< 처음 통과하지 못한 단계의 결과(없으면 Passed)
        AutomationResult      _finalResult;
        ScenarioFailurePolicy _failurePolicy;
        uint8                 _bBegun    : 1;
        uint8                 _bFinished : 1;
    };
} // namespace sw
