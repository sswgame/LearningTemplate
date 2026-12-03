/**
 * @file GamepadDevice.h
 * @brief 모든 플랫폼 게임패드 구현이 함께 쓰는 추상 기반 클래스입니다.
 */
#pragma once
#include "Core/Delegate/Delegate.h"
#include "Core/Foundation/Duration.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Engine/Input/Feedback/HapticPlayback.h"
#include "Engine/Input/Feedback/IInputFeedbackDevice.h"
#include "Engine/Input/GamepadButton.h"
#include "Engine/Input/IInputDevice.h"
#include "Engine/Reflection/ReflectionMacros.h"

namespace sw
{
    struct HapticEffectDef;

    enum class GamepadBatteryType : uint8
    {
        Disconnected = 0,
        Wired,
        Alkaline,
        Nimh,
        Unknown
    };

    ENUM()
    enum class GamepadBatteryLevel : uint8
    {
        Empty  ENUMERATOR( DisplayName = "Empty" ) = 0,
        Low    ENUMERATOR( DisplayName = "Low" ),
        Medium ENUMERATOR( DisplayName = "Medium" ),
        Full   ENUMERATOR( DisplayName = "Full (100%)" )
    };

    struct GamepadBatteryInfo
    {
        GamepadBatteryType  _type{ GamepadBatteryType::Unknown };
        GamepadBatteryLevel _level{ GamepadBatteryLevel::Empty };
    };
} // namespace sw

namespace sw
{
    class GamepadDevice;

    /**
     * @class GamepadFeedbackOutput
     * @brief 게임패드의 진동 출력 창구(`IInputFeedbackDevice`)입니다. 장치의 `setVibration` · `stopVibration`(플랫폼 백엔드 XInput · evdev 가 덮어쓴다)으로 넘깁니다.
     * @details 장치의 기반은 하나(`IInputDevice`)라 출력 인터페이스는 이 창구를 멤버로 들어 건다(`SubsystemCollection::exposeMember` 와 같은 모양).
     */
    class SW_API GamepadFeedbackOutput final : public IInputFeedbackDevice
    {
    public:
        explicit GamepadFeedbackOutput( GamepadDevice& owner );

        bool setVibration( float32 lowFrequency, float32 highFrequency ) override;
        void stopVibration() override;

    private:
        GamepadDevice& _owner;
    };
} // namespace sw

namespace sw
{
    /**
     * @class GamepadDevice
     * @brief 게임패드 버튼, 아날로그 스틱, 트리거 압력, 럼블 진동의 인터페이스를 정의하는 추상 기반 클래스입니다.
     * @details 진동 출력은 `getFeedbackOutput`(`IInputFeedbackDevice`) 이고 플랫폼 백엔드가 `setVibration` 을 덮어쓴다.
     */
    class SW_API GamepadDevice : public IInputDevice
    {
    public:
        using GamepadConnectionDelegate = Delegate<void( uint32, bool )>;

        explicit GamepadDevice( uint32 deviceIndex = 0 );
        ~GamepadDevice() override = default;

        GamepadDevice( const GamepadDevice& )            = delete;
        GamepadDevice& operator=( const GamepadDevice& ) = delete;

        // ------------------------------------------------------------------------------
        // 1) IInputDevice 수명 주기
        // ------------------------------------------------------------------------------
        InputDeviceKind            getDeviceKind() const override { return InputDeviceKind::Gamepad; }
        string_view                getDeviceName() const override { return "Gamepad"; }
        uint32                     getDeviceIndex() const override { return _deviceIndex; }
        virtual GamepadBatteryInfo getBatteryInfo() const { return GamepadBatteryInfo{}; }

        void onFrameBegin( float32 deltaTime ) override;
        void onPolled() override;
        void onFrameEnd() override;
        void resetState() override;
        /** @brief 연결 여부를 반환합니다. 가상 세션 동안은 가상 연결 이벤트가, 아니면 장치(폴링)가 정합니다(`isHardwareConnected`). */
        bool isConnected() const final { return _bVirtualSession == SW_TRUE ? _bVirtualConnected == SW_TRUE : isHardwareConnected(); }

