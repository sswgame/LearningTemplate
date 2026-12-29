/**
 * @file NeedStationComponent.h
 * @brief 상호작용하면 쓴 쪽의 욕구에 행동 하나를 겁니다(구급함의 항생제 · 붕대, 오염된 바늘, 재료를 끓이는 냄비 · 주전자).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class NeedStationComponent
     * @brief 같은 오브젝트의 상호작용(`InteractableComponent`)을 끝낸 쪽의 `NeedsComponent` 에 `_action` 을 겁니다(심즈의 가구 · 좀보이드의 약).
     */
    REFLECT( Category = "Gameplay", DisplayName = "Need Station", Tooltip = "Applies a needs action to whoever uses this object" )
    class SW_GAME_API NeedStationComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( NeedStationComponent );

        explicit NeedStationComponent( GameObject& owner )
            : Component{ owner }
        {
        }
        ~NeedStationComponent() override = default;

        void onBeginPlay() override;

        /** @brief 자율 행동 @p action 을 이 자리에서 할 수 있으면 true 입니다. 재료를 받는 자리는 가방이 없는 주민의 몫이 아닙니다. */
        bool canServeAutonomy( const hashed_string& action ) const { return _action == action && _materialCount <= 0 && isActiveInHierarchy(); }

    private:
        friend struct NeedStationComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        void handleUsed( const GameObject& user );
        /** @brief @p target 의 가방에서 재료를 받고 욕구에 `_action` 을 겁니다. 욕구 · 재료가 없거나 거절되면 false 입니다(게임 스레드, 틱 밖). */
        bool applyTo( GameObject& target );

    private:
        Subscription _usedSubscription; ///< 같은 오브젝트의 상호작용 완료 구독
        PROPERTY( DisplayName = "Action", Tooltip = "Needs action applied to the user" )
        hashed_string _action{};
        PROPERTY( DisplayName = "Material", Tooltip = "Item taken from the user's bag each use (raw meat for a cook pot, dirty water for a kettle)" )
        hashed_string _material{};
        PROPERTY( DisplayName = "Material Count", Min = 0, Tooltip = "Items per use; 0 is free" )
        int32 _materialCount{ 0 };
    };
} // namespace sw
