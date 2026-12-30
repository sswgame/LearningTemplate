#include "pch.h"

#include "Core/String/Name/DeclaredNameRegistry.h"
#include "Core/String/Name/TagRegistry.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCharacterEquipmentField{};
        template <>
        constexpr PrivateField<&CharacterEquipmentComponent::_bag> kCharacterEquipmentField<struct Bag>{};
        template <>
        constexpr PrivateField<&CharacterEquipmentComponent::_equipment> kCharacterEquipmentField<struct EquipmentValue>{};
        template <>
        constexpr PrivateField<&CharacterEquipmentComponent::_lastEnhance> kCharacterEquipmentField<struct LastEnhance>{};
    } // namespace

    /**
     * @struct CharacterEquipmentDevEntries
     * @brief `CharacterEquipmentComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CharacterEquipmentDevEntries final : DevEntryExtension<CharacterEquipmentDevEntries, CharacterEquipmentComponent>
    {
        REFLECT_BODY();

        /** @brief 가방에서 아이템이 든 칸 수입니다. 시작 전이면 0 입니다. */
        FUNCTION( Watch = "Equipment.BagUsedSlots", Tooltip = "Equipment bag slots that hold an item" )
        int32 countUsedBagSlots() const { return getBag().has_value() ? getBag()->getSlotCount() - getBag()->countEmptySlots() : 0; }
        /** @brief 가방 칸 @p bagSlot(0 부터)에 든 개수입니다(빈 칸은 0). 칸 번호가 가방 밖이면 값이 없습니다. */
        FUNCTION( Watch = "Equipment.BagCount", Tooltip = "How many items the equipment bag slot key holds (0 when empty)" )
        optional<int32> findBagSlotCount( int32 bagSlot ) const
        {
            if ( getBag().has_value() == false )
                return nullopt;
            if ( bagSlot < 0 || bagSlot >= getBag()->getSlotCount() )
                return nullopt;
            return getBag()->getSlot( bagSlot )._count;
        }
        /** @brief 장비 칸 @p slot 에 낀 아이템 id 입니다. 비었거나 없는 칸이면 `(empty)` 입니다. */
        FUNCTION( Watch = "Equipment.Worn", Tooltip = "Item the character's equipment wears in the slot named by key ('(empty)' when empty)" )
        string describeWornItem( const hashed_string& slot ) const
        {
            const InventorySlot* const pWorn = getEquipmentValue().has_value() ? getEquipmentValue()->findEquipped( slot ) : nullptr;
            return pWorn != nullptr && pWorn->isEmpty() == false ? string( pWorn->_itemID.c_str() ) : string( "(empty)" );
        }
        /** @brief 장비 칸 @p slot 에 낀 것의 강화 단계입니다. 비었거나 없는 칸이면 값이 없습니다. */
        FUNCTION( Watch = "Equipment.EnhanceLevel", Tooltip = "Enhancement level of the item worn in the slot named by key (no value when empty)" )
        optional<int32> findWornEnhanceLevel( const hashed_string& slot ) const
        {
            const InventorySlot* const pWorn = getEquipmentValue().has_value() ? getEquipmentValue()->findEquipped( slot ) : nullptr;
            if ( pWorn == nullptr || pWorn->isEmpty() )
                return nullopt;
            return pWorn->_enhanceLevel;
        }
        /** @brief 가방 칸 @p bagSlot 에 든 것의 강화 단계입니다. 빈 칸이거나 가방 밖이면 값이 없습니다. */
        FUNCTION( Watch = "Equipment.BagEnhanceLevel", Tooltip = "Enhancement level of the item in the equipment bag slot key (no value when empty)" )
        optional<int32> findBagEnhanceLevel( int32 bagSlot ) const
        {
            const InventorySlot* const pItem = getBag().has_value() ? getBag()->findFilledSlot( bagSlot ) : nullptr;
            if ( pItem == nullptr )
                return nullopt;
            return pItem->_enhanceLevel;
        }
        /** @brief 가방 칸 @p bagSlot 장비의 다음 강화 성공 확률(%)입니다. 강화할 단계가 없으면 값이 없습니다. */
        FUNCTION( Watch = "Equipment.BagEnhanceChance", Tooltip = "Success chance in percent of the next enhancement of the bag slot key, including the failure bonus" )
        optional<float32> findBagEnhanceChance( int32 bagSlot ) const
        {
            if ( getBag().has_value() == false || getEquipmentValue().has_value() == false )
                return nullopt;
            return ItemWorkshop::findEnhanceChancePercent( *getBag(), *getEquipmentValue(), hashed_string{}, bagSlot );
        }
        /** @brief 장비 칸 @p slot 에 낀 것의 어빌리티 칸 내용을 칸 번호 순서로 쉼표로 이어 씁니다(빈 칸은 `-`). 어빌리티 칸이 없으면 `(none)` 입니다. */
        FUNCTION( Watch = "Equipment.Sockets", Tooltip = "Socketed items of the slot named by key, comma separated ('-' for an empty socket, '(none)' without sockets)" )
        string describeWornSockets( const hashed_string& slot ) const
        {
            const InventorySlot* const pWorn = getEquipmentValue().has_value() ? getEquipmentValue()->findEquipped( slot ) : nullptr;
            const ItemDef* const       pDef  = pWorn != nullptr && pWorn->isEmpty() == false ? getEquipmentValue()->getCatalog().find( pWorn->_itemID ) : nullptr;
            if ( pDef == nullptr || pDef->_listSocket.empty() )
                return string( "(none)" );
            StringBuilder<constant::buffer::kMax256> text;
            for ( int32 socket = 0; socket < static_cast<int32>( pDef->_listSocket.size() ); ++socket )
            {
                const hashed_string item = pWorn->getSocketed( socket )._itemID;
                if ( socket > 0 )
                    text.append( ',' );
                text.append( item.empty() ? "-" : item.c_str() );
            }
            return text.toString();
        }
        /** @brief 낀 장비 가운데 태그 @p tag 나 그 하위 태그를 단 것의 수입니다(`Equipment::countWornTag` — 태그 수 효과 `<TagSet>` 의 단계가 보는 값). 태그 표에 없는 이름이거나 장비가 없으면 값이 없습니다. */
        FUNCTION( Watch = "Equipment.WornTagCount", Tooltip = "Worn items carrying the tag named key or a child tag (suppressed slots excluded) - the count <TagSet> tiers read" )
        optional<int32> findWornTagCount( string_view tag ) const
        {
            const optional<TagID> tagID = TagRegistry::find( tag );
            if ( tagID.has_value() == false || getEquipmentValue().has_value() == false )
                return nullopt; // 태그 표에 없는 이름을 0 으로 답하면 철자 실수가 통과한다(`AbilitySystemComponent::findOwnsTag`)
            return Equipment::countWornTag( getEquipmentValue()->getSlots(), getEquipmentValue()->getCatalog(), *tagID );
        }
        /** @brief 마지막 강화의 결과 이름입니다(`EnhanceResult` —한 적이 없으면 `None`). */
        FUNCTION( Watch = "Equipment.LastEnhance", Tooltip = "Outcome of the last enhancement: None, Success, Kept, Downgraded or Destroyed" )
        string describeLastEnhance() const { return string( EnumNameCache::getEnumName( kCharacterEquipmentField<LastEnhance>.read( getTarget() ) ) ); }

    private:
        const optional<Inventory>& getBag() const { return kCharacterEquipmentField<Bag>.read( getTarget() ); }
        const optional<Equipment>& getEquipmentValue() const { return kCharacterEquipmentField<EquipmentValue>.read( getTarget() ); }
    };
} // namespace sw

#include "CharacterEquipmentDevEntries.cpp.gen.inl"
