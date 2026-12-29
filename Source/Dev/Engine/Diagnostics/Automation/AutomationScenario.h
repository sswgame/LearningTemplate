/**
 * @file AutomationScenario.h
 * @brief 자동화 시나리오 한 편을 정의합니다. 시작 조건, 시간, 프레임별 단계 목록(읽은 값)을 가집니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationTimeLimits.h"
#include "Dev/Engine/Diagnostics/Automation/IAutomationStepContext.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Serialization/XML/NamedText.h"
#include "Engine/Platform/Input/RawInputEvent.h"

#include "sw/config/ConfigConstants.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    // 시나리오를 띄우는 쪽과 실행기가 나누는 글의 정본이다. 명령줄 철자(`-scenario` · `-unattended` …)는
    // 층마다의 인자 표(`Core/CommandLine/ArgumentList.xxx` · `EngineDevArgumentList.xxx` · `DevToolsArgumentList.xxx`)가 정본이다.
    /** @brief 자동화 산출물(시나리오 보고 · 로그 · 사진 · 녹화)을 쓰는 폴더이며 작업 폴더 기준입니다(손 실행과 CTest 모두 `Bin`). 시나리오의 산출물은 그 아래 `<시나리오 name>/<프로세스>/` 에 쌓인다 — 병렬 실행이 겹치지 않는다. */
    inline constexpr const utf8* kAutomationOutputFolder = config::kDirAutomation;
    /**
     * @brief 단계 값 안에서 이 실행의 산출물 폴더(`Automation/<시나리오>/<프로세스>`)를 가리키는 자리 표시입니다(`{out}/temp.animgraph.xml`).
     * @details 실행기가 시작할 때 펼친다(`AutomationScenario::setOutputFolder`). 산출물 폴더를 글로 적으면 프로세스 꼬리가 빠져 나란히 도는 실행(백엔드 넷)이
     *          같은 파일을 덮어썼다 — 읽기(`parse`)가 단계 값 안의 `Automation/` 직접 표기를 오류로 만든다.
     */
    inline constexpr const utf8* kAutomationOutputToken = "{out}";
    /**
     * @brief 부하 시나리오의 값 안에서 이번 규모를 가리키는 자리 표시의 앞머리입니다(`{scale}` · 상수 배 `{scale*20}`). 읽을 때 한 번 바꾼다(`AutomationScenario::parse`).
     * @details CMake 의 `<Launch>` 읽기(`Test/Integration/Scenario/ScenarioLaunch.cmake`)가 같은 규칙으로 바꾼다.
     */
    inline constexpr const utf8* kAutomationScaleTokenHead = "{scale";
    /**
     * @brief 시나리오 골든 · 테스트 입력을 두는 소스 트리 폴더(프로젝트 기준)입니다. `AssetDomainRole::ScenarioFixture` 도메인으로 붙인다(`AutomationGoldenUtil::mountFixtureDomain`).
     * @details 골든은 게임 콘텐츠가 아니라 테스트 기준이라 `Content/` 밖에 두고 팩에 굽지 않는다(언리얼 스크린샷 비교의 기준 그림도 프로젝트 `Test/` 아래다).
     *          파이썬 `common/content_layout.py` 의 `FIXTURE_FOLDER` 가 같은 글이다.
     */
    inline constexpr const utf8* kAutomationFixtureFolder = "Test/Integration/Scenario/Fixtures";
    /**
     * @brief 골든 그림 폴더 이름 — 픽스처 도메인 아래 `golden/<시나리오 폴더 id>/` 이다(`AutomationGoldenUtil::makeGoldenFolderID`).
     *        판정(`AutomationEvaluator`)이 읽고 쓰는 자리와 쓰기 문(`AutomationScratch`)이 여는 자리가 이 하나를 본다.
     */
    inline constexpr const utf8* kAutomationGoldenFolder = "golden";

    /** @brief 시나리오의 프레임 0 이 언제인가입니다. */
    ENUM()
    enum class AutomationStartCondition : uint8
    {
        Immediately = 0, ///< 시나리오를 시작한 뒤 첫 프레임입니다. 씬이 플레이 중일 필요는 없지만 시작 차단 조건(로딩 화면 · 감시 울타리)이 풀려야 한다 — 차단된 채 시작하지 않는다.
        ScenePlaying,    ///< 활성 씬의 오브젝트 매니저가 플레이를 시작했고 로딩 화면(UI Loading 층)이 걷힌 첫 프레임(기본)
    };

    /**
     * @struct AutomationStepAttributes
     * @brief 단계 원소의 속성 전부입니다. 단계 종류가 원소 이름이라 속성 이름은 단계마다 다르다 — 열린 이름 목록으로 받아 두고 단계 처리기가 제 구조체로 읽는다(`AutomationStep::readProperties`).
     */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationStepAttributes
    {
        REFLECT_BODY();

        PROPERTY()
        ExtraAttributeList<NamedText> _listAttribute{};
    };

    class ValidationContext;
    /** @brief 시나리오 하나가 쓰는 폴더의 원본과 사본입니다(`<Scratch from as>`). 둘 다 에셋 id 입니다. */
    struct SW_DEV_ENGINE_API AutomationScratchFolder
    {
        string _sourceID{};  ///< 원본 폴더(추적 중인 픽스처)
        string _scratchID{}; ///< 사본 폴더(시나리오가 적은 `as=` 그대로). `scratch/` 로 시작해야 한다

        /** @brief 두 id 가 맞는 모양인지 봅니다(빈 값 · `..` · 사본이 `scratch/` 밖 · 원본이 `scratch/` 안이면 그 이유). */
        void validate( ValidationContext& context ) const;
    };

    /**
     * @brief 시나리오 사본 폴더의 id 규칙(글 안의 id 바꾸기)입니다. 상태가 없습니다. 선언 검사는 `AutomationScratchFolder::validate` 다.
     * @details 시나리오가 `Content/` 원본에 쓰면 추적 중인 파일이 바뀌거나 잔여 파일이 남고, 중단된 실행의 잔여물이 다음 실행을 지게 한다(`new_material_2`).
     *          그래서 시나리오는 쓰는 폴더를 `<Scratch from="dev/editor/automation/engine/editor/asset_manage" as="scratch/assetmanage"/>` 로 선언하고, 실행기는 시작할 때 사본 폴더를 지운 뒤 원본을 복사한다
     *          (`AutomationScratchWorkspace::prepare`, 개발 도구 `Dev/Tools/Client/Automation` — 배포 구성에는 실행기가 없다). 사본 도메인의 디스크 자리가 이 프로세스의 실행 뿌리 아래라
     *          (`AssetPaths::getScratchFolderPath`) 같은 체크아웃에서 나란히 도는 App 의 사본이 이 프로세스의 콘텐츠 트리에 없다. 복사하면서 글 파일 안의 원본 id 를 사본 id 로 바꾼다(씬이 사본의 머티리얼을 가리키게).
     *          여기는 시나리오 읽기(`AutomationScenario`)가 쓰는 규칙만 둔다.
     */
    struct SW_DEV_ENGINE_API AutomationScratch
    {
        /**
         * @brief 글 @p text 안의 @p fromID 를 @p toID 로 바꿉니다. id 경계에서만 바꿉니다 — 앞은 id 글자가 아니고, 뒤는 글 끝 · `/` · id 글자가 아닌 곳이다.
         * @details 뒤 경계가 없으면 `scratch/a` 가 `scratch/ab/…` · `scratch/a_b/…` 의 앞머리도 바꿔 다른 폴더를 가리키게 된다.
         */
        static string rebaseText( string_view text, string_view fromID, string_view toID );
    };

    struct TypeInfo;

    /** @struct AutomationStep @brief 한 프레임에 할 일 하나입니다(엘리먼트 이름 + 속성). */
    struct SW_DEV_ENGINE_API AutomationStep
    {
        string _type{}; ///< 요소 이름입니다(`Tap`, `Expect` 등).
        uint32 _frameIndex{ 0 };
        uint32 _orderInFile{ 0 }; ///< 파일에서 몇 번째 단계인지입니다(0 부터이며, 오류와 실패 보고에 적습니다).

        /** @brief 속성 글을 적습니다(같은 이름이 있으면 바꿉니다). 속성 글을 꺼내는 함수는 없다 — 읽기는 `PROPERTY` 구조체(`readProperties` · `readPart`)뿐이다. */
        void setAttribute( string_view name, string_view value );
        /** @brief 모든 속성 글 안의 @p token 을 @p text 로 바꿉니다(`{out}` 펼치기). */
        void expandToken( string_view token, string_view text );
        /** @brief 어느 속성 글이든 @p text 를 담고 있으면 true 입니다(산출물 폴더의 직접 표기 찾기). */
        [[nodiscard]] bool hasValueContaining( string_view text ) const;
        /** @brief 보고에 적는 위치(`frame 40 <Expect> #7`)입니다. */
        string describe() const;
        /**
         * @brief 이 단계의 검사 · 준비 실패를 보고 글(`frame 40 <Expect> #7: <문장>: <대상>`)로 만듭니다.
         * @details 단계 함수의 오류는 위치를 담지 않는다(`sw::Error` 는 고정 문장 + 대상) — 어느 단계인지는 이 글을 짓는 쪽이 붙인다.
         */
        [[nodiscard]] string describeError( const Error& error ) const;
        /**
         * @brief 속성을 새 스키마 구조체 `TParams{}` 에 읽어 돌려줍니다(`XMLFields::readProperties` 와 같은 규칙 — 모르는 이름 · 필수 · 범위가 `PROPERTY` 에서 나온다). 틀리면 그 글이 대상인 오류입니다.
         * @details 출력 인자를 받지 않으므로 값을 먼저 넣고 부르는 모양이 없다(`XMLFields::readProperties<TDef>` 와 같은 계약).
         *          적었는지가 뜻인 속성은 `optional<T>` 칸이다.
         */
        template <typename TParams>
        [[nodiscard]] expected<TParams> readProperties() const
        {
            return readInto<TParams>( AttributeScope::Every );
        }
        /**
         * @brief `TPart` 의 칸에 해당하는 속성만 읽습니다(나머지 속성은 보지 않는다). `TPart` 의 필수 칸이 없거나 값이 틀리면 오류입니다.
         * @details 단계 종류를 가리지 않는 읽기(감시 값 · 슬롯 · 파일 이름 — 실행기 · 시작 검사 · 시나리오 읽기)가 쓴다. 모르는 속성의 거절은 등록의 스키마(`AutomationStepSchema`)가 한다.
         */
        template <typename TPart>
        [[nodiscard]] expected<TPart> readPart() const
        {
            return readInto<TPart>( AttributeScope::DeclaredOnly );
        }
        /** @brief 검사를 지난 단계의 스키마 구조체입니다(실행 함수가 읽는다). 시작 때 검사한 값이라 실패하면 계약 위반이므로 멈춥니다(빈 값으로 이어 가지 않는다). 프레임마다 도는 대기 함수는 `AutomationHeldProperties::read` 를 쓴다. */
        template <typename TParams>
        [[nodiscard]] TParams readValidatedProperties() const
        {
            expected<TParams> read = readProperties<TParams>();
            if ( read.has_value() == false )
                FatalFormat::reportFatalError( "검사를 지난 단계 속성을 다시 읽지 못했다: %#", describeError( read.error() ) );
            return std::move( *read );
        }

    private:
        /** @brief 읽을 속성의 범위입니다. */
        ENUM()
        enum class AttributeScope : uint8
        {
            Every,        ///< 모든 속성 — 스키마에 없는 이름은 오류
            DeclaredOnly, ///< 스키마의 칸에 해당하는 속성만
        };

        template <typename TParams>
        [[nodiscard]] expected<TParams> readInto( AttributeScope scope ) const
        {
            TParams        params{};
            const TParams  defaults{};
            expected<void> read = readPropertiesOf( &params, &defaults, *TParams::StaticType(), scope );
            if ( read.has_value() == false )
                return unexpected( std::move( read ).error() );
            return params;
        }
        [[nodiscard]] expected<void> readPropertiesOf( void* pParams, const void* pDefaults, const TypeInfo& typeInfo, AttributeScope scope ) const;

    private:
        vector<NamedText> _listAttribute{};
    };

    /** @brief `read` 가 붙잡은 단계의 상태로 맡기는 스키마 구조체입니다. */
    template <typename TParams>
    struct AutomationHeldProperties final : IAutomationStepState
    {
        /**
         * @brief 프레임마다 도는 대기 함수(`AutomationStepReadinessFunction`)가 읽는 검사 지난 속성입니다. 붙잡는 동안 한 번만 풀고 단계 상태로 지닌다(`readValidatedProperties` 는 부를 때마다 푼다).
         * @details 단계의 상태 칸을 쓰므로 같은 단계가 다른 상태(`setHeldStepState`)를 맡기는 대기 함수는 쓰지 않고 그 상태에 속성을 담는다. 참조는 그 대기 함수가 돌아올 때까지 산다(실행기가 걷은 상태를 함수가 돌아온 뒤에 지운다, `AutomationRunner::onFrameEnd`) — 함수 밖으로 넘기지 않는다.
         */
        [[nodiscard]] static const TParams& read( IAutomationStepContext& context, const AutomationStep& step )
        {
            IAutomationStepState* pState = context.findHeldStepState( step );
            if ( pState == nullptr )
            {
                unique_ptr<AutomationHeldProperties> pHeld = make_unique<AutomationHeldProperties>();
                pHeld->_params                             = step.readValidatedProperties<TParams>();
                pState                                     = &context.setHeldStepState( step, std::move( pHeld ) );
            }
            return static_cast<AutomationHeldProperties*>( pState )->_params;
        }

        TParams _params{};
    };

    class XMLNode;

    /**
     * @struct AutomationLoadRequest
     * @brief 부하 시나리오를 이번에 어떻게 돌릴지입니다(명령줄 `-scenario-scale` · `-scenario-load-frames` · `-scenario-load-check`). 선언(`<Load>`)은 시나리오가, 이 값은 띄우는 쪽이 정한다.
     */
    struct AutomationLoadRequest
    {
        uint32 _scale{ 0 };          ///< 잴 규모. 0 이면 `<Load scales>` 전부를 차례로 잰다(재지 않는 실행은 첫 값만)
        uint32 _frames{ 0 };         ///< `<Load frames>` 를 대신할 프레임 수(긴 실행). 0 이면 선언 그대로
        bool   _bCheckOnly{ false }; ///< 재지 않고 단계 · 판정만 본다 — 측정 세션을 열지 않아 여러 부하 시나리오가 한 체인에 든다
    };

    /**
     * @struct AutomationLoad
     * @brief 부하 시나리오의 부하 선언(루트 아래 `<Load>` 한 줄)입니다. 체인의 단계 하나가 규모 하나를 재고, 규모별 보고는 예산 대조(`Scripts/verify/load_budget.py`)가 견준다.
     * @details 창 길이는 프레임 수다 — 시간으로 적으면 빠른 기계가 더 많은 프레임 · 할당을 재어 기계마다 다른 것을 잰다. 창은 `<BeginLoadWindow/>` 가 연다(필수).
     *          `scope` · `steadyMemory` 는 예산 대조가 시나리오 파일에서 읽는다. 형식을 한 곳에서 검사하려고 엔진도 읽는다.
     *          받는 속성 · 필수 · 범위는 `PROPERTY` 가 정한다(단계 인자 `AutomationStepParams` 와 같은 읽기). 한 줄에 적는다(CMake 가 그 줄에서 `frames` · `scales` 를 읽는다).
     */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationLoad
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 10, Max = 1000000000, Tooltip = "Measured frames after the warm-up; at least one frame per memory round" )
        uint32 _frames{ 0 };
        PROPERTY( Required, Tooltip = "Scales to measure, comma separated and ascending; {scale} in any value becomes the scale of this run" )
        string _scales{};
        PROPERTY( Required, Tooltip = "Profile scopes this scenario watches against the budget, comma separated" )
        string _scope{};
        PROPERTY( Name = "steadyMemory", Tooltip = "Memory must settle inside the window (default true); false only when the window builds content up" )
        bool _bSteadyMemory{ true };

        /**
         * @brief 이번 실행이 잴 규모입니다. @p requestedScale 이 0 이면 `scales` 의 첫 값(손 실행 · 구조 확인 체인), 아니면 목록에 있는 그 값입니다.
         * @details 목록이 비었거나 오름차순 양의 정수가 아니거나, @p requestedScale 이 목록에 없으면 오류입니다 — 예산 표에 없는 규모를 재지 않는다.
         */
        [[nodiscard]] expected<uint32> selectScale( uint32 requestedScale ) const;
        /** @brief 첫 규모를 잰 뒤 같은 프로세스에서 이어 잴 규모(작은 값부터)입니다. @p request 가 규모를 골랐거나 재지 않는 실행이면 비어 있습니다. */
        [[nodiscard]] vector<uint32> collectRemainingScales( const AutomationLoadRequest& request ) const;
    };

    /**
     * @struct AutomationScenarioRoot
     * @brief `<Scenario>` 루트 속성의 스키마입니다 — 받는 속성 · 범위는 `PROPERTY` 가 정한다(`AutomationLoad` · 단계 인자와 같은 읽기).
     * @details 적었는지가 뜻을 가르거나 기본값이 `AutomationScenario` 에 있는 칸은 optional 이다(기본값을 이 구조체에 또 적지 않는다). 칸 사이 · 상수와의 비교는 읽는 쪽이 본다.
     */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationScenarioRoot
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Scenario name; names the report and the output folder (required)" )
        string _name{};
        PROPERTY( Min = 0, Units = s, Tooltip = "Fixed simulation step in seconds, more than zero; declaring it enables <AdvanceSimulation>" )
        optional<float32> _fixedDelta{};
        PROPERTY( Min = 0, Max = 2147483647, Tooltip = "Frame limit of the written frames" )
        optional<uint32> _timeoutFrames{};
        PROPERTY( Min = 0, Max = 2147483647, Tooltip = "Frames to wait for the start condition" )
        optional<uint32> _startTimeoutFrames{};
        PROPERTY( Units = s, Tooltip = "Wall clock limit from start to end, more than zero and below the clock-hold timeout" )
        optional<Duration> _wallTimeout{};
        PROPERTY( Name = "startAfter" )
        optional<AutomationStartCondition> _startCondition{};
        PROPERTY( Name = "input", Tooltip = "exclusive (default) or mixed" )
        string _inputMode{};
        PROPERTY( Name = "requireForeground", Tooltip = "Needs the window in the foreground; needs input=\"mixed\"" )
        optional<bool> _bRequiresForeground{};
        PROPERTY( Name = "editor", Tooltip = "Runs with the editor enabled" )
        optional<bool> _bRequiresEditor{};
        PROPERTY( Name = "present", Tooltip = "Presents the drawn frames on screen even when unattended" )
        optional<bool> _bPresents{};
        PROPERTY( Name = "presentCapture", Tooltip = "Keeps the Present capture on during the scenario (default true)" )
        optional<bool> _bKeepsPresentCapture{};
        PROPERTY( Name = "compilesShaders", Tooltip = "The scenario edits shaders or materials and compiles them; without it a shader that is not baked is an error" )
        optional<bool> _bAllowsShaderCompile{};
        PROPERTY( Name = "needsModule", Tooltip = "Modules that must all be enabled, comma separated" )
        optional<string> _requiredModules{}; ///< 적었는지가 뜻이다(적고 비우면 오류)
        PROPERTY( Tooltip = "Sequential ctest chain (Scenario.<pack>.<chain>) that runs this scenario one backend at a time instead of the game chain" )
        string _chain{}; ///< 구성(Test/Integration/Scenario/CMakeLists.txt)만 읽고 실행기는 읽지 않는다
    };

    /**
     * @struct AutomationTestParams
     * @brief 시나리오 파일이 실행기 · 테스트에게 하는 선언 묶음입니다. 단계 형식(시작 조건 · 시간 · 단계)과 달리 시나리오를 돌리는 쪽만 읽습니다.
     * @details Scratch · Launch · Load · editor · requireForeground · needsModule 이 여기 든다. 이 묶음이 테스트 Automation 폴더로 가는 경계다 — 형식(`AutomationScenario`)은
     *          이 구조를 통째로 들고만 있으므로 폴더를 가를 때 이 구조만 옮기면 된다(`AutomationSplit` 3절).
     */
    struct SW_DEV_ENGINE_API AutomationTestParams
    {
        vector<AutomationScratchFolder> _listScratchFolder{};  ///< 루트 아래 `<Scratch from as>`(여럿 가능). 실행기가 시작할 때 사본을 새로 만든다(`AutomationScratchWorkspace::prepare` — 개발 도구)
        vector<NamedText>               _listAllowedLog{};     ///< 루트 아래 `<AllowLog id reason>`(여럿 가능) — 이 시나리오에서 나와도 되는 로그 id(`_name`)와 사유(`_value`). 사유는 필수다
        vector<NamedText>               _listLaunchVariable{}; ///< 루트 아래 `<Launch variable value>`(여럿 가능). 첫 씬 · 렌더 파이프라인처럼 시작한 뒤에는 바꿀 수 없는 기동 때 값
        vector<string>                  _listRequiredModule{}; ///< 루트 `needsModule="A,B"` — 이 모듈이 모두 켜진 빌드에서만 돈다. 하나라도 없으면 건너뜀이다(언리얼에서 끈 플러그인의 테스트가 없는 것과 같다)
        optional<AutomationLoad>        _load{};               ///< 부하 선언(`<Load>`), 없으면 부하 시나리오가 아니다. 부하 시나리오는 `<Pass/>` 를 두지 않고 측정 창과 단계가 둘 다 끝나면 끝나며 `timeoutFrames` 를 보지 않는다
        uint32                          _loadScale{ 0 };       ///< 이번 실행의 규모(`AutomationLoad::selectScale`), 부하 시나리오가 아니면 0
        /** @brief 에디터를 켠 실행(`-EnableEditor`)에서 도는 시나리오입니다(루트 `editor="true"`). 띄우는 쪽이 인자를 고른다. `dev/editor/automation/engine/editor/` 의 시나리오는 폴더가 이미 에디터 실행이라 적지 않는다. */
        bool _bRequiresEditor{ false };
        /**
         * @brief 무인 실행(`-unattended`)에서도 그린 프레임을 화면에 내보내는 시나리오입니다(루트 `present="true"`). 표시 경로 자체(스왑체인 획득 · 표시 · 크기 · 최소화)를 보는 시나리오가 쓴다.
         * @details 무인 실행은 기본으로 내보내지 않는다(`RenderThread::setPresentInterval( 0 )` — 언리얼 -RenderOffScreen 자리). 그 길만 도는 체인은 표시 경로를 한 번도 지나지 않는다.
         */
        bool _bPresents{ false };
        /**
         * @brief 시나리오 동안 Present 캡처를 켜 두는지입니다(루트 `presentCapture`, 기본 true — `RenderThread::setScenarioCaptureEnabled`).
         * @details false 면 사진을 찍는 프레임만 캡처를 켠다(사진 모드 · 실행 중 요청과 같은 길). 그 길이 스스로 캡처를 켜는지 보는 시나리오가 쓴다.
         */
        bool _bKeepsPresentCapture{ true };
        /**
         * @brief 셰이더 · 머티리얼을 고치고 컴파일하는 것을 보는 시나리오입니다(루트 `compilesShaders="true"` — `ShaderCacheSubsystem::setEditCompileAllowed`).
         * @details 적지 않은 시나리오는 구워 둔 셰이더만 쓴다. 선언이 없는데 다시 읽기 · 재컴파일이 새 변형을 부르면 오류다.
         */
        bool _bAllowsShaderCompile{ false };
        /**
         * @brief 창이 전경이어야 도는 시나리오입니다(루트 `requireForeground="true"` — 실제 커서 클립 · 화면 복사를 본다. 데스크톱 전역 상태라 `input="mixed"` 시나리오에서만 쓸 수 있다).
         * @details 실행기가 시작 조건을 기다리는 프레임부터 창을 전경으로 가져온다. 시작하는 프레임까지 전경을 얻지 못하면 건너뜀(13)으로 끝낸다.
         *          단계가 아니라 루트 속성인 이유: 시작 뒤의 단계는 게임의 첫 틱보다 늦다.
         */
        bool _bRequiresForeground{ false };

        /** @brief `_listLaunchVariable` 을 명령줄 인자(`-gv_a=1 -gv_b=x`)로 씁니다. 선언이 없으면 빈 글입니다. 띄우는 쪽(ctest, 손 실행)이 명령줄에 붙이고, 실행기는 시작할 때 값이 같은지 보고 다르면 읽기 오류로 멈춘다. */
        string makeLaunchArguments() const;
    };

    /**
     * @class AutomationScenario
     * @brief 시나리오 파일 하나를 읽은 값입니다. 단계는 프레임 순이며 같은 프레임은 파일 순입니다.
     * @details 읽기는 형식만 본다(루트, 적은 순서의 단계와 `<AdvanceSimulation>`, 속성 텍스트). 단계 종류와 속성이 맞는지는 실행기가 시작할 때 본다(`AutomationRunner`).
     *          게임과 에디터 모듈이 등록하는 단계 종류는 그때 채워져 있다.
     */
    class SW_DEV_ENGINE_API AutomationScenario
    {
    public:
        /** @brief 시나리오 파일의 접미입니다(녹화 출력 경로 · 녹화 메뉴가 짓는 이름). */
        static constexpr const utf8* kExtension = ".scenario.xml";

        AutomationScenario();

        /**
         * @brief 에셋 경로 또는 절대 경로에서 읽습니다. 못 읽거나 형식이 틀리면 그 이유(문장 머리 `[read]` · `[xml]` 이 막힌 단계)입니다.
         * @param loadRequest 부하 시나리오의 규모 · 프레임 수. 부하 시나리오가 아닌데 규모나 프레임 수를 주면 오류입니다.
         */
        [[nodiscard]] expected<void> loadFromPath( const AssetID& assetID, const AutomationLoadRequest& loadRequest = {} );
        /** @brief XML 글에서 읽습니다. 형식이 틀리면 그 이유이고 시나리오는 부르기 전 그대로입니다. @p loadRequest 는 `loadFromPath` 와 같습니다. */
        [[nodiscard]] expected<void> parse( string_view xmlText, string_view sourceName, const AutomationLoadRequest& loadRequest = {} );

        const string& getName() const { return _name; }
        const string& getSourcePath() const { return _sourcePath; }
        float32       getFixedDelta() const { return _fixedDelta; }
        uint32        getTimeoutFrames() const { return _timeoutFrames; }
        uint32        getStartTimeoutFrames() const { return _startTimeoutFrames; }
        /**
         * @brief 시나리오 시작(읽기)부터 끝까지 지나도 되는 벽시계 시간입니다(`wallTimeout`, 없으면 `AutomationTimeLimits::kDefaultWallTimeout`). 넘으면 실행기가 시간 초과(12)로 끝내고 보고를 씁니다.
         * @details 프레임 시한(`timeoutFrames`)은 시계를 붙잡은 프레임(`WaitUntil` · 시계 잡기 조건)을 세지 않아 붙잡힌 채로는 영영 끝나지 않는다. 이 값은 그 틈을 막는 실시간 총량이다.
         */
        Duration                      getWallTimeout() const { return _wallTimeout; }
        AutomationStartCondition      getStartCondition() const { return _startCondition; }
        VirtualInputMode              getInputMode() const { return _inputMode; }
        const vector<AutomationStep>& getSteps() const { return _listStep; }
        /** @brief 시나리오 프레임 @p frameIndex 가 `<AdvanceSimulation>` 이 흘리는 프레임이면 true 입니다(실행기가 그 프레임을 시뮬레이션 진행으로 돌린다 — `AutomationRunner::advanceSimulation`). */
        bool isAdvanceSimulationFrame( uint32 frameIndex ) const;
        /** @brief 시나리오 프레임 @p frameIndex 에서 시작하는 `<AdvanceSimulation>` 진행 구간의 프레임 수입니다. 그 프레임에서 시작하는 구간이 없으면 0 입니다. */
        uint32 findAdvanceSimulationFramesStartingAt( uint32 frameIndex ) const;
        /** @brief 시나리오 프레임 @p frameIndex 에서 시작하는 모두 그리는 진행(`<AdvanceSimulation render="true">`)의 프레임 수입니다. 없으면 0 입니다. 재지 않는 부하 실행이 걸음을 묶을 때만 읽는다(`AutomationRunner::advanceSimulation`). */
        uint32 findRenderedAdvanceFramesStartingAt( uint32 frameIndex ) const;
        /**
         * @brief 시나리오 프레임 @p frameIndex 의 처음(입력 재생 · 게임 틱 전)에 할 일이 있으면 true 입니다 — 그 프레임에서 시작하는 `<AdvanceSimulation>` 구간,
         *        @p firstStepIndex 부터 그 프레임에 적힌 입력 단계 · 입력 전 단계(`_bBeforeInput`).
         * @details 실행기가 앞 `<Screenshot>` 이 아직 패킷에 실리지 않았을 때 그 프레임을 붙잡을지 정한다 — 그리지 않는 진행이 사진을 밀거나 입력이 사진에 들지 않게.
         */
        bool hasFrameStartJobAt( size_t firstStepIndex, uint32 frameIndex ) const;
        /**
         * @brief 단계 순번 @p firstStepIndex 부터의 단계 가운데 그린 결과를 읽는 것(`AutomationWatchRegistration::needsDrawnFrame` 인 감시 값 · 단계, 사진 · 렌더 정착 포함)이 있으면 true 입니다.
         * @details `render="true"` 읽기 검사가 본다. 진행 구간의 그리는 끝 프레임은 `needsDrawnAdvanceTail` 이 정한다.
         */
        [[nodiscard]] bool hasDrawnResultReaderFrom( size_t firstStepIndex ) const;
        /**
         * @brief 시나리오 프레임 @p spanFirstFrame 에서 시작하는 진행 구간이 끝 @p tailFrameCount 프레임을 그려야 하면 true 입니다 — 그 구간 뒤, 끝을 스스로 그리는 다음 구간 앞에 그린 결과를 읽는 단계가 있다.
         * @details 읽는 단계 바로 앞 구간만 끝을 그린다(`AutomationRunner::advanceSimulation`). 그 앞 구간이 끝에 쌓은 렌더 기록(TAA · 노출)은 다음 구간의 그리지 않는 프레임 뒤 첫 그린 프레임이 버려 아무도 읽지 않는다 —
         *          뒤에 읽는 단계가 하나라도 있으면 구간마다 끝을 그리던 때는 자리를 옮기며 시간을 흘리는 시나리오(발자국 서른두 자리)가 구간 수만큼 그렸다.
         *          @p tailFrameCount 보다 짧은 구간은 통째로 그려도 그 수를 못 채워 "끝을 스스로 그리는 구간" 에 들지 않는다. 그래서 읽는 단계 앞에는 그린 프레임이 늘 @p tailFrameCount 개 이상 이어진다.
         *          렌더 정착 뒤의 읽기도 센다 — 깊이 충돌 GPU 입자는 따라잡는 프레임에 앞 깊이가 없고, 정착 대기는 게임 시간을 멈춰 끝 프레임의 충돌을 대신하지 못한다.
         */
        [[nodiscard]] bool needsDrawnAdvanceTail( uint32 spanFirstFrame, uint32 tailFrameCount ) const;
        /**
         * @brief 단계 순번 @p firstStepIndex 부터의 단계가 그 앞 프레임의 렌더 기록(TAA · 노출 · 렌더 감시 값)을 읽으면 true 입니다. 그 앞 프레임은 그려야 한다.
         * @details 그리지 않는 대기(`AutomationRunner::canWaitWithoutDrawing`)가 본다.
         *          렌더를 읽는 것은 `AutomationWatchRegistration::needsDrawnFrame` 인 감시 값 · 단계다. 사이에 렌더 정착(`WaitRenderStable` · `Screenshot stability="Render"`)이 있으면 그 정착이 기록을 새로 쌓으므로
         *          뒤의 읽기는 앞 프레임과 상관없다. 측정 구간 · 값 이력(`_bReadsFrameHistory`)은 정착 뒤에 있어도 앞 프레임을 담는다.
         *          정착 감시 값(`_bRenderStableOrder`, `Assets.Pending`)을 기다리는 `<WaitUntil>` 은 제 프레임을 그려 가며 따라잡기까지 세므로 앞 프레임을 읽지 않는다. 스스로 자리 잡는 단계(`_bWaitsUntilStable`, 에디터 클릭)도 같다.
         */
        [[nodiscard]] bool needsDrawnFramesFrom( size_t firstStepIndex ) const;
        /**
         * @brief 단계 순번 @p stepIndex 바로 다음 단계가 다음 프레임에서 렌더 정착을 기다리면(`AutomationStepRegistration::needsRenderStable` — 기본 `<Screenshot>` · `<WaitRenderStable/>`) true 입니다.
         * @details 렌더 정착 대기(`<WaitRenderStable/>`)가 묻는다. 뒤 단계가 뷰 기록을 새로 시작해 덮개 · 에셋 일 · 정착 조건을 처음부터 다시 보므로 앞 대기가 그린 프레임은 버려진다.
         *          사이에 다른 단계(판정 · 입력)나 진행 구간이 있으면 false 다 — 그 단계는 앞 대기가 세운 화면을 읽는다.
         */
        [[nodiscard]] bool isFollowedByRenderStableStep( size_t stepIndex ) const;
        /** @brief @p step 과 같은 프레임에 있는 다른 단계 하나를 반환합니다. 없으면 nullptr 입니다(`WaitUntil` 은 그 프레임에 혼자 있어야 한다 — 실행기 준비와 실행기 없는 검사가 함께 쓴다). */
        const AutomationStep* findOtherStepAtSameFrame( const AutomationStep& step ) const;
        /** @brief 실행기와 테스트만 읽는 선언 묶음입니다(`AutomationTestParams`). 시나리오의 단계 형식과 섞이지 않게 따로 둔다. */
        const AutomationTestParams& getTestParams() const { return _testParams; }
        /** @brief 단계 속성 글 안의 `{out}`(`kAutomationOutputToken`)을 이 실행의 산출물 폴더 @p outputFolder 로 바꿉니다. 실행기가 시작할 때 한 번 부른다. */
        void setOutputFolder( string_view outputFolder );

        /** @brief `kAutomationOutputFolder` 의 절대 경로입니다(`ProcessRoots` 의 실행 산출물 루트 기준 - 작업 폴더를 보지 않는다). 디스크에 쓰는 경로는 이것에서 만든다 — 상대 경로는 에셋 id 입구에서 id 로 읽힌다. */
        static AbsolutePath makeOutputFolderPath();

        /**
         * @brief 시나리오 경로의 이름 줄기(`dev/game/automation/outdoor/fog.scenario.xml` → `fog`)입니다 — 보고 · 로그 · 에디터 상태 폴더 이름의 앞머리(`<줄기>_<백엔드>`)입니다.
         * @details 마지막 `/` 뒤 파일 이름의 첫 `.` 앞입니다. 스크립트가 같은 규칙을 쓴다.
         */
        static string getScenarioStem( string_view path );

    private:
        /** @brief `parse` 의 본문입니다. 기본값 시나리오(`StagedRead` 의 새 값)에서 돈다. */
        [[nodiscard]] expected<void> parseDocument( string_view xmlText, string_view sourceName, const AutomationLoadRequest& loadRequest );
        /** @brief @p root 아래 `<Load>` 요소를 읽고 규모를 정합니다(@p loadRequest 는 `loadFromPath` 와 같다). 요소가 둘이거나 모르는 속성 · 틀린 값이면 그 이유입니다. */
        [[nodiscard]] expected<void> parseLoad( const XMLNode& root, const AutomationLoadRequest& loadRequest );
        /** @brief `<Scenario>` 의 속성을 `AutomationScenarioRoot` 로 읽어 옮깁니다. 모르는 속성 · 틀린 값이면 그 이유입니다(오타가 기본값으로 조용히 바뀌지 않게 한다). */
        [[nodiscard]] expected<void> parseRoot( const XMLNode& root );
        /** @brief `<Scenario>` 의 자식(`<Scratch>` `<Launch>` `<AdvanceSimulation>` 와 단계)을 차례로 읽습니다. 틀리면 그 이유입니다. */
        [[nodiscard]] expected<void> parseChildren( const XMLNode& root );
        /** @brief 단계 요소 하나를 읽습니다(프레임 · 순번은 부르는 쪽이 정한다). */
        [[nodiscard]] expected<AutomationStep> parseStepNode( const XMLNode& stepNode ) const;

    private:
        /** @brief `<AdvanceSimulation>` 하나가 흘리는 프레임 구간입니다([첫 프레임, 첫 프레임 + 수)). */
        struct AdvanceSpan
        {
            uint32 _firstFrame{ 0 };
            uint32 _frameCount{ 0 };
        };

    private:
        vector<AutomationStep>   _listStep;
        vector<AdvanceSpan>      _listAdvanceSpan;         ///< 그리지 않는 `<AdvanceSimulation>` 구간(적은 순서 — 프레임 순이다)
        vector<AdvanceSpan>      _listRenderedAdvanceSpan; ///< 모두 그리는 `<AdvanceSimulation render="true">` 구간. 보통 실행에서는 보통 프레임이다
        AutomationTestParams     _testParams;
        string                   _name;
        string                   _sourcePath;
        float32                  _fixedDelta;
        Duration                 _wallTimeout;
        uint32                   _timeoutFrames;
        uint32                   _startTimeoutFrames;
        AutomationStartCondition _startCondition;
        VirtualInputMode         _inputMode;
        uint8                    _bFixedDeltaDeclared : 1; ///< 루트에 `fixedDelta` 를 적었다(`<AdvanceSimulation>` 은 이것이 있어야 받는다)
        [[maybe_unused]] uint8   _reservedScenario    : 7;
    };
} // namespace sw