        bool    isControlDown( uint16 controlIndex ) const override;
        bool    wasControlPressed( uint16 controlIndex ) const override;
        bool    wasControlReleased( uint16 controlIndex ) const override;
        float32 getControlValue( uint16 controlIndex ) const override;

        // ------------------------------------------------------------------------------
        // 2) 게임패드 전용 쿼리와 햅틱 진동
        // ------------------------------------------------------------------------------
        bool isButtonDown( GamepadButton button ) const;
        bool wasButtonPressed( GamepadButton button ) const;
        bool wasButtonReleased( GamepadButton button ) const;
        bool wasAnyButtonPressed() const { return ( _buttonMask & ~_previousButtonMask ) != 0; }

        float2  getLeftStick() const { return _leftStick; }
        float2  getRightStick() const { return _rightStick; }
        float32 getLeftTrigger() const { return _leftTrigger; }
        float32 getRightTrigger() const { return _rightTrigger; }
        float32 getLeftMotorVibration() const { return _leftMotorSpeed; }
        float32 getRightMotorVibration() const { return _rightMotorSpeed; }

        /** @brief 두 모터(왼쪽 저주파 · 오른쪽 고주파)의 세기를 지금 값으로 둡니다. 플랫폼 백엔드가 장치에 보냅니다. */
        virtual bool setVibration( float32 leftMotor, float32 rightMotor )
        {
            _leftMotorSpeed  = leftMotor;
            _rightMotorSpeed = rightMotor;
            return true;
        }
        /** @brief 진동과 재생 중인 효과를 멈춥니다. */
        virtual void stopVibration()
        {
            _hapticPlayback.clear();
            setVibration( 0.0f, 0.0f );
        }

        /** @brief @p durationSeconds 동안 고정 세기로 진동합니다(고정 효과 `HapticEffectDef::makeConstant` 를 재생한다). 0 이하면 멈춥니다. */
        bool playVibration( float32 leftMotor, float32 rightMotor, Duration length );
        /**
         * @brief 진동 효과(`*.haptic.xml` — `AssetRef<HapticEffectDef>` 가 준다)를 @p scale 배로 처음부터 재생합니다. 재생 중인 다른 효과와 겹쳐 모터마다 최대값으로 낸다(`HapticPlayback`).
         * @return 효과가 없거나 장치가 진동을 거절하면 false 입니다.
         */
        bool playHaptic( shared_ptr<const HapticEffectDef> pEffect, float32 scale = 1.0f );
        bool isHapticPlaying() const { return _hapticPlayback.isPlaying(); }
        /** @brief 이 장치의 진동 출력입니다(`IInputFeedbackDevice` — 재생 · 다른 진동 장치와 같은 창구). */
        IInputFeedbackDevice& getFeedbackOutput() { return _feedbackOutput; }

        /** @brief 트리거 데드존과 눌림 문턱을 넣습니다. 값은 엔진 입력 설정 `_triggerDeadzone` · `_triggerPressThreshold` 이고 `InputSubsystem` 가 패드를 등록할 때 넣는다. */
        void    setTriggerSettings( float32 deadzone, float32 pressThreshold );
        float32 getTriggerDeadzone() const { return _triggerDeadzone; }
        float32 getTriggerPressThreshold() const { return _triggerPressThreshold; }
        bool    isLeftTriggerDown( float32 threshold ) const { return _leftTrigger >= threshold; }
        bool    isRightTriggerDown( float32 threshold ) const { return _rightTrigger >= threshold; }

        void setButtonDown( GamepadButton button, bool bDown );
        void setAxis( uint16 axisIndex, float32 value );
        void setConnectionCallback( GamepadConnectionDelegate callback ) { _onConnectionChanged = std::move( callback ); }

        /**
         * @brief 배타 가상 입력이 붙거나(true) 떨어졌습니다(false). 상태를 지웁니다.
         * @details 가상 세션 동안 연결 여부는 폴링이 아니라 가상 연결 이벤트(`setVirtualConnected`)가 정한다. 처음에는 끊긴 상태다.
         */
        void setVirtualSession( bool bVirtual );
        /** @brief 가상 연결 이벤트를 적용합니다(`InputSubsystem` 가 가상 원천의 `GamepadConnectionChanged` 를 재생할 때 부릅니다). */
        void setVirtualConnected( bool bConnected ) { _bVirtualConnected = bConnected ? SW_TRUE : SW_FALSE; }
        bool isInVirtualSession() const { return _bVirtualSession == SW_TRUE; }

