/**
 * @file StealthCorpseComponent.h
 * @brief 쓰러지면 발견될 수 있는 몸입니다. 옮기기는 `GrabberComponent`, 숨기기는 `HidingSpotComponent::enter` 를 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class StealthCorpseComponent
     * @brief `State.Dead` 태그가 붙고 숨겨지지 않았으면 `StealthObserverComponent` 가 보고 수색을 시작합니다. 한 번 발견되면 다시 놀라지 않습니다.
     */
    REFLECT( Category = "Stealth", DisplayName = "Stealth Body", Tooltip = "Observers who see this dead body start searching" )
    class SW_GAME_API StealthCorpseComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( StealthCorpseComponent );

        explicit StealthCorpseComponent( GameObject& owner )
            : Component{ owner }
            , _bFound{ SW_FALSE }
        {
        }
        ~StealthCorpseComponent() override = default;

        bool isFound() const { return _bFound != SW_FALSE; }
        void markDiscovered() { _bFound = SW_TRUE; }

    private:
        PROPERTY( RuntimeState, Category = "Stealth", DisplayName = "Found" )
        uint8 _bFound : 1;
    };
} // namespace sw
