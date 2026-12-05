#include "pch.h"

#include "Engine/Input/Linux/LinuxGamepadDevice.h"

#include "Framework/TestCaseRegistration.h"

#include <cerrno>
#include <linux/input-event-codes.h>
#include <linux/joystick.h>

// LinuxGamepadDeviceTest - joydev 노드 판정과 non-blocking read 결과 판정(nogpu).

using namespace sw;

/**
 * @brief [LinuxGamepadDeviceTest] EINTR 은 다시 읽고, 파일 끝 · 부분 읽기는 연결 해제다(뽑힌 패드가 연결된 채 남지 않는다)
 */
SW_TEST_CASE( LinuxGamepadDeviceTest, ReadResultRetriesInterruptAndDisconnectsOnShortRead )
{
    using Result               = LinuxGamepadDevice::JoystickReadResult;
    constexpr int64 kEventSize = static_cast<int64>( sizeof( js_event ) );

    SW_EXPECT_TRUE( LinuxGamepadDevice::classifyJoystickRead( kEventSize, 0 ) == Result::Event );
    SW_EXPECT_TRUE( LinuxGamepadDevice::classifyJoystickRead( -1, EAGAIN ) == Result::Empty );
    SW_EXPECT_TRUE( LinuxGamepadDevice::classifyJoystickRead( -1, EINTR ) == Result::Interrupted );
    SW_EXPECT_TRUE( LinuxGamepadDevice::classifyJoystickRead( -1, ENODEV ) == Result::Disconnected );
    SW_EXPECT_TRUE( LinuxGamepadDevice::classifyJoystickRead( 0, 0 ) == Result::Disconnected );
    SW_EXPECT_TRUE( LinuxGamepadDevice::classifyJoystickRead( kEventSize - 1, 0 ) == Result::Disconnected );
}

/**
 * @brief [LinuxGamepadDeviceTest] 게임패드 버튼이 하나라도 있어야 패드다. 마우스 버튼만 있는 joydev 노드(가상 머신의 절대 좌표 마우스)는 열지 않는다
 */
SW_TEST_CASE( LinuxGamepadDeviceTest, ButtonMapNeedsAGamepadButton )
{
    const uint16 arrPad[]{ BTN_A, BTN_B };
    const uint16 arrMouse[]{ BTN_LEFT, BTN_RIGHT };
    SW_EXPECT_TRUE( LinuxGamepadDevice::isGamepadButtonMap( arrPad, 2 ) );
    SW_EXPECT_FALSE( LinuxGamepadDevice::isGamepadButtonMap( arrMouse, 2 ) );
    SW_EXPECT_FALSE( LinuxGamepadDevice::isGamepadButtonMap( nullptr, 2 ) );
}
