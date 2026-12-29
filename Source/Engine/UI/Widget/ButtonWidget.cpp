#include "pch.h"

#include "Engine/UI/Widget/ButtonWidget.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/UI/Accessibility/UIAccessibilitySnapshot.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Style/UIWidgetSkin.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/UIReply.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

namespace sw
{
    ButtonWidget::ButtonWidget()
        : BorderPanel{}
        , _onClicked{}
    {
        const UIWidgetSkin::Button& skin = engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._button;
        setBackground( skin._brush._normal );
        setStateBrushes( skin._brush._hovered, skin._brush._pressed, skin._brush._disabled );
        setContentPadding( skin._padding );
    }

    ButtonWidget::~ButtonWidget() = default;

    unique_ptr<Widget> ButtonWidget::makeTextButton( const hashed_string& command )
    {
        unique_ptr<ButtonWidget> button = make_unique<ButtonWidget>();
        button->setCommand( command );
        (void)button->addChild( make_unique<TextWidget>() );
        return button;
    }

    void ButtonWidget::setStateBrushes( const UIBrush& hovered, const UIBrush& pressed, const UIBrush& disabled )
    {
        _hoveredBrush  = hovered;
        _pressedBrush  = pressed;
        _disabledBrush = disabled;
        invalidate( WidgetDirty::Paint );
    }

    const UIBrush& ButtonWidget::selectBackgroundBrush( UIStyleState styleStates ) const
    {
        if ( EnumUtil::hasAnyFlag( styleStates, UIStyleState::Disabled ) )
            return _disabledBrush;
        if ( EnumUtil::hasAnyFlag( styleStates, UIStyleState::Pressed ) )
            return _pressedBrush;
        if ( EnumUtil::hasAnyFlag( styleStates, UIStyleState::Hover ) )
            return _hoveredBrush;
        return BorderPanel::selectBackgroundBrush( styleStates );
    }

    UIReply ButtonWidget::onPointerEvent( const UIPointerEvent& event, UIRoutePhase phase )
    {
        // 버블: 안의 텍스트와 이미지가 먼저 지나가고 버튼이 받는다. 누른 동안은 포인터를 잡아 경로의 잎이 버튼이다. 누름은 잡기다(`isPressed`) — :pressed 무효화도 잡기가 한다.
        if ( phase != UIRoutePhase::Bubble || event._button != MouseButton::Left )
            return UIReply::makeUnhandled();
        if ( event._type == UIPointerEventType::Down )
            return UIReply::makeHandled().capturePointer().requestFocus( getID() );
        if ( event._type == UIPointerEventType::Up && isPressed() )
        {
            // 누른 위젯과 뗀 위젯이 같을 때만 클릭이다(밖으로 끌고 나가 떼면 취소).
            float2 local{};
            if ( getGeometry().inverseTransformPoint( event._position, local ) && getGeometry().containsLocal( local ) )
                handleClick();
            return UIReply::makeHandled().releasePointer();
        }
        return UIReply::makeUnhandled();
    }

    UIReply ButtonWidget::onActionEvent( const UIActionEvent& event, UIRoutePhase phase )
    {
        if ( phase != UIRoutePhase::Bubble || event._action != hashed_string( UIActionName::kAccept ) )
            return UIReply::makeUnhandled();
        handleClick();
        return UIReply::makeHandled();
    }

    UIStyleState ButtonWidget::computeStyleStates() const
    {
        return Widget::computeStyleStates() | ( isPressed() ? UIStyleState::Pressed : UIStyleState::None );
    }

    void ButtonWidget::handleClick()
    {
        _onClicked.broadcast( getID() );
        UIScreen* pScreen = getTree() != nullptr ? getTree()->getScreen() : nullptr;
        if ( pScreen != nullptr )
            pScreen->dispatchCommand( _command, *this );
    }

    void ButtonWidget::describeAccessible( AccessibleInfo& outInfo )
    {
        outInfo._role  = AccessibleRole::Button;
        outInfo._bLeaf = true;
        outInfo._name  = getAccessibleName().empty() ? UIAccessibilitySnapshot::collectLabel( *this ) : getAccessibleName();
        if ( isPressed() )
            outInfo._states |= AccessibleState::Pressed;
    }
} // namespace sw
