/**
 * @file WebPadMotion.h
 * @brief 웹 패드 칸 하나의 자체 자이로입니다. WebHID 보고(WebPadMotion.js)를 `SonyPadProtocol` · `SwitchPadProtocol` 로 읽어 `GamepadDevice::setSensorGyro` 로 넣습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Platform/Input/Core/SonyPadProtocol.h"
#include "Engine/Platform/Input/Core/SwitchPadProtocol.h"

#if defined( SW_PLATFORM_WEB )

namespace sw
{
    class GamepadDevice;

    /** @class WebPadMotion @brief 패드 칸 하나의 WebHID 자이로 상태입니다. 칸마다 제 HID 장치를 묶으므로 패드 여럿이 저마다 자이로를 냅니다. */
    class WebPadMotion
    {
    public:
        explicit WebPadMotion( uint32 padIndex );

        /**
         * @brief 이 칸의 패드에 묶인 HID 장치가 있으면 모인 보고를 읽어 평균 각속도를 @p pad 에 넣습니다. @p bWanted 가 false 면 0 을 둡니다.
         * @details Switch 패드는 초기화 명령(보정 읽기 · IMU 켜기 · 전체 보고 방식)을 프레임마다 주고받고, 끝나야 각속도를 냅니다.
         */
        void poll( GamepadDevice& pad, float32 deltaTime, bool bWanted );
        /** @brief 칸의 패드가 끊기면 장치 묶음을 풀고 각속도를 0 으로 둡니다. */
        void release( GamepadDevice& pad );

    private:
        enum class Stage : uint8
        {
            Idle = 0,    ///< 묶인 장치가 없다
            Calibrating, ///< Sony 보정 보고를 기다린다
            Ready,       ///< 보고를 읽는다(Switch 는 초기화 명령도 여기서 주고받는다)
            Failed,      ///< 모르는 모델이거나, 보정 보고를 읽지 못했거나, Switch 패드가 초기화에 답하지 않았다
        };

        /** @param deviceID `swWebPadMotionAcquire` 가 준 (vendor << 16 | product) */
        void startProtocol( uint32 deviceID );
        void finishCalibration();
        void readReports( GamepadDevice& pad, float32 deltaTime, bool bWanted );
        void reset( GamepadDevice& pad );

    private:
        SonyPadProtocol   _sony;
        SwitchPadProtocol _switch;
        uint32            _padIndex;
        Stage             _stage;
        uint8             _bSwitch : 1; ///< 묶인 장치가 Switch 패드다(아니면 Sony)
    };
} // namespace sw

#endif
