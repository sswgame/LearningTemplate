/**
 * @file WebPadMotion.h
 * @brief 웹 패드 칸 하나의 자체 자이로입니다. WebHID 보고(WebPadMotion.js)를 `SonyPadProtocol` 로 읽어 `GamepadDevice::setSensorGyro` 로 넣습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Platform/Input/Core/SonyPadProtocol.h"

#if defined( SW_PLATFORM_WEB )

namespace sw
{
    class GamepadDevice;

    /** @class WebPadMotion @brief 패드 칸 하나의 WebHID 자이로 상태입니다. */
    class WebPadMotion
    {
    public:
        explicit WebPadMotion( uint32 padIndex );

        /** @brief 이 칸의 패드에 묶인 HID 장치가 있으면 모인 보고를 읽어 평균 각속도를 @p pad 에 넣습니다. @p bWanted 가 false 면 0 을 둡니다. */
        void poll( GamepadDevice& pad, bool bWanted );
        /** @brief 칸의 패드가 끊기면 장치 묶음을 풀고 각속도를 0 으로 둡니다. */
        void release( GamepadDevice& pad );

    private:
        enum class Stage : uint8
        {
            Idle = 0, ///< 묶인 장치가 없다
            Calibrating,
            Ready,
            Failed, ///< 모르는 모델이거나 보정 보고를 읽지 못했다
        };

        void startCalibration( uint16 productID );
        void finishCalibration();
        void readReports( GamepadDevice& pad, bool bWanted );
        void reset( GamepadDevice& pad );

    private:
        SonyPadProtocol _protocol;
        uint32          _padIndex;
        Stage           _stage;
    };
} // namespace sw

#endif
