/**
 * @file CharacterEquipmentComponentWatches.cpp
 * @brief 장비(`CharacterEquipmentComponent`)의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 여기 남은 `Equipment.BagItem` 은 인스턴스 값 수를 붙인 감시 값 전용 글(`<id> +N`)이라 런타임에 들이지 않는다. 나머지(`Equipment.Worn` · `BagUsedSlots` · `BagCount` · `ItemCount` · `Stat`)는 컴포넌트의 FUNCTION( Watch ) 다.
 */
#include "pch.h"

#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Data/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"

namespace sw
{
    namespace
    {
        struct CharacterEquipmentComponentWatchesInternal
        {
            /** @brief 감시 값 `Equipment.BagItem` — 가방 칸(key, 0 부터)의 아이템 id 와 인스턴스 값 수(`<id>` · `<id> +N`)입니다. 비었으면 `(empty)` 입니다. */
            [[nodiscard]] static bool tryGetBagItem( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CharacterEquipmentComponent* pEquipment = query.findTargetComponent<CharacterEquipmentComponent>( outValue );
                int32                              bagSlot    = 0;
                if ( pEquipment == nullptr )
                    return false;
                if ( pEquipment->isStarted() == false )
                {
                    outValue.setText( "equipment not started" );
                    return false;
                }
                if ( DevCommandRegistrySubsystem::readIntArgument( query._key, 0, pEquipment->requireBag().getSlotCount() - 1, bagSlot ) == false )
                {
                    outValue.setText( "key must be a bag slot index" );
                    return false;
                }
                const InventorySlot& item = pEquipment->requireBag().getSlot( bagSlot );
                if ( item.isEmpty() )
                {
                    outValue.setText( "(empty)" );
                    return true;
                }
                const size_t                            valueCount = item.getCustomization().getCount();
                fixed_string<constant::buffer::kMax256> text;
                if ( valueCount == 0 )
                    formatTruncated( text, "%#", item._itemID.c_str() );
                else
                    formatTruncated( text, "%# +%#", item._itemID.c_str(), static_cast<uint32>( valueCount ) );
                outValue.setText( text.view() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( equipmentBagItem, "Equipment.BagItem", "Item in the equipment bag slot key ('<id>' or '<id> +N' with N instance values, '(empty)')",
                               &CharacterEquipmentComponentWatchesInternal::tryGetBagItem, true, true, Simulation );
} // namespace sw
