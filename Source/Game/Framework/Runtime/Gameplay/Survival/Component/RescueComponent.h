/**
 * @file RescueComponent.h
 * @brief 구해야 하는 동료입니다. 둘레의 감염체를 치운 뒤 상호작용하면 그 사람을 따라옵니다(State of Decay 의 생존자 구조).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class RescueComponent
     * @brief 폰에 붙습니다. 따라가기는 그 폰을 쥔 `FollowOwnerAIControllerComponent` 가 하고, 이 컴포넌트는 주인을 정해 줄 뿐입니다.
     * @details 구하기 전에는 주인이 없어 제자리에 있다. 반경 `_safeRadius` 안에 살아 있는 감염체가 있으면 구하지 못한다.
     */
    REFLECT( Category = "Survival", DisplayName = "Rescue", Tooltip = "A trapped companion who follows whoever uses it once no threat is near" )
    class SW_GAME_API RescueComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( RescueComponent );

        explicit RescueComponent( GameObject& owner );
        ~RescueComponent() override = default;

        void onBeginPlay() override;

        /** @brief @p rescuer 를 따르게 합니다. 감염체가 가깝거나 따라갈 조종자가 없으면 false 를 반환합니다. */
        bool rescue( const GameObject& rescuer );
        /** @brief 누군가를 따르는 중이면 true 입니다. */
        FUNCTION( Watch = "Rescue.Following", Tooltip = "1 once the companion on target follows someone" )
        bool isFollowing() const;

    private:
        /** @brief 상호작용을 끝낸 쪽이 `rescue` 합니다. */
        void handleUsed( const GameObject& user ) { (void)rescue( user ); }

    private:
        Subscription _usedSubscription; ///< 같은 오브젝트의 상호작용 완료 구독
        PROPERTY( Category = "Rescue", DisplayName = "Safe Radius", Min = 0.0, Units = m, Tooltip = "No living threat may be this close when rescuing" )
        float32 _safeRadius{ 8.0f };
    };
} // namespace sw
