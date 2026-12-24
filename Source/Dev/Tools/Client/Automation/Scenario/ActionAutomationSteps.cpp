/**
 * @file ActionAutomationSteps.cpp
 * @brief 자동화 시나리오의 입력 맵 액션 단계(`Action`, `ActionPress`, `ActionRelease`, `ActionAxis`)를 정의합니다. 단계는 이 .cpp 의 정적 등록자가 등록합니다(Shipping 은 Engine 을 통째로 링크한다 — `sw_link_whole_archive_internal`).
 * @details 액션 이름을 시작 프레임의 통합 입력 맵(`InputSubsystem::getInputMap`)에서 바인딩으로 풀어 그 키 · 버튼 · 스틱을 가상 입력으로 낸다.
 *          그래서 트리거(Hold · DoubleTap · Tap), 레이어, UI 입력 소비가 사람의 입력과 같은 길을 지난다. 키 배치를 바꿔도 시나리오는 그대로다.
 *          언리얼 Enhanced Input 의 `InjectInputForAction` 이 값을 바로 넣는 것과 달리 장치 층에서 내므로 트리거 결함까지 잡는다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepParams.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/IAutomationStepContext.h"

#include "Engine/Platform/Input/Devices/GamepadDevice.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Platform/Input/Virtual/VirtualInputScript.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct ActionAutomationStepsInternal
        {
            /** @brief 누르는 길이 · 축 값을 내는 길이를 적지 않았을 때의 프레임 수입니다. */
            static constexpr uint32 kDefaultHoldFrames = 1;
            /** @brief `device` 속성이 고른 입력 장치입니다. `Any` 면 비어 아무 장치나 받습니다. */
            static optional<InputDeviceKind> toDeviceKind( AutomationActionDevice device )
            {
                switch ( device )
                {
                    case AutomationActionDevice::Keyboard:
                        return InputDeviceKind::Keyboard;
                    case AutomationActionDevice::Mouse:
                        return InputDeviceKind::Mouse;
                    case AutomationActionDevice::Gamepad:
                        return InputDeviceKind::Gamepad;
                    case AutomationActionDevice::Any:
                        return nullopt;
                }
                return nullopt;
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
             * @brief 액션의 바인딩 중 @p pAccept 가 받고 @p deviceChoice 에 맞는 첫 것을 찾습니다(`InputMap::findFirstBinding`). 액션이 없거나 받을 바인딩이 없으면 그 이유입니다(값은 nullptr 이 아니다).
             * @details 바인딩은 시작 프레임의 맵에서 찾는다. 게임이 맵을 다시 읽어도 단계가 이미 낸 이벤트는 그대로다.
             */
            static expected<const ActionBinding*> findBinding( IAutomationStepContext& runner, const string& name, AutomationActionDevice deviceChoice, bool ( ActionBinding::*pAccept )() const,
                                                               const utf8* pWhat )
            {
                const InputSubsystem* pInput = runner.findInputManager();
                if ( pInput == nullptr )
                    return unexpected( Error{ ErrorKind::Unsupported, "there is no input manager" } );
                const InputMap&     inputMap = pInput->getInputMap();
                const hashed_string action( name );
                if ( inputMap.hasAction( action ) == false )
                    return unexpected( Error{ ErrorKind::NotFound, "the input map has no such action", name } );
                const ActionBinding* const pBinding = inputMap.findFirstBinding( action, pAccept, toDeviceKind( deviceChoice ) );
                if ( pBinding != nullptr )
                    return pBinding;
                Error error{ ErrorKind::NotFound, "the action has no binding of that kind", name };
                error.appendDetail( ": " ).appendDetail( pWhat );
                if ( deviceChoice != AutomationActionDevice::Any )
                    error.appendDetail( " on " ).appendDetail( getEnumName( deviceChoice ) );
                return unexpected( error );
            }

            [[nodiscard]] static expected<void> prepareAction( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const AutomationActionParams         params  = step.readValidatedProperties<AutomationActionParams>();
                const expected<const ActionBinding*> binding = findBinding( runner, params._name, params._device, &ActionBinding::isButton, "single button" );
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

            /** @brief `ActionPress`(@p bPressed) · `ActionRelease` 의 몸통입니다. 등록 줄이 두 값으로 바로 고른다. */
            template <bool bPressed>
            [[nodiscard]] static expected<void> prepareButtonEdge( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const AutomationActionButtonParams   params  = step.readValidatedProperties<AutomationActionButtonParams>();
                const expected<const ActionBinding*> binding = findBinding( runner, params._name, params._device, &ActionBinding::isButton, "single button" );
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

            /**
             * @brief 축 값을 @p frames 동안 냅니다. 스틱은 그 값 그대로, 합성 축은 부호의 방향 키(크기는 1), 마우스 이동은 프레임마다 그 픽셀만큼입니다.
             * @details 합성 축 값의 크기가 1 이 아니어도 키는 켜고 끄는 것뿐이다 — 아날로그 크기가 필요하면 `device="Gamepad"` 로 스틱을 고른다.
             */
            [[nodiscard]] static expected<void> prepareAxis( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const AutomationActionAxisParams     params  = step.readValidatedProperties<AutomationActionAxisParams>();
                const expected<const ActionBinding*> binding = findBinding( runner, params._name, params._device, &ActionBinding::isAxis, "axis" );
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
                        const uint16 axisX = pBinding->_stick == GamepadStick::Left ? RawInputEvent::kLeftStickAxisX : RawInputEvent::kRightStickAxisX;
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
                        // 슬롯: 0 위 · 1 아래 · 2 왼쪽 · 3 오른쪽. 떼기는 구간의 끝이다(조건 대기가 시계를 멈춰도 제 프레임에 뗀다).
                        if ( valueY > 0.0f )
                            bOk = bOk && script.addTap( first, pBinding->_arrSlot[0], frames );
                        if ( valueY < 0.0f )
                            bOk = bOk && script.addTap( first, pBinding->_arrSlot[1], frames );
                        if ( valueX < 0.0f )
                            bOk = bOk && script.addTap( first, pBinding->_arrSlot[2], frames );
                        if ( valueX > 0.0f )
                            bOk = bOk && script.addTap( first, pBinding->_arrSlot[3], frames );
                        break;
                    }
                    case BindingKind::Axis1DComposite:
                    {
                        // 슬롯: 0 음 · 1 양
                        if ( valueX != 0.0f )
                            bOk = script.addTap( first, pBinding->_arrSlot[valueX < 0.0f ? 0 : 1], frames );
                        break;
                    }
                    case BindingKind::GamepadGyro2D:
                    {
                        // 값은 도/초이고 방향은 마우스와 같다(x 오른쪽, y 아래). 조준 액션이 걸린 바인딩은 그 액션의 패드 버튼을 함께 누른다.
                        const uint8 pad = pBinding->_deviceIndex;
                        script.addGamepadConnection( first, pad );
                        script.addGamepadAxisHold( first, frames, static_cast<uint16>( GamepadDevice::Axis::GyroYaw ), valueX, pad );
                        script.addGamepadAxisHold( first, frames, static_cast<uint16>( GamepadDevice::Axis::GyroPitch ), -valueY, pad );
                        if ( pBinding->_holdAction.empty() == false )
                        {
                            // 바인딩을 찾은 맵이라 입력 관리자는 있다
                            const InputMap&            inputMap = runner.findInputManager()->getInputMap();
                            const ActionBinding* const pHold    = inputMap.findFirstBinding( pBinding->_holdAction, &ActionBinding::isButton, InputDeviceKind::Gamepad );
                            bOk                                 = pHold != nullptr && script.addTap( first, pHold->_arrSlot[0], frames );
                        }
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
    SW_AUTOMATION_STEP( actionTap, "Action", nullptr, AutomationStepSchema::of<AutomationActionParams>( &ActionAutomationStepsInternal::validateAction ), AutomationStepDesc{}.withPrepare( &ActionAutomationStepsInternal::prepareAction ).withActionPress(), Simulation );
    SW_AUTOMATION_STEP( actionPress, "ActionPress", nullptr, AutomationStepSchema::of<AutomationActionButtonParams>(), AutomationStepDesc{}.withPrepare( &ActionAutomationStepsInternal::prepareButtonEdge<true> ), Simulation );
    SW_AUTOMATION_STEP( actionRelease, "ActionRelease", nullptr, AutomationStepSchema::of<AutomationActionButtonParams>(), AutomationStepDesc{}.withPrepare( &ActionAutomationStepsInternal::prepareButtonEdge<false> ), Simulation );
    SW_AUTOMATION_STEP( actionAxis, "ActionAxis", nullptr, AutomationStepSchema::of<AutomationActionAxisParams>( &ActionAutomationStepsInternal::validateAxis ), AutomationStepDesc{}.withPrepare( &ActionAutomationStepsInternal::prepareAxis ), Simulation );
} // namespace sw
