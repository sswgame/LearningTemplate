/**
 * @file AutomationStepRegistry.h
 * @brief 시나리오 단계 종류의 레지스트리를 정의합니다. 엔진 단계(입력 · 단언 · 끝)와 GameFramework(액션 계층 의도), 에디터(ImGui), 플랫폼(창 메시지)의 단계가 모두 여기 등록합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/SourcePathUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Time/Duration.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Engine/Diagnostics/Automation/AutomationReadiness.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class GameObjectManager;
    class IAutomationStepContext;
    class InputSubsystem;

    /** @brief 단계 하나를 실행합니다. 단언 실패는 `context.recordFailure`, 실행할 수 없으면 false(읽기 오류로 끝난다). 게임 스레드입니다. */
    using AutomationStepFunction = bool ( * )( IAutomationStepContext& context, const AutomationStep& step );
    /** @brief 시작 전에 단계의 속성을 검사합니다. 틀렸으면 그 이유(위치는 부르는 쪽이 `AutomationStep::describeError` 로 붙인다)입니다. */
    using AutomationStepValidateFunction = expected<void> ( * )( const AutomationStep& step );
    /**
     * @brief 검사를 통과한 단계를 시작할 때 실행기에 준비합니다(입력 단계는 가상 입력 원천으로 옮기고, 같은 프레임의 다른 단계와의 관계를 봅니다). 틀렸으면 그 이유입니다.
     * @details 검사(`AutomationStepSchema::validate`)와 같은 때(시작 조건이 참인 프레임) 단계마다 한 번 돈다.
     */
    using AutomationStepPrepareFunction = expected<void> ( * )( IAutomationStepContext& context, const AutomationStep& step );

    /** @brief 씬 틱 뒤 단계 차례에서 그 단계를 어떻게 할지입니다. */
    ENUM()
    enum class AutomationStepReadiness : uint8
    {
        Run,  ///< 지금 돌립니다.
        Wait, ///< 이 프레임은 붙잡습니다. 그 단계와 뒤 단계는 다음 프레임에 다시 봅니다.
        Skip, ///< 돌리지 않고 넘깁니다(실패는 묻는 함수가 적습니다).
    };
    /** @brief 씬 틱 뒤 단계 차례에 지금 돌릴지 묻습니다(조건 기다리기 · 스크린샷 기다리기). */
    using AutomationStepReadinessFunction = AutomationStepReadiness ( * )( IAutomationStepContext& context, const AutomationStep& step, InputSubsystem& input );
    /** @brief 이 단계가 렌더 정착(TAA 기록 · 노출 적응)을 기다리면 true 입니다. 속성을 읽지 못하면 false 다(시작 검사가 따로 거절한다). */
    using AutomationStepRenderStableFunction = bool ( * )( const AutomationStep& step );
    /** @brief 이 단계가 나올 것이라 선언한 로그 id 입니다(로그 게이트가 그 줄을 오류로 세지 않는다). 선언하지 않으면 비어 있습니다. */
    using AutomationStepLogFunction = optional<string> ( * )( const AutomationStep& step );

    /** @brief 단계에 적은 대기 시한입니다. 시나리오의 벽시계 상한이 더한다(`AutomationRunner::computeWallLimit`). 적지 않았으면 둘 다 0 입니다. */
    struct AutomationDeclaredWait
    {
        Duration _time{};
        uint32   _frames{ 0 }; ///< 시나리오 프레임 수(고정 델타를 곱한다)

        /** @brief `optional<uint32> _timeoutFrames` 칸을 가진 인자 형식의 `AutomationStepWaitFunction` 입니다. */
        template <typename TParams>
        [[nodiscard]] static AutomationDeclaredWait readFrameWait( const AutomationStep& step )
        {
            const expected<TParams> read = step.readProperties<TParams>();
            return AutomationDeclaredWait{ Duration{}, read.has_value() ? read->_timeoutFrames.value_or( 0u ) : 0u };
        }
    };

    /** @brief 이 단계에 적은 대기 시한을 냅니다. */
    using AutomationStepWaitFunction = AutomationDeclaredWait ( * )( const AutomationStep& step );

    /** @brief 단계 속성 하나가 가리키는 다른 등록 표입니다. 시작 검사가 그 이름이 이 프로세스에 있는지 본다(`AutomationStepValidation::findUnresolvedDependency`). */
    ENUM()
    enum class AutomationStepReference : uint8
    {
        None,           ///< 가리키는 표가 없다
        GlobalVariable, ///< `name` 속성이 전역 변수 이름이다
        DevCommandLine, ///< `line` 속성의 첫 낱말이 개발 명령 이름이다(배포 구성에는 개발 명령이 없다)
    };

    /**
     * @struct AutomationStepDesc
     * @brief 단계 등록의 선택 항목입니다. 없으면 씬 틱 뒤에 돌고 준비 · 차례 함수와 벽시계 몫이 없습니다. 조합마다 매크로를 두지 않으려는 자리입니다(C++17 이라 지정 초기화 대신 잇는 함수).
     * @details 등록 항목(`AutomationStepRegistration`)이 이것을 기반으로 들어 칸을 한 번만 선언한다. 실행기 · 시작 검사가 단계마다 다르게 다루는 자리는 이름이 아니라
     *          이 속성으로 가린다 — 같은 일을 하는 단계를 더해도 규칙이 따라온다.
     */
    struct AutomationStepDesc
    {
        AutomationStepPrepareFunction   _pPrepare{ nullptr };       ///< nullptr 이면 준비하지 않습니다.
        AutomationStepReadinessFunction _pStepReadiness{ nullptr }; ///< nullptr 이면 차례가 오면 늘 돌립니다.
        /// 렌더 정착을 기다리는지(nullptr 이면 기다리지 않는다). 정착 몫의 벽시계 상한을 더하고(`AutomationRunner::computeWallLimit`), 앞의 대기가 그리지 않고 흘릴 수 있는 경계다
        AutomationStepRenderStableFunction _pNeedsRenderStable{ nullptr };
        /// 나올 것이라 선언한 로그 id(nullptr 이면 선언하지 않는다, `AutomationLogPolicy::prepare`)
        AutomationStepLogFunction _pDeclaredLog{ nullptr };
        /// 단계에 적은 대기 시한(nullptr 이면 시한 칸이 없다)
        AutomationStepWaitFunction _pDeclaredWait{ nullptr };
        /**
         * @brief 이 단계 하나가 시나리오의 벽시계 상한에 더하는 시간입니다. 0 이면 더하지 않는다.
         * @details 단계 하나가 몇 초씩 드는 종류(백엔드 교체)가 쓴다. 상한이 그 수에 맞게 는다(`AutomationRunner::computeWallLimit`).
         */
        Duration _wallBudget{};
        /// 속성 하나가 가리키는 다른 등록 표(시작 검사 · 배포 구성에서 돌 수 없는 단계 찾기)
        AutomationStepReference _reference{ AutomationStepReference::None };
        bool                    _bBeforeInput{ false }; ///< 참이면 그 프레임의 입력 재생 전에 돕니다(액션 계층 주입). 거짓이면 씬 틱 뒤에 돕니다.
        /**
         * @brief 참이면 데스크톱 전역 상태(OS 커서 클립 · 전경 창 · 화면)를 읽거나 쓰는 단계입니다.
         * @details 이런 단계는 겹쳐 도는 다른 프로세스의 창과 서로 방해하므로 혼합 입력(`input="mixed"`) 시나리오에서만 쓸 수 있고, 그 시나리오가 `<타깃>_Desktop` 에서 혼자 돈다
         *          (`AutomationStepValidation::validateDesktopSteps`).
         */
        bool _bUsesDesktop{ false };
        /// `hold` 속성이 누르고 있는 프레임 수다 — 읽기가 뒤 단계를 떼는 프레임 뒤로 넘긴다(`AutomationScenario::parseChildren`)
        bool _bPressDuration{ false };
        /// `frames` 속성 동안 `pawn` 속성의 폰을 몬다 — 읽기가 같은 폰의 다음 단계를 같은 프레임에 두지 않는다(두면 앞 단계가 한 틱도 돌지 않는다)
        bool _bDrivesPawn{ false };
        /// `name` 액션을 `hold` 프레임 누른다(`count` · `interval` 반복) — 읽기가 같은 액션의 다음 누름을 떼는 프레임 뒤로 넘긴다
        bool _bPressesAction{ false };
        /// 시나리오를 통과로 끝낸다 — 측정 창이 끝내는 부하 시나리오(`<Load>`)에는 둘 수 없다
        bool _bEndsWithPass{ false };
        /// 부하 측정 창을 연다 — `<Load>` 시나리오에 꼭 하나 있어야 한다(읽기가 센다)
        bool _bLoadWindowBegin{ false };
        /// 앞 프레임들의 값(측정 구간 · 감시 값 이력)을 읽는다 — `watch` 가 있으면 실행기가 그 값을 프레임마다 모으고, 렌더를 읽으면 앞의 대기가 그리기를 건너뛰지 못한다
        bool _bReadsFrameHistory{ false };
        /// 그린 화면을 읽지만 제 프레임을 그려 가며 스스로 자리 잡기를 기다린다(에디터 클릭 · 정지 대기) — 앞의 대기는 그리지 않아도 된다
        bool _bWaitsUntilStable{ false };
        /// `file` 속성에 사진을 쓴다 — 두 단계가 같은 파일을 쓰면 시작 검사가 거절한다
        bool _bWritesImage{ false };
        /// `first` · `second` 속성의 두 사진을 견준다 — 두 사진이 렌더 정착 뒤 같은 차례로 찍히는지 시작 검사가 본다
        bool _bImageComparison{ false };
        /// 판정이 백엔드에 달렸다(그린 화소 · 백엔드 사이에 견주는 기록). 이 단계가 있는 시나리오는 나눠도 모든 백엔드에서 돈다(`AutomationPerBackend::assignScenarios`)
        bool _bBackendEvaluation{ false };

        /** @brief 검사를 지난 단계를 시작할 때 준비합니다(`AutomationStepRegistration::_pPrepare`). */
        [[nodiscard]] constexpr AutomationStepDesc withPrepare( AutomationStepPrepareFunction pPrepare ) const { return withField( &AutomationStepDesc::_pPrepare, pPrepare ); }
        /** @brief 씬 틱 뒤 차례에 지금 돌릴지 묻습니다(`AutomationStepRegistration::_pStepReadiness`). */
        [[nodiscard]] constexpr AutomationStepDesc withStepReadiness( AutomationStepReadinessFunction pHold ) const { return withField( &AutomationStepDesc::_pStepReadiness, pHold ); }
        /** @brief 그 프레임의 입력 재생 전에 돕니다(`AutomationStepRegistration::_bBeforeInput`). */
        [[nodiscard]] constexpr AutomationStepDesc withBeforeInput() const { return withField( &AutomationStepDesc::_bBeforeInput, true ); }
        /** @brief 데스크톱 전역 상태를 읽거나 씁니다(`AutomationStepRegistration::_bUsesDesktop`). */
        [[nodiscard]] constexpr AutomationStepDesc withDesktop() const { return withField( &AutomationStepDesc::_bUsesDesktop, true ); }
        /** @brief 단계 하나가 시나리오 벽시계 상한에 @p wallBudget 을 더합니다(`AutomationStepRegistration::_wallBudget`). */
        [[nodiscard]] constexpr AutomationStepDesc withWallBudget( Duration wallBudget ) const { return withField( &AutomationStepDesc::_wallBudget, wallBudget ); }
        /** @brief 렌더 정착을 기다리는지 묻는 함수입니다(`AutomationStepRegistration::_pNeedsRenderStable`). */
        [[nodiscard]] constexpr AutomationStepDesc withRenderStableWait( AutomationStepRenderStableFunction pNeedsRenderStable ) const { return withField( &AutomationStepDesc::_pNeedsRenderStable, pNeedsRenderStable ); }
        /** @brief 나올 로그 id 를 선언합니다(`AutomationStepRegistration::_pDeclaredLog`). */
        [[nodiscard]] constexpr AutomationStepDesc withLogDeclaration( AutomationStepLogFunction pDeclaredLog ) const { return withField( &AutomationStepDesc::_pDeclaredLog, pDeclaredLog ); }
        /** @brief 단계에 적은 대기 시한을 냅니다(`AutomationStepRegistration::_pDeclaredWait`). */
        [[nodiscard]] constexpr AutomationStepDesc withDeclaredWait( AutomationStepWaitFunction pDeclaredWait ) const { return withField( &AutomationStepDesc::_pDeclaredWait, pDeclaredWait ); }
        /** @brief 속성 하나가 다른 등록 표의 이름입니다(`AutomationStepRegistration::_reference`). */
        [[nodiscard]] constexpr AutomationStepDesc withReference( AutomationStepReference reference ) const { return withField( &AutomationStepDesc::_reference, reference ); }
        /** @brief `hold` 속성이 누르고 있는 프레임 수입니다(`AutomationStepRegistration::_bPressDuration`). */
        [[nodiscard]] constexpr AutomationStepDesc withPressDuration() const { return withField( &AutomationStepDesc::_bPressDuration, true ); }
        /** @brief `frames` 속성 동안 `pawn` 을 모는 단계입니다(`AutomationStepRegistration::_bDrivesPawn`). */
        [[nodiscard]] constexpr AutomationStepDesc withPawnDrive() const { return withField( &AutomationStepDesc::_bDrivesPawn, true ); }
        /** @brief `name` 액션을 누르는 단계입니다(`AutomationStepRegistration::_bPressesAction`). */
        [[nodiscard]] constexpr AutomationStepDesc withActionPress() const { return withField( &AutomationStepDesc::_bPressesAction, true ); }
        /** @brief 시나리오를 통과로 끝냅니다(`AutomationStepRegistration::_bEndsWithPass`). */
        [[nodiscard]] constexpr AutomationStepDesc withPassEnd() const { return withField( &AutomationStepDesc::_bEndsWithPass, true ); }
        /** @brief 부하 측정 창을 엽니다(`AutomationStepRegistration::_bLoadWindowBegin`). */
        [[nodiscard]] constexpr AutomationStepDesc withLoadWindowBegin() const { return withField( &AutomationStepDesc::_bLoadWindowBegin, true ); }
        /** @brief 앞 프레임들의 값을 읽습니다(`AutomationStepRegistration::_bReadsFrameHistory`). */
        [[nodiscard]] constexpr AutomationStepDesc withFrameHistory() const { return withField( &AutomationStepDesc::_bReadsFrameHistory, true ); }
        /** @brief 차례 함수가 제 프레임을 그려 가며 자리 잡기를 기다립니다(`AutomationStepRegistration::_bWaitsUntilStable`). */
        [[nodiscard]] constexpr AutomationStepDesc withStableWait() const { return withField( &AutomationStepDesc::_bWaitsUntilStable, true ); }
        /** @brief `file` 속성에 사진을 씁니다(`AutomationStepRegistration::_bWritesImage`). */
        [[nodiscard]] constexpr AutomationStepDesc withImageOutput() const { return withField( &AutomationStepDesc::_bWritesImage, true ); }
        /** @brief `first` · `second` 속성의 두 사진을 견줍니다(`AutomationStepRegistration::_bImageComparison`). */
        [[nodiscard]] constexpr AutomationStepDesc withImageComparison() const { return withField( &AutomationStepDesc::_bImageComparison, true ); }
        /** @brief 판정이 백엔드에 달린 단계입니다(`AutomationStepRegistration::_bBackendEvaluation`). */
        [[nodiscard]] constexpr AutomationStepDesc withBackendEvaluation() const { return withField( &AutomationStepDesc::_bBackendEvaluation, true ); }

    private:
        /** @brief 칸 하나만 바꾼 사본입니다. 잇는 함수들의 몸통입니다. */
        template <typename T>
        [[nodiscard]] constexpr AutomationStepDesc withField( T AutomationStepDesc::* pField, T value ) const
        {
            AutomationStepDesc params = *this;
            params.*pField            = value;
            return params;
        }
    };

    /**
     * @struct AutomationStepSchema
     * @brief 단계의 인자 형식(`PROPERTY` 구조체)과 의미 검사입니다. 인자 이름 · 필수 · 범위의 원본은 그 형식 하나이고, 도구 · 테스트는 `_pParamsType` 으로 실행 없이 압니다.
     */
    struct AutomationStepSchema
    {
        const TypeInfo& ( *_pParamsType )(){ nullptr };
        AutomationStepValidateFunction _pRead{ nullptr };  ///< 그 형식으로 읽히는지(모르는 속성 · 필수 · 범위)
        AutomationStepValidateFunction _pCheck{ nullptr }; ///< 형식으로 못 보는 검사. nullptr 이면 없다

        /** @brief 인자 형식 @p TParams 의 스키마입니다. */
        template <typename TParams>
        [[nodiscard]] static constexpr AutomationStepSchema of( AutomationStepValidateFunction pCheck = nullptr )
        {
            return AutomationStepSchema{ &getParamsType<TParams>, &readAs<TParams>, pCheck };
        }
        /** @brief 형식으로 읽고, 읽히면 의미 검사를 합니다. */
        [[nodiscard]] expected<void> validate( const AutomationStep& step ) const
        {
            expected<void> read = _pRead( step );
            if ( read.has_value() == false || _pCheck == nullptr )
                return read;
            return _pCheck( step );
        }

    private:
        template <typename TParams>
        static const TypeInfo& getParamsType()
        {
            return *TParams::StaticType();
        }
        template <typename TParams>
        static expected<void> readAs( const AutomationStep& step )
        {
            return step.readProperties<TParams>().transform( []( const TParams& ) {} );
        }
    };

    /**
     * @struct AutomationStepRegistration
     * @brief 등록 항목 하나입니다. 문자열과 함수는 등록한 이미지의 정적 저장소에 있습니다. 엔진 단계(`Tap`, `Expect` 등)도 같은 모양으로 등록합니다.
     * @details 선택 항목은 기반(`AutomationStepDesc`)의 칸 그대로다 — 칸을 두 번 선언하면 하나를 더할 때 옮기는 줄을 빠뜨린다.
     */
    struct AutomationStepRegistration : AutomationStepDesc
    {
        const utf8*            _pType{};  ///< 요소 이름입니다.
        AutomationStepFunction _pRun{};   ///< nullptr 이면 프레임에 할 일이 없습니다(입력 단계 — 준비에서 가상 입력으로 옮긴다).
        AutomationStepSchema   _schema{}; ///< 인자 형식과 의미 검사
        /**
         * @brief 단계 구현이 렌더 결과(GPU 판독 · 그린 화면 · 창 캡처 · 뷰포트 고르기)를 읽으면 `Render` 입니다. 등록 매크로가 꼭 받는 인자라 기본값이 없다(`AutomationReadSource`).
         * @details 앞의 `<WaitUntil>` · `<AdvanceSimulation>` 은 그리는 프레임을 남긴다(`AutomationScenario::needsDrawnFramesFrom` · `needsDrawnAdvanceTail`). 그리지 않은 뒤 첫 그린 프레임은 뷰 기록을 버리기 때문이다.
         */
        AutomationReadSource _source{};

        /** @brief @p step 이 렌더 정착을 기다리면 true 입니다(`_pNeedsRenderStable`). */
        [[nodiscard]] bool needsRenderStable( const AutomationStep& step ) const { return _pNeedsRenderStable != nullptr && _pNeedsRenderStable( step ); }

        /**
         * @brief 실행 없이 시계만 붙잡는 단계(`WaitUntil` · `EditorWaitStable`)면 true 입니다.
         * @details 이런 단계는 제 프레임을 혼자 갖는다 — 붙잡힌 프레임에 같이 적힌 다른 단계(입력 · 입력 전 단계)가 다시 돌지 않게(`AutomationScenario` 의 프레임 배정),
         *          그리고 같은 프레임의 단계 순서 검사(`validateStepPhaseOrder`)에서 빠진다. 이름이 아니라 등록 모양으로 가린다 — 기다리는 단계를 더해도 규칙이 따라온다.
         */
        [[nodiscard]] bool isWaitOnly() const { return _pRun == nullptr && _pStepReadiness != nullptr; }
        /** @brief 그 프레임의 처음(입력 재생 · 게임 틱 전)에 도는 단계(입력 · `_bBeforeInput`)면 true 입니다. 기다리기만 하는 단계는 아니다. */
        [[nodiscard]] bool isFrameStartStep() const { return isWaitOnly() == false && ( _pRun == nullptr || _bBeforeInput ); }

        static constexpr const utf8* kEntryType = "Automation step";

        const utf8* getEntryName() const { return _pType; }
        /** @brief 실행 · 준비 함수 가운데 하나는 있습니다. */
        bool isEntryValid() const { return _pRun != nullptr || _pPrepare != nullptr; }
        /** @brief 등록 목록입니다(등록 순서). EngineDev 이미지의 함수 정적이라 모듈이 바뀌어도 남는다. 게임 스레드와 정적 초기화에서만 만진다. */
        SW_DEV_ENGINE_API static RegistrationList<const AutomationStepRegistration>& getEntries();
    };

    /**
     * @brief 조건의 문턱(`Config/Dev/DevConfig.json:_scenarioRun` 의 `_mapConditionThreshold.<조건 이름>`)을 조건을 등록한 기능이 받아 제 자리에 둡니다. 범위 밖이면 까닭입니다.
     * @details 공용 구조체에 칸을 더하지 않는다 — 기능마다 칸을 더하던 닫힌 집합체(배포 엔진 설정의 사진 정착 문턱 칸)가 세 갈래의 충돌 자리였다.
     */
    using AutomationConditionConfigureFunction = expected<void> ( * )( float64 threshold );

    /** @brief 차단 조건이 무엇을 미루는지입니다. 넓은 쪽이 좁은 쪽을 포함한다 — 시작을 미루는 조건은 캡처도 미룬다. */
    ENUM()
    enum class AutomationBlockScope : uint8
    {
        Finish,       ///< `<Pass/>` 만 미룹니다 - 단계는 막지 않는 뒤의 일(편집기 UI 캡처의 파일 쓰기)이 시나리오 끝 전에 마치게 한다. 넓은 범위에 들지 않는다(같은 범위만 본다).
        RenderStable, ///< 사진 앞 렌더 정착(`<Screenshot stability="Render">` · `<WaitRenderStable/>`)만 기다립니다 — TAA 기록 · 노출 적응. 넓은 범위에 들지 않는다(같은 범위만 본다).
        Capture,      ///< 화면 캡처만 미룹니다(화면 페이드 — 입력은 막지 않으므로 시작은 미루지 않는다).
        Start,        ///< `ScenePlaying` 시작과 캡처를 미룹니다(로딩 화면).
        Clock,        ///< 시작 · 캡처를 미루고 도는 시나리오의 시계도 멈춥니다(`SW_AUTOMATION_BLOCKER` 의 `Clock` 범위).
    };

    /**
     * @struct AutomationBlocker
     * @brief 시나리오 시작 · 시계 · 화면 캡처를 미루는 조건 하나입니다. 실행기보다 위 계층(UI 의 로딩 화면, 게임 프레임워크의 화면 페이드, 렌더러의 TAA 기록)이 아래로 등록하며,
     *        실행기는 그 계층을 include 하지 않습니다.
     * @details 조건은 세 값(`AutomationReadiness`)을 낸다 — 해당 없음은 막지 않고, 진행 중은 진척 수와 무엇을 기다리는지를 낸다(`bool` 조건은 등록할 수 없다).
     *          `Clock` 은 결과를 로그로 늦게 내는 백그라운드 작업(저장 검증)이 쓴다. 시계가 그 작업보다 앞서 가면 뒤 단계(임시 폴더 지우기)가 작업이 읽을 파일을 바꾸고,
     *          결과 줄이 다음 시나리오 창에 떨어진다. 언리얼 자동화가 셰이더 · 에셋 컴파일을 기다린 뒤 다음 명령을 도는 것과 같다.
     *          `Capture` 는 그림을 덮는 것(페이드)이다 — 캡처가 자리 잡은 화면을 찍게 한다(`isReadyForCapture`).
     *          `RenderStable` 은 조건마다 이름으로 등록한다(TAA 기록 같은 렌더 조건은 `RenderStabilityWatches.cpp`) — 실행기는 조건 이름만 안다.
     */
    struct AutomationBlocker
    {
        /** @brief 지금 기다리는 조건 하나(이름 · 무엇 · 진척)입니다. 기다리는 것이 없으면 이름이 nullptr 입니다. */
        struct WaitingCondition
        {
            const utf8* _pName{ nullptr };
            const utf8* _pWhat{ nullptr };
            uint64      _progress{ 0 };

            [[nodiscard]] bool isWaiting() const { return _pName != nullptr; }
        };

        const utf8*                          _pName{}; ///< 로그 · 중복 판정 · `Config/Dev/DevConfig.json:_scenarioRun` 의 `_mapConditionThreshold` 칸 이름입니다.
        AutomationReadinessFunction          _pReadiness{};
        AutomationBlockScope                 _scope{};               ///< 등록 매크로가 꼭 받는다(`SW_AUTOMATION_BLOCKER`)
        AutomationConditionConfigureFunction _pConfigure{ nullptr }; ///< 문턱을 받는 함수(없으면 문턱이 없는 조건)

        static constexpr const utf8* kEntryType = "Automation blocker";
        /// 남은 캡처 일(`countPendingCaptureJobs`)을 내는 감시 값의 이름. 실패 문구가 시나리오에 적을 수 있는 이름을 대게 한다(등록은 `CaptureWatches.cpp`)
        static constexpr const utf8* kPendingCaptureWatch = "Assets.Pending";

        const utf8* getEntryName() const { return _pName; }
        bool        isEntryValid() const { return _pReadiness != nullptr; }
        /** @brief 등록 목록입니다(등록 순서). 게임 스레드와 정적 초기화에서만 만진다. 올리기 · 내리기는 `NamedEntryRegistry` 다. */
        SW_DEV_ENGINE_API static RegistrationList<const AutomationBlocker>& getEntries();

        /**
         * @brief @p scope 를 미루는 조건 가운데 지금 진행 중인 첫 조건입니다. 해당 없음 · 준비됨은 막지 않는다.
         * @details `Start` · `Capture` · `Clock` 은 그 범위 이상(넓은 범위가 좁은 범위를 포함)을 보고 — 시작은 `Start` · `Clock`, 캡처는 `Capture` · `Start` · `Clock` —
         *          `Finish`(`<Pass/>`) · `RenderStable`(사진 앞 렌더 정착)은 같은 범위만 본다.
         */
        SW_DEV_ENGINE_API static WaitingCondition findWaiting( AutomationBlockScope scope );
        /** @brief 지금 진행 중인 조건(정착 조건 `RenderStable` 은 빼고) 모두를 "이름 (무엇, progress N)" 으로 잇습니다. 없으면 "none" 입니다. 오래 기다릴 때의 보고(`AutomationRunner::reportOngoingWait`)가 부른다. */
        SW_DEV_ENGINE_API static string describeActiveBlockers();
        /**
         * @brief 문턱을 받는 조건마다 @p mapThreshold(`Config/Dev/DevConfig.json:_scenarioRun` 의 `_mapConditionThreshold`)에서 제 이름의 값을 넘깁니다. 값이 없거나 조건이 거절하면 그 오류입니다(첫 오류에서 멈춘다).
         * @details 시나리오를 시작할 때마다 부른다(`AutomationRunPolicy::load`). 뒤에 올라온 모듈의 조건도 문턱을 받는다.
         */
        [[nodiscard]] SW_DEV_ENGINE_API static expected<void> configureConditions( const map<string, float64>& mapThreshold );
        /**
         * @brief 지금 찍으면 자리 잡은 주 화면 그림인지입니다 — 캡처를 미루는 조건(`AutomationBlockScope`: 로딩 화면 · 화면 페이드 · 시계 잡기)이 없고 남은 일(`countPendingCaptureJobs`)이 0 입니다. 게임 스레드에서만 씁니다.
         * @details 시나리오 `<Screenshot>` 의 기다림과 시작 인자 캡처(`-gv_screenshotStableFrames`, 골든 이미지)가 같은 판정을 씁니다(언리얼 자동화 스크린샷이 레벨 로드 · 스트리밍 · 셰이더 컴파일을 기다린 뒤 찍는 자리).
         *          씬이 플레이를 시작했는지는 보지 않는다(편집 모드 시나리오도 찍는다). 첫 씬을 기다려야 하는 시작 인자 캡처는 그것을 따로 본다.
         */
        [[nodiscard]] SW_DEV_ENGINE_API static bool isReadyForCapture( const GameObjectManager* pManager );
        /** @brief 씬 @p pManager 의 주 화면 캡처까지 남은 일 수입니다(`IEngineRenderer::countPendingCaptureJobs`). 렌더러가 없으면(전용 서버) 찍을 그림도 없어 0 입니다. */
        [[nodiscard]] SW_DEV_ENGINE_API static uint32 countPendingCaptureJobs( const GameObjectManager* pManager );
    };

    /** @brief 단계 되돌리기 함수입니다. 게임 스레드에서 다음 단계의 실행기를 세우기 전에 부릅니다. */
    using AutomationScenarioResetFunction = void ( * )();

    /**
     * @struct AutomationScenarioResetRegistration
     * @brief 체인의 다음 단계 앞에서 에디터가 자기 세션을 새 프로세스처럼 되돌리는 등록 항목입니다(`SW_AUTOMATION_SCENARIO_RESET`). 문자열과 함수는 등록한 이미지의 정적 저장소에 있습니다.
     * @details 세션은 단계마다 전역 변수 · 사용자 설정을 되돌리고 게임을 다시 시작한다(`AutomationSessionSubsystem::startStage`) — 게임과 함께 사라질 엔진 · 모듈 상태는 서브시스템이
     *          스스로 비우므로(`Subsystem::resetGameInstanceState`) 여기에 등록하지 않는다. 여기는 게임 인스턴스와 무관한 에디터 세션(패널 · 팝업 · 배치)만이다 — 되돌리지 않으면 앞 단계가 연 팝업 · 닫은 패널이 다음 단계의 클릭을 막았다
     *          (혼자 돌면 통과하는 시나리오가 체인에서 졌다). 언리얼 PIE 가 플레이마다 새 GameInstance 를 만드는 것과 같은 자리를 모듈 상태까지 넓힌다.
     */
    struct AutomationScenarioResetRegistration
    {
        static constexpr const utf8* kEntryType = "Automation stage reset";

        const utf8*                     _pName;     ///< 무엇을 되돌리는지(로그 · 중복 검사)
        AutomationScenarioResetFunction _pFunction; ///< 되돌리는 함수

        const utf8* getEntryName() const { return _pName; }
        bool        isEntryValid() const { return _pFunction != nullptr; }
        /** @brief 등록 목록입니다(등록 순서, EngineDev 이미지의 함수 정적이라 모듈이 바뀌어도 남는다). 게임 스레드와 정적 초기화에서만 만진다. */
        SW_DEV_ENGINE_API static RegistrationList<const AutomationScenarioResetRegistration>& getEntries();
    };

    /**
     * @class AutomationScenarioResetRegistry
     * @brief 단계 되돌리기 레지스트리입니다. 모듈을 내리면 그 모듈의 항목도 빠집니다. 게임 스레드와 정적 초기화에서만 씁니다.
     */
    class AutomationScenarioResetRegistry : public NamedEntryRegistry<AutomationScenarioResetRegistration>
    {
    public:
        /** @brief 등록된 되돌리기를 등록 순서로 모두 부르고 부른 수를 돌려줍니다. */
        SW_DEV_ENGINE_API static uint32 resetAll();
    };

    /** @brief `SW_AUTOMATION_SCENARIO_RESET` 이 두는 정적 등록자입니다(거절된 등록은 내리지 않는다). */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( AutomationScenarioResetAutoRegister, AutomationScenarioResetRegistration );

    /**
     * @typedef AutomationStepRegistry
     * @brief 단계 종류 레지스트리입니다. 엔진 단계(`Tap`, `Expect` 등, `AutomationRunnerSteps.cpp`)도 여기 등록하므로 그 이름과 같은 등록은 중복으로 거절합니다.
     *        모듈을 언로드하면 그 모듈의 단계도 빠집니다(핫 리로드는 옛 이미지를 뗀 뒤 새 이미지를 붙인다).
     */
    using AutomationStepRegistry = NamedEntryRegistry<AutomationStepRegistration>;

    /** @brief `SW_AUTOMATION_STEP` 가 두는 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( AutomationStepAutoRegister, AutomationStepRegistration );
    /** @brief `SW_AUTOMATION_BLOCKER` · `SW_AUTOMATION_STABILITY_CONDITION` 이 두는 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( AutomationBlockerAutoRegister, AutomationBlocker );
} // namespace sw

/**
 * @brief 단계 종류를 등록합니다(.cpp 의 파일 범위, `namespace sw` 안). 모양이 다른 단계도 이 매크로 하나이고, 다른 점은 @p desc 에만 적습니다.
 * @details 넷째 인자는 `AutomationStepSchema::of<TParams>()` 입니다(모르는 속성 · 필수 · 범위가 `PROPERTY` 에서 나온다). 의미 검사가 더 있을 때만 `of<TParams>( &검사 )` 로 씁니다.
 * @code
 *     SW_AUTOMATION_STEP( controlMount, "Mount", &runMount, AutomationStepSchema::of<MountStepParams>(), AutomationStepDesc{}, Simulation );
 *     SW_AUTOMATION_STEP( runnerPress, "Press", nullptr, AutomationStepSchema::of<AutomationSlotParams>( &validateSlot ), AutomationStepDesc{}.withPrepare( &preparePress ), Simulation );
 * @endcode
 *          @p pType 는 글자 리터럴만 받는다(`"" pType` — 상수 변수면 컴파일 오류). 바뀐 소스가 닿는 시나리오를 고르는 `Scripts/verify/affected_tests.py` 가 등록 줄의 글자를 읽는다.
 *          @p source 는 `Simulation` 이나 `Render` 낱말이다(`AutomationStepRegistration::_source`). 단계 구현이 렌더 결과를 읽으면 `Render`, 애매해도 `Render` 다.
 */
