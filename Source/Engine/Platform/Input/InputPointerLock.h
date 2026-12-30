/**
 * @file InputPointerLock.h
 * @brief 마우스 잠금을 쥔 것들과 잠금 · 커서의 상태를 드는 `InputPointerLock` 을 선언합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Delegate.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/InputClaimList.h"
#include "Engine/Platform/Window/CursorShape.h"

namespace sw
{
    enum class WindowPointerLock : uint8;

    /**
     * @class InputPointerLock
     * @brief 게임이 청한 마우스 잠금과, 그것을 지금 걸어도 되는지 가르는 상태(다시 잡음 · Alt) · 삼킨 버튼 · 커서 모양과 숨김입니다.
     * @details OS 에 거는 일은 하지 않는다. 바뀌었다고 답하면 주인(`InputSubsystem`)이 플랫폼 훅을 부른다.
     */
    class SW_API InputPointerLock
    {
    public:
        /** @param onReleased 잠금 구독 하나가 풀린 뒤 부릅니다. */
        explicit InputPointerLock( Delegate<void()> onReleased );

        /** @brief 쥔 잠금을 모두 비우고 삼킨 버튼을 잊습니다. 알리지 않습니다. */
        void clear();
        /** @brief 창이 포커스를 잃었습니다. 클라이언트를 다시 누를 때까지 잡지 않고, Alt 도 뗀 것으로 봅니다(Alt+Tab 의 Alt 뗌은 다른 창으로 간다). */
        void onFocusLost();
        /** @brief @p mode 로 잠그기를 청합니다. 구독이 풀릴 때까지이고, 여럿이 청하면 뒤가 이깁니다. */
        [[nodiscard]] Subscription claim( WindowPointerLock mode ) { return _claims.add( mode ); }
        /** @brief 지금 청한 잠금 방식입니다. 쥔 것이 없으면 `Released` 입니다. */
        WindowPointerLock getWantedMode() const;

        /** @brief 클라이언트를 눌러(또는 전경에서 잠금을 새로 켜서) 잠금을 잡았는지 정합니다. */
        void setEngaged( bool bEngaged ) { _bEngaged = bEngaged ? SW_TRUE : SW_FALSE; }
        bool isEngaged() const { return _bEngaged == SW_TRUE; }
        /** @brief Alt 를 누르고 있는지 정합니다. 누르는 동안 잠금을 쉽니다. @return 바뀌었으면 true 입니다. */
        [[nodiscard]] bool setAltHeld( bool bHeld );
        bool               isAltHeld() const { return _bAltHeld == SW_TRUE; }

        /** @brief 잠금을 잡느라 삼킨 누름의 버튼을 적습니다. 짝인 뗌도 게임에 넘기지 않는다. */
        void consumeButton( MouseButton button );
        /** @brief @p button 이 떼어졌습니다. 삼킨 누름의 짝이면 삼킴을 풀고 true 입니다. */
        [[nodiscard]] bool tryReleaseButton( MouseButton button );
        bool               isButtonConsumed( MouseButton button ) const;

        /** @brief OS 커서를 숨겨 둘지 정합니다. 숨기기는 카운터(Win32 `ShowCursor`)라 바뀔 때만 OS 에 적용한다. @return 바뀌었으면 true 입니다. */
        [[nodiscard]] bool setCursorHidden( bool bHidden );
        /** @brief 커서 모양을 적습니다. @return 지금 OS 에 적용해야 하면 true 입니다(모양이 바뀌었고 커서가 보인다). 숨긴 동안 바뀐 모양은 다시 보일 때 적용한다. */
        [[nodiscard]] bool setCursorShape( CursorShape shape );
        CursorShape        getCursorShape() const { return _cursorShape; }

    private:
        CursorShape                       _cursorShape;
        uint8                             _consumedButtonMask; ///< 삼킨 뒤 아직 떼지 않은 마우스 버튼(`1 << MouseButton`)
        uint8                             _bEngaged      : 1;
        uint8                             _bAltHeld      : 1;
        uint8                             _bCursorHidden : 1;
        [[maybe_unused]] uint8            _reserved      : 5;
        InputClaimList<WindowPointerLock> _claims; ///< 맨 끝 — 다른 멤버보다 먼저 닫힌다
    };
} // namespace sw
