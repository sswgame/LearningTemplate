/**
 * @file WebGamepadBackend.h
 * @brief Gamepad API 로 웹 패드 칸 하나를 읽는 `WebGamepadBackend` 를 선언합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/Web/WebPadMotion.h"

#if defined( SW_PLATFORM_WEB )

namespace sw
{
    /**
     * @class WebGamepadBackend
     * @brief 웹 패드 칸 하나의 백엔드입니다. 프레임마다 Gamepad API 를 읽어 패드에 넣는다(standard 배치만 — `PlatformGamepadLayout`).
     * @details Gamepad 인터페이스에는 모션 · 자이로 속성이 없어(https://www.w3.org/TR/gamepad/) 패드 자체 자이로는 칸마다 WebHID 로 읽고(`WebPadMotion` — Sony · Switch),
     *          기기 본체의 자이로는 `devicemotion` 으로 온다(`WebWindow::onDeviceMotion`).
     */
    class WebGamepadBackend final : public IGamepadBackend
    {
    public:
        explicit WebGamepadBackend( uint32 padIndex );

        void poll( GamepadDevice& pad, float32 deltaTime ) override;
        // 웹 Gamepad API 의 진동(`vibrationActuator`)은 emscripten html5 API 에 없다 — 세기만 패드에 남는다.
        bool setVibration( [[maybe_unused]] float32 leftMotor, [[maybe_unused]] float32 rightMotor ) override { return true; }
        void stopVibration() override {}
        // Gamepad API 에는 적응형 방아쇠가 없다(https://w3c.github.io/gamepad/). WebHID 는 자이로를 원할 때만 여는 장치라 출력에 쓰지 않는다.
        bool setTriggerEffect( [[maybe_unused]] GamepadTrigger trigger, [[maybe_unused]] const GamepadTriggerEffect& effect ) override { return false; }
        void flushOutput( [[maybe_unused]] float32 deltaTime ) override {} // 내는 출력이 없다

    private:
        WebPadMotion           _motion; ///< 패드 자체 자이로(WebHID)
        uint32                 _padIndex;
        uint8                  _bMappingReported : 1; ///< standard 배치가 아닌 패드를 이미 알렸다
        [[maybe_unused]] uint8 _reserved         : 7;
    };
} // namespace sw

#endif
