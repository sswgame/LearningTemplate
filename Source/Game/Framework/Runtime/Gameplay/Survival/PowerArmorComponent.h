/**
 * @file PowerArmorComponent.h
 * @brief 가방의 강화복을 입고 벗습니다. 동력 코어를 쓰며 물기를 막고, 동력이 다하면 무거운 껍데기가 됩니다(Fallout 의 Power Armor).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Character/Movement/IMovementConstraintSource.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ItemDef;

    /**
     * @class PowerArmorComponent
     * @brief `_wearButton` 으로 가방에 `_suitItem` 이 있으면 입고, 다시 누르면 벗습니다. 입을 때 동력이 없으면 `_coreItem` 하나를 씁니다.
     * @details 입은 동안 동력이 시간만큼 줄고, 동력이 있으면 `InfectedComponent` 의 물기를 대신 받습니다(`absorbBite`).
     */
    REFLECT( Category = "Survival", DisplayName = "Power Armor", Tooltip = "Wears the suit in the bag; a power core keeps it running and it takes bites for the wearer" )
    class SW_GAME_API PowerArmorComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit PowerArmorComponent( GameObject& owner );
        ~PowerArmorComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 입었으면 벗고, 아니면 입습니다(게임 스레드, 틱 밖). 가방에 강화복이 없거나, 동력도 코어도 없으면 false 입니다. */
        bool toggleWorn();
        /** @brief 입었고 동력이 있으면 물기를 받고 동력을 줄입니다. 받지 않았으면 false 입니다. */
        bool absorbBite();
        /** @brief 입은 동안의 이동 배율입니다. 동력이 없으면 `_emptySpeedScale` 입니다. */
        [[nodiscard]] MovementConstraint getMovementConstraint() const;

        FUNCTION( Watch = "Suit.Worn", Tooltip = "1 while the power armor is worn" )
        bool isWorn() const { return _bWorn != SW_FALSE; }
        FUNCTION( Watch = "Suit.Charge", Tooltip = "Power left in the suit in seconds" )
        float32 getCharge() const { return _charge; }

    private:
        PROPERTY( Category = "Suit", DisplayName = "Wear Button", Tooltip = "Pawn button that puts the suit on and takes it off" )
        hashed_string _wearButton{};
        PROPERTY( Category = "Suit", DisplayName = "Suit Item" )
        CatalogKey<ItemDef> _suitItem{};
        PROPERTY( Category = "Suit", DisplayName = "Core Item", Tooltip = "Item spent to power an empty suit" )
        CatalogKey<ItemDef> _coreItem{};
        PROPERTY( Category = "Suit", DisplayName = "Core Duration", Min = 0.1, Units = s )
        Duration _coreDuration{ Duration::fromSeconds( 60 ) };
        PROPERTY( Category = "Suit", DisplayName = "Bite Cost", Min = 0.0, Units = s, Tooltip = "Power a blocked bite takes" )
        Duration _biteCost{ Duration::fromSeconds( 20 ) };
        PROPERTY( Category = "Suit", DisplayName = "Speed Scale", Min = 0.0 )
        float32 _speedScale{ 0.85f };
        PROPERTY( Category = "Suit", DisplayName = "Empty Speed Scale", Min = 0.0 )
        float32 _emptySpeedScale{ 0.5f };

        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _charge{ 0.0f };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bWorn{ SW_FALSE };

        PROPERTY( Interface = IMovementConstraintSource )
        MovementConstraintPort<PowerArmorComponent> _movementConstraintPort{ *this };
        PROPERTY( Transient )
        optional<int32> _wearIndex;
    };
} // namespace sw
