/**
 * @file DualSenseHidPad.h
 * @brief DualSense 를 Windows HID 로 여는 형식입니다. XInput 은 DualSense 를 내지 않고 모션 센서도 없다.
 * @details GameInput 의 모션 API 는 v0 에서만 있고 v1 에서 빠졌으며 새 판은 재배포 패키지를 함께 내야 해 HID 를 직접 읽는다.
 *          출처: https://learn.microsoft.com/en-gb/gaming/gdk/docs/reference/input/gameinput-v0/structs/gameinputmotionstate-v0
 *          열거 · 열기: https://learn.microsoft.com/en-us/windows-hardware/drivers/hid/finding-and-opening-a-hid-collection
 *          읽기: https://learn.microsoft.com/en-us/windows-hardware/drivers/hid/obtaining-hid-reports
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/Windows/ScopedWindowsHandle.h"
#include "Core/Container/vector.h"

#include "Engine/Platform/Input/Core/DualSenseCalibration.h"

namespace sw
{
    /**
     * @class DualSenseHidPad
     * @brief 처음 찾은 DualSense 하나를 겹친 I/O 로 열어 매 프레임 쌓인 보고를 기다리지 않고 읽습니다.
     * shortcut: 진동 · DualShock 4 · Switch 패드는 다루지 않는다. 그 패드의 자이로를 요청받으면 형식을 더한다.
     */
    class DualSenseHidPad
    {
    public:
        DualSenseHidPad();
        ~DualSenseHidPad();

        DualSenseHidPad( const DualSenseHidPad& )            = delete;
        DualSenseHidPad& operator=( const DualSenseHidPad& ) = delete;

        /** @brief 꽂혀 있는 DualSense 를 찾아 엽니다. HID 목록을 훑으므로 간격을 두고 부릅니다. */
        [[nodiscard]] bool open();
        void               close();
        bool               isOpen() const { return _device.isValid(); }

        /**
         * @brief 쌓인 입력 보고를 모두 읽습니다. 스틱 · 버튼은 마지막 보고, 각속도는 읽은 보고의 평균입니다.
         * @return 읽기가 실패하면(뽑힘) false 입니다. 새 보고가 없으면 직전 상태를 그대로 줍니다.
         */
        [[nodiscard]] bool read( DualSenseState& outState );

    private:
        [[nodiscard]] bool openPath( const wchar_t* pPath );
        /** @brief 다음 보고의 읽기를 겁니다. 실패하면 false 입니다. */
        [[nodiscard]] bool requestRead();

    private:
        ScopedWindowsHandle    _device;
        ScopedWindowsHandle    _readEvent;
        OVERLAPPED             _overlapped;
        vector<uint8>          _buffer;
        DualSenseCalibration   _calibration;
        DualSenseState         _state;
        uint8                  _bBluetooth         : 1;
        uint8                  _bReadPending       : 1;
        uint8                  _bOpenFailureLogged : 1; ///< 1 초마다 다시 열어 보므로 실패 로그는 한 번만 남긴다
        [[maybe_unused]] uint8 _reserved           : 5;
    };
} // namespace sw
