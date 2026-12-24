/**
 * @file HidGamepad.h
 * @brief XInput 이 내지 않는 패드(DualSense · DualShock 4 · Switch Pro)를 Windows HID 로 여는 형식입니다.
 * @details GameInput 의 모션 API 는 v0 에서만 있고 v1 에서 빠졌으며 새 판은 재배포 패키지를 함께 내야 해 HID 를 직접 읽는다.
 *          출처: https://learn.microsoft.com/en-gb/gaming/gdk/docs/reference/input/gameinput-v0/structs/gameinputmotionstate-v0
 *          열거 · 열기: https://learn.microsoft.com/en-us/windows-hardware/drivers/hid/finding-and-opening-a-hid-collection
 *          읽기 · 쓰기: https://learn.microsoft.com/en-us/windows-hardware/drivers/hid/obtaining-hid-reports
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/Windows/ScopedWindowsHandle.h"
#include "Core/Container/vector.h"

#include "Engine/Platform/Input/Core/HidPadState.h"
#include "Engine/Platform/Input/Core/SonyPadProtocol.h"
#include "Engine/Platform/Input/Core/SwitchPadProtocol.h"

namespace sw
{
    /**
     * @class HidGamepad
     * @brief 처음 찾은 지원 패드 하나를 겹친 I/O 로 열어 매 프레임 쌓인 보고를 기다리지 않고 읽습니다.
     * shortcut: 패드 하나만 열고 진동은 다루지 않는다. 여러 HID 패드 · 진동 요청이 오면 칸마다 열고 출력 보고를 더한다.
     */
    class HidGamepad
    {
    public:
        HidGamepad();
        ~HidGamepad();

        HidGamepad( const HidGamepad& )            = delete;
        HidGamepad& operator=( const HidGamepad& ) = delete;

        /** @brief 꽂혀 있는 지원 패드를 찾아 엽니다. HID 목록을 훑으므로 간격을 두고 부릅니다. */
        [[nodiscard]] bool open();
        void               close();
        bool               isOpen() const { return _device.isValid(); }
        /** @brief 입력을 내는 상태입니다. Switch 는 초기화가 끝나야 참입니다. */
        bool isReady() const { return isOpen() && ( _kind == Kind::Sony || _switch.isReady() ); }

        /**
         * @brief 쌓인 입력 보고를 모두 읽고 초기화 명령이 있으면 보냅니다. 스틱 · 버튼은 마지막 보고, 각속도는 읽은 보고의 평균입니다.
         * @return 읽기 · 쓰기가 실패하거나(뽑힘) 패드 초기화가 실패하면 false 입니다. 새 보고가 없으면 직전 상태를 그대로 줍니다.
         */
        [[nodiscard]] bool read( float32 deltaTime, HidPadState& outState );

    private:
        enum class Kind : uint8
        {
            Sony = 0,
            Switch,
        };

        [[nodiscard]] bool openPath( const wchar_t* pPath );
        /** @brief 다음 보고의 읽기를 겁니다. 실패하면 false 입니다. */
        [[nodiscard]] bool requestRead();
        /** @brief Switch 초기화 명령을 보냅니다. 앞 쓰기가 끝나지 않았으면 다음 프레임에 봅니다. */
        [[nodiscard]] bool writeCommand( float32 deltaTime );
        void               logOpenFailureOnce( const utf8* pReason );

    private:
        ScopedWindowsHandle    _device;
        ScopedWindowsHandle    _readEvent;
        ScopedWindowsHandle    _writeEvent;
        OVERLAPPED             _overlapped;
        OVERLAPPED             _writeOverlapped;
        vector<uint8>          _buffer;
        vector<uint8>          _writeBuffer;
        SonyPadProtocol        _sony;
        SwitchPadProtocol      _switch;
        HidPadState            _state;
        Kind                   _kind;
        uint8                  _bReadPending       : 1;
        uint8                  _bWritePending      : 1;
        uint8                  _bOpenFailureLogged : 1; ///< 1 초마다 다시 열어 보므로 실패 로그는 한 번만 남긴다
        [[maybe_unused]] uint8 _reserved           : 5;
    };
} // namespace sw
