/**
 * @file TestRunner.h
 * @brief 등록된 케이스(`SW_TEST_CASE`)를 거르고 섞어 돌리는 실행기입니다. `App --test` 가 헤드리스로 선 엔진 위에서 부른다(`HeadlessSubsystem`).
 * @details 기본은 한 프로세스가 모두 돈다 — 실행 파일 · 정책 표 · 샤드 비용표가 없다. 케이스가 늘면 `--test-shard=i/n` 으로 이름 해시에 따라 나눠
 *          프로세스 여럿이 돈다(CTest `SW_UNIT_TEST_SHARDS`, GoogleTest 샤딩과 같다). 결과는 표준 출력(사람)과 JSON 보고(`--test-report`)로 낸다.
 *          보고에는 거른 케이스 수 · 돈 케이스 수 · 씨앗 · 케이스별 시간 · 실패 글 · 갱신한 스냅숏이 든다 — 구성마다 실제로 몇 개가 돌았는지가 보인다.
 *          보고 형식은 판 번호(`kReportSchemaVersion`)를 단다. 케이스마다 이름 · 정의한 파일과 줄 · 회차 · 결과 · 시간 · 격리 여부 · 실패 글(`파일(줄): error:` 꼴)이다.
 *          CTest 는 실행마다 빌드 폴더의 고정 경로(`Testing/Reports/<항목>.json`)에 보고를 남긴다(`IntegrationTests/CMakeLists.txt`) — 통과한 실행도 시간 추세가 남는다.
 *          격리 케이스(`._bIsolated`)는 이 실행 파일을 자식으로 다시 띄워(`--test-isolated-case`) 돌린다 — 크래시 · 교착 · 강제 종료가 그 케이스의 실패로 남고 나머지는 이어진다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Path/AbsolutePath.h"

namespace sw
{
    class CrashHandler;
} // namespace sw

namespace sw::test
{
    /**
     * @brief 기준선(단위 테스트 스냅숏 `SW_EXPECT_SNAPSHOT` · 시나리오 골든 이미지)을 쓰는 범위입니다. 명령줄 깃발 둘을 값 하나로 받는다
     *        (스냅숏 `--record-missing-snapshots` · `--update-snapshots`, 골든 `-scenario-record-missing-golden` · `-scenario-update-golden`).
     * @details `Missing` 은 없는 것만 쓰고 그 케이스 · 시나리오를 실패(`SnapshotMissing` · `MissingBaseline`)로 지게 한다. 사람이 보고 커밋한 뒤 기록 없이 다시 돌려 통과해야 한다(preflight `changed` 단계).
     *          있는 기준선은 달라도 덮지 않는다. `All` 은 진 것도 써서 바뀐 케이스의 회귀를 가린다.
     */
    enum class BaselineWriteMode : uint8
    {
        Off,     ///< 쓰지 않는다. 없거나 다르면 실패
        Missing, ///< 없는 것만 쓰고 실패로 알린다
        All,     ///< 없거나 다른 것(골든은 크기가 다르거나 · 근접 · 진 것)을 쓰고 통과한다
    };

    enum class TestStep : uint8;

    /**
     * @struct TestHostCall
     * @brief 실행기가 호스트 프레임에 맡기는 케이스 본문 한 번입니다(보통 케이스는 본문 전체, 단계형 케이스는 한 단계). 받은 쪽이 자기 스레드에서 `invoke` 를 한 번 부른다.
     */
    struct TestHostCall
    {
        void ( *_pfnInvoke )( void* pContext ){ nullptr };
        void* _pContext{ nullptr };

        void invoke() const { _pfnInvoke( _pContext ); }
    };

    /** @struct TestCaseResult @brief 끝난 케이스 하나의 판정입니다(`TestRunOptions::_onCaseResult`). 글은 콜백 안에서만 유효합니다. */
    struct TestCaseResult
    {
        const utf8* _pName{ nullptr };
        string_view _firstFailure{}; ///< 첫 실패 줄. 통과했거나 건너뛰었으면 비어 있다
        uint32      _stepCount{ 0 }; ///< 단계형 케이스가 쓴 단계 수(보통 케이스는 0)
        bool        _bPassed{ false };
        bool        _bSkipped{ false };
    };

    /** @struct TestRunOptions @brief 실행기의 명령줄 값입니다. */
    struct TestRunOptions
    {
        string            _filter{ "*" };    ///< 케이스 이름 와일드카드(쉼표로 여럿, 앞에 `-` 면 뺀다)
        string            _sourceFolder{};   ///< 비지 않으면 정의한 파일 경로에 이 폴더(`/` 구분, 쉼표로 여럿, 예: `Source/Editor/`)가 든 케이스만 돈다 — 에디터 이미지의 케이스를 에디터 안에서, 게임이 싣는 키트 케이스를 그 게임으로(`--test-source`)
        AbsolutePath      _reportPath{};     ///< JSON 보고를 쓸 경로(비면 실패한 실행만 남겨 둔 쓰기 폴더 `<뿌리>/<프로세스>/report.json` 에 쓴다 — 모두 통과한 실행은 폴더째 지운다)
        string            _scratchRoot{};    ///< 케이스별 쓰기 폴더의 뿌리(비면 `Saved/Test`)
        string            _childRole{};      ///< 비지 않으면 이 자식 역할(`SW_TEST_CHILD_ROLE`) 하나만 돈다 — 거르개 · 샤드 · 반복은 보지 않는다(`runChildRole` 이 띄운 자식)
        string            _childArgument{};  ///< 자식 역할이 `getChildRoleArgument` 로 받는 값
        string            _isolatedCase{};   ///< 비지 않으면 이 케이스(`._bIsolated` 인 보통 케이스) 하나만 이 프로세스에서 돈다 — 부모 실행기가 격리 케이스마다 띄운 자식이다. 거르개 · 샤드 · 반복은 보지 않는다
        uint32            _seed{ 0 };        ///< 순서 섞기 씨앗(0 이면 시각에서 고르고 찍는다)
        uint32            _repeatCount{ 1 }; ///< 같은 순서를 몇 번 돌지(간헐 실패를 찾는다). 회차마다 씨앗을 하나씩 올린다
        uint32            _shardIndex{ 0 };  ///< 이 프로세스가 도는 몫(0 부터)
        uint32            _shardCount{ 1 };  ///< 몫 수 — 케이스는 이름 해시로 나뉜다(섞기 · 거르개와 무관하게 늘 같은 몫)
        BaselineWriteMode _snapshotWriteMode{ BaselineWriteMode::Off };
        bool              _bListOnly{ false };
        bool              _bRunDisabled{ false }; ///< `_disabledReason` 이 있는 케이스도 돈다(고친 뒤 확인)
        Delegate<void()>  _onCaseBegin{};         ///< 케이스 앞에 부른다 — 부르는 쪽(엔진을 아는 쪽)이 프로세스 상태를 찍는다
        /// 케이스 뒤, 로그를 아직 이 케이스의 것으로 모으는 동안 부른다 — 케이스가 흘린 것을 한 줄씩 채우면 그 케이스가 `StateLeak` 으로 진다(`DevTools/Diagnostics/TestCaseStateSnapshot`)
        Delegate<void( vector<string>& )> _onCaseEnd{};
        CrashHandler*                     _pCrashHandler{ nullptr }; ///< 도는 케이스 이름을 문맥(`TestCase`)에 적을 크래시 처리기 — 크래시 보고에 어느 케이스였는지 남는다. nullptr 이면 적지 않는다
        /**
         * 프레임 구동기. 호스트가 대기 종류(`TestStep::Continue` 는 다음 프레임, `WaitStable` 은 호스트가 멈춘 뒤)대로 프레임을 돌린 뒤 그 프레임 안에서 본문 한 번을 부른다.
         * 호스트가 끝나 부를 수 없으면 false 를 돌려주고 그 케이스는 실패다. 묶지 않으면 실행기가 본문을 바로 부른다(헤드리스 `App --test`).
         * 프레임 루프 안에서 실행을 거는 호스트(에디터)는 `HostFrameTestRun` 이 묶는다.
         */
        Delegate<bool( TestStep, const TestHostCall& )> _frameDriver{};
        Delegate<void( const TestCaseResult& )>         _onCaseResult{}; ///< 케이스 판정 뒤 부른다. 결과를 화면 · 감시 값에 보이는 쪽(에디터 Test Runner)이 받는다
    };

    /**
     * @class TestRunner
     * @brief 케이스 실행기입니다(전부 static).
     */
    class SW_API TestRunner
    {
    public:
        /**
         * @brief JSON 보고 형식의 판입니다. 칸을 바꾸면 올린다(읽는 도구가 판으로 가른다).
         *        실패 종류는 케이스의 `failureKind`(Assertion · NoAssertion · UndeclaredLog · ExpectedLogMissing · SnapshotMissing · SnapshotDiffers · Timeout · Crash · StateLeak, 통과 · 건너뜀이면 빈 글),
         *           위 `failureKinds`(종류별 진 케이스 수) · `unmatchedPatterns`(등록된 케이스에 맞지 않은 더하기 패턴).
         *        건너뜀(`SW_TEST_SKIP`) — 위 `skippedCount`, 케이스의 `skipped` · `skipReason`. 건너뛴 케이스는 `passed` 가 거짓이다(통과로 세지 않는다).
         */
        static constexpr uint32 kReportSchemaVersion = 0;

        /** @brief @p name(`스위트.케이스`)이 거르개에 맞는지입니다. */
        [[nodiscard]] static bool matchesFilter( string_view filter, string_view name );
        /** @brief 태그까지 봅니다 — 패턴 `[태그]` 는 @p tags(공백으로 가른 낱말) 가운데 하나와 같으면 맞는다(`-[태그]` 는 빼기). */
        [[nodiscard]] static bool matchesFilter( string_view filter, string_view name, string_view tags );
        /**
         * @brief 거르개의 문법 오류입니다(맞으면 빈 글). 패턴은 이름 글자 · `.` · `*` · `?` · `/` 이거나 `[태그]` 이고 앞의 `-` 는 빼기다 — 그 밖의 글자(`:` · `;` · 공백)는 인자 오류다.
         * @details GoogleTest 의 `:` 문법을 쓴 거르개가 아무 케이스에도 맞지 않아 "맞는 케이스 없음" 과 같은 길로 빠졌다(`NO TESTS`). 문법이 틀린 것과 맞는 것이 없는 것을 가른다.
         */
        [[nodiscard]] static string findFilterError( string_view filter );
        /** @brief 등록된 케이스(자식 역할 빼고) 어느 것에도 맞지 않는 더하기 패턴입니다(빼기 패턴은 보지 않는다). 하나라도 있으면 실행은 실패다. */
        [[nodiscard]] static vector<string> findUnmatchedPatterns( string_view filter );
        /** @brief `i/n`(0 ≤ i < n)을 읽습니다. 틀리면 false 입니다. */
        [[nodiscard]] static bool parseShard( string_view text, uint32& outIndex, uint32& outCount );
        /** @brief @p name 이 @p shardCount 몫 가운데 몇 번째인지입니다(이름의 FNV-1a — 실행 · 빌드마다 같다). */
        [[nodiscard]] static uint32 getShardOf( string_view name, uint32 shardCount );
        /** @brief 지금 등록된 케이스 이름입니다(이름 순, 자식 역할은 빼고). */
        static vector<string> collectCaseNames();
        /**
         * @brief 파일 경로에 @p listFolder 중 하나가 든 케이스를 뺀 이름입니다(이름 순, 자식 역할은 빼고).
         * @details 에디터 · 편집기 플러그인 케이스는 `App -test` 에 등록되지 않는다 — 그쪽으로 자식을 띄우는 곳이 돌리지 못할 이름을 고르지 않게 거른다. 구분자는 `/` 로 적는다.
         */
        static vector<string> collectCaseNamesOutside( std::initializer_list<string_view> listFolder );
        /** @brief 거르개 @p filter(태그 포함)와 소스 폴더 @p sourceFolder(`TestRunOptions::_sourceFolder` 와 같은 뜻)에 맞는 케이스 이름입니다(이름 순, 자식 역할은 빼고). 실행 전에 목록을 보이는 쪽(에디터 Test Runner)이 쓴다. */
        static vector<string> collectMatchingCaseNames( string_view filter, string_view sourceFolder );
        /**
         * @brief 거른 케이스를 섞어 돌립니다. 모두 통과하면 true 입니다.
         * @details 시작 때 겹친 정적 등록이 있으면 돌지 않는다(`LOAD_ERROR`). 거르개 문법이 틀리면 인자 오류(`ARGUMENT_ERROR`), 등록된 케이스에 맞지 않는 더하기 패턴이 있으면 실패다.
         *          표준 출력의 마지막 줄은 늘 `TEST_RESULT=<PASSED|FAILED|NO_TESTS|TIMEOUT|ARGUMENT_ERROR|LOAD_ERROR> run=… failed=… skipped=…` 다(목록만 찍는 실행은 빼고).
         *          거르개에 맞는 케이스가 없으면 실패다(빈 실행을 통과로 보지 않는다). 케이스 하나는 실패 단언 · 단언 0 개 · 적지 않은 Warning · Error 로그 ·
         *          적었는데 나오지 않은 로그 가운데 하나라도 있으면 실패다. 비활성 케이스는 돌지 않고 까닭과 함께 센다. 시한을 넘긴 케이스는 실행을 끝낸다(`ProcessExitCode::TimedOut`).
         * @param pOutListFailure 비지 않으면 실패 줄(`<케이스>: <파일>(<줄>): error: …`)을 받는다. 표준 출력을 남기지 않는 실행이 로그에 사유를 적을 때 쓴다.
         */
        [[nodiscard]] static bool run( const TestRunOptions& options, vector<string>* pOutListFailure = nullptr );
    };
} // namespace sw::test
