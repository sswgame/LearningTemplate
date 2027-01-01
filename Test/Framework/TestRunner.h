/**
 * @file TestRunner.h
 * @brief 등록된 케이스(`SW_TEST_CASE`)를 거르고 섞어 돌리는 실행기입니다. `App --test` 가 헤드리스로 선 엔진 위에서 부른다(`HeadlessSubsystem`).
 * @details 기본은 한 프로세스가 모두 돈다 — 실행 파일 · 정책 표 · 샤드 비용표가 없다. 케이스가 늘면 `--test-shard=i/n` 으로 이름 해시에 따라 나눠
 *          프로세스 여럿이 돈다(CTest `SW_UNIT_TEST_SHARDS`, GoogleTest 샤딩과 같다). 결과는 표준 출력(사람)과 JSON 보고(`--test-report`)로 낸다.
 *          보고에는 거른 케이스 수 · 돈 케이스 수 · 씨앗 · 케이스별 시간 · 실패 글 · 갱신한 스냅숏이 든다 — 구성마다 실제로 몇 개가 돌았는지가 보인다.
 *          보고는 테스트 보고 공통 형식(`TestReportWriter`, 종류 `UnitTest`)이다. 항목은 케이스 한 번이고 공통 칸 뒤에 정의한 파일과 줄 · 회차 · 격리 여부를 덧붙인다.
 *          `result` 는 Passed · Failed · Skipped, `failureType` 는 Assertion · NoAssertion · UndeclaredLog · ExpectedLogMissing · SnapshotMissing · SnapshotDiffers ·
 *          Timeout · Crash · StateLeak(통과 · 건너뜀이면 빈 글), `reason` 은 건너뛴 까닭이다. `run` 에는 씨앗 · 거르개 · 수 · 샤드 · 비활성 · 안 맞은 패턴 · 종류별 진 수 · 갱신한 스냅숏이 든다.
 *          CTest 는 실행마다 빌드 폴더의 고정 경로(`Testing/Reports/<항목>.json`)에 보고를 남긴다(`Test/Integration/CMakeLists.txt`) — 통과한 실행도 시간 추세가 남는다.
 *          격리 케이스(`._bIsolated`)는 이 실행 파일을 자식으로 다시 띄워(`--test-isolated-case`) 돌린다 — 크래시 · 교착 · 강제 종료가 그 케이스의 실패로 남고 나머지는 이어진다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/FormatString.h"
#include "Core/Time/Duration.h"

#include <initializer_list>
#include <type_traits>

namespace sw
{
    class CrashHandler;
    class FlagName;
    class MemoryProfiler;

    struct TagID;

    enum class FlagLifetime : uint8;
    enum class FlagScope : uint8;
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

    /** @struct TestRunParams @brief 실행기의 명령줄 값입니다. */
    struct TestRunParams
    {
        /** @struct CaseResult @brief 끝난 케이스 하나의 판정입니다(`TestRunParams::_onCaseResult`). 글은 콜백 안에서만 유효합니다. */
        struct CaseResult
        {
            const utf8* _pName{ nullptr };
            string_view _firstFailure{}; ///< 첫 실패 줄. 통과했거나 건너뛰었으면 비어 있다
            uint32      _stepCount{ 0 }; ///< 단계형 케이스가 쓴 단계 수(보통 케이스는 0)
            bool        _bPassed{ false };
            bool        _bSkipped{ false };
        };

        string            _filter{ "*" };    ///< 케이스 이름 와일드카드(쉼표로 여럿, 앞에 `-` 면 뺀다)
        string            _sourceFolder{};   ///< 비지 않으면 정의한 파일의 모듈 경로에 이 폴더(`/` 구분, 쉼표로 여럿, 예: `Source/Editor/` 는 `Test/Unit/Editor/` 와 같다)가 든 케이스만 돈다 — 에디터 이미지의 케이스를 에디터 안에서, 게임이 싣는 키트 케이스를 그 게임으로(`--test-source`)
        AbsolutePath      _reportPath{};     ///< JSON 보고를 쓸 경로(비면 실패한 실행만 남겨 둔 쓰기 폴더 `<뿌리>/<프로세스>/report.json` 에 쓴다 — 모두 통과한 실행은 폴더째 지운다)
        string            _scratchRoot{};    ///< 케이스별 쓰기 폴더의 뿌리(비면 `Test`)
        string            _childRole{};      ///< 비지 않으면 이 자식 역할(`SW_TEST_CHILD_ROLE`) 하나만 돈다 — 거르개 · 샤드 · 반복은 보지 않는다(`ChildRunResult::runChildRole` 이 띄운 자식)
        string            _childArgument{};  ///< 자식 역할이 `TestRunner::getChildRoleArgument` 로 받는 값
        string            _isolatedCase{};   ///< 비지 않으면 이 케이스(`._bIsolated` 인 보통 케이스) 하나만 이 프로세스에서 돈다 — 부모 실행기가 격리 케이스마다 띄운 자식이다. 거르개 · 샤드 · 반복은 보지 않는다
        uint32            _seed{ 0 };        ///< 순서 섞기 씨앗(0 이면 시각에서 고르고 찍는다)
        uint32            _repeatCount{ 1 }; ///< 같은 순서를 몇 번 돌지(간헐 실패를 찾는다). 회차마다 씨앗을 하나씩 올린다
        uint32            _shardIndex{ 0 };  ///< 이 프로세스가 도는 몫(0 부터)
        uint32            _shardCount{ 1 };  ///< 몫 수 — 케이스는 이름 해시로 나뉜다(섞기 · 거르개와 무관하게 늘 같은 몫)
        BaselineWriteMode _snapshotWriteMode{ BaselineWriteMode::Off };
        bool              _bListOnly{ false };
        bool              _bRunDisabled{ false }; ///< `_pDisabledReason` 이 있는 케이스도 돈다(고친 뒤 확인)
        Delegate<void()>  _onCaseBegin{};         ///< 케이스 앞에 부른다 — 부르는 쪽(엔진을 아는 쪽)이 프로세스 상태를 찍는다
        /// 케이스 뒤, 로그를 아직 이 케이스의 것으로 모으는 동안 부른다 — 케이스가 흘린 것을 한 줄씩 채우면 그 케이스가 `StateLeak` 으로 진다(`Dev/Tools/Diagnostics/TestCaseStateSnapshot`)
        Delegate<void( vector<string>& )> _onCaseEnd{};
        CrashHandler*                     _pCrashHandler{ nullptr };   ///< 도는 케이스 이름을 문맥(`TestCase`)에 적을 크래시 처리기 — 크래시 보고에 어느 케이스였는지 남는다. nullptr 이면 적지 않는다
        MemoryProfiler*                   _pMemoryProfiler{ nullptr }; ///< 할당기에 걸린 메모리 프로파일러 — 케이스가 `test::TestRunner::findRunMemoryProfiler` 로 받는다. nullptr 이면 받지 못한다
        /**
         * 호스트 프레임 디스패처. 호스트가 대기 종류(`TestStep::Continue` 는 다음 프레임, `WaitStable` 은 호스트가 멈춘 뒤)대로 프레임을 돌린 뒤 그 프레임 안에서 본문 한 번을 부른다.
         * 호스트가 끝나 부를 수 없으면 false 를 돌려주고 그 케이스는 실패다. 묶지 않으면 실행기가 본문을 바로 부른다(헤드리스 `App --test`).
         * 프레임 루프 안에서 실행을 거는 호스트(에디터)는 `HostFrameTestRun` 이 묶는다.
         */
        Delegate<bool( TestStep, const TestHostCall& )> _hostFrameDispatcher{};
        Delegate<void( const CaseResult& )>             _onCaseResult{}; ///< 케이스 판정 뒤 부른다. 결과를 화면 · 감시 값에 보이는 쪽(에디터 Test Runner)이 받는다
    };

    /** @brief 조건 대기(`TestRunner::waitUntil`)의 기본 시한입니다. 멈춘 실행을 잡는 그물이라 넉넉하다 — 옳은 실행은 조건이 서는 대로 돌아온다. */
    inline constexpr Duration kDefaultWaitTimeout = Duration::fromSeconds( 10 );

    /**
     * @class TestRunner
     * @brief 케이스 실행기와, 케이스 본문이 부르는 단언 · 로그 선언 · 쓰기 폴더의 창구입니다(전부 static).
     * @details 내보내기 매크로는 .cpp 에 몸통이 있는 멤버에만 붙인다. 형식 전체에 붙이면 clang 이 헤더에 몸통이 있는 멤버까지 Engine.dll 에서 찾는다.
     */
    class TestRunner
    {
    public:
        /** @brief @p name(`스위트.케이스`)이 거르개에 맞는지입니다. 패턴 `[태그]` 는 @p tags(공백으로 가른 낱말) 가운데 하나와 같으면 맞는다(`-[태그]` 는 빼기). */
        [[nodiscard]] SW_API static bool matchesFilter( string_view filter, string_view name, string_view tags );
        /**
         * @brief 거르개의 문법 오류입니다(맞으면 빈 글). 패턴은 이름 글자 · `.` · `*` · `?` · `/` 이거나 `[태그]` 이고 앞의 `-` 는 빼기다 — 그 밖의 글자(`:` · `;` · 공백)는 인자 오류다.
         * @details GoogleTest 의 `:` 문법을 쓴 거르개가 아무 케이스에도 맞지 않아 "맞는 케이스 없음" 과 같은 길로 빠졌다(`NO TESTS`). 문법이 틀린 것과 맞는 것이 없는 것을 가른다.
         */
        [[nodiscard]] SW_API static string findFilterError( string_view filter );
        /** @brief 등록된 케이스(자식 역할 빼고) 어느 것에도 맞지 않는 더하기 패턴입니다(빼기 패턴은 보지 않는다). 하나라도 있으면 실행은 실패다. */
        [[nodiscard]] SW_API static vector<string> findUnmatchedPatterns( string_view filter );
        /** @brief `i/n`(0 ≤ i < n)을 읽습니다. 틀리면 false 입니다. */
        [[nodiscard]] SW_API static bool parseShard( string_view text, uint32& outIndex, uint32& outCount );
        /** @brief @p name 이 @p shardCount 몫 가운데 몇 번째인지입니다(이름의 FNV-1a — 실행 · 빌드마다 같다). */
        [[nodiscard]] SW_API static uint32 getShardOf( string_view name, uint32 shardCount );
        /** @brief 지금 등록된 케이스 이름입니다(이름 순, 자식 역할은 빼고). */
        SW_API static vector<string> collectCaseNames();
        /**
         * @brief 파일 경로에 @p listFolder 중 하나가 든 케이스를 뺀 이름입니다(이름 순, 자식 역할은 빼고).
         * @details 에디터 · 편집기 플러그인 케이스는 `App -test` 에 등록되지 않는다 — 그쪽으로 자식을 띄우는 곳이 돌리지 못할 이름을 고르지 않게 거른다. 구분자는 `/` 로 적는다.
         */
        SW_API static vector<string> collectCaseNamesOutside( std::initializer_list<string_view> listFolder );
        /** @brief 거르개 @p filter(태그 포함)와 소스 폴더 @p sourceFolder(`TestRunParams::_sourceFolder` 와 같은 뜻)에 맞는 케이스 이름입니다(이름 순, 자식 역할은 빼고). 실행 전에 목록을 보이는 쪽(에디터 Test Runner)이 쓴다. */
        SW_API static vector<string> collectMatchingCaseNames( string_view filter, string_view sourceFolder );
        /**
         * @brief @p roleName 이 `Test/Unit/Core/` 에 적힌 자식 역할이면 true 입니다. 그 본문은 코어 범위만 선 프로세스에서 돈다(`CommandletStage::CoreScope`).
         * @details 이미지로 가르지 않는다 — Core 는 Engine 과 한 DLL 이라, 타입 레지스트리가 있어야 하는 Engine 자식 역할까지 코어 범위에서 돌았다.
         */
        [[nodiscard]] SW_API static bool isCoreChildRole( string_view roleName );
        /**
         * @brief 거른 케이스를 섞어 돌립니다. 모두 통과하면 true 입니다.
         * @details 시작 때 겹친 정적 등록이 있으면 돌지 않는다(`LOAD_ERROR`). 거르개 문법이 틀리면 인자 오류(`ARGUMENT_ERROR`), 등록된 케이스에 맞지 않는 더하기 패턴이 있으면 실패다.
         *          표준 출력의 마지막 줄은 늘 `TEST_RESULT=<PASSED|FAILED|NO_TESTS|TIMEOUT|ARGUMENT_ERROR|LOAD_ERROR> run=… failed=… skipped=…` 다(목록만 찍는 실행은 빼고).
         *          거르개에 맞는 케이스가 없으면 실패다(빈 실행을 통과로 보지 않는다). 케이스 하나는 실패 단언 · 단언 0 개 · 적지 않은 Warning · Error 로그 ·
         *          적었는데 나오지 않은 로그 가운데 하나라도 있으면 실패다. 비활성 케이스는 돌지 않고 까닭과 함께 센다. 시한을 넘긴 케이스는 실행을 끝낸다(`ProcessExitCode::TimedOut`).
         * @param pOutListFailure 비지 않으면 실패 줄(`<케이스>: <파일>:<줄>: error: …`)을 받는다. 표준 출력을 남기지 않는 실행이 로그에 사유를 적을 때 쓴다.
         */
        [[nodiscard]] SW_API static bool run( const TestRunParams& params, vector<string>* pOutListFailure = nullptr );

        /** @brief 지금 도는 케이스에 실패 하나를 적습니다(`파일:줄: error: … [케이스]` 로 바로 찍는다 — IDE 가 그 줄로 간다). */
        SW_API static void reportFailure( string_view message, source_location location = source_location::current() );
        /** @brief 단언 하나를 셉니다(통과든 실패든). 단언이 없는 케이스는 실패다. */
        SW_API static void countAssertion();
        /**
         * @brief 지금 케이스를 건너뜀으로 적습니다(`SW_TEST_SKIP` 이 부르고 본문에서 돌아간다). @p reason 이 비면 실패로 적는다 — 까닭 없는 건너뜀은 보고에서 가릴 수 없다.
         * @details 격리 케이스(`._bIsolated`)는 자식의 종료 코드로만 판정되므로 자식 안의 건너뜀은 부모에서 통과로 보인다 — 환경을 묻는 케이스는 격리하지 않는다.
         */
        SW_API static void skipCase( string_view reason, source_location location = source_location::current() );
        /** @brief 이 케이스가 일부러 내는 로그 id 를 적습니다. 그 id 의 Warning · Error 는 실패로 세지 않고, 끝까지 한 번도 안 나오면 실패입니다. */
        SW_API static void expectLog( const utf8* pLogID, source_location location = source_location::current() );
        /**
         * @brief 지금 도는 케이스가 @p pLogID 를 `SW_EXPECT_LOG` 로 선언했으면 true 입니다. 실행 밖이거나 id 가 없으면 false 입니다.
         * @details 시나리오 안에서 단위 테스트가 돌 때(에디터 자체 테스트 `<EditorSelfTest>`) 자동화 로그 게이트가 같은 줄을 두 번 세지 않게 묻는다. 예전에는 로거가 이 질의를 들고 있어
         *          모든 실행(배포본 포함)의 로거에 테스트 개념이 들어 있었다 — 묻는 쪽(테스트 틀 · 자동화)끼리 잇는다.
         */
        [[nodiscard]] SW_API static bool isExpectedLog( const utf8* pLogID );
        /**
         * @brief 이 케이스만 쓰는 빈 폴더 아래의 절대 경로입니다(`<작업 폴더>/Test/<프로세스>/<케이스>/<회차>/<name>`).
         * @details 폴더는 처음 부를 때 만든다. 테스트는 이 밖(Bin · 소스 트리 · 고정 이름 임시 경로)에 쓰지 않는다 — 나란히 도는 프로세스 · 반복 회차가 부딪치지 않게.
         *          디스크 경로 형식이라 I/O 에 그대로 넘기고 `join` 으로 잇는다(글로 잇고 `toDiskPath` 로 다시 올리는 왕복이 없다). 글이 필요하면 `.str()`.
         *          @p name 이 `..` 로 케이스 폴더 위에 오르면 빈 경로다(`AbsolutePath::join`).
         */
        SW_API static AbsolutePath makeScratchPath( string_view name );
        /**
         * @brief @p actual 을 케이스 파일 옆 `Snapshots/<케이스>.<name>.txt` 와 비교합니다(줄 끝은 LF 로 맞춘다).
         * @details 스냅숏이 없거나 다르면 실패이고, `--update-snapshots` 로 돌면 파일을 쓰고 통과한다(쓴 것을 보고에 적는다). 손으로 옮겨 적는 기대값을 대신한다.
         */
        SW_API static bool checkSnapshot( string_view name, string_view actual, source_location location = source_location::current() );
        /** @brief 견주고 찍을 값입니다. 무효 인덱스 표지(`constant::InvalidIndexValue`)는 그 정수다 — 부호가 다른 정수 규칙(`isValueEqual`)이 표지에도 선다. */
        template <typename T>
        static constexpr const T& toComparable( const T& value )
        {
            return value;
        }

        template <typename T>
        static constexpr T toComparable( const constant::InvalidIndexValue<T>& marker )
        {
            return marker;
        }

        /** @brief 단언 실패 글에 값을 넣습니다. 숫자 · 문자열이면 값을, 그 밖의 타입이면 `(value)` 를 씁니다. */
        template <typename T>
        static string describeValue( const T& value )
        {
            using TValue = std::decay_t<T>;
            if constexpr ( std::is_same_v<TValue, bool> )
            {
                return value ? string( "true" ) : string( "false" );
            }
            else if constexpr ( std::is_enum_v<TValue> )
            {
                return describeValue( static_cast<std::underlying_type_t<TValue>>( value ) );
            }
            else if constexpr ( std::is_arithmetic_v<TValue> || std::is_convertible_v<const TValue&, string_view> )
            {
                utf8 buffers[constant::buffer::kMax256];
                formatstring( buffers, constant::buffer::kMax256, "%#", value );
                return string( buffers );
            }
            else
            {
                return string( "(value)" );
            }
        }

        /** @brief 실패의 문장과 대상을 공백으로 이은 글입니다(성공이면 빈 글). 오류 글을 확인하는 단언 · `*_MSG` 단언의 글에 쓴다. */
        template <typename T>
        static string describeError( const expected<T>& result )
        {
            if ( result.has_value() )
                return string{};
            // 문장은 짧은 리터럴이고 대상은 `Error::kDetailCapacity`(383) 바이트 이하라 512 에 다 들어간다.
            utf8 buffers[constant::buffer::kMax512];
            formatstring( buffers, constant::buffer::kMax512, "%#", result.error() );
            return string( buffers );
        }

        /**
         * @brief 두 값이 같은지 봅니다. 부호가 다른 정수끼리는 값으로 견준다(C++20 `std::cmp_equal` 과 같다) — `SW_TRUE`(int) 와 부호 없는 비트필드처럼 섞인 비교가
         *        `==` 의 부호 변환(-1 == 0xFFFFFFFF)으로 잘못 통과하지 않고 경고도 내지 않는다.
         */
        template <typename TExpected, typename TActual>
        static constexpr bool isValueEqual( const TExpected& expected, const TActual& actual )
        {
            using TLhs                  = std::decay_t<TExpected>;
            using TRhs                  = std::decay_t<TActual>;
            constexpr bool bBothInteger = std::is_integral_v<TLhs> && std::is_integral_v<TRhs> && std::is_same_v<TLhs, bool> == false && std::is_same_v<TRhs, bool> == false;
            if constexpr ( bBothInteger && std::is_signed_v<TLhs> != std::is_signed_v<TRhs> )
            {
                if constexpr ( std::is_signed_v<TLhs> )
                    return expected >= 0 && static_cast<std::make_unsigned_t<TLhs>>( expected ) == actual;
                else
                    return actual >= 0 && expected == static_cast<std::make_unsigned_t<TRhs>>( actual );
            }
            else
            {
                return expected == actual;
            }
        }

        /** @brief `SW_EXPECT_EQUAL` 의 본체입니다. */
        template <typename TExpected, typename TActual>
        static bool checkEqual( const TExpected& expected, const TActual& actual, const utf8* pExpression, source_location location = source_location::current() )
        {
            countAssertion();
            if ( isValueEqual( toComparable( expected ), toComparable( actual ) ) )
                return true;
            const string expectedText = describeValue( toComparable( expected ) );
            const string actualText   = describeValue( toComparable( actual ) );
            utf8         buffers[constant::buffer::kMax1024];
            formatstring( buffers, constant::buffer::kMax1024, "%# — expected %#, actual %#", pExpression, expectedText.c_str(), actualText.c_str() );
            reportFailure( buffers, location );
            return false;
        }

        /** @brief `SW_EXPECT_NOT_EQUAL` 의 본체입니다. */
        template <typename TUnexpected, typename TActual>
        static bool checkNotEqual( const TUnexpected& unexpected, const TActual& actual, const utf8* pExpression, source_location location = source_location::current() )
        {
            countAssertion();
            if ( ( unexpected == actual ) == false )
                return true;
            const string valueText = describeValue( toComparable( actual ) );
            utf8         buffers[constant::buffer::kMax1024];
            formatstring( buffers, constant::buffer::kMax1024, "%# — both are %#", pExpression, valueText.c_str() );
            reportFailure( buffers, location );
            return false;
        }

        /** @brief `*_MSG` 단언의 본체입니다 — 실패 글에 식과 함께 @p message 를 붙인다. */
        SW_API static bool checkConditionWithMessage( bool bPassed, const utf8* pExpression, string_view message, source_location location = source_location::current() );
        /**
         * @brief 자식 역할로 띄워진 이 프로세스가 받은 `--test-child-arg` 의 값입니다(없으면 빈 글).
         * @details 자식 역할 케이스 밖에서 부르면 실패다(평소 실행에서 빈 값으로 이어 가지 않는다).
         */
        SW_API static string getChildRoleArgument();
        /** @brief 지금 케이스가 격리 케이스의 자식 프로세스(`._bIsolated` — `--test-isolated-case`)에서 도는지입니다. 격리가 실제로 일어났는지 보는 케이스가 쓴다. */
        SW_API static bool isRunningIsolated();
        /**
         * @brief 실행을 건 쪽이 넘긴 메모리 프로파일러(`TestRunParams::_pMemoryProfiler`)입니다. `App --test` 는 할당기에 걸린 엔진 것을 넘기고, 넘기지 않은 실행은 nullptr 입니다.
         * @details 엔진 서비스 범위를 보지 못하는 Core 케이스가 실제 할당을 잴 때 쓴다. 위 층 케이스는 `engine::EngineScopeUtil::findSubsystem<MemoryProfiler>()` 로 찾는다.
         */
        [[nodiscard]] SW_API static MemoryProfiler* findRunMemoryProfiler();
        /** @brief `SW_EXPECT_NEAR` 의 본체입니다. */
        SW_API static bool checkNear( float64 expected, float64 actual, float64 tolerance, const utf8* pExpression, source_location location = source_location::current() );
        /** @brief `SW_EXPECT_TRUE` · `SW_EXPECT_FALSE` · `SW_REQUIRE_TRUE` 의 본체입니다. */
        SW_API static bool checkCondition( bool bPassed, const utf8* pExpression, source_location location = source_location::current() );

        /** @brief 지금 케이스가 이미 졌거나 건너뛰었으면 true 입니다. */
        [[nodiscard]] SW_API static bool hasFailedOrSkipped();
        /** @brief 픽스처 케이스 하나를 돌립니다(`SW_TEST_CASE_F` 가 부른다). 준비(생성자)가 지거나 건너뛰면 본문 `runBody` 는 부르지 않는다. */
        template <typename TFixtureCase>
        static void runFixtureCase()
        {
            TFixtureCase instance;
            if ( hasFailedOrSkipped() == false )
                instance.runBody();
        }

        // 아래 넷의 몸통은 쓰는 쪽만 include 하는 헤더(`TestWait.h` · `TestFlags.h` · `TestTags.h`)에 있다. 케이스가 있는 모듈마다 그 자리에서 짓는다.
        /** @brief @p predicate 가 참이 될 때까지 기다립니다. @p timeout 이 지나면 false 입니다(`TestWait.h`). */
        template <typename FPredicate>
        [[nodiscard]] static bool waitUntil( FPredicate&& predicate, Duration timeout = kDefaultWaitTimeout );
        /** @brief `waitUntil` 이 조건을 다시 보기 전에 1 ms 잡니다. 게임 층 테스트는 OS 시계 헤더를 볼 수 없어 몸통이 TestRunner.cpp 에 있다. */
        SW_API static void sleepBeforeRetry();
        /** @brief 테스트용 깃발을 선언합니다. 수명 · 범위를 적지 않으면 `FlagLifetime::Permanent` · `FlagScope::World` 입니다(`TestFlags.h`). */
        static FlagName declareTestFlag( const utf8* pName, FlagLifetime lifetime, FlagScope scope );
        /** @brief 테스트용 깃발 여럿을 선언합니다(`TestFlags.h`). */
        static void declareTestFlags( std::initializer_list<const utf8*> listName, FlagLifetime lifetime );
        /** @brief 테스트용 태그를 선언합니다(`TestTags.h`). */
        static TagID declareTestTag( string_view fullName );
    };
} // namespace sw::test