#define SW_AUTOMATION_STEP( id, pType, pRun, schema, desc, source ) \
    SW_DEV_REGISTRATION_PATH_CHECK( "SW_AUTOMATION_STEP" );         \
    SW_STATIC_REGISTRATION( automationStep, ::sw::AutomationStepRegistration, ::sw::AutomationStepAutoRegister, id, desc, "" pType, pRun, schema, ::sw::AutomationReadSource::source )

/**
 * @brief 차단 조건을 등록합니다(.cpp 의 파일 범위, `namespace sw` 안). 진행 중(`AutomationReadiness::waiting`)인 동안 @p scope 가 정한 것을 미룬다.
 * @param scope `AutomationBlockScope` 열거자 낱말이다. `Start`(로딩 화면) · `Clock`(결과를 늦게 내는 백그라운드 작업) · `Finish`(끝나기 전에만 기다릴 뒤의 일)
 *              · `Capture`(입력은 막지 않고 그림만 덮는 화면 페이드). 문턱을 받는 정착 조건은 `SW_AUTOMATION_STABILITY_CONDITION` 이다.
 */
#define SW_AUTOMATION_BLOCKER( id, pName, pReadiness, scope )  \
    SW_DEV_REGISTRATION_PATH_CHECK( "SW_AUTOMATION_BLOCKER" ); \
    SW_STATIC_REGISTRATION( automationBlocker, ::sw::AutomationBlocker, ::sw::AutomationBlockerAutoRegister, id, pName, pReadiness, ::sw::AutomationBlockScope::scope )

