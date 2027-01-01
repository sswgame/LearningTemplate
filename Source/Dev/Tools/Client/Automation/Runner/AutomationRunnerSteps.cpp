#include "pch.h"

#include "Core/Container/pair.h"
#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/WallClock.h"

#include "Dev/Tools/Automation/AutomationRunnerParams.h"
#include "Dev/Tools/Automation/Interface/AutomationStepParams.h"
#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"
#include "Dev/Tools/Automation/Interface/AutomationTimeLimits.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationExitCodeUtil.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationImage.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationRunTitleTracker.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationRunner.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationStepArgsUtil.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationEnvironmentSteps.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationStepValidation.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderConvergenceSample.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"
#include "Engine/Rendering/Renderer/RenderThread.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    /** @brief `MouseDelta` · `Wheel` 의 인자입니다. 없는 축은 0 입니다. */
    REFLECT()
    struct AutomationAxisPairParams
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _y{ 0.0f };
    };

    /** @brief `MousePosition` 의 인자입니다(클라이언트 영역의 비율). */
    REFLECT()
    struct AutomationMousePositionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0, Max = 1 )
        float32 _x{ 0.0f };
        PROPERTY( Required, Min = 0, Max = 1 )
        float32 _y{ 0.0f };
    };

    /** @brief `Touch` 의 인자입니다(클라이언트 영역의 비율 · 닿아 있는 프레임 수). 손가락 0 이 닿았다 뗀다 — 휴대 기기의 탭을 데스크톱 시나리오에서 흉내 낸다. */
    REFLECT()
    struct AutomationTouchParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0, Max = 1 )
        float32 _x{ 0.0f };
        PROPERTY( Required, Min = 0, Max = 1 )
        float32 _y{ 0.0f };
        PROPERTY( Name = "frames", Min = 1, Max = 600 )
        uint32 _holdFrameCount{ 1 };
    };

    /** @brief `GamepadAxis` 의 인자입니다. */
    REFLECT()
    struct AutomationGamepadAxisParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        uint32 _axis{ 0 };
        PROPERTY( Required )
        float32 _value{ 0.0f };
        PROPERTY()
        uint32 _pad{ 0 };
    };

    /** @brief `Text` 의 인자입니다. `composition="true"` 면 확정 글 대신 IME 조합 글(확정 전 — 한글 조합 중인 음절)로 넣습니다. */
    REFLECT()
    struct AutomationTextStepParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _value{};
        PROPERTY( Name = "composition" )
        bool _bComposition{ false }; ///< 확정 글이 아니라 조합 글로 넣는다
    };

    /** @brief `CloseWindow` 의 인자입니다. */
    REFLECT()
    struct AutomationCloseWindowParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Units = s )
        Duration _within{ AutomationTimeLimits::kDefaultExitWithin };
    };

    /**
     * @brief `ExpectExitWithin` 의 인자입니다.
     * @details `exitCode` 는 엔진이 스스로 끝낼 때 요청한 종료 코드(`QuitRequestSubsystem`, `Config/Build/ProcessExitCodes.json` 의 수)다 — 장치 분실 정책이 `DeviceLost`(18)로
     *          끝내는지 같은, "정해진 코드로 끝난다" 를 시나리오가 판정한다. 맞으면 시나리오는 통과(0)로 끝난다. 창 닫기로 끝나는 보통의 경우는 0 이다.
     */
    REFLECT()
    struct AutomationExpectExitWithinParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Units = s )
        Duration _within{ AutomationTimeLimits::kDefaultExitWithin }; // `CloseWindow` 와 같은 속성 이름
        PROPERTY( Min = 0, Max = 255 )
        int32 _exitCode{ 0 };
    };

    /** @brief `Fail` · `Skip` 의 인자입니다. */
    REFLECT()
    struct AutomationEndStepParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _reason{};
    };

    /**
     * @brief `SkipUnless` 의 인자입니다. 감시 값(`watch`)이 0 이면 시나리오를 건너뛰고(Skipped), 0 이 아니면 다음 단계로 간다.
     * @details 장치 능력이 없어 그 그림을 그리지 않는다고 선언된 백엔드(예: `RHI.MaterialTessellation` — 변위 머티리얼)에서 시나리오가 그 능력을 요구할 때 쓴다.
     *          조용히 통과시키지 않고 보고에 건너뛴 까닭이 남는다. 감시 값을 못 읽으면 실패다.
     */
    REFLECT()
    struct AutomationSkipUnlessParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _watch{};
        PROPERTY( Required )
        string _reason{};
    };

    /**
     * @struct AutomationRunnerEngineSteps
     * @brief 실행기 상태(가상 입력 원천, 스크린샷 대기열, 종료 시한)를 직접 만지는 엔진 단계의 준비 · 실행 · 차례 함수입니다. `AutomationRunner` 의 friend 입니다.
     * @details 엔진 단계도 다른 모듈의 단계와 같이 `AutomationStepRegistry` 에 등록한다. 실행기는 단계 이름으로 분기하지 않는다.
     */
    struct AutomationRunnerEngineSteps
    {
        // 등록 매크로(`SW_AUTOMATION_STEP`)가 이름 공간 범위에서 검사 · 준비 함수의 주소를 잡아 멤버가 모두 public 이다.
        // 시한 상수(기다리는 프레임 · 초)는 `AutomationTimeLimits` 한 곳에 있다.
        /**
         * @brief 에셋 일이 0 이 된 뒤 스크린샷 전에 더 기다리는 프레임 수입니다. 올린 텍스처는 같은 SRV 번호에 다시 묶이지만 그 뒤 만든
         *        스냅샷이 렌더 큐를 지나야 화면에 나온다 — 씬 빌드 한 프레임 + 큐에 쌓이는 패킷 수(링 칸 수 − 1, `RenderThread::submit` 은 한 칸을 비워 둔다).
         */
        static constexpr uint32 kAssetStabilityTrailFrames = 1u + ( constant::render::kRenderFrameQueueDepth - 1u );

        // --- 단계 인자: 검사 함수와 준비 · 실행 함수가 같은 읽기(`parse*`) 하나를 쓴다 -----------------------------------------
        //     검사가 읽어 본 뒤 실행이 결과를 버리며 다시 읽던 것을 없앤다. 실행 때 읽기가 실패하면(핫 리로드로 바뀐 단계) 버리지 않고 오류로 끝낸다.
        //     기본값은 구조체의 초기값 하나다.

        /** @brief `Press` · `Release` · `Tap` 의 읽은 값입니다. */
        struct SlotStepRequest
        {
            InputKey _slot{};
            uint32   _holdFrameCount{ 1 }; ///< `Tap` 이 누르고 있는 프레임 수
        };

        [[nodiscard]] static expected<SlotStepRequest> parseSlotStep( const AutomationStep& step )
        {
            const expected<AutomationSlotStepParams> read = step.readProperties<AutomationSlotStepParams>();
            if ( read.has_value() == false )
                return unexpected( read.error() );
            const AutomationSlotStepParams& params = *read;
            SlotStepRequest                 args;
            args._holdFrameCount = params._hold;
            if ( InputKey::tryParse( params._slot, args._slot ) == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "unknown slot (Key.E · Mouse.Left · Gamepad.A · Gamepad1.A)", params._slot } );
            return args;
        }

        // --- 엔진 단계의 검사 함수(`AutomationStepValidateFunction`). 속성의 허용 값과 오류 메시지가 여기 있다 -------------

        /** @brief `Press` · `Release` · `Tap` 의 슬롯 글을 봅니다. `hold` 는 `Tap` 의 스키마에만 있다. */
        static expected<void> validateSlot( const AutomationStep& step )
        {
            const expected<SlotStepRequest> args = parseSlotStep( step );
            if ( args.has_value() == false )
                return unexpected( args.error() );
            return {};
        }

        /** @brief `WaitRenderStable` 은 늘 렌더 정착을 기다린다(`AutomationStepRegistration::_pNeedsRenderStable`). */
        static bool needsRenderStableAlways( const AutomationStep& /*step*/ ) { return true; }

        /** @brief `Screenshot` 은 `stability="Render"`(기본)일 때 렌더 정착을 기다린다. 속성을 읽지 못하면 false 다(시작 검사가 따로 거절한다). */
        static bool needsRenderStableForScreenshot( const AutomationStep& step )
        {
            const expected<AutomationScreenshotParams> read = step.readProperties<AutomationScreenshotParams>();
            return read.has_value() && read->_stability == AutomationScreenshotStability::Render;
        }

        /** @brief `ExpectLog` 의 `id` 는 나올 것이라는 선언이다. `count="0"` 은 "없어야 한다" 는 단언이라 선언이 아니다. */
        static optional<string> findDeclaredLog( const AutomationStep& step )
        {
            const expected<AutomationExpectLogParams> params = step.readProperties<AutomationExpectLogParams>();
            if ( params.has_value() == false || params->_id.empty() )
                return {};
            const bool bAbsent = params->_count.has_value() && *params->_count == 0;
            return bAbsent ? optional<string>{} : optional<string>{ params->_id };
        }

        /** @brief `WaitUntil` 에 적은 시한입니다(`AutomationStepRegistration::_pDeclaredWait`). 읽지 못하면 0 이다(시작 검사가 거절한다). */
        static AutomationDeclaredWait findDeclaredWait( const AutomationStep& step )
        {
            const expected<AutomationWaitUntilParams> params = step.readProperties<AutomationWaitUntilParams>();
            if ( params.has_value() == false )
                return {};
            const AutomationStepArgsUtil::WaitTimeoutParams timeout = AutomationStepArgsUtil::resolveWaitTimeout( *params );
            if ( timeout._declaredCount == 0 )
                return {};
            if ( timeout._bWallSeconds )
                return AutomationDeclaredWait{ timeout._wallTimeout, 0 };
            if ( timeout._bSeconds )
                return AutomationDeclaredWait{ timeout._gameTimeout, 0 };
            return AutomationDeclaredWait{ Duration{}, timeout._timeoutFrames };
        }

        /** @brief 등록된 전역 변수입니다. 엔진 서비스가 묶이기 전이거나 모르는 이름이면 nullptr 입니다. */
        static GlobalVariableInfo* findVariableInfo( string_view name )
        {
            GlobalVariableManager* const pVariables = engine::EngineScopeUtil::findSubsystem<GlobalVariableManager>();
            return pVariables != nullptr ? pVariables->findVariable( name ) : nullptr;
        }

        /** @brief `name` 이 등록된 전역 변수인지 봅니다. 아니면 그 이름이 대상인 오류입니다. */
        static expected<GlobalVariableInfo*> findRegisteredVariable( const string& name )
        {
            GlobalVariableInfo* pInfo = findVariableInfo( name );
            if ( pInfo == nullptr )
                return unexpected( Error{ Error::Type::NotFound, "unknown global variable", name } );
            return pInfo;
        }

        static expected<void> validateVariable( const AutomationStep& step )
        {
            const expected<AutomationVariableParams> read = step.readProperties<AutomationVariableParams>();
            if ( read.has_value() == false )
                return unexpected( read.error() );
            const AutomationVariableParams&     params = *read;
            const expected<GlobalVariableInfo*> info   = findRegisteredVariable( params._name );
            if ( info.has_value() == false )
                return unexpected( info.error() );
            return {};
        }

        /**
         * @brief 감시 값 `GlobalVariable.Value`(key = 변수 이름)입니다. 정수 · 실수 변수는 수(`equals` · `near` 로 견준다), 나머지는 `getValueAsString` 글(`is`)입니다.
         * @details bool 은 `true` · `false`, enum 은 열거자 이름이다. 비밀 변수는 늘 가린 글이라 값을 내지 않는다.
         */
        [[nodiscard]] static bool tryGetGlobalVariableValue( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            const GlobalVariableInfo* pInfo = findVariableInfo( query._key );
            if ( pInfo == nullptr )
            {
                outValue.setText( "unknown global variable" );
                return false;
            }
            const optional<float64> number = pInfo->getNumberValue();
            if ( number.has_value() )
            {
                outValue.setNumber( *number );
                return true;
            }
            if ( pInfo->_type == GlobalVariableType::Secret )
            {
                outValue.setText( "a secret variable has no readable value" );
                return false;
            }
            if ( pInfo->_type == GlobalVariableType::Enum )
            {
                // 열거자 이름으로 낸다 — 값을 넣는 쪽(`<Variable>` · 명령줄)도 이름만 받는다. Core 의 `getValueAsString` 은 리플렉션을 몰라 숫자다.
                const EnumInfo* pEnum = engine::EngineScopeUtil::getSubsystem<TypeRegistry>().findEnum( hashed_string( pInfo->_enumType.c_str() ) );
                if ( pEnum == nullptr )
                {
                    outValue.setText( "the enum of this variable is not reflected" );
                    return false;
                }
                outValue.setText( pEnum->toString( pInfo->getEnumValue() ) );
                return true;
            }
            outValue.setText( pInfo->getValueAsString() );
            return true;
        }

        /** @brief 감시 값 이름과 그 감시 값이 꼭 받아야 하는 `target` · `key` 를 봅니다. */
        static expected<void> validateWatchReference( const AutomationRecordParams& params )
        {
            const AutomationWatchRegistration* pRegistration = AutomationWatchRegistry::find( params._watch );
            if ( pRegistration == nullptr )
                return unexpected( Error{ Error::Type::NotFound, "unknown watch (is the game that registers it running?)", params._watch } );
            // 항목 함수 감시 값(반사 `FUNCTION( Watch )` · `PROPERTY( Watch )`)은 컴포넌트면 `target` 을 받는다 — 서브시스템 것의 `target` 은 읽을 때 그 함수가 거절한다.
            // `key` 는 인자 하나를 받는 감시 함수만 받는다(`_bNeedsKey`).
            const bool bTakesKey           = pRegistration->_pQueryFunction != nullptr || pRegistration->_bNeedsKey;
            const bool bQueryOnlyAttribute = ( pRegistration->canTakeQuery() == false && params._target.empty() == false ) || ( bTakesKey == false && params._key.empty() == false );
            if ( bQueryOnlyAttribute )
                return unexpected( Error{ Error::Type::InvalidArgument, "this watch takes no target or key", params._watch } );
            if ( pRegistration->_bNeedsTarget && params._target.empty() )
                return unexpected( Error{ Error::Type::NotFound, "needs the attribute", "target" } );
            if ( pRegistration->_bNeedsKey && params._key.empty() )
                return unexpected( Error{ Error::Type::NotFound, "needs the attribute", "key" } );
            return {};
        }

        /** @brief 공백 없이 `/` 뒤 끝 칸에 확장자가 있는 글(`engine/ui/screens/pause.ui.xml`)이면 true 입니다. 이름 · 상태 글(`1/1:Rename X`, `A / B#0`)은 공백이 있어 아니다.
         *        시나리오가 만든 작업 도메인 사본(`scratch/…`)은 저장소에 정체성이 없어 GUID 로 적을 수 없으니 넣지 않는다. */
        static bool isAssetPathText( string_view text )
        {
            if ( AssetPaths::isScratchAssetID( text ) )
                return false;
            const size_t slash = text.rfind( '/' );
            return slash != string_view::npos && text.find( ' ' ) == string_view::npos && text.find( '.', slash ) != string_view::npos;
        }

        /** @brief 글 비교 셋의 공통 검사입니다. 글에는 허용 폭이 없다. */
        static expected<void> validateText( const AutomationExpectParams& params, const AutomationStepArgsUtil::WatchComparison& )
        {
            if ( params._tolerance.has_value() )
                return unexpected( Error{ Error::Type::InvalidArgument, "tolerance goes with near · oppositeOf · sameAs · differsFrom (is · isAsset · isOneOf compare text)" } );
            return {};
        }

        static expected<void> validateIs( const AutomationExpectParams& params, const AutomationStepArgsUtil::WatchComparison& comparison )
        {
            // 에셋 경로 글을 `is` 에 적으면 에셋을 옮길 때 낡는다. 읽는 경계에서 막고 `isAsset` 으로 적게 한다.
            if ( isAssetPathText( *comparison._pOperand ) )
                return unexpected( Error{ Error::Type::InvalidArgument, "is=\"…\" holds an asset path - write it as isAsset=\"guid:…\" so asset moves follow it", *comparison._pOperand } );
            return validateText( params, comparison );
        }

        /** @brief 기억한 값과의 비교입니다. 기억한 값은 실행 때 본다(sameAs · differsFrom 은 tolerance 가 있으면 수로 견준다). */
        static expected<void> validateStored( const AutomationExpectParams&, const AutomationStepArgsUtil::WatchComparison& ) { return {}; }

        static expected<void> validateIncreaseBy( const AutomationExpectParams&, const AutomationStepArgsUtil::WatchComparison& comparison )
        {
            float32 increase = 0.0f; // 기억한 수는 실행 때 본다
            if ( StringUtil::parseFloat( string_view{ *comparison._pOperand }, increase ) == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "increaseBy needs a number", *comparison._pOperand } );
            return {};
        }

        static expected<void> validateNumber( const AutomationExpectParams& params, const AutomationStepArgsUtil::WatchComparison& )
        {
            const expected<AutomationStepArgsUtil::NumberComparison> number = AutomationStepArgsUtil::parseNumberComparison( params, MathUtil::kLooseEpsilon );
            if ( number.has_value() == false )
                return unexpected( number.error() );
            return {};
        }

        /** @brief 비교별 검사 함수입니다(`WatchRule` 차례 — 열거자와 같은 목록에서 나온다). */
        static constexpr expected<void> ( *kWatchValidators[] )( const AutomationExpectParams&, const AutomationStepArgsUtil::WatchComparison& ) = {
#define SW_AUTOMATION_WATCH_RULE_VALIDATE( id, name, Type, bText, numberRule, numberMatch, validator, comparer, propertyArguments ) validator,
            SW_AUTOMATION_WATCH_RULE_LIST( SW_AUTOMATION_WATCH_RULE_VALIDATE )
#undef SW_AUTOMATION_WATCH_RULE_VALIDATE
        };

        /** @brief 감시 값 단계(`Expect`, `WaitUntil`)의 공통 부분입니다. 감시 값이 있고 비교가 정확히 하나이며 수 비교는 수로 읽혀야 합니다(`is` 는 글 비교). */
        static expected<void> validateWatchComparison( const AutomationExpectParams& params )
        {
            expected<void> reference = validateWatchReference( params );
            if ( reference.has_value() == false )
                return reference;
            using Rule                                                    = AutomationStepArgsUtil::WatchRule;
            const expected<AutomationStepArgsUtil::WatchComparison> found = AutomationStepArgsUtil::findWatchComparison( params );
            if ( found.has_value() == false )
                return unexpected( found.error() );
            // `increaseFrom` 은 `increaseBy` 의 짝이다 — 한쪽만 있으면 무엇에서 늘었는지 모른다.
            if ( ( found->_rule == Rule::IncreaseBy ) != params._increaseFrom.has_value() )
                return unexpected( Error{ Error::Type::InvalidArgument, "increaseBy=\"N\" and increaseFrom=\"<stored name>\" go together" } );
            return kWatchValidators[static_cast<size_t>( found->_rule )]( params, *found );
        }

        static expected<void> validateExpect( const AutomationStep& step )
        {
            return step.readProperties<AutomationExpectParams>().and_then( []( const AutomationExpectParams& params )
            { return validateWatchComparison( params ); } );
        }

        /** @brief `WaitUntil` 입니다. 그 프레임에 혼자 있는지는 준비 함수(`AutomationRunnerEngineSteps::prepareWaitUntil`)가 시나리오 전체를 보고 확인합니다. */
        static expected<void> validateWaitUntil( const AutomationStep& step )
        {
            const expected<AutomationWaitUntilParams> read = step.readProperties<AutomationWaitUntilParams>();
            if ( read.has_value() == false )
                return unexpected( read.error() );
            const AutomationStepArgsUtil::WaitTimeoutParams timeout = AutomationStepArgsUtil::resolveWaitTimeout( *read );
            if ( timeout._declaredCount > 1 )
                return unexpected( Error{ Error::Type::InvalidArgument, "give one of timeoutFrames, timeout or timeoutWall" } );
            expected<void> comparison = validateWatchComparison( *read );
            if ( comparison.has_value() == false )
                return comparison;
            // 바깥 일을 따르는 값(`SW_AUTOMATION_WALL_WATCH`)은 벽시계로만 기다린다 — 프레임은 실시간보다 빨리 돌아 시한이 몇 초인지 정하지 못한다.
            const AutomationWatchRegistration* pRegistration = AutomationWatchRegistry::find( read->_watch );
            if ( pRegistration->_bWallClock && timeout._bWallSeconds == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "this watch follows work outside the engine frame - wait for it with timeoutWall", pRegistration->_pName } );
            return {};
        }

        /** @brief `ExpectVisited` 입니다. `is`(그 값을 한 번이라도 거쳤다) 또는 `sequence`(쉼표로 적은 값을 이 순서로 거쳤다) 하나와 `since`(프레임) 입니다. */
        static expected<void> validateExpectVisited( const AutomationStep& step )
        {
            const expected<AutomationExpectVisitedParams> params = step.readProperties<AutomationExpectVisitedParams>();
            if ( params.has_value() == false )
                return unexpected( params.error() );
            expected<void> watch = validateWatchReference( *params );
            if ( watch.has_value() == false )
                return watch;
            if ( params->_is.has_value() == params->_sequence.has_value() )
                return unexpected( Error{ Error::Type::InvalidArgument, "needs exactly one of is · sequence" } );
            // 값이 하나도 없는 sequence 는 늘 맞는다(거칠 값이 없다) - 실행이 아니라 읽기에서 진다.
            const bool bEmptySequence = params->_sequence.has_value() && StringUtil::split( *params->_sequence, ",", StringUtil::kSplitTrimDropEmpty ).empty();
            if ( bEmptySequence )
                return unexpected( Error{ Error::Type::InvalidArgument, "sequence lists no value", *params->_sequence } );
            return {};
        }

        /** @brief `Record` 입니다. 감시 값 값을 보고의 `records` 에 남깁니다. */
        static expected<void> validateRecord( const AutomationStep& step )
        {
            return step.readProperties<AutomationRecordParams>().and_then( []( const AutomationRecordParams& params )
            { return validateWatchReference( params ); } );
        }

        /** @brief `Store` 입니다. 감시 값 값을 `as` 이름으로 기억합니다(뒤 단계의 `sameAs` · `differsFrom` 이 비교한다). */
        static expected<void> validateStore( const AutomationStep& step )
        {
            return step.readProperties<AutomationStoreParams>().and_then( []( const AutomationStoreParams& params )
            { return validateWatchReference( params ); } );
        }

        static expected<void> validateExpectLog( const AutomationStep& step )
        {
            // 사건은 로그 id 로만 센다 — 문장으로 세면 문구를 고칠 때 단언이 조용히 낡는다. contains 는 그 id 줄의 값(경로 · 수)을 좁히는 데만 쓴다.
            // 세려는 줄에 id 가 없으면 소스에서 `SW_LOG_*_ID` 로 쓴다.
            const expected<AutomationExpectLogParams> read = step.readProperties<AutomationExpectLogParams>();
            if ( read.has_value() == false )
                return unexpected( read.error() );
            const AutomationExpectLogParams& params = *read;
            if ( params._count.has_value() == params._atLeast.has_value() )
                return unexpected( Error{ Error::Type::InvalidArgument, "needs exactly one of count · atLeast" } );
            return {};
        }

        static expected<void> validateExpectImagesDiffer( const AutomationStep& step )
        {
            const expected<AutomationExpectImagesDifferParams> read = step.readProperties<AutomationExpectImagesDifferParams>();
            if ( read.has_value() == false )
                return unexpected( read.error() );
            const AutomationExpectImagesDifferParams& params = *read;
            if ( params._minDiffering > params._maxDiffering )
                return unexpected( Error{ Error::Type::InvalidArgument, "minDiffering must not exceed maxDiffering" } );
            AutomationImageRegion region{};
            if ( params._region.empty() == false && AutomationImage::tryParseRegion( params._region, region ) == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "region must be x0,y0,x1,y1 in 0..1 with x0<x1 and y0<y1", params._region } );
            return {};
        }

        static expected<void> validateExpectImage( const AutomationStep& step )
        {
            const expected<AutomationStepArgsUtil::ExpectImageParams> args = AutomationStepArgsUtil::parseExpectImage( step );
            if ( args.has_value() == false )
                return unexpected( args.error() );
            return {};
        }

        /** @brief 엔진 단계는 실행기 자신의 상태(가상 입력 원천 · 스크린샷 대기열 · 종료 시한)를 만진다. 그래서 문맥을 실행기로 되돌려 쓴다 — 이 단계들은 실행기에만 등록되어 돈다. */
        static AutomationRunner& asRunner( IAutomationStepContext& context ) { return static_cast<AutomationRunner&>( context ); }

        // --- 준비(`AutomationStepPrepareFunction`): 입력 단계는 가상 입력 원천으로 옮긴다. 인자는 검사와 같은 `parse*` 로 읽고, 실패하면 버리지 않고 오류다 ---

        /** @brief 슬롯 단계의 인자를 읽고, 패드 단추면 그 패드를 먼저 연결합니다. 가상 입력 세션의 패드는 끊긴 채 시작한다(안 하면 단추가 입력 맵에 닿지 않는다). */
        [[nodiscard]] static expected<SlotStepRequest> prepareSlotArgs( AutomationRunner& runner, const AutomationStep& step )
        {
            const expected<SlotStepRequest> args = parseSlotStep( step );
            if ( args.has_value() && args->_slot._deviceType == InputDeviceType::Gamepad )
                runner._inputScript.addGamepadConnection( step._frameIndex, args->_slot._deviceIndex );
            return args;
        }

        [[nodiscard]] static expected<void> validateSlotAdded( bool bAdded )
        {
            if ( bAdded == false )
                return unexpected( Error{ Error::Type::Unsupported, "that slot cannot be pressed (an axis or an unknown device)" } );
            return {};
        }

        /** @brief `Press` · `Release` 의 몸통입니다. */
        [[nodiscard]] static expected<void> prepareSlotEdge( IAutomationStepContext& context, const AutomationStep& step, bool bPressed )
        {
            AutomationRunner&               runner = asRunner( context );
            const expected<SlotStepRequest> args   = prepareSlotArgs( runner, step );
            if ( args.has_value() == false )
                return unexpected( args.error() );
            return validateSlotAdded( runner._inputScript.addSlot( step._frameIndex, args->_slot, bPressed ) );
        }

        [[nodiscard]] static expected<void> preparePress( IAutomationStepContext& context, const AutomationStep& step ) { return prepareSlotEdge( context, step, true ); }

        [[nodiscard]] static expected<void> prepareRelease( IAutomationStepContext& context, const AutomationStep& step ) { return prepareSlotEdge( context, step, false ); }

        [[nodiscard]] static expected<void> prepareTap( IAutomationStepContext& context, const AutomationStep& step )
        {
            AutomationRunner&               runner = asRunner( context );
            const expected<SlotStepRequest> args   = prepareSlotArgs( runner, step );
            if ( args.has_value() == false )
                return unexpected( args.error() );
            return validateSlotAdded( runner._inputScript.addTap( step._frameIndex, args->_slot, args->_holdFrameCount ) );
        }

        [[nodiscard]] static expected<void> prepareWheel( IAutomationStepContext& context, const AutomationStep& step )
        {
            AutomationRunner&                        runner = asRunner( context );
            const expected<AutomationAxisPairParams> read   = step.readProperties<AutomationAxisPairParams>();
            if ( read.has_value() == false )
                return unexpected( read.error() );
            const AutomationAxisPairParams& args = *read;
            if ( args._y != 0.0f )
                runner._inputScript.addEvent( step._frameIndex, RawInputEvent::makeMouseWheel( args._y ) );
            if ( args._x != 0.0f )
                runner._inputScript.addEvent( step._frameIndex, RawInputEvent::makeMouseHorizontalWheel( args._x ) );
            return {};
        }

        [[nodiscard]] static expected<void> prepareMouseDelta( IAutomationStepContext& context, const AutomationStep& step )
        {
            AutomationRunner&                        runner = asRunner( context );
            const expected<AutomationAxisPairParams> read   = step.readProperties<AutomationAxisPairParams>();
            if ( read.has_value() == false )
                return unexpected( read.error() );
            const AutomationAxisPairParams& args = *read;
            runner._inputScript.addMouseDelta( step._frameIndex, args._x, args._y );
            return {};
        }

        /**
         * @brief 창 클라이언트 영역의 비율(@p x, @p y — 0..1)을 픽셀로 바꿉니다(시작할 때의 창 크기). `MousePosition` · `Touch` 가 같은 규칙을 쓴다.
         * @return 창이 없으면(헤드리스) 그 위치를 낼 수 없어 @p pNoWindowReason 오류입니다.
         */
        [[nodiscard]] static expected<pair<int32, int32>> findClientPixel( float32 x, float32 y, const utf8* pNoWindowReason )
        {
            const GenericWindow* pWindow   = MainWindowSubsystem::findMainWindow();
            const bool           bNoWindow = pWindow == nullptr || pWindow->getWidth() == 0 || pWindow->getHeight() == 0;
            if ( bNoWindow )
                return unexpected( Error{ Error::Type::Unsupported, pNoWindowReason } );
            return pair<int32, int32>{ MathUtil::roundToInt<int32>( x * static_cast<float32>( pWindow->getWidth() - 1 ) ),
                                       MathUtil::roundToInt<int32>( y * static_cast<float32>( pWindow->getHeight() - 1 ) ) };
        }

        [[nodiscard]] static expected<void> prepareMousePosition( IAutomationStepContext& context, const AutomationStep& step )
        {
            const expected<AutomationMousePositionParams> read = step.readProperties<AutomationMousePositionParams>();
            if ( read.has_value() == false )
                return unexpected( read.error() );
            const expected<pair<int32, int32>> pixel = findClientPixel( read->_x, read->_y, "no window to place the pointer in" );
            if ( pixel.has_value() == false )
                return unexpected( pixel.error() );
            asRunner( context )._inputScript.addMousePosition( step._frameIndex, pixel->first, pixel->second );
            return {};
        }

        [[nodiscard]] static expected<void> prepareTouch( IAutomationStepContext& context, const AutomationStep& step )
        {
            AutomationRunner&                     runner = asRunner( context );
            const expected<AutomationTouchParams> read   = step.readProperties<AutomationTouchParams>();
            if ( read.has_value() == false )
                return unexpected( read.error() );
            const AutomationTouchParams& args = *read;
            // 손가락은 마우스와 따로 간다 — 터치 장치의 포인터 0 이다.
            const expected<pair<int32, int32>> pixel = findClientPixel( args._x, args._y, "no window to touch" );
            if ( pixel.has_value() == false )
                return unexpected( pixel.error() );
            const int32 x = pixel->first;
            const int32 y = pixel->second;
            runner._inputScript.addEvent( step._frameIndex, RawInputEvent::makeTouch( RawInputEventType::TouchDown, 0, x, y ) );
            runner._inputScript.addSpanEnd( step._frameIndex + args._holdFrameCount, RawInputEvent::makeTouch( RawInputEventType::TouchUp, 0, x, y ), step._frameIndex );
            return {};
        }

        [[nodiscard]] static expected<void> prepareGamepadAxis( IAutomationStepContext& context, const AutomationStep& step )
        {
            AutomationRunner&                           runner = asRunner( context );
            const expected<AutomationGamepadAxisParams> read   = step.readProperties<AutomationGamepadAxisParams>();
            if ( read.has_value() == false )
                return unexpected( read.error() );
            const AutomationGamepadAxisParams& args = *read;
            // 가상 입력 세션의 패드는 끊긴 채 시작하고 끊긴 패드의 스틱은 입력 맵 · 가상 커서가 읽지 않는다 — 축을 내는 단계는 그 패드를 먼저 연결한다.
            runner._inputScript.addGamepadConnection( step._frameIndex, static_cast<uint8>( args._pad ) );
            runner._inputScript.addGamepadAxis( step._frameIndex, static_cast<uint16>( args._axis ), args._value, static_cast<uint8>( args._pad ) );
            return {};
        }

        [[nodiscard]] static expected<void> prepareText( IAutomationStepContext& context, const AutomationStep& step )
        {
            AutomationRunner&              runner = asRunner( context );
            const AutomationTextStepParams params = step.readValidatedProperties<AutomationTextStepParams>();
            // 조합 글은 한 조각으로 넣는다(시나리오의 조합은 음절 몇 개라 칸을 넘지 않는다 — 넘으면 페이로드가 글자 경계에서 자른다).
            runner._inputScript.addEvent( step._frameIndex, params._bComposition ? RawInputEvent::makeTextComposition( params._value, false ) : RawInputEvent::makeTextInput( params._value ) );
            return {};
        }

        /** @brief 붙잡는 동안 같은 프레임의 다른 단계가 여러 번 돌거나(입력 전 단계) 조건보다 먼저 돌지 않게, 기다림은 그 프레임에 혼자 둔다(순차 형식은 읽기가 자리를 나눈다 — 이것은 그 약속의 그물이다). */
        [[nodiscard]] static expected<void> prepareWaitUntil( IAutomationStepContext& context, const AutomationStep& step )
        {
            AutomationRunner&     runner     = asRunner( context );
            const AutomationStep* pOtherStep = runner._scenario.findOtherStepAtSameFrame( step );
            if ( pOtherStep != nullptr )
                return unexpected( Error{ Error::Type::InvalidArgument, "<WaitUntil> must be the only step at its frame - move the other step", pOtherStep->describe() } );
            return {};
        }

        // --- 실행(`AutomationStepFunction`): 씬 틱 뒤에 돈다 -------------------------------------------------------

        static bool runVariable( IAutomationStepContext& context, const AutomationStep& step )
        {
            AutomationRunner&              runner = asRunner( context );
            const AutomationVariableParams params = step.readValidatedProperties<AutomationVariableParams>();
            if ( engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().setValueFromString( params._name, params._value ) == false )
                runner.recordFailureFormat( step, "could not set %# to '%#'", params._name, params._value );
            return true;
        }

        /** @brief 판정기(`AutomationEvaluator`) 함수 @p TEvaluate 하나를 실행기를 문맥으로 부르는 단계입니다. */
        template <auto TEvaluate>
        static bool runEvaluator( IAutomationStepContext& context, const AutomationStep& step )
        {
            AutomationRunner& runner = asRunner( context );
            ( runner._evaluator.*TEvaluate )( runner, step );
            return true;
        }

        static bool runScreenshot( IAutomationStepContext& context, const AutomationStep& step )
        {
            AutomationRunner&                 runner = asRunner( context );
            const AutomationScreenshotParams& params = step.readValidatedProperties<AutomationScreenshotParams>();
            const AbsolutePath                path   = runner.resolveOutputPath( params._file );
            if ( path.empty() )
            {
                SW_LOG_ERROR_ID( "Automation.ScreenshotPathNotAbsolute", "Screenshot '%#' was not taken: the output path is not absolute", params._file );
                return true;
            }
            (void)FileUtil::tryRemoveFile( path ); // 지난 실행의 이미지를 읽지 않게 지운다
            // 렌더 정착 사진은 그 프레임의 측정값으로 노출을 맞춘다. 정착 조건의 노출 오차는 컷 뒤 0 에서 시작해 컷 뒤에 도착한 텍스처가 바꾼 목표를 보지 못하고,
            // 남은 적응량이 에셋 캐시 상태(앞 실행이 남긴 것)를 따라 사진마다 ±1~3 단계 갈렸다(유니티 HDRP 그래픽 테스트의 Fixed 노출 적응과 같은 자리).
            const PacketScreenshotExposure exposure = params._stability == AutomationScreenshotStability::Render ? PacketScreenshotExposure::Instant : PacketScreenshotExposure::AsDrawn;
            runner._run.requestScreenshot( PacketScreenshotRequest{ path, exposure } );
            return true;
        }

        static bool runExpectImagesDiffer( IAutomationStepContext& context, const AutomationStep& step )
        {
            asRunner( context )._evaluator.deferExpectImagesDiffer( step );
            return true;
        }

        /** @brief 종료 시한을 겁니다. @p bClose 면 창 닫기도 요청합니다(`CloseWindow`). 시한을 읽지 못하면(핫 리로드로 바뀐 단계) 오류로 끝나도록 false 입니다. */
        [[nodiscard]] static bool startExitDeadline( AutomationRunner& runner, const AutomationStep& step, bool bClose )
        {
            const Duration within = bClose ? step.readValidatedProperties<AutomationCloseWindowParams>()._within : step.readValidatedProperties<AutomationExpectExitWithinParams>()._within;
            // 종료 시한도 멈춘 루프를 잡는 그물이다(통과는 창이 닫힌 사건) — 다른 벽시계 시한처럼 기계 배율로 늘린다.
            runner._run._exitDeadline = MonotonicClock::now() + AutomationRunner::scaleWallTime( within );
            if ( bClose == false )
            {
                runner._run._expectedExitCode = step.readValidatedProperties<AutomationExpectExitWithinParams>()._exitCode;
                return true;
            }
            GenericWindow* pWindow = MainWindowSubsystem::findMainWindow();
            if ( pWindow == nullptr )
                runner.recordFailure( step, "there is no window to close" );
            else
                pWindow->forceClose();
            return true;
        }

        static bool runCloseWindow( IAutomationStepContext& context, const AutomationStep& step ) { return startExitDeadline( asRunner( context ), step, true ); }

        static bool runExpectExitWithin( IAutomationStepContext& context, const AutomationStep& step ) { return startExitDeadline( asRunner( context ), step, false ); }

        static bool runPass( IAutomationStepContext& context, const AutomationStep& /*step*/ )
        {
            AutomationRunner& runner = asRunner( context );
            runner._evaluator.evaluateDeferred( runner ); // 스크린샷 · 끝 차단 조건의 뒤의 일은 `holdPass` 가 다 끝난 뒤에 놓는다
            runner.finish( AutomationRunResult::passed() );
            return true;
        }

        /**
         * @brief 뒤의 일 - 요청한 스크린샷의 쓰기와 등록된 끝 차단 조건(`AutomationBlocker::findWaiting( Finish )`, 편집기 UI 캡처의 파일 쓰기) - 이 끝날 때까지 `<Pass/>` 를 붙잡습니다.
         *        미룬 `<ExpectImage>` 는 그 뒤 `runPass` 가 판정한다. 상한을 넘기면 실패로 적고 끝낸다.
         */
        static AutomationStepReadiness holdPass( IAutomationStepContext& context, const AutomationStep& step, InputSubsystem& input )
        {
            AutomationRunner&                       runner   = asRunner( context );
            const utf8*                             pBlocker = runner._run.hasPendingScreenshot() ? "Screenshot" : AutomationBlocker::findWaiting( AutomationBlockScope::Finish )._pName;
            fixed_string<constant::buffer::kMax256> waitingFor;
            if ( runner.isWaitingForDue() ) // 대기 까닭 글은 실행기가 글을 쓸 차례에만 짓는다 — 나머지 프레임은 앞 글이 남는다
                formatstring( waitingFor, "background work to finish before <Pass/> (%#)", pBlocker != nullptr ? pBlocker : "none" );
            const AutomationStepReadiness hold = runner.waitUntilReady( step, input, pBlocker == nullptr, AutomationTimeLimits::kMaxFinishWaitFrames, waitingFor.view() );
            runner._run._bFinishWaiting        = hold == AutomationStepReadiness::Wait;
            if ( hold == AutomationStepReadiness::Run && pBlocker != nullptr )
            {
                fixed_string<constant::buffer::kMax256> failure;
                formatstring( failure, "background work did not finish before the scenario ended (%#)", pBlocker );
                runner._evaluator.addFailure( step, failure.view(), AutomationFailureType::WaitTimeout );
            }
            return hold;
        }

        /** @brief `Fail` · `Skip` 의 `reason` 칸입니다. 적지 않았으면 단계 글 @p stepText 다. */
        static string readEndReason( const AutomationStep& step, string_view stepText )
        {
            string reason = step.readValidatedProperties<AutomationEndStepParams>()._reason;
            if ( reason.empty() )
                reason = string( stepText );
            return reason;
        }

        static bool runFail( IAutomationStepContext& context, const AutomationStep& step )
        {
            AutomationRunner& runner = asRunner( context );
            const string      reason = readEndReason( step, "<Fail/>" );
            runner.recordFailure( step, reason );
            runner.finish( AutomationRunResult::failed( AutomationFailureType::Assertion, reason, step.describe() ) );
            return true;
        }

        static bool runSkip( IAutomationStepContext& context, const AutomationStep& step )
        {
            asRunner( context ).finish( AutomationRunResult::skipped( readEndReason( step, "<Skip/>" ), false ) );
            return true;
        }

        /** @brief 감시 값이 0 이면 건너뛴다(장치 능력이 없다고 선언된 백엔드). 못 읽으면 실패다 — 읽지 못한 것을 능력 없음으로 짐작하지 않는다. */
        static bool runSkipUnless( IAutomationStepContext& context, const AutomationStep& step )
        {
            AutomationRunner&                runner = asRunner( context );
            const AutomationSkipUnlessParams params = step.readValidatedProperties<AutomationSkipUnlessParams>();
            AutomationWatchValue             value{};
            string                           message;
            if ( runner._evaluator.readWatchValue( context, params._watch, {}, {}, AutomationWatchText::Build, value, message ) == false || value._bText )
            {
                StringBuilder<constant::buffer::kMax256> reason;
                reason.appendFormat( "<SkipUnless> could not read a number: %#", message );
                runner.recordFailure( step, reason.view() );
                runner.finish( AutomationRunResult::failed( AutomationFailureType::Assertion, reason.view(), step.describe() ) );
                return true;
            }
            if ( value._number == 0.0 )
                runner.finish( AutomationRunResult::skipped( params._reason, false ) ); // reason 은 필수 칸이다
            return true;
        }

        // --- 차례(`AutomationStepReadinessFunction`) -------------------------------------------------------------------

        /** @brief 조건이 참이 될 때까지(또는 시한까지) 시나리오 시계를 붙잡습니다. 놓으면 단계는 끝난다(실행 함수가 없다). */
        static AutomationStepReadiness holdWaitUntil( IAutomationStepContext& context, const AutomationStep& step, InputSubsystem& input )
        {
            AutomationRunner& runner = asRunner( context );
            if ( runner.shouldHoldForCondition( step, input ) )
                return AutomationStepReadiness::Wait;
            runner._assetWaitPause.reset();
            return AutomationStepReadiness::Run;
        }

        /**
         * @brief 렌더러의 뷰 기록(TAA · 노출 · 지터 순번 — `IEngineRenderer::resetViewTargets`)을 버리고, 새 기록의 첫 프레임을 그린 때의 그린 프레임 수를 적습니다.
         * @details 렌더 정착 대기에서 에셋 일이 처음 0 이 된 프레임에 한 번 부른다. 그 전의 기록에는 텍스처 · PSO 를 기다리며 덜 그린 프레임이 남는데, 그 수는
         *          프로세스 안 캐시 상태(같은 에셋을 처음 쓰는가)에 따라 실행마다 다르다. 정착 조건(TAA 정지 프레임 · 지터 위상 0)은 버린 뒤부터 다시 세므로 사진의 기록은
         *          늘 "다 그린 프레임 N 장" 이다. 언리얼이 카메라 컷(`bCameraCut`)에서 `FSceneViewState` 기록을 버리는 자리이고, 시나리오가 손으로 넣던 `camera.cut` 과 같은 일이다.
         *          그리는 렌더러가 없으면 버릴 기록이 없다 — 기다릴 프레임 없이 지나간다.
         */
        static void restartViewHistory( AutomationStepTimeline& run )
        {
            IEngineRenderer* const    pEngineRenderer = engine::EngineScopeUtil::findSubsystem<IEngineRenderer>();
            const RenderThread* const pRenderThread   = pEngineRenderer != nullptr ? pEngineRenderer->findRenderThread() : nullptr;
            if ( pRenderThread == nullptr || pRenderThread->isAttached() == false )
            {
                run._historyRestartPresentedFrames = 0u;
                return;
            }
            // 받은 패킷을 다 그린 뒤 버린다(`EngineRenderer::resetViewTargets`). 그래서 이 프레임의 패킷이 새 기록의 첫 프레임이다.
            pEngineRenderer->resetViewTargets();
            run._historyRestartPresentedFrames = RenderPresentCounter::read() + 1u;
        }

        /**
         * @brief 렌더 정착: 화면 덮개(`AutomationBlocker::findWaiting( Capture )`: 로딩 화면 · 화면 페이드)가 걷히고, 에셋 일이 0 이고, 정착 조건(`AutomationBlocker::findWaiting( RenderStable )`:
         *        TAA 기록 · 노출 적응, 해당 없음은 막지 않는다)이 모두 설 때까지 붙잡습니다.
         * @return 섰으면 Run(이 프레임은 붙잡지 않고 붙잡기를 놓았다 — `waitUntilReady`), 아직이면 Hold, 정지 시한 · 벽시계 상한에 걸려 시나리오를 끝냈으면 Skip
         * @details 정지 시한은 그린 프레임(`RenderPresentCounter`)으로 센다. 장치를 다시 만드는 동안처럼 그리지 않는 프레임에는 조건이 나아갈 기회가 없다. 덮개와 에셋 일은 바깥 일(씬 로드 ·
         *          워커 로드)이라 진척을 세지 않고 벽시계 상한(`kMaxRenderStableWall`)만 본다. 페이드는 고정 프레임 시간 실행에서 프레임마다 같은 만큼 걷히므로(`FrameTimestep::advance` 가
         *          덮어쓴 시간을 실제 경과에도 쓴다) 덮개를 기다린 프레임 수는 실행마다 같다. 기다리는 동안 게임 시간을 멈추므로(`AutomationRunner::holdGameTimeUntilRenderStable`)
         *          게임이 옮기는 카메라 · 물체는 서 있고, TAA 는 같은 장면을 지터만 바꿔 쌓는다. 게임 시간 밖에서 움직이는 것이 있으면 TAA 조건의 진척(정지 프레임)이 0 에 머물러 정지 시한에 진다.
         *          움직임 자체(모션 벡터 · 잔상)를 찍는 사진은 `stability="Assets"` 로 찍는다. `<Screenshot stability="Render">` 와 `<WaitRenderStable/>` 가 같이 쓴다. 덮인 화면에서 값을 단언하거나
         *          `stability="None"` 사진 앞 자리를 잡으면 그 장면의 상태가 아니어서, 사진이 아닌 대기도 덮개를 기다린다.
         *          덮개가 걷히고 에셋 일이 처음 0 이 된 프레임에 뷰 기록을 새로 시작한다(`restartViewHistory`). 그래서 정착 조건이 세는 기록에는 다 그린 프레임만 든다.
         *          게임 시간은 정지를 건 다음 프레임부터 선다. 첫 프레임에 이미 에셋 일이 0 이어도 한 프레임 뒤에 새로 시작해, 새 기록의 첫 프레임은 늘 멈춘 장면이다.
         */
        static AutomationStepReadiness holdForRenderStable( AutomationRunner& runner, const AutomationStep& step, InputSubsystem& input )
        {
            const AutomationRunPolicy* pPolicy = runner.loadRunPolicy( step );
            if ( pPolicy == nullptr )
                return AutomationStepReadiness::Skip;
            const bool bGameTimeStopped = runner._renderStablePause.isActive(); // 앞 프레임에 건 정지만 이 프레임에 듣는다
            runner.holdGameTimeUntilRenderStable();                             // 기다리는 동안 장면은 단계를 적은 순간에 서고 렌더만 돈다 — 놓는 쪽은 `holdWaitRenderStable` · 사진 전달
            runner.finishAppearDither();                                        // 멈춘 게임 시간(경과 0 인 도착 단계)으로는 등장 디더가 끝나지 않아 에셋 일이 0 이 되지 않는다
            GameObjectManager* const                  pManager        = runner.findActiveObjectManager();
            AutomationStepTimeline&                   run             = runner._run;
            const uint32                              pendingJobCount = AutomationBlocker::countPendingCaptureJobs( pManager );
            const AutomationBlocker::WaitingCondition cover           = AutomationBlocker::findWaiting( AutomationBlockScope::Capture );
            const bool                                bNothingPending = pendingJobCount == 0 && cover.isWaiting() == false;
            const bool                                bCanRestart     = bNothingPending && bGameTimeStopped;
            if ( bCanRestart && run._historyRestartPresentedFrames.has_value() == false )
                restartViewHistory( run );
            const uint64 presentedFrames = RenderPresentCounter::read();
            // 새 기록의 첫 프레임을 그리기 전에는 정착 값이 버리기 전 기록의 것이다 — 그 값으로 놓지 않는다.
            const bool                                bRestartPending = run._historyRestartPresentedFrames.has_value() ? presentedFrames < *run._historyRestartPresentedFrames : bNothingPending;
            const AutomationBlocker::WaitingCondition condition       = cover.isWaiting() ? cover : AutomationBlocker::findWaiting( AutomationBlockScope::RenderStable );
            const bool                                bStable         = pendingJobCount == 0 && bRestartPending == false && condition.isWaiting() == false;
            if ( bStable )
            {
                run._stabilityStallClock.reset();
                run._historyRestartPresentedFrames.reset();                                   // 다음 정착 대기가 다시 새로 시작한다
                return runner.waitUntilReady( step, input, true, 0, "the render to settle" ); // 놓는다 — 붙잡은 프레임 수를 남기고 0 으로 되돌린다
            }
            if ( presentedFrames != run._stabilityPresentedFrames )
            {
                run._stabilityPresentedFrames = presentedFrames;
                // 덮개 · 에셋 일 · 기록을 버린 프레임의 렌더 큐는 바깥 일이라 정지 시한을 세지 않는다(위 설명).
                (void)run._stabilityStallClock.advance( pendingJobCount > 0 || cover.isWaiting() || bRestartPending ? nullptr : condition._pName, condition._progress );
            }
            // 정착을 기다리는 프레임마다 도는 길이라 글을 복사하지 않는다 — 모두 정적 글이다(`condition._pName` 은 차단 조건 등록의 이름).
            const string_view conditionName = cover.isWaiting() || ( bRestartPending == false && condition.isWaiting() ) ? string_view{ condition._pName }
                                                                                                                         : string_view{ bRestartPending ? "ViewHistoryRestart" : AutomationBlocker::kPendingCaptureWatch };
            if ( run._stabilityStallClock.getUnchangedCount() >= pPolicy->_stallFrames )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "the render did not settle - %# made no progress for %# drawn frame(s): %#", conditionName, run._stabilityStallClock.getUnchangedCount(),
                                          condition._pWhat != nullptr ? condition._pWhat : "" );
                runner.giveUpWait( step, AutomationFailureType::WaitStalled, conditionName, textBuilder.view() );
                return AutomationStepReadiness::Skip;
            }
            // 대기 까닭 글은 실행기가 글을 쓸 차례(`isWaitingForDue`)와 시한이 나 실패 문구가 쓸 때만 짓는다 — 나머지 프레임은 앞 글이 남는다.
            StringBuilder<constant::buffer::kMax256> waitingForBuilder;
            const auto                               describeWaiting = [&]() -> string_view
            {
                if ( cover.isWaiting() )
                    waitingForBuilder.appendFormat( "the render to settle (covered by %#)", cover._pName );
                else if ( pendingJobCount > 0 )
                    waitingForBuilder.appendFormat( "the render to settle (%# asset job(s) pending)", pendingJobCount );
                else if ( bRestartPending )
                    waitingForBuilder.append( "the render to settle (the view history restarted - waiting for its first drawn frame)" );
                else
                    waitingForBuilder.appendFormat( "the render to settle (%#: %#, progress %#)", conditionName, condition._pWhat != nullptr ? condition._pWhat : "", condition._progress );
                return waitingForBuilder.view();
            };
            const AutomationStepReadiness hold = runner.waitUntilReadyWithin( step, input, false, AutomationTimeLimits::kMaxRenderStableWall, runner.isWaitingForDue() ? describeWaiting() : string_view{} );
            if ( hold == AutomationStepReadiness::Wait )
                return hold;
            StringBuilder<constant::buffer::kMax256> reason;
            reason.appendFormat( "the render did not settle within its wall-clock limit - waited for %#", waitingForBuilder.view().empty() ? describeWaiting() : waitingForBuilder.view() );
            runner.giveUpWait( step, AutomationFailureType::WaitTimeout, conditionName, reason.view() );
            return AutomationStepReadiness::Skip;
        }

        /** @brief 같은 시나리오 프레임에 @p step 보다 앞에 적힌 단계가 있으면 true 입니다 — 그 단계는 이 엔진 프레임에 먼저 돌았다. */
        [[nodiscard]] static bool hasEarlierStepInItsFrame( const AutomationRunner& runner, const AutomationStep& step )
        {
            for ( const AutomationStep& other : runner._scenario.getSteps() )
            {
                const bool bSameFrameOther = &other != &step && other._frameIndex == step._frameIndex;
                if ( bSameFrameOther && other._orderInFile < step._orderInFile )
                    return true;
            }
            return false;
        }

        /** @brief `holdScreenshot` 가 붙잡는 동안 든 상태입니다 — 단계의 `stability` 칸. */
        struct ScreenshotHoldState final : IAutomationStepState
        {
            AutomationScreenshotStability _stability;

            explicit ScreenshotHoldState( AutomationScreenshotStability stability )
                : _stability{ stability }
            {
            }
        };

        /**
         * @brief 사진 앞에서 화면이 자리 잡을 때까지 스크린샷을 미룹니다(`stability` — `AutomationScreenshotStability`).
         *        `Render`(기본)는 먼저 렌더 정착(`holdForRenderStable`)을 기다리고, 선 프레임을 하나 붙잡은 뒤 화면 덮개 · 에셋 일 · 뒤 프레임을 기다린다 — 옛
         *        정착 감시 값 `<WaitUntil>` 뒤의 `<Screenshot>` 과 같은 프레임에 찍는다(그 대기는 제 프레임을 혼자 가졌고 사진은 다음 프레임에 돌았다).
         *        `Assets` 는 화면 덮개 · 에셋 일 · 뒤 프레임만, `None` 은 화면 덮개만 기다린다. 어느 대기든 시한 · 정지 시한에 걸리면 시나리오를 끝낸다(`AutomationRunner::giveUpWait`).
         * @details 메시 · 텍스처는 워커가 읽고 페이드는 실제 시간으로 걷힌다 — 첫 프레임을 찍으면 빈 메시 · 로드 중 회색 · 어두운 화면이 찍힌다. 시나리오마다 기다림을 적지 않고 찍는 단계가 기다린다.
         *          기다리는 동안은 `WaitUntil` 처럼 시나리오 시계를 붙잡는다 — 세면 뒤 단계의 프레임이 지나 버려 사진을 요청한 프레임에 한꺼번에 돌고,
         *          그 변화(순간이동 · 변수)가 다음 패킷이 찍는 사진에 들어간다. 상용 엔진 비교: 언리얼 스크린샷 기능 테스트는 흔들리는 기능을 끄고 지연 뒤 찍는다 — 여기서는 끄지 않고 정착을 기다린다.
         */
        static AutomationStepReadiness holdScreenshot( IAutomationStepContext& context, const AutomationStep& step, InputSubsystem& input )
        {
            AutomationRunner& runner = asRunner( context );
            // 정착을 기다리는 프레임마다 도는 길이라 단계 칸 전체(파일 · 영역 글 …)를 다시 읽지 않는다 — 붙잡는 동안 정착 방식만 단계 상태에 든다.
            ScreenshotHoldState* pState = static_cast<ScreenshotHoldState*>( runner.findHeldStepState( step ) );
            if ( pState == nullptr )
                pState = static_cast<ScreenshotHoldState*>( &runner.setHeldStepState( step, make_unique<ScreenshotHoldState>( step.readValidatedProperties<AutomationScreenshotParams>()._stability ) ) );
            const AutomationScreenshotStability stability = pState->_stability; // 아래 `waitUntilReady` 가 놓으면 상태가 지워지므로 값으로 복사한다
            AutomationStepTimeline&             run       = runner._run;
            if ( stability == AutomationScreenshotStability::Render && run._stableHoldFrame == AutomationStepTimeline::kNotStable )
            {
                // 같은 프레임에 앞 단계가 있으면 첫 프레임은 보지 않고 붙잡는다 — 옛 대기 단계는 제 프레임을 혼자 가져(`AutomationScenario` 의 프레임 배정) 앞 단계 다음 프레임부터 봤다.
                if ( run._holdFrameCount == 0 && hasEarlierStepInItsFrame( runner, step ) )
                    return runner.waitUntilReady( step, input, false, UINT32_MAX, "the render to settle (the step before it in this frame runs first)" );
                const AutomationStepReadiness stableHold = holdForRenderStable( runner, step, input );
                if ( stableHold != AutomationStepReadiness::Run )
                    return stableHold;
                // 선 프레임은 붙잡는다 — 다음 프레임부터 덮개 · 뒤 프레임을 센다(옛 대기 단계가 놓인 뒤 사진 단계가 다음 프레임에 돌던 것과 같은 프레임에 찍는다).
                run._stableHoldFrame = run._holdFrameCount;
                return runner.waitUntilReady( step, input, false, UINT32_MAX, "the screen to settle before the screenshot (the render settled - trailing frames)" );
            }
            const AutomationBlocker::WaitingCondition cover = AutomationBlocker::findWaiting( AutomationBlockScope::Capture );
            // `None` 도 덮개(로딩 화면 · 화면 페이드)는 기다린다. 덮인 화면은 그 프레임의 그림이 아니어서, LoadScene 바로 뒤 사진이 검은 페이드를 찍었다.
            // 에셋 일 · 뒤 프레임은 세지 않는다. 페이드는 고정 프레임 시간 실행에서 프레임마다 같은 만큼 걷히므로 기다린 프레임 수도 실행마다 같다.
            const bool bNone           = stability == AutomationScreenshotStability::None;
            const bool bStable         = bNone ? cover.isWaiting() == false : AutomationBlocker::isReadyForCapture( runner.findActiveObjectManager() );
            run._assetStableFrameCount = bStable ? run._assetStableFrameCount + 1 : 0;
            const bool bReady          = bNone ? bStable : run._assetStableFrameCount > kAssetStabilityTrailFrames;
            // 덮개 · 에셋 일의 시한은 렌더 정착이 선 뒤부터 센다(정착을 기다린 프레임은 그 대기의 몫이다).
            const uint32 firstFrame = run._stableHoldFrame == AutomationStepTimeline::kNotStable ? 0u : run._stableHoldFrame + 1u;
            // 대기 까닭 글은 실행기가 글을 쓸 차례(`isWaitingForDue`)에만 짓는다 — 나머지 프레임은 앞 글이 남는다. 놓이는 길은 글을 쓰지 않는다.
            fixed_string<constant::buffer::kMax256> waitingFor;
            if ( runner.isWaitingForDue() )
            {
                if ( cover.isWaiting() )
                    formatstring( waitingFor, "the screen to settle before the screenshot (covered by %#)", cover._pName );
                else
                    formatstring( waitingFor, "the screen to settle before the screenshot (%#)", bStable ? "trailing frames" : "assets pending" );
            }
            const AutomationStepReadiness hold = runner.waitUntilReady( step, input, bReady, firstFrame + AutomationTimeLimits::kMaxAssetStabilityFrames, waitingFor.view() );
            if ( hold == AutomationStepReadiness::Wait )
                return hold;
            if ( bReady == false )
            {
                fixed_string<constant::buffer::kMax256> reason;
                if ( cover.isWaiting() )
                    formatstring( reason, "the screen did not settle before the screenshot was due (still covered by %#)", cover._pName );
                else
                    formatstring( reason, "assets were still loading when the screenshot was due (%# never reached 0)", AutomationBlocker::kPendingCaptureWatch );
                runner.giveUpWait( step, AutomationFailureType::WaitTimeout, cover.isWaiting() ? cover._pName : AutomationBlocker::kPendingCaptureWatch, reason.view() );
                return AutomationStepReadiness::Skip;
            }
            run.clearScreenshotStability();
            return hold;
        }

        /** @brief `<WaitRenderStable/>` — 화면 덮개와 렌더 정착(`holdForRenderStable`, 사진 `stability="Render"` 와 같은 대기)을 기다립니다. 사진이 아닌 단계(백엔드 교체 · 창 크기 · 값 단언) 앞이나 프레임이 정해진 사진(`stability="None"`) 앞에 둔다. */
        static AutomationStepReadiness holdWaitRenderStable( IAutomationStepContext& context, const AutomationStep& step, InputSubsystem& input )
        {
            AutomationRunner& runner = asRunner( context );
            // 바로 뒤 단계(기본 `<Screenshot>`)가 렌더 정착을 다시 기다리면 여기서는 기다리지 않는다. 뒤 단계가 뷰 기록을 새로 시작해(`restartViewHistory`) 덮개 · 에셋 일 · 정착 조건을
            // 처음부터 다시 보므로 이 대기가 그린 프레임은 버려진다(사진마다 같은 정착을 두 번 그렸다). 단계의 프레임은 그대로라 앞 단계의 변경은 전과 같은 수의 틱을 받는다.
            // 차례 함수는 `_nextStepIndex` 의 단계로 불린다(`AutomationRunner::onFrameEnd`).
            if ( runner._scenario.isFollowedByRenderStableStep( runner._run._nextStepIndex ) )
                return AutomationStepReadiness::Run;
            const AutomationStepReadiness hold = holdForRenderStable( runner, step, input );
            if ( hold != AutomationStepReadiness::Wait )
                runner._renderStablePause.reset(); // 뒤 단계는 다음 프레임부터 흐르는 시간에서 돈다
            return hold;
        }
    };

    // 엔진 단계입니다. 다른 모듈의 단계와 같은 레지스트리에 올라, 같은 이름의 등록은 중복으로 거절됩니다.
    SW_AUTOMATION_STEP( runnerPress, "Press", nullptr, AutomationStepSchema::of<AutomationSlotParams>( &AutomationRunnerEngineSteps::validateSlot ), AutomationStepDesc{}.withPrepare( &AutomationRunnerEngineSteps::preparePress ), Simulation );
    SW_AUTOMATION_STEP( runnerRelease, "Release", nullptr, AutomationStepSchema::of<AutomationSlotParams>( &AutomationRunnerEngineSteps::validateSlot ), AutomationStepDesc{}.withPrepare( &AutomationRunnerEngineSteps::prepareRelease ), Simulation );
    SW_AUTOMATION_STEP( runnerTap, "Tap", nullptr, AutomationStepSchema::of<AutomationSlotStepParams>( &AutomationRunnerEngineSteps::validateSlot ), AutomationStepDesc{}.withPrepare( &AutomationRunnerEngineSteps::prepareTap ).withPressDuration(), Simulation );
    SW_AUTOMATION_STEP( runnerMouseDelta, "MouseDelta", nullptr, AutomationStepSchema::of<AutomationAxisPairParams>(), AutomationStepDesc{}.withPrepare( &AutomationRunnerEngineSteps::prepareMouseDelta ), Simulation );
    SW_AUTOMATION_STEP( runnerWheel, "Wheel", nullptr, AutomationStepSchema::of<AutomationAxisPairParams>(), AutomationStepDesc{}.withPrepare( &AutomationRunnerEngineSteps::prepareWheel ), Simulation );
    SW_AUTOMATION_STEP( runnerMousePosition, "MousePosition", nullptr, AutomationStepSchema::of<AutomationMousePositionParams>(), AutomationStepDesc{}.withPrepare( &AutomationRunnerEngineSteps::prepareMousePosition ), Simulation );
    SW_AUTOMATION_STEP( runnerTouch, "Touch", nullptr, AutomationStepSchema::of<AutomationTouchParams>(), AutomationStepDesc{}.withPrepare( &AutomationRunnerEngineSteps::prepareTouch ), Simulation );
    SW_AUTOMATION_STEP( runnerGamepadAxis, "GamepadAxis", nullptr, AutomationStepSchema::of<AutomationGamepadAxisParams>(), AutomationStepDesc{}.withPrepare( &AutomationRunnerEngineSteps::prepareGamepadAxis ), Simulation );
    SW_AUTOMATION_STEP( runnerText, "Text", nullptr, AutomationStepSchema::of<AutomationTextStepParams>(), AutomationStepDesc{}.withPrepare( &AutomationRunnerEngineSteps::prepareText ), Simulation );
    SW_AUTOMATION_STEP( runnerVariable, "Variable", &AutomationRunnerEngineSteps::runVariable, AutomationStepSchema::of<AutomationVariableParams>( &AutomationRunnerEngineSteps::validateVariable ), AutomationStepDesc{}.withReference( AutomationStepReference::GlobalVariable ), Simulation );
    SW_AUTOMATION_QUERY_WATCH( runnerGlobalVariable, "GlobalVariable.Value", "Value of the global variable named by key (a number for int and float variables, the enumerator name for enums, text otherwise)",
                               &AutomationRunnerEngineSteps::tryGetGlobalVariableValue, false, true, Simulation );
    SW_AUTOMATION_STEP( runnerExpect, "Expect", &AutomationRunnerEngineSteps::runEvaluator<&AutomationEvaluator::runExpect>, AutomationStepSchema::of<AutomationExpectParams>( &AutomationRunnerEngineSteps::validateExpect ), AutomationStepDesc{}.withReadOnly(), Simulation );
    SW_AUTOMATION_STEP( runnerWaitUntil, "WaitUntil", nullptr, AutomationStepSchema::of<AutomationWaitUntilParams>( &AutomationRunnerEngineSteps::validateWaitUntil ),
                        AutomationStepDesc{}.withPrepare( &AutomationRunnerEngineSteps::prepareWaitUntil ).withStepReadiness( &AutomationRunnerEngineSteps::holdWaitUntil ).withDeclaredWait( &AutomationRunnerEngineSteps::findDeclaredWait ), Simulation );
    SW_AUTOMATION_STEP( runnerExpectVisited, "ExpectVisited", &AutomationRunnerEngineSteps::runEvaluator<&AutomationEvaluator::runExpectVisited>, AutomationStepSchema::of<AutomationExpectVisitedParams>( &AutomationRunnerEngineSteps::validateExpectVisited ), AutomationStepDesc{}.withReadOnly().withFrameHistory(), Simulation );
    SW_AUTOMATION_STEP( runnerRecord, "Record", &AutomationRunnerEngineSteps::runEvaluator<&AutomationEvaluator::runRecord>, AutomationStepSchema::of<AutomationRecordParams>( &AutomationRunnerEngineSteps::validateRecord ), AutomationStepDesc{}.withReadOnly().withBackendEvaluation( AutomationBackendEvaluation::CrossCheck ), Simulation );
    SW_AUTOMATION_STEP( runnerStore, "Store", &AutomationRunnerEngineSteps::runEvaluator<&AutomationEvaluator::runStore>, AutomationStepSchema::of<AutomationStoreParams>( &AutomationRunnerEngineSteps::validateStore ), AutomationStepDesc{}.withReadOnly(), Simulation );
    SW_AUTOMATION_STEP( runnerExpectLog, "ExpectLog", &AutomationRunnerEngineSteps::runEvaluator<&AutomationEvaluator::runExpectLog>, AutomationStepSchema::of<AutomationExpectLogParams>( &AutomationRunnerEngineSteps::validateExpectLog ),
                        AutomationStepDesc{}.withReadOnly().withLogDeclaration( &AutomationRunnerEngineSteps::findDeclaredLog ), Simulation );
    SW_AUTOMATION_STEP( runnerScreenshot, "Screenshot", &AutomationRunnerEngineSteps::runScreenshot, AutomationStepSchema::of<AutomationScreenshotParams>(),
                        AutomationStepDesc{}.withReadOnly().withStepReadiness( &AutomationRunnerEngineSteps::holdScreenshot ).withRenderStableWait( &AutomationRunnerEngineSteps::needsRenderStableForScreenshot ).withImageOutput(), Render );
    SW_AUTOMATION_STEP( runnerWaitRenderStable, "WaitRenderStable", nullptr, AutomationStepSchema::of<AutomationNoParams>(),
                        AutomationStepDesc{}.withPrepare( &AutomationRunnerEngineSteps::prepareWaitUntil ).withStepReadiness( &AutomationRunnerEngineSteps::holdWaitRenderStable ).withRenderStableWait( &AutomationRunnerEngineSteps::needsRenderStableAlways ), Render );
    SW_AUTOMATION_STEP( runnerExpectImage, "ExpectImage", &AutomationRunnerEngineSteps::runEvaluator<&AutomationEvaluator::deferExpectImage>, AutomationStepSchema::of<AutomationExpectImageParams>( &AutomationRunnerEngineSteps::validateExpectImage ), AutomationStepDesc{}.withReadOnly().withBackendEvaluation( AutomationBackendEvaluation::EveryBackend ), Simulation );
    SW_AUTOMATION_STEP( runnerExpectImagesDiffer, "ExpectImagesDiffer", &AutomationRunnerEngineSteps::runExpectImagesDiffer, AutomationStepSchema::of<AutomationExpectImagesDifferParams>( &AutomationRunnerEngineSteps::validateExpectImagesDiffer ), AutomationStepDesc{}.withReadOnly().withImageComparison().withBackendEvaluation( AutomationBackendEvaluation::EveryBackend ), Simulation );
    SW_AUTOMATION_STEP( runnerCloseWindow, "CloseWindow", &AutomationRunnerEngineSteps::runCloseWindow, AutomationStepSchema::of<AutomationCloseWindowParams>(), AutomationStepDesc{}, Simulation );
    SW_AUTOMATION_STEP( runnerExpectExitWithin, "ExpectExitWithin", &AutomationRunnerEngineSteps::runExpectExitWithin, AutomationStepSchema::of<AutomationExpectExitWithinParams>(), AutomationStepDesc{}.withPassEnd(), Simulation );
    SW_AUTOMATION_STEP( runnerPass, "Pass", &AutomationRunnerEngineSteps::runPass, AutomationStepSchema::of<AutomationNoParams>(), AutomationStepDesc{}.withStepReadiness( &AutomationRunnerEngineSteps::holdPass ).withPassEnd(), Simulation );
    SW_AUTOMATION_STEP( runnerFail, "Fail", &AutomationRunnerEngineSteps::runFail, AutomationStepSchema::of<AutomationEndStepParams>(), AutomationStepDesc{}, Simulation );
    SW_AUTOMATION_STEP( runnerSkip, "Skip", &AutomationRunnerEngineSteps::runSkip, AutomationStepSchema::of<AutomationEndStepParams>(), AutomationStepDesc{}, Simulation );
    SW_AUTOMATION_STEP( runnerSkipUnless, "SkipUnless", &AutomationRunnerEngineSteps::runSkipUnless, AutomationStepSchema::of<AutomationSkipUnlessParams>(), AutomationStepDesc{}.withReadOnly(), Simulation );
} // namespace sw

#include "AutomationRunnerSteps.cpp.gen.inl"
