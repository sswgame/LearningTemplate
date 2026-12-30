/**
 * @file CommandletRegistration.h
 * @brief 헤드리스 작업(쿠킹 · 테스트 · 문서 · 베이크 …)의 등록 줄과 그 결과 상태입니다 — 작업은 자기 자리에서 `SW_STATIC_REGISTRATION` 한 줄로 오르고, 기동 단계 `Headless` 가 차례로 고릅니다.
 * @details 예전에는 `HeadlessSubsystem` 이 작업 열둘을 `||` 사슬로 손에 들고(쿠커 여섯을 직접 include), 서버가 거절할 작업을 따로 표로 적었다 — 작업을 더할 때마다 두 곳을 고쳤다.
 *          줄 하나가 이름 · 우선순위(작을수록 먼저, 주석이던 "순서가 곧 우선순위" 를 값으로) · 도는 호스트 · 요청 판정 · 본문을 함께 든다.
 *          - 요청된 작업 가운데 이 호스트에서 돌지 않는 것이 하나라도 있으면 아무것도 돌리지 않고 실패한다(조용히 넘기지 않는다 — 옛 `rejectClientOnlyTask`).
 *          - 그다음 요청된 작업 중 우선순위가 가장 앞선 하나만 돈다. 들어가며 `CommandletState::enterHeadless` 가 누수 기준선을 잡는다.
 *          배포에서 빠지는 작업(단위 테스트)은 그 줄을 `#if !defined( SW_SHIPPING )` 안에 둔다(CppStyle.md "Build configuration switches"). 언리얼 커맨드릿(`-run=`)이 클래스 등록으로 찾히는 것과 같은 자리다.
 *          바닥 층(0)이라 어느 층의 기능 폴더든 자기 작업을 올릴 수 있다(쿠커를 Dev/Tools/Cook 으로 옮길 때 줄도 함께 옮긴다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Subsystem/Subsystem.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CommandLine;

    /** @brief 헤드리스 작업의 결과입니다(호스트 소유). */
    struct SW_API CommandletState
    {
        optional<int32> _failureExitCode; ///< 실패했을 때 작업이 정한 종료 코드(정하지 않았으면 비어 있다) — 백엔드마다 실행은 시나리오 종료 코드(10 · 11 · 12 · 13 · 15)를 그대로 낸다
        uint8           _bFailed : 1;     ///< 그 작업이 실패했다 — 호스트가 종료 코드로 내보낸다. 아래 private 비트필드와 한 바이트라 public 칸의 끝에 둔다

        CommandletState();

        /**
         * @brief 헤드리스 작업으로 들어갑니다 — 누수 기준선을 잡고 헤드리스로 표시합니다. 헤드리스로 표시하는 길은 이것뿐입니다.
         * @details 헤드리스 작업은 보통 실행이 기준선을 잡는 자리(`Engine::initialize` 끝)에 닿지 않는다. 기준선이 없으면 종료 때 살아 있는
         *          기동 블록을 모두 누수로 찍으므로, 표시와 기준선을 한 호출로 묶어 분기마다 따로 기억하지 않게 한다.
         * @param pProfiler 누수 창을 열 프로파일러입니다. 프로파일러가 없는 구성(배포본)은 nullptr 입니다.
         */
        void enterHeadless( MemoryProfiler* pProfiler )
        {
            // 들어가기는 한 번이다 — 다시 불러도 열린 누수 창을 한 번 더 열지 않는다.
            if ( _bHeadless == SW_TRUE )
                return;
            MemoryProfiler::captureMemoryLeakBaseline( pProfiler );
            markHeadless();
        }

        /**
         * @brief 누수 기준선을 잡지 않고 헤드리스로만 표시합니다 — 기준선은 프로세스 전역(`MemoryProfiler`)이라, 이미 헤드리스 작업 안에서 도는 실행(단위 테스트가 고르는 규칙을 볼 때)이
         *        다시 잡으면 열린 누수 창을 한 번 더 연다. 실제 기동 길은 `enterHeadless` 다.
         */
        void markHeadless() { _bHeadless = SW_TRUE; }

        bool isHeadless() const { return _bHeadless; }

    private:
        uint8 _bHeadless : 1; ///< 헤드리스 작업을 했다(뒤 단계를 세우지 않았다)
    };

    /** @brief 모듈 호스트가 모듈 라이브러리를 여는 방법입니다. 헤드리스 작업은 등록 줄에 적고, 보통 실행은 `ShadowCopy` 입니다(`CommandletRegistration::findModuleOpenMode`). */
    ENUM()
    enum class ModuleOpenMode : uint8
    {
        ShadowCopy, ///< 섀도 복사본으로 연다. 도는 동안 원본(`Bin/Modules`)을 다시 짓고 갈아 끼울 수 있다(App · Server 의 보통 실행, 자식 App 을 띄워 기다리는 작업)
        Direct,     ///< 원본을 그대로 연다. 복사 · 모듈 폴더 감시 · 리로드가 없고, 작업이 끝날 때까지 원본 DLL 을 다시 링크할 수 없다(단위 테스트 · 쿠킹 · 도구. 언리얼 커맨드릿에 라이브 코딩이 없는 것과 같다)
    };

    /**
     * @brief 작업이 읽는 콘텐츠입니다. 콘텐츠 정책은 에셋 매니저가 기동 때 이 값으로 고른다(`CommandletRegistration::findRequiredContent`).
     * @details 소스를 읽는 작업(쿠킹 · 임포트 · 대조 · 글 수집 · 베이크)이 쿠킹본 정책(`-cooked-content`)에서 돌면 임포트 원본(`raw/…`)을 못 읽고 템플릿 · 입력을 팩의 사본에서 읽는다.
     *          그래서 둘을 함께 주면 기동이 멈춘다(언리얼 커맨드릿도 쿠킹 데이터로 돌지 않는다).
     */
    ENUM()
    enum class CommandletContent : uint8
    {
        Any,    ///< 콘텐츠 정책을 묻지 않는다(도움말 · 단위 테스트 · 문서 · 자식 App 을 띄우는 작업 · 팩만 다루는 작업)
        Source, ///< 소스 트리를 읽는다. 청해지면 정책은 소스이고, 쿠킹본 정책과 함께 주면 기동이 멈춘다
    };

    /** @brief 작업이 도는 자리입니다 — 자리보다 위의 범위는 세우지 않는다. */
    ENUM()
    enum class CommandletStage : uint8
    {
        Startup,   ///< 기동 단계 뒤(`HeadlessSubsystem`) — 엔진 서브시스템과 타입 공급자 모듈이 서 있다
        CoreScope, ///< 코어 범위만 선 자리(`Engine::initialize`) — 명령줄 · 로거 · 크래시 처리기 · 콘텐츠 루트만 있고 서브시스템 칸은 비어 있다
    };

    /** @brief 엔진 작업의 우선순위입니다(작을수록 먼저). 순서는 한 곳에서 읽히게 여기 둔다 — 새 작업은 사이 값을 고른다. */
    namespace CommandletPriority
    {
        inline constexpr int32 kHelp               = 100; ///< 도움말은 무엇과 함께 주어도 먼저다
        inline constexpr int32 kUnitTestCoreChild  = 190; ///< Core 자식 역할 — 같은 `--test` 를 보는 `kUnitTest` 보다 먼저 골라야 코어 범위에서 돈다
        inline constexpr int32 kUnitTest           = 200;
        inline constexpr int32 kScenarioPerBackend = 300;
        inline constexpr int32 kMaterialGraphs     = 350; ///< 머티리얼 그래프 생성물 다시 쓰기 · 확인. 하나만 도므로 `--cook-shaders` 와 함께 주면 쿠킹은 돌지 않는다(쿠킹은 시작할 때 스스로 다시 쓴다)
        inline constexpr int32 kCookShaders        = 400;
        inline constexpr int32 kReflectionDocs     = 500;
        inline constexpr int32 kStateLayouts       = 550;
        inline constexpr int32 kBakeRetarget       = 600;
        inline constexpr int32 kVerifyShaders      = 700;
        inline constexpr int32 kMakePatch          = 800;
        inline constexpr int32 kCook               = 900;
        inline constexpr int32 kEditorTools        = 1100; ///< 에디터 모듈이 하는 도구 — 엔진은 헤드리스로 세우기만 하고 호스트가 엔진이 선 뒤에 돌린다(`Dev/Tools/Host/EditorModuleHeadlessSession`)
    } // namespace CommandletPriority

    /** @brief 이 명령줄이 작업을 청했으면 true 입니다. 읽기만 합니다. */
    using CommandletRequestFunction = bool ( * )( const CommandLine& commandLine );

    /** @brief 헤드리스로 들어갈 때 누수 기준선을 잡을지입니다 — 기준선은 프로세스 전역이라 실제 기동 길(`runRequested`)만 잡는다. */
    ENUM()
    enum class CommandletLeakBaseline : uint8
    {
        Capture, ///< 기동 길 — 기준선을 잡는다(`CommandletState::enterHeadless`)
        Keep,    ///< 이미 잡힌 기준선 안에서 고르는 규칙만 본다(테스트) — 표시만 한다(`markHeadless`)
    };

    /** @brief `CommandletRegistration::selectAndRun` 의 결과입니다. */
    ENUM()
    enum class CommandletSelection : uint8
    {
        NotRequested, ///< 청한 작업이 없다 — 보통 기동을 이어 간다
        Ran,          ///< 작업 하나를 돌렸다(성패는 상태의 `_bFailed`)
        Rejected,     ///< 이 호스트에서 돌지 않는 작업이 청해졌다 — 실패로 끝냈다
    };

    /**
     * @struct CommandletRegistration
     * @brief 등록 줄 하나와 그 레지스트리입니다(파일 머리말). 문자열과 함수는 등록한 이미지의 정적 저장소에 있습니다.
     *        정적 초기화와 기동 단계(게임 스레드)에서만 씁니다. 모듈을 내리면 그 모듈의 줄도 빠집니다.
     */
    REFLECT( DevReflect )
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init): 등록 줄의 필수 칸은 기본값이 없어야 빠뜨린 줄이 컴파일 경고(-Wmissing-field-initializers)가 된다
    struct SW_API CommandletRegistration
    {
        REFLECT_BODY( DevReflect );
        /** @brief `SW_STATIC_REGISTRATION` 이 두는 정적 등록자입니다. */
        using AutoRegister = NamedEntryAutoRegister<CommandletRegistration>;

        /** @brief 작업 본문이 받는 문맥입니다. */
        struct Context
        {
            CommandLine&      _commandLine;
            CommandletState&  _state; ///< 본문이 실패 종료 코드(`_failureExitCode`)를 정할 때 쓴다. `_bFailed` 는 본문의 반환값이 정한다
            SubsystemHostMask _host;  ///< 이 프로세스의 호스트 하나(`EngineSubsystemHost::kClient` · `kServer`, `All` 아님). 전용 서버가 굽는 팩은 서버가 읽지 않는 종류를 뺀다.
        };

        /** @brief 작업 본문입니다. 성공이면 true 입니다(헤드리스 표시 · 누수 기준선은 부르기 전에 잡혔다). */
        using RunFunction = bool ( * )( Context& context );

        const utf8*       _pName;    ///< 로그 · 중복 검사 이름
        int32             _priority; ///< 여럿이 청해졌을 때 작을수록 먼저 고른다(`CommandletPriority`)
        SubsystemHostMask _host;     ///< 도는 호스트 마스크 — 이 프로세스의 호스트와 겹치지 않는 호스트에 청해지면 기동이 실패한다
        /** @brief 이 작업이 모듈을 여는 방법입니다. 작업이 띄운 자식 App 이 모듈을 다시 지을 수 있으면 `ShadowCopy` 다(원본을 쥔 부모가 자식의 링크를 막는다). */
        ModuleOpenMode            _moduleOpenMode;
        CommandletContent         _content; ///< 이 작업이 읽는 콘텐츠
        CommandletRequestFunction _pIsRequested;
        RunFunction               _pRun;
        CommandletStage           _stage{ CommandletStage::Startup }; ///< 작업이 도는 자리(적지 않으면 기동 단계 뒤)

        static constexpr const utf8* kEntryType = "Headless task";

        const utf8* getEntryName() const { return _pName; }
        int32       getEntryOrder() const { return _priority; }
        bool        isEntryValid() const { return _pIsRequested != nullptr && _pRun != nullptr; }
        /** @brief 등록 목록입니다((우선순위, 이름) 순). Engine 이미지의 함수 정적이라 모듈이 바뀌어도 남는다. 올리기 · 내리기는 `NamedEntryRegistry` 다. */
        static RegistrationList<const CommandletRegistration>& getEntries();

        /** @brief 등록된 작업으로 `selectAndRun` 합니다. */
        static CommandletSelection runRequested( Context& context );
        /**
         * @brief 청해진 작업 가운데 우선순위가 가장 앞선 것이 `CommandletStage::CoreScope` 면 지금 `runRequested` 합니다. 아니면 `NotRequested` 이고 기동을 이어 간다.
         * @details `Engine::initialize` 가 공용 범위 앞에서 부른다. 서브시스템 칸이 묶이기 전이라 누수 기준선을 잡을 @p pMemoryProfiler 를 받는다.
         */
        static CommandletSelection runRequestedOnCoreScope( Context& context, MemoryProfiler* pMemoryProfiler );
        /**
         * @brief 이 명령줄이 등록된 작업을 하나라도 청했으면 true 입니다 — `Headless` 단계보다 먼저 서는 것(오디오 장치 · 파일 감시 · 모듈 로드)이 헤드리스 실행인지 미리 본다.
         * @details 작업은 엔진 · 개발 도구 이미지에 있어 기동 단계를 채울 때 모두 올라와 있다(모듈이 올리는 헤드리스 작업은 없다 — 모듈 로드 뒤라 여기서 보이지 않는다).
         */
        [[nodiscard]] static bool isAnyRequested( const CommandLine& commandLine );
        /** @brief 이 명령줄로 설 모듈 호스트의 여는 방법입니다. 청해진 작업 가운데 우선순위가 가장 앞선 것(`selectAndRun` 이 고를 것)의 값이고, 없으면 `ShadowCopy` 입니다. */
        [[nodiscard]] static ModuleOpenMode findModuleOpenMode( const CommandLine& commandLine );
        /** @brief 등록된 작업으로 `findRequiredContent` 합니다. */
        [[nodiscard]] static CommandletContent findRequiredContent( const CommandLine& commandLine );

    private:
        /**
         * @brief @p listRegistration 가운데 청해진 작업을 고릅니다 — 이 호스트에서 돌지 않는 것이 청해졌으면 거절, 아니면 우선순위가 가장 앞선 하나를 돌립니다.
         * @details 등록 목록과 떼어 둔 것은 테스트가 자기 줄로 고르는 규칙을 보게 하려는 것이다. 목록은 우선순위 순이어야 한다(`runRequested` 가 그 순서로 넘긴다).
         */
        FUNCTION( TestCallable )
        static CommandletSelection selectAndRun( span<const CommandletRegistration* const> listRegistration, Context& context, CommandletLeakBaseline leakBaseline );
        /**
         * @brief @p listRegistration 가운데 청해진 작업이 하나라도 소스를 읽으면 `Source`, 아니면 `Any` 입니다.
         * @details 고른 하나만이 아니라 청해진 모두를 본다. 에디터 모듈 작업은 고른 작업과 따로 엔진이 선 뒤에 돈다(`EditorModuleCommandlet::runRequested`).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static CommandletContent findRequiredContentIn( span<const CommandletRegistration* const> listRegistration, const CommandLine& commandLine );
    };
} // namespace sw