/**
 * @brief 사진 앞 렌더 정착 조건을 등록합니다(.cpp 의 파일 범위, `namespace sw` 안). 그 상태(TAA 기록 · 노출 적응)를 만든 기능이 제 폴더에서 등록한다(`AutomationBlockScope::RenderStable`).
 * @param pConfigure 문턱(`Config/Dev/DevConfig.json:_scenarioRun` 의 `_mapConditionThreshold.<pName>`)을 받는 함수(`AutomationConditionConfigureFunction`) — 칸이 없으면 시나리오가 읽기 오류로 시작하지 않는다
 */
#define SW_AUTOMATION_STABILITY_CONDITION( id, pName, pReadiness, pConfigure ) \
    SW_DEV_REGISTRATION_PATH_CHECK( "SW_AUTOMATION_STABILITY_CONDITION" );     \
    SW_STATIC_REGISTRATION( automationStabilityCondition, ::sw::AutomationBlocker, ::sw::AutomationBlockerAutoRegister, id, pName, pReadiness, ::sw::AutomationBlockScope::RenderStable, pConfigure )

// 배포 분기는 두지 않는다. EngineDev 를 링크하지 않는 타깃(배포 · 키트 · 게임)은 `SW_DEV_ENGINE_API` 가 없어 컴파일에서 멈춘다(키트는 TargetLayers 가드가 `Dev/` include 부터 막는다).
/** @brief 단계 되돌리기를 등록합니다(.cpp 의 파일 범위, `namespace sw` 안). @p id 는 정적 이름을 만드는 식별자입니다. */
#define SW_AUTOMATION_SCENARIO_RESET( id, pName, pFunction )          \
    SW_DEV_REGISTRATION_PATH_CHECK( "SW_AUTOMATION_SCENARIO_RESET" ); \
    SW_STATIC_REGISTRATION( automationStageReset, ::sw::AutomationScenarioResetRegistration, ::sw::AutomationScenarioResetAutoRegister, id, pName, pFunction )
