/**
 * @file CharacterEquipmentComponentWatches.cpp
 * @brief 장비(`CharacterEquipmentComponent`)의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 여기 남은 둘은 표시 글(`(empty)` · `<id> +N`)을 내고, 빈 칸을 값 없음이 아닌 글로 판정한다. 수를 내는 감시 값(`Equipment.BagUsedSlots` · `BagCount` · `ItemCount` · `Stat`)은 컴포넌트의 FUNCTION( Watch ) 다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectEvents.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearancePartDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CustomizationSchemaDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ItemVisualCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/PickupComponent.h"

namespace sw
{
    namespace
    {
        struct CharacterEquipmentComponentWatchesInternal
        {
            static const CharacterEquipmentComponent* findTarget( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return query.findTargetComponent<CharacterEquipmentComponent>( "CharacterEquipmentComponent", outValue );
            }

            /** @brief 감시 값 `Equipment.Worn` — 칸(key)에 낀 아이템 id 입니다. 비었으면 `(empty)` 입니다. */
            [[nodiscard]] static bool tryGetWorn( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CharacterEquipmentComponent* pEquipment = findTarget( query, outValue );
                if ( pEquipment == nullptr )
                    return false;
                const InventorySlot* pWorn = pEquipment->getEquipment().findEquipped( hashed_string( query._key ) );
                outValue.setText( pWorn != nullptr && pWorn->isEmpty() == false ? pWorn->_itemID.c_str() : "(empty)" );
                return true;
            }

            /** @brief 감시 값 `Equipment.BagItem` — 가방 칸(key, 0 부터)의 아이템 id 와 인스턴스 값 수(`<id>` · `<id> +N`)입니다. 비었으면 `(empty)` 입니다. */
            [[nodiscard]] static bool tryGetBagItem( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CharacterEquipmentComponent* pEquipment = findTarget( query, outValue );
                int32                              bagSlot    = 0;
                if ( pEquipment == nullptr )
                    return false;
                if ( StringUtil::parseInt( query._key, bagSlot ) == false || bagSlot < 0 || bagSlot >= pEquipment->getBag().getSlotCount() )
                {
                    outValue.setText( "key must be a bag slot index" );
                    return false;
                }
                const InventorySlot& item = pEquipment->getBag().getSlot( bagSlot );
                if ( item.isEmpty() )
                {
                    outValue.setText( "(empty)" );
                    return true;
                }
                const size_t                            valueCount = item.getCustomization().getCount();
                fixed_string<constant::buffer::kMax256> text;
                if ( valueCount == 0 )
                    text.assignFormatTruncated( "%#", item._itemID.c_str() );
                else
                    text.assignFormatTruncated( "%# +%#", item._itemID.c_str(), static_cast<uint32>( valueCount ) );
                outValue.setText( text.view() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( equipmentWorn, "Equipment.Worn", "Item the character's equipment wears in the slot named by key ('(empty)' when empty)",
                               &CharacterEquipmentComponentWatchesInternal::tryGetWorn, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( equipmentBagItem, "Equipment.BagItem", "Item in the equipment bag slot key ('<id>' or '<id> +N' with N instance values, '(empty)')",
                               &CharacterEquipmentComponentWatchesInternal::tryGetBagItem, true, true, Simulation );
} // namespace sw
