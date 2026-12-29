/**
 * @file AdventureWeaponWear.h
 * @brief 야생의 숨결의 무기 내구도 규칙입니다. 칠 때마다 인벤토리 슬롯의 내구도가 닳고, 부서지는 마지막 한 방은 피해가 커지며(치명), 내구도가 얼마 남지 않으면 경고합니다.
 * @details 내구도와 부서짐 처리 자체는 기반 `Inventory::reduceSlotDurability` 이 한다(0이 되면 슬롯이 빈다). 내구도가 없는 아이템(`_maxDurability` 가 0)은 닳지 않는다.
 *          서버가 가진 장비(`InventorySlot::isServerItem`)는 부서져도 슬롯에 남고 `_brokenDamageRatio` 만큼만 피해를 준다. 산 장비를 없애지 않고 수리하게 한다(WoW · 디아블로 4 의 내구도 0).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Inventory;

    /** @brief 내구도 규칙입니다. 값은 데이터에 있고 코드에는 기본값이 없다. */
    REFLECT()
    struct SW_KIT_API AdventureWeaponWearRules
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 0.0 )
        float32 _wearPerHit{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _wearPerThrow{ 0.0f }; ///< 던지면 더 많이 닳는다
        PROPERTY( Required, Min = 0.0 )
        float32 _breakMultiplier{ 0.0f }; ///< 부서지는 한 방의 피해 배율
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _brokenDamageRatio{ 0.0f }; ///< 부서진 채 남은 서버 장비가 주는 피해의 비율. 고칠 때까지 이만큼이다
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _warningRatio{ 0.0f }; ///< 남은 내구도가 최대값의 이 비율 아래면 경고한다(무기 아이콘이 깜빡인다)
    };

    /**
     * @class AdventureWeaponWear
     * @brief 규칙만 가지고 상태는 없습니다. 무기는 인벤토리 슬롯 하나입니다.
     */
    class SW_KIT_API AdventureWeaponWear
    {
    public:
        /** @brief 한 번 친 결과입니다. */
        struct StrikeResult
        {
            hashed_string _itemID{};
            float32       _damage{ 0.0f };
            float32       _durabilityLeft{ 0.0f };
            uint8         _bBroke{ SW_FALSE };
            uint8         _bWarning{ SW_FALSE }; ///< 이번에 경고 구간에 들어섰다(한 번만 true 가 된다)
        };

        AdventureWeaponWear();

        void setSettings( const AdventureWeaponWearRules& settings ) { _settings = settings; }

        /**
         * @brief @p slot 의 무기로 칩니다. 빈 슬롯이면 피해가 0입니다.
         * @param bThrown 던지기이면 `_wearPerThrow` 만큼 닳는다
         */
        StrikeResult strike( Inventory& inventory, int32 slot, float32 baseDamage, bool bThrown = false ) const;

    private:
        AdventureWeaponWearRules _settings;
    };
} // namespace sw
