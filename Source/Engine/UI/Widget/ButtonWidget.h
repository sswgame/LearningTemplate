/**
 * @file ButtonWidget.h
 * @brief 누르는 버튼입니다(UMG 의 Button, 유니티의 Button, Godot 의 Button 에 해당).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/UI/Widget/BorderPanel.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ButtonWidget
     * @brief 포커스를 받는 테두리 패널입니다. 자식(텍스트, 이미지)을 감싸고, 상태(보통, 호버, 누름, 꺼짐)마다 배경 브러시를 바꿉니다.
     * @details 클릭은 왼쪽 버튼을 이 버튼 위에서 누르고 이 버튼 위에서 떼는 것이다(누른 동안 포인터를 잡으며, 밖에서 떼면 클릭이 아니다. Slate 와 같다). 포커스를 가진 채 `UI.Accept` 를 눌러도 클릭이다.
     *          클릭하면 `getOnClicked()` 를 부르고, `_command` 가 있으면 화면의 명령(`UIScreen::onCommand`, UI 문서가 쓰는 경로)을 낸다. 누르면 포커스가 이 버튼으로 온다. 포커스 표시는 포커스 테두리(탐색 방식)다.
     */
    REFLECT( Category = "UI", DisplayName = "Button", Tooltip = "Focusable bordered panel that fires a click" )
    class SW_API ButtonWidget : public BorderPanel
    {
    public:
        REFLECT_BODY( Override );

        /** @brief 클릭 알림입니다(인자는 버튼 번호). */
        using ClickedDelegate = MulticastDelegate<void( WidgetID )>;

        ButtonWidget();
        ~ButtonWidget() override;

        /** @brief 명령 @p command 를 내는 단추에 빈 글(`getChild( 0 )` 의 `TextWidget`) 하나를 담아 만듭니다. 코드가 짓는 목록의 줄입니다. */
        [[nodiscard]] static unique_ptr<Widget> makeTextButton( const hashed_string& command );

        bool             supportsFocus() const override { return true; }
        ClickedDelegate& getOnClicked() { return _onClicked; }
        /** @brief 이 버튼 위에서 눌렀고 아직 떼지 않았으면 true 입니다(포인터를 잡았다 — `hasPointerCapture`). */
        bool isPressed() const { return hasPointerCapture(); }
        /** @brief 클릭하면 화면에 보낼 명령입니다. 비면 명령을 내지 않습니다. */
        const hashed_string& getCommand() const { return _command; }
        void                 setCommand( const hashed_string& command ) { _command = command; }

        /** @brief 상태별 브러시를 바꿉니다(보통은 `setBackground`). Paint. */
        void setStateBrushes( const UIBrush& hovered, const UIBrush& pressed, const UIBrush& disabled );

        UIReply onPointerEvent( const UIPointerEvent& event, UIRoutePhase phase ) override;
        UIReply onActionEvent( const UIActionEvent& event, UIRoutePhase phase ) override;
        /** @brief 기본 상태에 누름(`:pressed`)을 더합니다. */
        UIStyleState computeStyleStates() const override;
        /** @brief 단추로 내보입니다. 이름은 `accessibleName`, 없으면 안의 글입니다. 안의 글은 따로 읽지 않습니다. */
        void describeAccessible( AccessibleInfo& outInfo ) override;

    protected:
        /** @brief 꺼짐 > 누름 > 호버 > 기본 순으로 상태 브러시를 고릅니다. */
        const UIBrush& selectBackgroundBrush( UIStyleState styleStates ) const override;
        /** @brief 클릭됐을 때 부릅니다. 기본 구현은 알림을 부르고, 체크 상자는 값을 뒤집은 뒤 부릅니다. */
        virtual void handleClick();

    private:
        ClickedDelegate _onClicked;
        PROPERTY( DisplayName = "Hovered Brush" )
        UIBrush _hoveredBrush{};
        PROPERTY( DisplayName = "Pressed Brush" )
        UIBrush _pressedBrush{};
        PROPERTY( DisplayName = "Disabled Brush" )
        UIBrush _disabledBrush{};
        PROPERTY( DisplayName = "Command", Tooltip = "Command sent to the screen when clicked (UIScreen::onCommand)" )
        hashed_string _command{};
    };
} // namespace sw
