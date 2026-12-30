/**
 * @file PlatformInputConverter.h
 * @brief 콜백 입력 창(웹 · Android)이 실은 `PlatformInputEvent` 가운데 OS 마다 뜻이 다른 것(키 번호 · 패드)을 옮기는 `PlatformInputConverter` 를 선언합니다.
 * @details 정의는 OS 폴더에 하나씩 있다(`Web/InputSubsystemWeb.cpp` · `Android/InputSubsystemAndroid.cpp`). 뜻이 같은 종류는 `PlatformInputSubsystem.cpp` 가 옮긴다.
 */
#pragma once
#include "Engine/Platform/Input/Core/Key.h"

#if defined( SW_PLATFORM_WEB ) || defined( SW_PLATFORM_ANDROID )

namespace sw
{
    struct PlatformInputEvent;

    class InputSubsystem;

    /** @struct PlatformInputConverter @brief 콜백 입력 창의 OS 마다 다른 입력을 엔진 값으로 옮깁니다. */
    struct PlatformInputConverter
    {
        /** @brief 키 이벤트의 엔진 키입니다. 모르는 키는 `Key::Unknown` 입니다. */
        static Key toKey( const PlatformInputEvent& event );
        /** @brief 패드의 키 · 축 이벤트(`GamepadKeyDown` · `GamepadKeyUp` · `GamepadAxis`)를 원시 이벤트로 @p input 에 넣습니다. 엔진이 쓰지 않는 키 · 축은 버립니다. */
        static void postGamepadEvent( InputSubsystem& input, const PlatformInputEvent& event );
    };
} // namespace sw

#endif
