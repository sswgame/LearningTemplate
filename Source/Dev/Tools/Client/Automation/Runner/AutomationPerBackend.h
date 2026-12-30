/**
 * @file AutomationPerBackend.h
 * @brief 시나리오 하나를 RHI 백엔드마다 자식 App 프로세스로 동시에 돌리고 결과를 하나로 모읍니다(`-scenario=<경로> -scenario-backends=all|dx11,vk`).
 * @details 언리얼 Gauntlet 의 컨트롤러 자리다 — 이 프로세스는 창 · GPU 를 세우지 않는 헤드리스 작업으로 서고, 자식마다 `-<백엔드>` 를 붙여 띄운 뒤 기다린다.
 *          시나리오 상태는 프로세스로 끊긴다(백엔드 사이에 씬 · 전역 변수 · 장치가 이어지지 않는다). 골든이 백엔드별이라 자식마다 제 골든과 견준다.
 *          자식의 로그는 `-log-file` 로 따로 쓴다 — 부모가 `-log-file=X.log` 를 받았으면 `X.<백엔드>.log`, 아니면 `Automation/<시나리오>/matrix-<프로세스>/<백엔드>.log`.
 *          보고(`-scenario-report=R.json`)를 받았으면 자식은 `R.<백엔드>.json`, 부모는 `R.json` 에 백엔드별 결과(맡은 단계 · 띄운 시각 · 종료 코드)를 쓴다. 받지 않아도 자식은 기본 폴더의 `<백엔드>.json`, 부모는 `parent.json` 에 쓴다 —
 *          부모가 그 보고의 `records[]`(`<Record>`)를 시나리오마다 백엔드 사이에 견주고(`findRecordMismatches`), 하나라도 다르거나 같이 맡은 백엔드가 열리지 않아 견줄 상대가 없으면 실행이 실패(10)다. 언리얼 자동화의 결정성 대조 자리다.
 *          자식 창은 2 열 바둑판으로 놓아(`-WinTile` · `-WinTileColumns`, 칸 간격은 자식 창이 제 틀 두께로 정한다, 넘겨받은 인자에 `-WinX` · `-WinTile` 이 있으면 두지 않는다) 백엔드마다 화면이 겹치지 않고 한 번에 보인다.
 *          자식마다 실행 뿌리(`<이 실행 뿌리>/<백엔드>`, `ProcessRoots::_run`, 환경 `SW_RUN_ROOT`)를 비워 준다. 자식의 상태(사용자 데이터 · 에디터 상태 · 시나리오 사본)가 모두 그 아래다.
 *          자식은 로그가 정지 시한(`AutomationTimeLimits::kProcessStall`) 넘게 자라지 않거나 프로세스 시한(`kProcessKillSeconds` × 그 자식이 맡은 단계 수, `computeProcessKillTimeout`)을 넘기면 죽이고 시간 초과(12)로 센다.
 *          종료 코드: 하나라도 실패면 표 순서로 첫 실패 백엔드의 코드, 아니면 하나라도 통과면 0, 모두 건너뜀이면 13. 이 기계에서 못 도는 백엔드(77)는 건너뜀으로 센다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"

#include "Dev/Tools/Automation/Interface/AutomationScenario.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationReportParams.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Duration;

    /** @brief 체인 목록의 시나리오를 경로마다 한 번 읽은 표입니다(`AutomationPerBackend::loadScenarios`). 읽지 못한 경로는 nullptr 이다 — 그 시나리오는 자식이 읽기 오류로 끝낸다. */
    using AutomationScenarioTable = unordered_map<string, shared_ptr<const AutomationScenario>>;

    /**
     * @enum AutomationBackendSplit @brief 체인의 시나리오를 백엔드에 어떻게 나눠 줄지입니다(`-scenario-backend-split=independent|all|every-backend|one-backend`).
     * @details Independent 는 시나리오의 판정 정도(`AutomationBackendEvaluation`)만큼의 백엔드에 주고, All 은 모든 시나리오를 돌아가며 하나에게 준다 — 그림 · 기록 대조는 둘 이상의 백엔드를 도는
     *          구성(Release)이 맡고, 검사 빌드(Debug)는 단언 · 검사를 시나리오마다 한 번 지나는 것이 목적이라 All 이다(언리얼 CI 가 Debug 를 RHI 하나로 도는 것과 같다).
     *          EveryBackendPart · OneBackendPart 는 Independent 의 두 몫이다 — 같은 목록을 받은 ctest 항목 둘이 한 몫씩 돈다. 백엔드 하나에서 도는 몫은 자식이 겹칠 까닭이 없어
     *          슬롯을 적게 쥔 항목(`-scenario-backend-slots`)으로 떼면, 모든 백엔드 몫이 슬롯 넷을 쥔 동안 남는 ctest 슬롯에서 돈다. 두 몫의 배정은 Independent 와 같다(같은 판정 · 같은 돌림 차례).
     */
    ENUM()
    enum class AutomationBackendSplit : uint8
    {
        None,             ///< 모든 시나리오를 모든 백엔드에서
        Independent,      ///< 백엔드와 무관한 시나리오만 하나씩
        All,              ///< 모든 시나리오를 하나씩
        EveryBackendPart, ///< Independent 가운데 둘 이상의 백엔드에서 도는 시나리오만(나머지는 돌지 않는다)
        OneBackendPart,   ///< Independent 가운데 하나씩 돌아가며 도는 시나리오만(나머지는 돌지 않는다)
    };

    /** @struct AutomationPerBackendParams @brief 백엔드마다 실행 하나의 입력입니다. */
    struct AutomationPerBackendParams
    {
        static constexpr int32 kSplitOffsetByDate = -1; ///< `run` 이 UTC 날짜로 정한다

        AbsolutePath           _executablePath{};                      ///< 자식으로 띄울 App(이 프로세스의 실행 파일)
        string                 _scenarioPath{};                        ///< `-scenario` 의 값 그대로
        vector<string>         _listBackend{};                         ///< 명령줄 이름(`dx11` · `vk` …) — 쿠킹 표 순서
        vector<string>         _listPassThroughArgument{};             ///< 자식에 그대로 넘길 원본 인자(`-unattended` · `-EnableEditor` …) — 백엔드 목록 · 로그 · 보고 · 백엔드 인자는 뺐다
        AbsolutePath           _logFilePath{};                         ///< 부모의 `-log-file`(비면 기본 폴더)
        AbsolutePath           _reportPath{};                          ///< 부모의 `-scenario-report`(비면 기본 폴더의 `parent.json`)
        int32                  _splitOffset{ kSplitOffsetByDate };     ///< `-scenario-backend-split-offset` — 나눌 때 첫 시나리오를 맡을 백엔드. -1 이면 `run` 이 UTC 날짜로 정한다
        AutomationBackendSplit _split{ AutomationBackendSplit::None }; ///< `-scenario-backend-split` — 백엔드 하나에만 줄 시나리오(`assignScenarios`)
        AutomationLoadRequest  _loadRequest{};                         ///< 부하 시나리오의 규모 · 프레임 수. 자식은 넘겨받은 같은 인자를 읽는다
        int32                  _slotCount{ 0 };                        ///< `-scenario-backend-slots` — 동시에 도는 자식 수의 상한. 0 이면 모두 함께 띄운다
        string                 _userDataRoot{};                        ///< 부모의 사용자 데이터 뿌리(`AutomationUserDataRoot::resolve`) — 비지 않으면 자식마다 제 실행 뿌리의 `userdata` 를 건다. 비면(사람이 OS 폴더를 고름) 환경을 그대로 물려준다
    };

    /** @struct AutomationStageFailure @brief 한 백엔드에서 진 단계 하나의 판정(자식 단계 보고의 `name` · `failure`)입니다 — 부모 요약(`foldFailures`)의 재료입니다. */
    struct AutomationStageFailure
    {
        string _stage{};   ///< 시나리오 이름(보고의 `name`)
        string _backend{}; ///< 명령줄 백엔드 이름(`dx12`)
        string _type{};    ///< 실패 종류(`AutomationFailureType` 이름 — 보고가 없으면 종료 코드 이름)
        string _reason{};  ///< 까닭 한 줄
    };

    /** @class AutomationPerBackend @brief 백엔드마다 실행입니다. 게임 스레드가 아닌 헤드리스 작업에서 부릅니다. */
    REFLECT( DevReflect )
    class SW_DEV_TOOLS_API AutomationPerBackend
    {
    public:
        /** @struct Records @brief 한 시나리오를 한 백엔드에서 돌린 기록(자식 보고의 `records[]`, 적은 순서)입니다. */
        struct Records
        {
            string                   _backend{};
            vector<AutomationRecord> _listRecord{};
        };

        REFLECT_BODY( DevReflect );
        /**
         * @brief `all` 이나 `dx11,vk` 를 쿠킹 표 순서의 명령줄 이름 목록으로 바꿉니다. 모르는 이름 · 빈 목록 · 겹친 이름이면 그 이름이 대상인 오류입니다.
         */
        [[nodiscard]] static expected<vector<string>> parseBackendList( string_view text );

        /** @brief `-scenario-backend-split` 의 값(`independent` · `all` · `every-backend` · `one-backend`)을 읽습니다. 다른 값(빈 값 포함)은 그 값이 대상인 오류입니다. */
        [[nodiscard]] static expected<AutomationBackendSplit> parseBackendSplit( string_view text );

        /** @brief 원본 인자에서 부모가 자식마다 다시 정하는 인자(백엔드 목록 · 로그 파일 · 보고 · 백엔드 선택)를 뺀 목록입니다. */
        static vector<string> filterPassThroughArguments( const vector<string>& listOriginalArgument );

        /**
         * @brief 같은 시나리오의 백엔드별 기록(@p listRecord)을 순번마다 견주어, 다른 순번마다 한 줄을 돌려줍니다(모두 같으면 빈 목록).
         * @details 줄 모양: `record #2 'frame 300 Nile.Money': dx11=120 dx12=120 vk=118 gl=120`. 이름(프레임 · 감시 값)이 다른 백엔드는 `'frame N 이름 = 값'` 을, 그 순번이 없는 백엔드는 `(none)` 을 적는다.
         *          백엔드가 하나면 견줄 것이 없어 빈 목록이다. 다만 그 하나가 기록을 남겼고 같이 맡은 백엔드(@p listUnusableBackend)가 이 기계에서 열리지 않았으면 한 줄을 돌려준다 —
         *          둘에게만 맡긴 `<Record>` 시나리오가 대조 없이 통과하지 않는다.
         */
        static vector<string> findRecordMismatches( const vector<Records>& listRecord, const vector<string>& listUnusableBackend = {} );

        /**
         * @brief 백엔드마다 자식을 동시에 띄우고 모두 끝나기를 기다린 뒤 모은 종료 코드를 돌려줍니다(파일 머리 주석의 규칙).
         * @details 끝에 진 단계를 백엔드로 접은 요약(`foldFailures`)을 로그에 남기고, 표준 출력의 마지막 줄로 `makeResultLine` 을 쓴다.
         */
        [[nodiscard]] static int32 run( const AutomationPerBackendParams& params );

    private:
        /**
         * @brief 백엔드마다(@p params 의 `_listBackend` 순서) 돌릴 `-scenario` 목록입니다. 나누지 않으면 모두 같은 목록입니다.
         * @details Independent 로 나누면 시나리오 단계의 가장 큰 판정 정도(`AutomationBackendEvaluation`)를 따른다. `EveryBackend`(`<ExpectImage>` · `<ExpectImagesDiffer>` · `<SimulateAppSuspend>` · `everyBackend` 를 적은 단계 · 렌더러 감시 값 `RHI.*` · `GPU.*` · `Render.*` …)는 모두에게,
         *          `CrossCheck`(CPU 값의 `<Record>`)는 순서대로 이어지는 둘에게, 나머지는 돌아가며 하나에게 준다. 정착 감시 값(`Assets.Pending`)을 기다리기만 하는 `<WaitUntil>` 은 판정이 아니라 준비라 세지 않는다.
         *          All 이면 모든 시나리오를 돌아가며 하나에게 준다. 체인의 순서는 그대로다.
         *          읽지 못하는 시나리오도 모두에게 준다 — 자식마다 읽기 오류를 낸다.
         *          EveryBackendPart 는 Independent 의 배정에서 둘 이상에게 간 것만, OneBackendPart 는 하나에게 간 것만 남긴다 — 두 몫을 합치면 Independent 의 배정 그대로다(빠지는 시나리오가 없다).
         *          맡은 것이 없는 백엔드의 목록은 빈 글이다.
         */
        FUNCTION( TestCallable )
        static vector<string> assignScenarios( const AutomationPerBackendParams& params, const AutomationScenarioTable& table );
        /** @brief 목록(@p scenarioList, 쉼표로 이은 경로)의 시나리오를 경로마다 한 번 읽습니다. 배정 · 자식별 시한 · 자식별 실행 인자 · 부모 보고의 이름이 이 표를 함께 쓴다. @p loadRequest 는 자식과 같은 부하 규모 · 프레임 수입니다(시한 · `<Launch>` 값이 같아야 한다). */
        FUNCTION( TestCallable )
        static AutomationScenarioTable loadScenarios( string_view scenarioList, const AutomationLoadRequest& loadRequest = {} );
        /**
         * @brief 자식이 맡은 목록(@p scenarioList)의 첫 시나리오가 적은 `<Launch>` 값의 인자(`-gv_이름=값`)입니다. 게임이 기동하며 읽는 값이라 명령줄로 주고, 다음 단계의 값은 세션이 건다.
         * @details 자식마다 첫 시나리오가 다르다(나누기). 예전에는 ctest 가 체인의 첫 시나리오 값을 적어 모든 자식이 물려받아, 그 시나리오를 맡지 않은 자식이 남의 미니게임으로 섰다.
         *          @p listGivenArgument 에 이미 있는 이름(사람이 준 값)은 내지 않는다.
         */
        FUNCTION( TestCallable )
        static vector<string> makeLaunchArguments( string_view scenarioList, const AutomationScenarioTable& table, const vector<string>& listGivenArgument );
        /**
         * @brief 자식 하나가 맡은 목록(@p scenarioList)의 프로세스 시한입니다 — 단계마다 기본 몫(`kProcessKillSeconds`)에 실행기 벽시계 상한이 기본보다 긴 만큼을 더한 합이다.
         * @details 자식마다 제 목록으로 잰다. 나눌 때(`assignScenarios`) 체인 전체의 합을 주면 한 단계를 맡은 자식이 멈춰도 체인 전체만큼 기다렸다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static Duration computeProcessKillTimeout( string_view scenarioList, const AutomationScenarioTable& table );
        /**
         * @brief 진 단계들을 (단계 · 종류 · 까닭)이 같은 것끼리 백엔드로 접은 요약 줄입니다(처음 나온 순서). 줄 모양: `vfxsort: GoldenMismatch dx11,dx12,vk,gl - <까닭>`.
         * @details 모든 백엔드가 같은 까닭으로 진 것(시나리오의 전제)과 한 백엔드만 진 것(백엔드 결함)이 한눈에 갈린다. `preflight.sh` 가 단계 끝마다 이 줄을 찍는다.
         */
        FUNCTION( TestCallable )
        static vector<string> foldFailures( const vector<AutomationStageFailure>& listStageFailure );
        /**
         * @brief 부모의 끝 줄입니다 — `SCENARIO_RESULT=<PASSED|FAILED|SKIPPED|TIMEOUT|LOAD_ERROR> stages=… failed=… notRun=…`(`WINDOWS_OK=` 와 같은 꼴, 스크립트가 읽는다).
         * @param exitCode 부모가 낼 종료 코드(`run` 의 값) — 결과 이름은 이것이 정한다
         */
        FUNCTION( TestCallable )
        static string makeResultLine( int32 exitCode, uint32 stageCount, uint32 failedCount, uint32 notRunCount );
    };
} // namespace sw
