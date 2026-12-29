/**
 * @file GamepadDevice.h
 * @brief 모든 플랫폼 게임패드 구현이 함께 쓰는 추상 기반 클래스와, 콜백 입력 플랫폼의 패드 배치 표입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/CoreFwd.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Feedback/HapticPlayback.h"
#include "Engine/Platform/Input/IInputDevice.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct HapticEffectDef;

    ENUM()
    enum class GamepadBatteryType : uint8
    {
        Disconnected = 0,
        Wired,
        Alkaline,
        Nimh,
        Unknown,
    };

    ENUM()
    enum class GamepadBatteryLevel : uint8
    {
        Empty  ENUMERATOR( DisplayName = "Empty" ) = 0,
        Low    ENUMERATOR( DisplayName = "Low" ),
        Medium ENUMERATOR( DisplayName = "Medium" ),
        Full   ENUMERATOR( DisplayName = "Full (100%)" ),
    };

    struct GamepadBatteryInfo
    {
        GamepadBatteryType  _type{ GamepadBatteryType::Unknown };
        GamepadBatteryLevel _level{ GamepadBatteryLevel::Empty };
    };

    class GamepadDevice;

    /**
     * @class IGamepadBackend
     * @brief 게임패드 칸 하나의 플랫폼 백엔드(XInput · Linux joydev · 웹 Gamepad API)입니다. 하드웨어를 읽어 받은 패드에 넣고, 진동을 하드웨어로 보냅니다.
     * @details 패드 상태(버튼 · 축 · 연결 · 진동 세기)는 `GamepadDevice` 가 들고, 백엔드는 패드의 공개 입력 칸(`setHardwareConnected` · `setButtonMask` · `setAxis`)으로만 쓴다.
     *          진동 출력은 두 모터 계약 `IInputFeedbackDevice` 를 그대로 쓴다. 패드는 하드웨어가 연결돼 있을 때만 백엔드로 진동을 보낸다.
     *          백엔드가 없는 패드(서버 · Android — Android 는 창이 이벤트로 밀어 준다)는 폴링할 것이 없다. Godot 의 `JoypadLinux` · `JoypadWindows` 가 `Input` 에 값을 넣는 것과 같은 모양이다.
     */
    class SW_API IGamepadBackend : public IInputFeedbackDevice
    {
    public:
        /** @brief 끊긴 동안 하드웨어를 다시 물어보는 간격(초)입니다. 없는 패드를 매 프레임 물으면 느리다(`XInputGetState` · joydev 열기). */
        static constexpr int32 kReconnectIntervalSeconds = 1;

        /** @brief 하드웨어를 읽어 @p pad 에 넣습니다. `GamepadDevice::poll` 이 부릅니다. */
        virtual void poll( GamepadDevice& pad, float32 deltaTime ) = 0;
        /** @brief 방아쇠 한쪽의 적응형 효과를 장치에 둡니다. 적응형 방아쇠를 내지 못하는 장치 · 백엔드면 false 입니다. */
        virtual bool setTriggerEffect( GamepadTrigger trigger, const GamepadTriggerEffect& effect ) = 0;
        /** @brief 실어 둔 진동 · 방아쇠 출력을 입력을 읽지 않고 장치로 내보냅니다. 폴링을 쉬는 프레임마다 옵니다(`GamepadDevice::pauseOutput`). 싣는 즉시 내는 백엔드는 할 일이 없습니다. */
        virtual void flushOutput( float32 deltaTime ) = 0;
        /** @brief 연결된 패드의 배터리입니다. 패드는 하드웨어가 연결돼 있을 때만 묻습니다. 모르면 기본값입니다. */
        virtual GamepadBatteryInfo getBatteryInfo() const { return GamepadBatteryInfo{}; }
    };

    /**
     * @class GamepadFeedbackOutput
     * @brief 게임패드의 진동 출력 창구(`IInputFeedbackDevice`)입니다. 장치의 `setVibration` · `stopVibration`(장치가 세기를 적고 백엔드로 보낸다)으로 넘깁니다.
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

    /**
     * @class GamepadDevice
     * @brief 게임패드 칸 하나의 버튼, 아날로그 스틱, 트리거 압력, 럼블 진동 상태입니다.
     * @details 하드웨어는 멤버로 든 플랫폼 백엔드(`IGamepadBackend`)가 읽어 이 패드에 넣는다. 진동 출력은 `getFeedbackOutput`(`IInputFeedbackDevice`) 이다.
     */
    class SW_API GamepadDevice final : public IInputDevice
    {
    public:
        using GamepadConnectionDelegate = Delegate<void( uint32, bool )>;

        // 버튼 뒤의 컨트롤 번호(`isControlDown`). 버튼 열거자와 겹치지 않게 100 부터 쓴다.
        static constexpr uint16 kLeftTriggerControl  = 100;
        static constexpr uint16 kRightTriggerControl = 101;

        /** @brief 백엔드 · 원시 이벤트가 넣는 축 번호입니다(`setAxis`). 녹화 파일의 `RawInputEvent` 축 칸이 이 번호라 순서를 바꾸지 않는다. */
        ENUM()
        enum class Axis : uint16
        {
            LeftX = 0,
            LeftY,
            RightX,
            RightY,
            LeftTrigger,
            RightTrigger,
            GyroPitch, ///< 각속도(도/초). 고개를 드는 쪽이 +
            GyroYaw,   ///< 오른쪽으로 도는 쪽이 +
            GyroRoll,  ///< 플레이어 쪽 축에서 반시계가 +
            // 기기 본체의 자이로(폰 · 태블릿). 패드 센서와 따로 두어 패드가 연결되지 않아도 읽는다. 부호는 `Gyro*` 와 같다
            DeviceGyroPitch,
            DeviceGyroYaw,
            DeviceGyroRoll,
            Count,
        };

        /**
         * @brief 방아쇠를 버튼으로 읽는 컨트롤 @p controlIndex 의 방아쇠 축입니다. 방아쇠 컨트롤이 아니면 빈 값입니다.
         * @details 입력 맵 파일 · 슬롯 글 · 글리프가 방아쇠 컨트롤을 축 이름(`LeftTrigger` · `RightTrigger`)으로 적는다 — 이름을 따로 두지 않는다.
         */
        [[nodiscard]] static optional<Axis> findTriggerAxis( uint16 controlIndex );
        /** @brief 방아쇠 축 @p axis 를 버튼으로 읽는 컨트롤 번호입니다. 방아쇠 축이 아니면 빈 값입니다. */
        [[nodiscard]] static optional<uint16> findTriggerControl( Axis axis );

        /** @brief 칸 @p deviceIndex 의 패드입니다. @p pBackend 가 비면 폴링할 하드웨어가 없다(서버 · 이벤트로 밀어 주는 Android). */
        explicit GamepadDevice( uint32 deviceIndex = 0, unique_ptr<IGamepadBackend> pBackend = nullptr );
        ~GamepadDevice() override = default;

        GamepadDevice( const GamepadDevice& )            = delete;
        GamepadDevice& operator=( const GamepadDevice& ) = delete;

        // ------------------------------------------------------------------------------
        // 1) IInputDevice 수명 주기
        // ------------------------------------------------------------------------------
        InputDeviceType    getDeviceType() const override { return InputDeviceType::Gamepad; }
        string_view        getDeviceName() const override { return "Gamepad"; }
        uint32             getDeviceIndex() const override { return _deviceIndex; }
        GamepadBatteryInfo getBatteryInfo() const;

        /** @brief 멈춘 출력(`pauseOutput`)을 되돌리고 하드웨어를 읽습니다. */
        void poll( float32 deltaTime ) override;
        void onFrameBegin( float32 deltaTime ) override;
        void onPolled() override;
        void onFrameEnd() override;
        void resetState() override;
        /** @brief 패드의 순간 값은 직전 값과의 차이라 직전 값을 지금 값으로 둔다. */
        void hideFrameEdges() override;
        void restoreFrameEdges() override;
        /** @brief 연결 여부를 반환합니다. 가상 세션 동안은 가상 연결 이벤트가, 아니면 하드웨어가 정합니다(`isHardwareConnected`). */
        bool isConnected() const override { return _bVirtualSession == SW_TRUE ? _bVirtualConnected == SW_TRUE : isHardwareConnected(); }
        /** @brief 실제 장치가 연결돼 있는지 반환합니다(백엔드 · 창 이벤트가 `setHardwareConnected` 로 넣는다). */
        bool isHardwareConnected() const { return _bHardwareConnected == SW_TRUE; }

        bool isControlDown( uint16 controlIndex ) const override;
        bool wasControlPressed( uint16 controlIndex ) const override;
        bool wasControlReleased( uint16 controlIndex ) const override;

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
        /** @brief 자이로 각속도(도/초)입니다. x = 피치(들기 +), y = 요(오른쪽 +), z = 롤. 모션 센서가 없으면 0 입니다. */
        float3 getGyro() const { return _gyro; }
        /** @brief 이 칸에 실린 기기 본체의 자이로 각속도(도/초, `getGyro` 와 같은 축)입니다. 연결 여부와 무관합니다(0 번 칸만 받는다). */
        float3 getDeviceGyro() const { return _deviceGyro; }

        /** @brief 두 모터(왼쪽 저주파 · 오른쪽 고주파)의 세기를 지금 값으로 둡니다. 하드웨어가 연결돼 있으면 백엔드가 장치에 보냅니다. */
        bool setVibration( float32 leftMotor, float32 rightMotor );
        /** @brief 진동과 재생 중인 효과를 멈춥니다. */
        void stopVibration();

        /** @brief @p length 동안 고정 세기로 진동합니다(고정 효과 `HapticEffectDef::createConstant` 를 재생한다). 0 이하면 멈춥니다. */
        bool playVibration( float32 leftMotor, float32 rightMotor, Duration length );
        /**
         * @brief 진동 효과(`*.haptic.xml` — `AssetRef<HapticEffectDef>` 가 준다)를 @p scale 배로 처음부터 재생합니다. 재생 중인 다른 효과와 겹쳐 모터마다 최대값으로 낸다(`HapticPlayback`).
         * @return 효과가 없거나 장치가 진동을 거절하면 false 입니다.
         */
        bool playHaptic( shared_ptr<const HapticEffectDef> pEffect, float32 scale = 1.0f );
        /** @brief 재생 중인 진동 효과 수입니다(`HapticPlayback::kMaxActiveEffects` 까지). */
        uint32 getActiveHapticCount() const { return _hapticPlayback.getActiveCount(); }
        /** @brief 두 모터에 마지막으로 낸 세기(x 저주파, y 고주파)입니다. 장치가 없어도 남습니다. */
        float2 getMotorSpeed() const { return float2{ _leftMotorSpeed, _rightMotorSpeed }; }
        /** @brief 이 장치의 진동 출력입니다(`IInputFeedbackDevice` — 재생 · 다른 진동 장치와 같은 창구). */
        IInputFeedbackDevice& getFeedbackOutput() { return _feedbackOutput; }
        /**
         * @brief 방아쇠 한쪽의 적응형 효과를 둡니다(DualSense). 다시 둘 때까지 남고, 하드웨어가 다시 붙으면 다시 보냅니다.
         * @details 게임은 이 함수 대신 `InputSubsystem::claimTriggerEffects` 로 건다 — 구독이 풀릴 때 꺼지고, 사용자의 패드를 서브시스템이 고른다.
         * @return 연결된 패드가 적응형 방아쇠를 내지 못하면 false 입니다(값만 들고 장치에는 아무 일도 없다). 끊겼거나 출력을 멈춘 동안(`pauseOutput`)에는 값만 적고 true 입니다.
         */
        bool setTriggerEffect( GamepadTrigger trigger, const GamepadTriggerEffect& effect );
        /** @brief 방아쇠 @p trigger 에 둔 효과입니다(끊긴 동안 적어 둔 값 포함). */
        const GamepadTriggerEffect& getTriggerEffect( GamepadTrigger trigger ) const { return _arrTriggerEffect[static_cast<uint32>( trigger )]; }
        /**
         * @brief 폴링을 쉬는 프레임에 `poll` 대신 부릅니다. 장치의 진동 · 방아쇠 효과를 끄고, 실린 끄기 명령을 내보냅니다.
         * @details 든 세기 · 효과는 그대로 두고 멈춘 동안의 새 값도 적기만 한다. 다음 `poll` 이 든 값을 다시 보낸다.
         *          패드는 마지막 명령을 계속 내므로, 쉬는 동안 끄지 않으면 다른 창을 쓰는 내내 떨린다.
         */
        void pauseOutput( float32 deltaTime );

        /** @brief 트리거 데드존과 눌림 문턱을 넣습니다. 값은 엔진 입력 설정 `_triggerDeadzone` · `_triggerPressThreshold` 이고 `InputSubsystem` 가 패드를 등록할 때 넣는다. */
        void    setTriggerSettings( float32 deadzone, float32 pressThreshold );
        float32 getTriggerDeadzone() const { return _triggerDeadzone; }
        float32 getTriggerPressThreshold() const { return _triggerPressThreshold; }
        bool    isLeftTriggerDown( float32 threshold ) const { return _leftTrigger >= threshold; }
        bool    isRightTriggerDown( float32 threshold ) const { return _rightTrigger >= threshold; }

        void setButtonDown( GamepadButton button, bool bDown );
        /** @brief 버튼 전체를 한 번에 둡니다(`1 << GamepadButton` 비트). 상태를 통째로 읽는 백엔드(XInput · 웹)가 씁니다. */
        void setButtonMask( uint32 mask ) { _buttonMask = mask; }
        void setAxis( Axis axis, float32 value );
        /**
         * @brief 센서 좌표의 각속도(도/초)를 자이로 축에 넣습니다. 부호를 바꾸는 곳은 `toEngineGyro` 하나입니다.
         * @details 센서 좌표는 +X 오른쪽 · +Y 위 · +Z 플레이어 쪽, 반시계가 + 입니다(DualSense 입력 보고 · evdev 모션 노드의 RX · RY · RZ 순서).
         *          출처: https://wiki.libsdl.org/SDL3/SDL_SensorType
         */
        void setSensorGyro( const float3& sensorRate );
        /** @brief 센서 좌표(+X 오른쪽 · +Y 위 · +Z 플레이어 쪽, 반시계 +)의 각속도를 엔진 자이로 축(피치 · 요 · 롤)으로 바꿉니다. 요만 뒤집힙니다. */
        static float3 toEngineGyro( const float3& sensorRate ) { return float3{ sensorRate._x, -sensorRate._y, sensorRate._z }; }
        void          setConnectionCallback( GamepadConnectionDelegate callback ) { _onConnectionChanged = std::move( callback ); }
        /**
         * @brief 실제 장치가 붙었거나(true) 떨어졌습니다(false). 바뀌었을 때만 연결 콜백을 부릅니다.
         * @details 떨어지면 버튼 · 스틱 · 트리거를 비운다 — 뽑힌 패드의 버튼이 눌린 채 남지 않게. 직전 값은 두어 이번 프레임의 뗌 엣지는 그대로 보인다.
         */
        void setHardwareConnected( bool bConnected );

        /**
         * @brief 배타 가상 입력이 붙거나(true) 떨어졌습니다(false). 상태를 지웁니다.
         * @details 가상 세션 동안 연결 여부는 폴링이 아니라 가상 연결 이벤트(`setVirtualConnected`)가 정한다. 처음에는 끊긴 상태다.
         */
        void setVirtualSession( bool bVirtual );
        /** @brief 가상 연결 이벤트를 적용합니다(`InputSubsystem` 가 가상 원천의 `GamepadConnectionChanged` 를 재생할 때 부릅니다). */
        void setVirtualConnected( bool bConnected ) { _bVirtualConnected = bConnected ? SW_TRUE : SW_FALSE; }
        bool isInVirtualSession() const { return _bVirtualSession == SW_TRUE; }

    private:
        /** @brief 트리거 눌림 문턱입니다. 설정을 받지 않은 패드(`setTriggerSettings` 전)로 판정하면 단언으로 멈춘다. */
        float32 getCheckedPressThreshold() const;
        /** @brief 진동 · 방아쇠 효과를 지금 장치로 보낼 수 있으면 true 입니다(연결됐고 출력을 멈추지 않았다). */
        bool canSendOutput() const;
        /** @brief 든 진동 · 방아쇠 효과 가운데 켜진 것만 백엔드로 보냅니다. @p bSilent 면 값 대신 꺼진 값을 보냅니다. */
        void sendHeldOutput( bool bSilent );

    private:
        unique_ptr<IGamepadBackend> _pBackend; /**< 하드웨어를 읽는 플랫폼 백엔드입니다. 비면 폴링하지 않는다. */
        GamepadConnectionDelegate   _onConnectionChanged;
        uint32                      _deviceIndex;            /**< 컨트롤러 슬롯 인덱스입니다(로컬 멀티플레이어 0~3번 패드). */
        uint32                      _buttonMask;             /**< 이번 프레임의 디지털 버튼 눌림 비트마스크입니다(GamepadButton 인덱스로 비트를 조회). */
        uint32                      _previousButtonMask;     /**< 직전 프레임의 버튼 비트마스크입니다. wasButtonPressed/Released 의 엣지 판정에 씁니다. */
        float2                      _leftStick;              /**< 왼쪽 스틱 [-1.0, 1.0] 입니다(데드존을 적용하지 않은 원시값). */
        float2                      _rightStick;             /**< 오른쪽 스틱 [-1.0, 1.0] 입니다. */
        float32                     _leftTrigger;            /**< 왼쪽 트리거 압력 [0.0, 1.0] 입니다. 모든 입력 경로가 `setAxis` 로 넣어 _triggerDeadzone 을 거칩니다. */
        float32                     _rightTrigger;           /**< 오른쪽 트리거 압력 [0.0, 1.0] 입니다. */
        float3                      _gyro;                   /**< 자이로 각속도(도/초, `getGyro`)입니다. */
        float3                      _deviceGyro;             /**< 기기 본체 자이로(`getDeviceGyro`)입니다. 패드를 뽑아도 남는다. */
        float32                     _previousLeftTrigger;    /**< 직전 프레임의 왼쪽 트리거 값입니다. wasControlPressed/Released 의 눌림 문턱 판정에 씁니다. */
        float32                     _previousRightTrigger;   /**< 직전 프레임의 오른쪽 트리거 값입니다. */
        uint32                      _hiddenButtonMask;       /**< `hideFrameEdges` 가 따로 둔 직전 버튼 비트마스크 */
        float32                     _hiddenLeftTrigger;      /**< 직전 왼쪽 트리거 값(같은 용도) */
        float32                     _hiddenRightTrigger;     /**< 직전 오른쪽 트리거 값(같은 용도) */
        float32                     _leftMotorSpeed;         /**< 마지막으로 설정한 왼쪽(저주파) 진동 모터 세기 [0.0, 1.0] 입니다. */
        float32                     _rightMotorSpeed;        /**< 마지막으로 설정한 오른쪽(고주파) 진동 모터 세기 [0.0, 1.0] 입니다. */
        GamepadTriggerEffect        _arrTriggerEffect[2];    /**< 방아쇠마다 걸어 둔 적응형 효과입니다(`GamepadTrigger` 순서). 하드웨어가 붙을 때 다시 보냅니다. */
        float32                     _triggerDeadzone;        /**< 트리거 축 노이즈를 거르는 데드존입니다. 이 값 미만이면 0 으로 취급한다. `setAxis` 가 적용합니다. */
        float32                     _triggerPressThreshold;  /**< 트리거를 버튼으로 읽을 때 눌림으로 보는 값입니다(`isControlDown` · `wasControlPressed`). 받기 전에는 0 이고 판정이 단언으로 멈춘다. */
        GamepadFeedbackOutput       _feedbackOutput;         /**< 진동 출력 창구(`getFeedbackOutput`) — 이 장치의 `setVibration` 으로 넘긴다. */
        HapticPlayback              _hapticPlayback;         /**< 재생 중인 진동 효과(`playVibration` · `playHaptic`). `onFrameBegin` 이 진행하고 끝나면 멈춘다. */
        uint8                       _bSuppressEdgeOnce  : 1; /**< resetState() 뒤 첫 폴링 값을 "직전 값" 으로 삼아, 누르고 있던 버튼이 새로 눌린 것처럼 보이지 않게 합니다. */
        uint8                       _bVirtualSession    : 1; /**< 배타 가상 입력 중인지 나타냅니다. 이 동안 연결 여부는 `_bVirtualConnected` 가 정합니다. */
        uint8                       _bVirtualConnected  : 1; /**< 가상 세션의 연결 여부입니다(가상 연결 이벤트가 정합니다). */
        uint8                       _bHardwareConnected : 1; /**< 실제 장치의 연결 여부입니다(`setHardwareConnected`). */
        uint8                       _bOutputPaused      : 1; /**< 폴링을 쉬는 동안입니다(`pauseOutput`). 진동 · 방아쇠 값은 적기만 하고 장치는 꺼 둡니다. */
        [[maybe_unused]] uint8      _reserved           : 3;
    };

    /**
     * @struct PlatformGamepadLayout
     * @brief 콜백 입력 플랫폼(웹 · Android)의 패드 배치를 엔진 버튼 · 축으로 옮기는 순수 표입니다. 장치 없이 돌아 단위 테스트가 본다.
     * @details 웹은 W3C Gamepad 의 "standard" 배치(https://w3c.github.io/gamepad/#remapping — 버튼 17 · 축 4, 세로축은 아래가 +),
     *          Android 는 `AMOTION_EVENT_AXIS_HAT_X/Y`(D패드를 축으로 주는 패드 — -1 · 0 · 1)를 쓴다. 엔진 스틱은 XInput 과 같이 위가 + 다(`XInputGamepadBackend`).
     *          언리얼 · 유니티도 브라우저 패드는 standard 배치만 고정 표로 옮긴다(기억). 배치가 다른 패드는 연결하지 않는다(`WebGamepadBackend`).
     */
    struct SW_API PlatformGamepadLayout
    {
        static constexpr uint32  kStandardButtonCount  = 17;   ///< W3C standard 배치의 버튼 수(16 은 가운데 홈 — 엔진 버튼이 없다)
        static constexpr uint32  kStandardAxisCount    = 4;    ///< 왼 스틱 X · Y, 오른 스틱 X · Y
        static constexpr uint32  kStandardLeftTrigger  = 6;    ///< 아날로그 방아쇠(버튼 값 0 ~ 1 — 축 4 로 넣는다)
        static constexpr uint32  kStandardRightTrigger = 7;    ///< 축 5
        static constexpr float32 kHatThreshold         = 0.5f; ///< 해트 축이 이 값을 넘으면 그 방향 D패드를 누른 것이다

        /** @brief standard 배치의 버튼 번호 @p index 의 엔진 버튼입니다. 엔진 버튼이 없는 번호(방아쇠 6 · 7, 홈 16, 범위 밖)는 비어 있습니다. */
        [[nodiscard]] static optional<GamepadButton> mapStandardButton( uint32 index );
        /** @brief standard 배치의 눌림 @p pDigital (@p count 개)를 엔진 버튼 비트(`1 << GamepadButton`)로 모읍니다. */
        static uint32 makeStandardButtonMask( const bool* pDigital, uint32 count );
        /** @brief 플랫폼 세로축(아래가 + — 웹 standard · Android AXIS_Y/RZ)을 엔진 세로축(위가 +)으로 바꿉니다. */
        static float32 toEngineStickY( float32 platformY ) { return -platformY; }
        /** @brief 해트 축 값 @p value 가 음의 방향(@p bOutNegative: 왼쪽 · 위)인지 양의 방향(@p bOutPositive: 오른쪽 · 아래)인지 나눕니다. 가운데면 둘 다 거짓입니다. */
        static void splitHatAxis( float32 value, bool& bOutNegative, bool& bOutPositive );
        /**
         * @brief 기기 본체 좌표(자연 방향 기준)의 각속도를 화면 좌표(센서 좌표 규약)로 바꿉니다. 센서 축은 화면이 돌아도 따라 돌지 않는다.
         * @param quarterTurns 화면 회전을 90 도 단위로 센 값(Android `Display.getRotation` 의 `ROTATION_90` = 1, 웹 `orientationAngle` / 90).
         * @details 출처: https://developer.android.com/develop/sensors-and-location/sensors/sensors_overview#sensors-coords
         */
        static float3 toScreenGyro( const float3& deviceRate, uint32 quarterTurns );
    };
} // namespace sw
