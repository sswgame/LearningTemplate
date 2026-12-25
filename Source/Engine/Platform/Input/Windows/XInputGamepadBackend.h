/**
 * @file XInputGamepadBackend.h
 * @brief Windows 입력 백엔드의 장치 형식입니다. XInput 게임패드 백엔드(`IGamepadBackend`)와 Win32 원시 마우스 보고(`RAWMOUSE`) 읽기, 커서 표시 카운터.
 * @details Windows 빌드만 짓는 폴더의 헤더라 OS 헤더를 include 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Countdown.h"

#include "Engine/Platform/Input/Devices/GamepadDevice.h"
#include "Engine/Platform/Input/Windows/HidGamepad.h"

namespace sw
{
    /**
     * @class XInputGamepadBackend
     * @brief Windows XInput API 로 하드웨어 게임패드를 폴링하고 진동을 보내는 `GamepadDevice` 의 백엔드입니다.
     * @details 빈 칸은 XInput 패드를 먼저, 없으면 DualSense · DualShock 4 · Switch Pro · Joy-Con 을 HID 로 찾는다(자이로 · 진동 · 적응형 방아쇠 포함, `HidGamepad`).
     *          패드는 낮은 빈 칸부터 차고, 칸들이 함께 든 `PadClaimTracker` 가 한 패드를 두 칸이 쥐지 않게 한다.
     *          칸 번호는 XInput 사용자 번호가 아니다 — 칸이 쥔 패드는 뽑힐 때까지 그 칸에 남고, 나중에 꽂힌 패드는 XInput 번호가 몇이든 그때 빈 가장 낮은 칸이 쥔다.
     */
    class SW_API XInputGamepadBackend final : public IGamepadBackend
    {
    public:
        /** @param pClaimTracker 네 칸이 함께 드는 하드웨어 표입니다(`InputSubsystem::registerPlatformGamepads` 가 하나를 만들어 넘긴다). */
        XInputGamepadBackend( uint32 slotIndex, shared_ptr<PadClaimTracker> pClaimTracker );

        void               poll( GamepadDevice& pad, float32 deltaTime ) override;
        GamepadBatteryInfo getBatteryInfo() const override;
        bool               setVibration( float32 leftMotor, float32 rightMotor ) override;
        void               stopVibration() override;
        /** @brief HID 로 연 DualSense 만 받습니다. XInput 에는 적응형 방아쇠가 없습니다. */
        bool setTriggerEffect( GamepadTrigger trigger, const GamepadTriggerEffect& effect ) override;
        /** @brief HID 로 연 패드에 실린 출력을 내보냅니다. XInput 진동은 `setVibration` 이 바로 냅니다. */
        void flushOutput( float32 deltaTime ) override;

    private:
        /** @brief 쥔 XInput 사용자의 상태를 읽어 @p pad 에 넣습니다. 뽑혔으면 번호를 놓고 끊김을 알립니다. */
        void pollXInput( GamepadDevice& pad );
        void pollHidPad( GamepadDevice& pad, float32 deltaTime );

    private:
        uint32                      _slotIndex;      ///< 패드 칸 번호
        optional<uint32>            _xInputUser;     ///< 이 칸이 쥔 XInput 사용자 번호. 비었으면 XInput 패드가 없다
        RealCountdown               _reconnectTimer; ///< 빈 칸이 패드를 다음에 찾을 때까지 남은 시간(쉬면 첫 프레임에 바로 찾는다)
        shared_ptr<PadClaimTracker> _pClaimTracker;
        HidGamepad                  _hidPad;
    };

    /**
     * @struct Win32RawMouseUtil
     * @brief 외부 형식 `RAWMOUSE`(WM_INPUT)를 픽셀 이동량으로 읽는 함수 묶음입니다. 등록 · 해제는 `InputSubsystemWin32.cpp` 가 잠금과 함께 한다.
     * @details 상대 보고(보통 마우스)는 그대로, 절대 보고(원격 데스크톱 · 가상 머신 · 펜 — `MOUSE_MOVE_ABSOLUTE`)는 0..65535 정규 좌표를
     *          화면 픽셀로 바꿔 직전 보고와의 차이를 낸다(언리얼 `FWindowsApplication` 의 WM_INPUT 처리와 같은 규칙).
     */
    struct Win32RawMouseUtil
    {
        /** @brief 절대 보고의 정규 좌표 최댓값입니다(`RAWMOUSE` 문서 — 0..65535). */
        static constexpr LONG kAbsoluteRange = 65535;

        /**
         * @brief 절대 보고가 가리키는 화면 사각형입니다. `MOUSE_VIRTUAL_DESKTOP` 이면 가상 데스크톱 전체, 아니면 주 모니터입니다.
         * @return `left` · `top` 은 원점, `right` · `bottom` 은 너비 · 높이입니다(`RAWMOUSE` 문서 예제와 같은 모양).
         */
        [[nodiscard]] static RECT getAbsoluteArea( const RAWMOUSE& mouse )
        {
            if ( ( mouse.usFlags & MOUSE_VIRTUAL_DESKTOP ) != 0 )
                return RECT{ GetSystemMetrics( SM_XVIRTUALSCREEN ), GetSystemMetrics( SM_YVIRTUALSCREEN ), GetSystemMetrics( SM_CXVIRTUALSCREEN ), GetSystemMetrics( SM_CYVIRTUALSCREEN ) };
            return RECT{ 0, 0, GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ) };
        }

        /**
         * @brief 보고 하나의 이동량(픽셀)입니다.
         * @param absoluteArea 절대 보고일 때만 읽는 화면 사각형입니다(`getAbsoluteArea`). 테스트가 고정 값을 넣는다.
         * @param inoutLastAbsolute 직전 절대 보고의 픽셀 좌표입니다. 첫 절대 보고는 기준점이 없어 이동 0 이다(시작할 때 시점이 튀지 않게).
         *        상대 보고가 오면 비운다 — 장치가 바뀐 뒤의 첫 절대 보고도 기준점 없이 시작한다.
         */
        [[nodiscard]] static float2 readMotion( const RAWMOUSE& mouse, const RECT& absoluteArea, optional<int2>& inoutLastAbsolute )
        {
            if ( ( mouse.usFlags & MOUSE_MOVE_ABSOLUTE ) == 0 )
            {
                inoutLastAbsolute = nullopt;
                return float2{ static_cast<float32>( mouse.lLastX ), static_cast<float32>( mouse.lLastY ) };
            }

            const int2 absolute{ static_cast<int32>( MulDiv( mouse.lLastX, absoluteArea.right, kAbsoluteRange ) + absoluteArea.left ),
                                 static_cast<int32>( MulDiv( mouse.lLastY, absoluteArea.bottom, kAbsoluteRange ) + absoluteArea.top ) };
            float2     motion{};
            if ( inoutLastAbsolute.has_value() )
                motion = float2{ static_cast<float32>( absolute._x - inoutLastAbsolute->_x ), static_cast<float32>( absolute._y - inoutLastAbsolute->_y ) };
            inoutLastAbsolute = absolute;
            return motion;
        }
    };

    /**
     * @struct Win32CursorUtil
     * @brief OS 커서 표시 카운터(`ShowCursor`)를 다루는 함수 묶음입니다.
     */
    struct Win32CursorUtil
    {
        /**
         * @brief 표시 카운터를 보임(0 이상) 또는 숨김(음수) 쪽으로 넘기고, 넘긴 뒤의 카운터를 돌려줍니다.
         * @details 카운터는 스레드 입력 큐마다 하나라 다른 코드(미들웨어 · 셸 확장)도 움직인다. 한 번 불러서는 문턱을 못 넘을 수 있어
         *          넘을 때까지 부른다(언리얼 `FWindowsCursor::Show` 와 같다). 부를 때마다 카운터가 하나씩 움직이므로 반복은 끝난다.
         */
        static int32 setCursorVisible( bool bVisible )
        {
            int32 count = 0;
            if ( bVisible )
            {
                do
                {
                    count = ShowCursor( TRUE );
                } while ( count < 0 );
                return count;
            }
            do
            {
                count = ShowCursor( FALSE );
            } while ( count >= 0 );
            return count;
        }
    };
} // namespace sw
