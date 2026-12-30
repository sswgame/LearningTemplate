/**
 * @file InputSubsystemWeb.cpp
 * @brief 웹의 입력 플랫폼 훅 가운데 웹만의 것(DOM 키 이름 · Gamepad API 패드)입니다. Android 와 같은 훅은 `PlatformInputSubsystem.cpp` 에 있습니다.
 */
#include "pch.h"

#include "Engine/Platform/Input/Core/InputKeyTable.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/PlatformInputConverter.h"
#include "Engine/Platform/Input/Web/WebGamepadBackend.h"
#include "Engine/Platform/Window/PlatformInputEvent.h"

namespace sw
{
    Key PlatformInputConverter::toKey( const PlatformInputEvent& event )
    {
        // 키 표는 모든 플랫폼에서 짓는다(InputKeyTable — 데스크톱 단위 테스트 PlatformInputTest 가 본다). 여기는 플랫폼 입력에서 code 를 꺼내 넘기기만 한다.
        return InputKeyTable::mapWebKeyCode( string_view( event._arrText ) );
    }

    void PlatformInputConverter::postGamepadEvent( [[maybe_unused]] InputSubsystem& input, [[maybe_unused]] const PlatformInputEvent& event )
    {
        // 웹 패드는 이벤트가 아니라 `WebGamepadBackend::poll` 이 읽는다 — 창이 이 종류를 보내지 않는다.
    }

    void InputSubsystem::registerPlatformGamepads()
    {
        registerGamepadSlots<WebGamepadBackend>();
    }
} // namespace sw