    protected:
        /** @brief 실제 장치가 연결되어 있는지 반환합니다(플랫폼 백엔드가 폴링 결과로 답합니다). */
        virtual bool isHardwareConnected() const { return true; }

    private:
        /** @brief 트리거 눌림 문턱입니다. 설정을 받지 않은 패드(`setTriggerSettings` 전)로 판정하면 단언으로 멈춘다. */
        float32 getCheckedPressThreshold() const;

    protected:
        GamepadConnectionDelegate _onConnectionChanged;
        uint32                    _deviceIndex;           /**< 컨트롤러 슬롯 인덱스입니다(로컬 멀티플레이어 0~3번 패드). */
        uint32                    _buttonMask;            /**< 이번 프레임의 디지털 버튼 눌림 비트마스크입니다(GamepadButton 인덱스로 비트를 조회). */
        uint32                    _previousButtonMask;    /**< 직전 프레임의 버튼 비트마스크입니다. wasButtonPressed/Released 의 엣지 판정에 씁니다. */
        float2                    _leftStick;             /**< 왼쪽 스틱 [-1.0, 1.0] 입니다(데드존을 적용하지 않은 원시값). */
        float2                    _rightStick;            /**< 오른쪽 스틱 [-1.0, 1.0] 입니다. */
        float32                   _leftTrigger;           /**< 왼쪽 트리거 압력 [0.0, 1.0] 입니다. 모든 입력 경로가 `setAxis` 로 넣어 _triggerDeadzone 을 거칩니다. */
        float32                   _rightTrigger;          /**< 오른쪽 트리거 압력 [0.0, 1.0] 입니다. */
        float32                   _previousLeftTrigger;   /**< 직전 프레임의 왼쪽 트리거 값입니다. wasControlPressed/Released 의 눌림 문턱 판정에 씁니다. */
        float32                   _previousRightTrigger;  /**< 직전 프레임의 오른쪽 트리거 값입니다. */
        float32                   _leftMotorSpeed;        /**< 마지막으로 설정한 왼쪽(저주파) 진동 모터 세기 [0.0, 1.0] 입니다. */
        float32                   _rightMotorSpeed;       /**< 마지막으로 설정한 오른쪽(고주파) 진동 모터 세기 [0.0, 1.0] 입니다. */
        float32                   _triggerDeadzone;       /**< 트리거 축 노이즈를 거르는 데드존입니다. 이 값 미만이면 0 으로 취급한다. `setAxis` 가 적용합니다. */
        float32                   _triggerPressThreshold; /**< 트리거를 버튼으로 읽을 때 눌림으로 보는 값입니다(`isControlDown` · `wasControlPressed`). 받기 전에는 0 이고 판정이 단언으로 멈춘다. */
        GamepadFeedbackOutput     _feedbackOutput;        /**< 진동 출력 창구(`getFeedbackOutput`) — 이 장치의 `setVibration` 으로 넘긴다. */
        HapticPlayback            _hapticPlayback;        /**< 재생 중인 진동 효과(`playVibration` · `playHaptic`). `onFrameBegin` 이 진행하고 끝나면 멈춘다. */
        uint8                     _bSuppressEdgeOnce : 1; /**< resetState() 뒤 첫 폴링 값을 "직전 값" 으로 삼아, 누르고 있던 버튼이 새로 눌린 것처럼 보이지 않게 합니다. */
        uint8                     _bVirtualSession   : 1; /**< 배타 가상 입력 중인지 나타냅니다. 이 동안 연결 여부는 `_bVirtualConnected` 가 정합니다. */
        uint8                     _bVirtualConnected : 1; /**< 가상 세션의 연결 여부입니다(가상 연결 이벤트가 정합니다). */
        [[maybe_unused]] uint8    _reserved          : 5;
    };
} // namespace sw
