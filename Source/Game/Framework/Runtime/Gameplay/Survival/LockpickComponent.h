/**
 * @file LockpickComponent.h
 * @brief 따개로 여는 자물쇠입니다. 같은 오브젝트의 상호작용을 끝낸 쪽이 한 번씩 돌려 보고, 열리면 문의 몸을 끄고 보상을 줍니다. 돌리는 규칙은 `LockpickState` 입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Survival/LockpickState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class LockpickComponent
     * @brief 같은 오브젝트의 상호작용을 끝낸 쪽이 따개(`_pickItem`)를 가지고 한 번 돌려 봅니다. 열리면 문의 몸(메시 · 콜라이더)을 끄고 안의 보상(`_rewardItem`)을 내줍니다.
     */
    REFLECT( Category = "Survival", DisplayName = "Lockpick Lock", Tooltip = "A lock opened by repeated picking; picks wear and break" )
    class SW_GAME_API LockpickComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit LockpickComponent( GameObject& owner );
        ~LockpickComponent() override = default;

        void onBeginPlay() override;
        void onStateApplied( bool bRestored ) override;

        /** @brief 자물쇠가 열렸으면 true 입니다. */
        bool isOpen() const { return _state._bOpen == SW_TRUE; }
        /** @brief 지금 따개로 시도한 횟수입니다. */
        int32 getWear() const { return _state._wear; }

    private:
        void handleUsed( const GameObject& user ) { (void)tryPick( user ); }
        /** @brief 보상을 가방에 넣습니다. 가방이 차 있으면 남겨 다음 E 에 다시 줍니다. */
        void giveReward( const GameObject& user );
        void showState();
        /** @brief 따개를 가진 @p user 가 한 번 시도합니다. 열렸으면 남은 보상을 건넵니다. 따개가 없거나 할 일이 없으면 false 입니다(게임 스레드, 틱 밖). */
        bool tryPick( const GameObject& user );

    private:
        Subscription _usedSubscription;
        PROPERTY( Category = "Lock", DisplayName = "Sweet Angle", Min = -90.0, Max = 90.0, Meta = "Shape=None" )
        Radians _sweetAngle{ Radians::fromDegrees( 30.0f ) };
        PROPERTY( Category = "Lock", DisplayName = "Tolerance", Min = 1.0, Max = 45.0, Tooltip = "Angle around the sweet angle that opens the lock", Meta = "Shape=None" )
        Radians _tolerance{ Radians::fromDegrees( 8.0f ) };
        PROPERTY( Category = "Lock", DisplayName = "Pick Item" )
        CatalogKey<ItemDef> _pickItem{};
        PROPERTY( Category = "Lock", DisplayName = "Pick Durability", Min = 1, Tooltip = "Failed attempts one pick survives" )
        int32 _pickDurability{ 4 };
        PROPERTY( Category = "Lock", DisplayName = "Reward Item" )
        CatalogKey<ItemDef> _rewardItem{};
        PROPERTY( Category = "Lock", DisplayName = "Reward Count", Min = 1 )
        int32 _rewardCount{ 1 };
        PROPERTY( RuntimeState )
        LockpickState _state{};
    };
} // namespace sw
