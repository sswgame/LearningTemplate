#include "pch.h"

#include "Engine/UI/Accessibility/UIAccessibilityActions.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/UI/Accessibility/UIAccessibilitySnapshot.h"
#include "Engine/UI/Accessibility/UIAccessibilitySubsystem.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Screen/UIScreenStack.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/SliderWidget.h"
#include "Engine/UI/WidgetTree/UIReply.h"
#include "Engine/UI/WidgetTree/UIWidgetPath.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Foundation/Reflection/HasStaticType.h"

#include <utility>

namespace sw
{
    namespace
    {
        struct UIAccessibilityActionsInternal
        {
            /** @brief 사람이 입력할 수 있는 화면만 찾습니다. 스크린 리더가 쥔 요소는 낡을 수 있어(뒤에 모달이 떴다) 시킬 때 다시 본다. */
            static UIScreen* findInteractiveScreen( const UISubsystem& ui, uint32 screen )
            {
                vector<UIScreen*> listScreen;
                UIAccessibilitySubsystem::collectInteractiveScreens( ui.getScreenStack().getScreens(), listScreen );
                for ( UIScreen* pScreen : listScreen )
                {
                    if ( pScreen->getHandle() == UIScreenHandle{ screen } )
                        return pScreen;
                }
                return nullptr;
            }

            /** @brief (화면, 위젯)을 찾습니다. 없거나 보이지 않거나(읽을 노드가 없다) 꺼졌으면 nullptr 입니다. 그런 위젯은 사람도 누르지 못한다. */
            static Widget* findEnabledWidget( const UISubsystem& ui, uint32 screen, const WidgetID& widget )
            {
                UIScreen* pScreen = findInteractiveScreen( ui, screen );
                if ( pScreen == nullptr )
                    return nullptr;
                // 서비스의 캐시 스냅샷(UI 갱신마다 새로 뽑고 시킨 일 뒤에도 버린다)에서 노드를 찾는다 — 동작마다 화면 트리를 훑어 새로 짓지 않는다.
                if ( engine::EngineScopeUtil::getSubsystem<UIAccessibilitySubsystem>().getOrCreateSnapshot().findNode( screen, widget ).has_value() == false )
                    return nullptr;
                Widget* pWidget = pScreen->getTree().findWidgetByID( widget );
                return pWidget != nullptr && pWidget->isEnabledInHierarchy() ? pWidget : nullptr;
            }
        };
    } // namespace

    bool UIAccessibilityActions::invoke( UISubsystem& ui, uint32 screen, const WidgetID& widget )
    {
        Widget* pWidget = UIAccessibilityActionsInternal::findEnabledWidget( ui, screen, widget );
        if ( pWidget == nullptr )
            return false;
        WidgetTree&  tree = *pWidget->getTree();
        UIWidgetPath path{};
        if ( UIWidgetPath::tryMakePathTo( tree, widget, path ) == false )
            return false;
        UIActionEvent event{};
        event._action = hashed_string( UIActionName::kAccept );
        WidgetID   handler{ kInvalidWidgetID };
        const bool bHandled = UIWidgetPath::routeActionEvent( tree, path, event, handler ).isHandled();
        engine::EngineScopeUtil::getSubsystem<UIAccessibilitySubsystem>().invalidateSnapshot(); // 누른 일이 화면 · 상태를 바꿨을 수 있다
        return bHandled;
    }

    bool UIAccessibilityActions::focus( UISubsystem& ui, uint32 screen, const WidgetID& widget )
    {
        Widget* pWidget = UIAccessibilityActionsInternal::findEnabledWidget( ui, screen, widget );
        if ( pWidget == nullptr )
            return false;
        const bool bFocused = ui.getInputRouter().getFocusManager().setFocus( *pWidget->getTree(), widget );
        engine::EngineScopeUtil::getSubsystem<UIAccessibilitySubsystem>().invalidateSnapshot(); // 포커스 상태가 노드에 들어 있다
        return bFocused;
    }

    bool UIAccessibilityActions::setRangeValue( UISubsystem& ui, uint32 screen, const WidgetID& widget, float32 value )
    {
        SliderWidget* pSlider = TypeCastUtil::castTo<SliderWidget>( UIAccessibilityActionsInternal::findEnabledWidget( ui, screen, widget ) );
        if ( pSlider == nullptr )
            return false;
        pSlider->setValueFromUser( value );
        engine::EngineScopeUtil::getSubsystem<UIAccessibilitySubsystem>().invalidateSnapshot(); // 값이 노드에 들어 있다
        return true;
    }
} // namespace sw
