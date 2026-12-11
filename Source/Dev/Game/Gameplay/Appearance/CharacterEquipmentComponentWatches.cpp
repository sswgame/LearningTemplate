/**
 * @file CharacterEquipmentComponentWatches.cpp
 * @brief 장비(`CharacterEquipmentComponent`)의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 여기 남은 `Equipment.BagItem` 은 인스턴스 값 수를 붙인 감시 값 전용 글(`<id> +N`)이라 런타임에 들이지 않는다. 나머지(`Equipment.Worn` · `BagUsedSlots` · `BagCount` · `ItemCount` · `Stat`)는 컴포넌트의 FUNCTION( Watch ) 다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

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

            /** @brief 감시 값 `Equipment.BagItem` — 가방 칸(key, 0 부터)의 아이템 id 와 인스턴스 값 수(`<id>` · `<id> +N`)입니다. 비었으면 `(empty)` 입니다. */
            [[nodiscard]] static bool tryGetBagItem( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CharacterEquipmentComponent* pEquipment = findTarget( query, outValue );
                int32                              bagSlot    = 0;
                if ( pEquipment == nullptr )
                    return false;
                if ( DevCommandRegistrySubsystem::readIntArgument( query._key, 0, pEquipment->getBag().getSlotCount() - 1, bagSlot ) == false )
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

    SW_AUTOMATION_QUERY_WATCH( equipmentBagItem, "Equipment.BagItem", "Item in the equipment bag slot key ('<id>' or '<id> +N' with N instance values, '(empty)')",
                               &CharacterEquipmentComponentWatchesInternal::tryGetBagItem, true, true, Simulation );
} // namespace sw
