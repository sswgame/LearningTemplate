/**
 * @file ActionAutomationSteps.cpp
 * @brief 자동화 시나리오의 입력 맵 액션 단계(`Action`, `ActionPress`, `ActionRelease`, `ActionAxis`)를 정의합니다. 단계는 이 .cpp 의 정적 등록자가 등록합니다(Shipping 은 Engine 을 통째로 링크한다 — `sw_link_whole_archive`).
 * @details 액션 이름을 시작 프레임의 통합 입력 맵(`InputSubsystem::getInputMap`)에서 바인딩으로 풀어 그 키 · 버튼 · 스틱을 가상 입력으로 낸다.
 *          그래서 트리거(Hold · DoubleTap · Tap), 레이어, UI 입력 소비가 사람의 입력과 같은 길을 지난다. 키 배치를 바꿔도 시나리오는 그대로다.
 *          언리얼 Enhanced Input 의 `InjectInputForAction` 이 값을 바로 넣는 것과 달리 장치 층에서 내므로 트리거 결함까지 잡는다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationScenario.h"
#include "Dev/Engine/Automation/AutomationStepParams.h"
#include "Dev/Engine/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Automation/IAutomationStepContext.h"

#include "Engine/Input/IInputDevice.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Input/Map/InputMap.h"
#include "Engine/Input/RawInputEvent.h"
#include "Engine/Input/Virtual/VirtualInputScript.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct AutomationActionStepsInternal
        {
            /** @brief 왼쪽 · 오른쪽 스틱의 X 축 번호입니다(Y 는 그다음 — `GamepadDevice::setAxis`). */
            static constexpr uint16 kLeftStickAxisX  = 0;
            static constexpr uint16 kRightStickAxisX = 2;

            /** @brief 누르는 길이 · 축 값을 내는 길이를 적지 않았을 때의 프레임 수입니다. */
            static constexpr uint32 kDefaultHoldFrames = 1;
            /** @brief `device` 속성이 고른 장치입니다. 없으면 아무 장치나 받습니다. */
            struct DeviceFilter
            {
                bool            _bAny{ true };                      ///< 장치를 고르지 않았다
                InputDeviceKind _kind{ InputDeviceKind::Keyboard }; ///< `_bAny` 가 거짓일 때 고른 장치
            };

            /** @brief 스키마의 장치를 입력 장치 고르기로 바꿉니다. */
            static DeviceFilter makeDeviceFilter( AutomationActionDevice device )
            {
                DeviceFilter filter{};
                filter._bAny = device == AutomationActionDevice::Any;
                if ( device == AutomationActionDevice::Keyboard )
                    filter._kind = InputDeviceKind::Keyboard;
                else if ( device == AutomationActionDevice::Mouse )
                    filter._kind = InputDeviceKind::Mouse;
                else if ( device == AutomationActionDevice::Gamepad )
                    filter._kind = InputDeviceKind::Gamepad;
                return filter;
            }

            /** @brief 프레임과 초를 함께 적었으면 두 속성 이름이 대상인 오류입니다. */
            [[nodiscard]] static expected<void> validateDurationChoice( const optional<uint32>& frames, const optional<Duration>& gameTime, const utf8* pFramesName, const utf8* pSecondsName )
            {
                if ( frames.has_value() == false || gameTime.has_value() == false )
                    return {};
                return unexpected( Error{ ErrorKind::InvalidArgument, "give the frames or the seconds, not both", pFramesName }.appendDetail( " / " ).appendDetail( pSecondsName ) );
            }

            /** @brief 길이를 프레임으로 냅니다 — 적은 쪽(초는 시나리오 고정 프레임 시간으로 바꾼다), 둘 다 없으면 @p defaultFrames 입니다. */
            static uint32 resolveDuration( const IAutomationStepContext& runner, const optional<uint32>& frames, const optional<Duration>& gameTime, uint32 defaultFrames )
            {
                if ( gameTime.has_value() )
                    return runner.convertToFrames( *gameTime );
                return frames.value_or( defaultFrames );
            }

            static expected<void> validateAction( const AutomationStep& step )
            {
                return step.readProperties<AutomationActionParams>().and_then( []( const AutomationActionParams& params )
                { return validateDurationChoice( params._hold, params._holdTime, "hold", "holdTime" ).and_then( [&]()
                  { return validateDurationChoice( params._interval, params._intervalTime, "interval", "intervalTime" ); } ); } );
            }

            static expected<void> validateAxis( const AutomationStep& step )
            {
                return step.readProperties<AutomationActionAxisParams>().and_then( []( const AutomationActionAxisParams& params )
                { return validateDurationChoice( params._frames, params._holdTime, "frames", "holdTime" ); } );
            }

            /**
             * @brief 액션의 바인딩 중 @p pAccept 가 받고 @p device 에 맞는 첫 것을 찾습니다(바인딩 순서 — 입력 맵 파일의 순서). 액션이 없거나 받을 바인딩이 없으면 그 이유입니다(값은 nullptr 이 아니다).
             * @details 바인딩은 시작 프레임의 맵에서 찾는다. 게임이 맵을 다시 읽어도 단계가 이미 낸 이벤트는 그대로다.
             */
            static expected<const ActionBinding*> findBinding( IAutomationStepContext& runner, const string& name, AutomationActionDevice deviceChoice, bool ( *pAccept )( const ActionBinding& ),
                                                               const utf8* pWhat )
            {
                const InputSubsystem* pInput = runner.getInputManager();
                const DeviceFilter    device = makeDeviceFilter( deviceChoice );
                if ( pInput == nullptr )
                    return unexpected( Error{ ErrorKind::Unsupported, "there is no input manager" } );
                const InputMap&     inputMap = pInput->getInputMap();
                const hashed_string action( name );
                if ( inputMap.hasAction( action ) == false )
                    return unexpected( Error{ ErrorKind::NotFound, "the input map has no such action", name } );
                const uint32 bindingCount = inputMap.getBindingCount( action );
                for ( uint32 bindIndex = 0; bindIndex < bindingCount; ++bindIndex )
                {
                    const ActionBinding* pBinding = inputMap.getBinding( action, bindIndex );
                    const bool           bUsable  = pBinding != nullptr && pAccept( *pBinding ) && ( device._bAny || pBinding->getDeviceKind() == device._kind );
                    if ( bUsable )
                        return pBinding;
                }
                Error error{ ErrorKind::NotFound, "the action has no binding of that kind", name };
                error.appendDetail( ": " ).appendDetail( pWhat );
                if ( device._bAny == false )
                    error.appendDetail( " on " ).appendDetail( getEnumName( deviceChoice ) );
                return unexpected( error );
            }

            /** @brief 누를 수 있는 슬롯 하나(키 · 마우스 단추 · 패드 단추)인 바인딩입니다. */
            static bool isButtonBinding( const ActionBinding& binding ) { return binding._kind == BindingKind::SingleSlot; }

            /** @brief 축 값을 낼 수 있는 바인딩(합성 축 · 스틱 · 마우스 이동)입니다. */
            static bool isAxisBinding( const ActionBinding& binding )
            {
                const bool bComposite = binding._kind == BindingKind::Axis1DComposite || binding._kind == BindingKind::Vector2DComposite;
                return bComposite || binding._kind == BindingKind::GamepadStick2D || binding._kind == BindingKind::MouseDelta2D;
            }

            [[nodiscard]] static expected<void> prepareAction( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const AutomationActionParams         params  = step.readValidatedProperties<AutomationActionParams>();
                const expected<const ActionBinding*> binding = findBinding( runner, params._name, params._device, &isButtonBinding, "single button" );
                if ( binding.has_value() == false )
                    return unexpected( binding.error() );
                const ActionBinding* pBinding       = *binding;
                const uint32         holdFrames     = resolveDuration( runner, params._hold, params._holdTime, kDefaultHoldFrames );
                const uint32         intervalFrames = resolveDuration( runner, params._interval, params._intervalTime, holdFrames + 1 ); // 적지 않으면 떼고 한 프레임 뒤 다시 누른다
                if ( params._count > 1 && intervalFrames <= holdFrames )
                {
                    StringBuilder<constant::buffer::kMax64> framesBuilder;
                    framesBuilder.appendFormat( "interval %# frames, hold %# frames", intervalFrames, holdFrames );
                    return unexpected( Error{ ErrorKind::InvalidArgument, "interval must be longer than hold to press again", framesBuilder.view() } );
                }
                connectGamepad( runner.getInputScript(), step._frameIndex, pBinding->_arrSlot[0] );
                for ( uint32 pressIndex = 0; pressIndex < params._count; ++pressIndex )
                {
                    if ( runner.getInputScript().addTap( step._frameIndex + pressIndex * intervalFrames, pBinding->_arrSlot[0], holdFrames ) == false )
                        return unexpected( Error{ ErrorKind::Unsupported, "the slot cannot be pressed", InputSlot::toText( pBinding->_arrSlot[0] ) } );
                }
                return {};
            }

            [[nodiscard]] static expected<void> preparePress( IAutomationStepContext& runner, const AutomationStep& step ) { return prepareButtonEdge( runner, step, true ); }

            [[nodiscard]] static expected<void> prepareRelease( IAutomationStepContext& runner, const AutomationStep& step ) { return prepareButtonEdge( runner, step, false ); }

            /** @brief `ActionPress`(@p bPressed) · `ActionRelease` 의 몸통입니다. */
            [[nodiscard]] static expected<void> prepareButtonEdge( IAutomationStepContext& runner, const AutomationStep& step, bool bPressed )
            {
                const AutomationActionButtonParams   params  = step.readValidatedProperties<AutomationActionButtonParams>();
                const expected<const ActionBinding*> binding = findBinding( runner, params._name, params._device, &isButtonBinding, "single button" );
                if ( binding.has_value() == false )
                    return unexpected( binding.error() );
                const ActionBinding* pBinding = *binding;
                connectGamepad( runner.getInputScript(), step._frameIndex, pBinding->_arrSlot[0] );
                if ( runner.getInputScript().addSlot( step._frameIndex, pBinding->_arrSlot[0], bPressed ) )
                    return {};
                return unexpected( Error{ ErrorKind::Unsupported, "the slot cannot be pressed", InputSlot::toText( pBinding->_arrSlot[0] ) } );
            }

            /** @brief 슬롯이 패드 단추면 그 패드를 먼저 연결합니다(`VirtualInputScript::addGamepadConnection`). */
            static void connectGamepad( VirtualInputScript& script, uint32 frameIndex, const InputSlot& slot )
            {
                if ( slot._deviceKind == InputDeviceKind::Gamepad )
                    script.addGamepadConnection( frameIndex, slot._deviceIndex );
            }

            /** @brief 디지털 슬롯 하나를 @p frames 동안 누릅니다. */
            [[nodiscard]] static bool holdSlot( VirtualInputScript& script, uint32 frameIndex, const InputSlot& slot, uint32 frames )
            {
                return script.addTap( frameIndex, slot, frames ); // 떼기는 구간의 끝이다 — 조건 대기가 시계를 멈춰도 제 프레임에 뗀다
            }

            /**
             * @brief 축 값을 @p frames 동안 냅니다. 스틱은 그 값 그대로, 합성 축은 부호의 방향 키(크기는 1), 마우스 이동은 프레임마다 그 픽셀만큼입니다.
             * @details 합성 축 값의 크기가 1 이 아니어도 키는 켜고 끄는 것뿐이다 — 아날로그 크기가 필요하면 `device="Gamepad"` 로 스틱을 고른다.
             */
            [[nodiscard]] static expected<void> prepareAxis( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const AutomationActionAxisParams     params  = step.readValidatedProperties<AutomationActionAxisParams>();
                const expected<const ActionBinding*> binding = findBinding( runner, params._name, params._device, &isAxisBinding, "axis" );
                if ( binding.has_value() == false )
                    return unexpected( binding.error() );
                const ActionBinding* pBinding = *binding;
                const float32        valueX   = params._x;
                const float32        valueY   = params._y;
                const uint32         frames   = resolveDuration( runner, params._frames, params._holdTime, kDefaultHoldFrames );
                VirtualInputScript&  script   = runner.getInputScript();
                const uint32         first    = step._frameIndex;
                bool                 bOk      = true;
                switch ( pBinding->_kind )
                {
                    case BindingKind::GamepadStick2D:
                    {
                        const uint16 axisX = pBinding->_stick == GamepadStick::Left ? kLeftStickAxisX : kRightStickAxisX;
                        // 한 성분 바인딩(`axis="Y"`, 1D 액션)은 x 값이 그 성분이다 — 액션 값과 같은 규칙(InputMapEvaluate).
                        const bool    bYOnly = pBinding->_stickAxis == GamepadStickAxis::Y;
                        const bool    bXOnly = pBinding->_stickAxis == GamepadStickAxis::X;
                        const float32 stickX = bYOnly ? 0.0f : valueX;
                        const float32 stickY = bYOnly ? valueX : ( bXOnly ? 0.0f : valueY );
                        script.addGamepadConnection( first, pBinding->_deviceIndex );
                        script.addGamepadAxisHold( first, frames, axisX, stickX, pBinding->_deviceIndex );
                        script.addGamepadAxisHold( first, frames, static_cast<uint16>( axisX + 1 ), stickY, pBinding->_deviceIndex );
                        break;
                    }
                    case BindingKind::Vector2DComposite:
                    {
                        // 슬롯: 0 위 · 1 아래 · 2 왼쪽 · 3 오른쪽
                        if ( valueY > 0.0f )
                            bOk = bOk && holdSlot( script, first, pBinding->_arrSlot[0], frames );
                        if ( valueY < 0.0f )
                            bOk = bOk && holdSlot( script, first, pBinding->_arrSlot[1], frames );
                        if ( valueX < 0.0f )
                            bOk = bOk && holdSlot( script, first, pBinding->_arrSlot[2], frames );
                        if ( valueX > 0.0f )
                            bOk = bOk && holdSlot( script, first, pBinding->_arrSlot[3], frames );
                        break;
                    }
                    case BindingKind::Axis1DComposite:
                    {
                        // 슬롯: 0 음 · 1 양
                        if ( valueX != 0.0f )
                            bOk = holdSlot( script, first, pBinding->_arrSlot[valueX < 0.0f ? 0 : 1], frames );
                        break;
                    }
                    default:
                    {
                        for ( uint32 frame = 0; frame < frames; ++frame )
                        {
                            script.addMouseDelta( first + frame, valueX, valueY );
                        }
                        break;
                    }
                }
                if ( bOk == false )
                    return unexpected( Error{ ErrorKind::Unsupported, "a key of the composite binding cannot be pressed" } );
                return {};
            }
        };
    } // namespace

    // 액션 단계는 입력 단계처럼 시작할 때 가상 입력으로 옮겨진다(프레임에 할 일이 없다).
    SW_AUTOMATION_STEP( actionTap, "Action", nullptr, &AutomationActionStepsInternal::validateAction, AutomationStepDesc{}.withPrepare( &AutomationActionStepsInternal::prepareAction ), Simulation );
    SW_AUTOMATION_STEP( actionPress, "ActionPress", nullptr, &AutomationStep::validateProperties<AutomationActionButtonParams>, AutomationStepDesc{}.withPrepare( &AutomationActionStepsInternal::preparePress ), Simulation );
    SW_AUTOMATION_STEP( actionRelease, "ActionRelease", nullptr, &AutomationStep::validateProperties<AutomationActionButtonParams>, AutomationStepDesc{}.withPrepare( &AutomationActionStepsInternal::prepareRelease ), Simulation );
    SW_AUTOMATION_STEP( actionAxis, "ActionAxis", nullptr, &AutomationActionStepsInternal::validateAxis, AutomationStepDesc{}.withPrepare( &AutomationActionStepsInternal::prepareAxis ), Simulation );
} // namespace sw
