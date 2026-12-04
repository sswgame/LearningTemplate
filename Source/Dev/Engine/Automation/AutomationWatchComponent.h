/**
 * @file AutomationWatchComponent.h
 * @brief `AutomationWatchQuery::findTargetComponent` 의 정의입니다 — 컴포넌트를 찾는 감시 값 구현(.cpp)만 include 한다.
 * @details `AutomationWatchRegistry.h` 는 에디터 창(View)이 include 해도 되는 `Dev/Tools/Client/` 헤더(`AutomationLogCapture.h`)가 include 하므로 씬 헤더(GameObject)를 끌어오지 않는다(EditorLayers.toml panelViewGuard).
 */
#pragma once
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Object/GameObject/GameObject.h"

namespace sw
{
    template <typename TComponent>
    const TComponent* AutomationWatchQuery::findTargetComponent( const utf8* pWhat, AutomationWatchValue& outValue ) const
    {
        const TComponent* pComponent = _pTargetObject != nullptr ? _pTargetObject->getComponent<TComponent>() : nullptr;
        if ( pComponent == nullptr )
            outValue.setText( describeMissing( pWhat ) );
        return pComponent;
    }
} // namespace sw
