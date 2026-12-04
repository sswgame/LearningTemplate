/**
 * @file XInputGamepadDevice.h
 * @brief Windows XInput 게임패드 구현입니다(GamepadDevice 상속).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/Countdown.h"

#include "Engine/Input/Devices/GamepadDevice.h"

namespace sw
{
    /**
     * @class XInputGamepadDevice
     * @brief Windows XInput API 로 하드웨어 게임패드를 폴링하고 진동을 제어하는 GamepadDevice 구현입니다.
     */
    class SW_API XInputGamepadDevice : public GamepadDevice
    {
    public:
        explicit XInputGamepadDevice( uint32 userIndex = 0 );
        ~XInputGamepadDevice() override = default;

        XInputGamepadDevice( const XInputGamepadDevice& )            = delete;
        XInputGamepadDevice& operator=( const XInputGamepadDevice& ) = delete;

        void poll( float32 deltaTime ) override;
        void pollUser( uint32 userIndex, float32 deltaTime );

        GamepadBatteryInfo getBatteryInfo() const override;

        bool setVibration( float32 leftMotor, float32 rightMotor ) override;
        void setVibration( float32 leftMotor, float32 rightMotor, uint32 userIndex ) const;
        void stopVibration() override;

    protected:
        bool isHardwareConnected() const override { return _bConnected == SW_TRUE; }

    private:
        /**
         * @brief 연결이 끊긴 상태로 비웁니다(버튼, 스틱, 트리거). 이번에 끊겼으면(@p bWasConnected) 연결 콜백에 알립니다.
         * @details `XInputGetState` 를 찾지 못했을 때, 호출이 실패했을 때, 비 Windows 스텁이 함께 쓴다.
         */
        void markDisconnected( uint32 userIndex, bool bWasConnected );

        /** @brief 끊긴 동안 다시 물어보는 간격입니다. 없는 패드에 `XInputGetState` 를 매 프레임 부르면 느리다. */
        static constexpr Duration kReconnectInterval = Duration::fromSeconds( 1 );

    private:
        [[maybe_unused]] RealCountdown _reconnectTimer; ///< 끊긴 동안 다음에 물어볼 때까지 남은 시간(쉬면 첫 프레임에 바로 묻는다)
        uint8                          _bConnected  : 1;
        [[maybe_unused]] uint8         _reservedPad : 7;
    };

} // namespace sw
