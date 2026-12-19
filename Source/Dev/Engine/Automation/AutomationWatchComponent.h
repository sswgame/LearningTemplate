/**
 * @file AutomationWatchComponent.h
 * @brief 컴포넌트를 찾는 템플릿(`AutomationWatchQuery::findTargetComponent` · `AutomationTarget::findComponent*`)의 정의입니다. 대상의 컴포넌트를 찾는 감시 값 · 개발 명령 · 단계(.cpp)만 include 한다.
 * @details `AutomationWatchRegistry.h` 는 에디터 창(View)이 include 해도 되는 `Dev/Tools/Client/` 헤더(`AutomationLogCapture.h`)가 include 하므로 씬 헤더(GameObject)를 끌어오지 않는다(EditorLayers.toml panelViewGuard).
 */
#pragma once
#include "Core/String/formatString.h"

#include "Dev/Engine/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Automation/IAutomationStepContext.h"

#include "Engine/Object/GameObject/GameObject.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    template <typename TComponent>
    const TComponent* AutomationWatchQuery::findTargetComponent( AutomationWatchValue& outValue ) const
    {
        const TComponent* pComponent = _pTargetObject != nullptr ? _pTargetObject->getComponent<TComponent>() : nullptr;
        if ( pComponent == nullptr )
            outValue.setText( describeMissing( TComponent::StaticType()->_name.c_str() ) );
        return pComponent;
    }

    template <typename TComponent, typename TObject>
    expected<TComponent*> AutomationTarget::findComponentOnObject( const expected<TObject*>& found, string_view target )
    {
        using TPlain = std::remove_const_t<TComponent>;
        if ( found.has_value() == false )
            return unexpected( found.error() );
        TComponent* const pComponent = ( *found )->template getComponent<TPlain>();
        if ( pComponent == nullptr )
            return failComponent( "the object has no component of that type", target, TPlain::StaticType() );
        return pComponent;
    }

    template <typename TComponent, typename TManager>
    expected<TComponent*> AutomationTarget::findComponent( TManager* pManager, string_view target )
    {
        return findComponentOnObject<TComponent>( find( pManager, target ), target );
    }

    template <typename TComponent>
    expected<TComponent*> AutomationTarget::findComponentInActiveScene( string_view target )
    {
        return findComponentOnObject<TComponent>( findInActiveScene( target ), target );
    }

    template <typename TComponent>
    expected<TComponent*> AutomationTarget::findStartedComponentInActiveScene( string_view target )
    {
        const expected<TComponent*> found = findComponentInActiveScene<TComponent>( target );
        if ( found.has_value() && ( *found )->isStarted() == false )
            return failComponent( "the component has not started yet", target, std::remove_const_t<TComponent>::StaticType() );
        return found;
    }

    template <typename TComponent>
    TComponent* AutomationTarget::findComponentForStep( IAutomationStepContext& context, const AutomationStep& step, string_view target )
    {
        const expected<TComponent*> found = findComponent<TComponent>( context.findActiveObjectManager(), target );
        if ( found.has_value() == false )
        {
            context.recordFailure( step, toString( found.error() ) );
            return nullptr;
        }
        return *found;
    }
} // namespace sw
