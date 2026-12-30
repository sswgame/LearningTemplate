/**
 * @file CharacterEquipmentComponentDevCommands.cpp
 * @brief 장비(`CharacterEquipmentComponent`)의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Data/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CustomizationSchemaDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct CharacterEquipmentComponentDevCommandsInternal
        {
            /** @brief 명령 입구(`ControlSystem::acceptCommand`)가 거절했을 때의 답입니다. 개발 명령도 화면과 같은 길로 가방을 바꾼다. */
            static constexpr const utf8* kReadOnlyReply = "a replay is playing - the bag is read-only";

            /** @brief 장비 명령의 결과입니다. 오브젝트를 찾지 못했거나 명령 입구가 거절했으면(재생 중) 그 까닭이 실패다. */
            using EquipmentResult = expected<InventoryCommandResult, DevCommandFailure>;

            /** @brief 이름이 @p objectName 인 오브젝트의 시작한 장비입니다. 개발 명령은 그 가방 명령 함수를 부른다(인벤토리 화면과 같은 명령 길). */
            static expected<CharacterEquipmentComponent*, DevCommandFailure> findEquipment( const string& objectName )
            {
                const expected<CharacterEquipmentComponent*> equipment = AutomationTarget::findStartedComponentInActiveScene<CharacterEquipmentComponent>( objectName );
                if ( equipment.has_value() == false )
                    return DevCommandFailure::make( equipment.error() );
                return *equipment;
            }

            /** @brief 가방 명령 함수의 답을 장비 명령의 결과로 옮깁니다. 명령 입구가 거절했으면(재생 중) 그 까닭이 실패다. */
            static EquipmentResult toResult( const optional<InventoryCommandResult>& result )
            {
                if ( result.has_value() == false )
                    return DevCommandFailure::make( kReadOnlyReply );
                return *result;
            }

            /** @brief `equipment.give <object> <item>` — 가방에 새 아이템 인스턴스 하나를 넣는다. */
            static DevCommandResult runGive( const vector<string>& listArgument )
            {
                const expected<CharacterEquipmentComponent*, DevCommandFailure> equipment = findEquipment( listArgument[0] );
                if ( equipment.has_value() == false )
                    return unexpected( equipment.error() );
                const EquipmentResult result = toResult( ( *equipment )->giveItem( listArgument[1], 1 ) );
                if ( result.has_value() == false )
                    return unexpected( result.error() );
                if ( *result != InventoryCommandResult::Ok )
                    return DevCommandFailure::makeFormat( "the bag cannot take '%#' (unknown item or no room)", listArgument[1] );
                return DevCommandReply::okFormat( "gave %#", listArgument[1] );
            }

            /** @brief `equipment.equip <object> <bagSlot> [slot]` — 가방 칸의 인스턴스를 낀다. 벗겨진 것은 가방으로 간다. */
            static DevCommandResult runEquip( const vector<string>& listArgument )
            {
                int32 bagSlot = 0;
                if ( StringUtil::parseInt( listArgument[1], bagSlot ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<CharacterEquipmentComponent*, DevCommandFailure> equipment = findEquipment( listArgument[0] );
                if ( equipment.has_value() == false )
                    return unexpected( equipment.error() );
                const string_view     equipSlot = listArgument.size() == 3 ? string_view( listArgument[2] ) : string_view{};
                const EquipmentResult result    = toResult( ( *equipment )->equipItem( bagSlot, equipSlot ) );
                if ( result.has_value() == false )
                    return unexpected( result.error() );
                if ( *result != InventoryCommandResult::Ok )
                    return DevCommandFailure::makeFormat( "could not equip bag slot %# (%#)", listArgument[1], EnumNameCache::getEnumName( *result ) );
                return DevCommandReply::okFormat( "equipped bag slot %#", listArgument[1] );
            }

            /** @brief `item.pickup <character> <worldItem>` — 월드 아이템의 조각을 캐릭터 가방에 모두 넣고 그 오브젝트를 없앤다. 다 들어가지 않으면 그대로 둔다(가방 가득). */
            static DevCommandResult runPickUp( const vector<string>& listArgument )
            {
                const expected<CharacterEquipmentComponent*, DevCommandFailure> equipment = findEquipment( listArgument[0] );
                if ( equipment.has_value() == false )
                    return unexpected( equipment.error() );
                const EquipmentResult result = toResult( ( *equipment )->pickUpItem( listArgument[1] ) );
                if ( result.has_value() == false )
                    return unexpected( result.error() );
                if ( *result == InventoryCommandResult::InvalidSlot )
                    return DevCommandFailure::makeFormat( "no object named '%#' with a PickupComponent", listArgument[1] );
                if ( *result == InventoryCommandResult::OutOfReach )
                    return DevCommandFailure::makeFormat( "'%#' 은 '%#' 의 손이 닿지 않는 곳에 있다", listArgument[1], listArgument[0] );
                if ( *result != InventoryCommandResult::Ok )
                {
                    SW_LOG_INFO_ID( "Pickup.PickUpRefused", "The bag of %# has no room for %# - it stays on the ground", listArgument[0].c_str(), listArgument[1].c_str() );
                    return DevCommandFailure::makeFormat( "the bag has no room for %#", listArgument[1] );
                }
                return DevCommandReply::okFormat( "picked up %#", listArgument[1] );
            }

            /** @brief `item.spawn <prefab> <item> <count> <x> <y> <z>` — 플레이 중 떨군 것과 같은 길(`PickupComponent::spawn`)로 월드 아이템 하나를 세운다. 이름은 `PickupComponent::kSpawnedName` 이다. */
            static DevCommandResult runSpawn( const vector<string>& listArgument )
            {
                InventorySlot item;
                item._itemID = hashed_string( listArgument[1] );
                float3     position;
                const bool bCount    = StringUtil::parseInt( listArgument[2], item._count ) && item._count > 0;
                const bool bPosition = StringUtil::parseFloat( listArgument[3], position._x ) && StringUtil::parseFloat( listArgument[4], position._y ) && StringUtil::parseFloat( listArgument[5], position._z );
                if ( bCount == false || bPosition == false )
                    return DevCommandFailure::invalidArguments();
                const expected<string, DevCommandFailure> prefabPath = DevCommandRegistrySubsystem::readAssetArgument( listArgument[0] );
                if ( prefabPath.has_value() == false )
                    return DevCommandFailure::make( prefabPath.error() );
                GameObjectManager* const pManager = GameInstanceSubsystem::getSubsystem<SceneSubsystem>().findActiveObjectManager();
                if ( pManager == nullptr || PickupComponent::spawn( *pManager, *prefabPath, item, position ) == nullptr )
                    return DevCommandFailure::makeFormat( "could not spawn a pickup of '%#' from '%#'", listArgument[1], listArgument[0] );
                return DevCommandReply::okFormat( "spawned %# x%#", listArgument[1], item._count );
            }

            /**
             * @brief `equipment.dye <object> <slot> <parameter> <value…>` — 낀 아이템 인스턴스의 꾸미기 값 하나를 바꾼다(염색). 값의 종류는 그 아이템 외형의 스키마가 정한다
             *        (슬라이더: 수 하나, 색: `r g b [a]`, 고르기: 항목 이름).
             */
            static DevCommandResult runDye( const vector<string>& listArgument )
            {
                const expected<CharacterEquipmentComponent*> equipment = AutomationTarget::findStartedComponentInActiveScene<CharacterEquipmentComponent>( listArgument[0] );
                if ( equipment.has_value() == false )
                    return DevCommandFailure::make( equipment.error() );
                CharacterEquipmentComponent* const pEquipment = *equipment;
                const hashed_string                slot       = hashed_string( listArgument[1] );
                const InventorySlot*               pWorn      = pEquipment->requireEquipment().findEquipped( slot );
                const AppearanceDatabase*          pDatabase  = GameInstanceSubsystem::findSubsystem<AppearanceDatabase>();
                const CustomizationSchemaDef*      pSchema    = pWorn != nullptr && pDatabase != nullptr ? pDatabase->findItemSchema( pWorn->_itemID ) : nullptr;
                const CustomizationParamDef*       pParam     = pSchema != nullptr ? pSchema->findParameter( hashed_string( listArgument[2] ) ) : nullptr;
                if ( pParam == nullptr )
                    return DevCommandFailure::makeFormat( "the item in '%#' has no customization parameter '%#'", listArgument[1], listArgument[2] );
                CustomizationValue value;
                value._parameter                            = pParam->_name;
                const size_t                      valueSize = listArgument.size() - 3;
                bool                              bRead     = false;
                const CustomizationValueTypeInfo& valueType = CustomizationValueTypeInfo::find( pParam->_type );
                if ( valueType._componentCount == 0 )
                {
                    value._option = hashed_string( listArgument[3] );
                    bRead         = valueSize == 1 && pParam->findOption( value._option ) != nullptr;
                }
                else
                {
                    bRead = static_cast<size_t>( valueType._requiredComponentCount ) <= valueSize && valueSize <= static_cast<size_t>( valueType._componentCount );
                    for ( size_t index = 0; bRead && index < static_cast<size_t>( valueType._componentCount ); ++index )
                    {
                        if ( index < valueSize )
                            bRead = StringUtil::parseFloat( listArgument[3 + index], value._number.data()[index] );
                        else
                            value._number.data()[index] = 1.0f; // 적지 않은 알파
                    }
                }
                const EquipmentResult result = bRead ? toResult( pEquipment->dyeItem( slot.view(), value._parameter.view(), value._option.view(), value._number._x, value._number._y, value._number._z,
                                                                                      value._number._w ) )
                                                     : EquipmentResult( InventoryCommandResult::Refused );
                if ( result.has_value() == false )
                    return unexpected( result.error() );
                if ( *result != InventoryCommandResult::Ok )
                    return DevCommandFailure::makeFormat( "parameter '%#' does not take that value (slider: one number, color: r g b [a], choice: an option name)", listArgument[2] );
                return DevCommandReply::okFormat( "%# dyed", listArgument[2] );
            }

            /** @brief 가방 명령 함수의 답 @p result 를 명령 이름 @p pCommand 로 답합니다. `Ok` 가 아니면 결과 이름으로 실패입니다. */
            static DevCommandResult reply( const utf8* pCommand, const optional<InventoryCommandResult>& result )
            {
                const EquipmentResult applied = toResult( result );
                if ( applied.has_value() == false )
                    return unexpected( applied.error() );
                if ( *applied != InventoryCommandResult::Ok )
                    return DevCommandFailure::makeFormat( "%# refused (%#)", pCommand, EnumNameCache::getEnumName( *applied ) );
                return DevCommandReply::okFormat( "%# done", pCommand );
            }

            /** @brief 대상 인자입니다 — 수면 가방 칸, 아니면 장비 칸 이름입니다(가방 칸은 `InventoryCommand::kNoSlot`). */
            struct Target
            {
                string_view _equipSlot{};
                int32       _bagSlot{ InventoryCommand::kNoSlot };
            };

            /** @brief 대상 인자 @p target 을 읽습니다. 돌려준 이름은 @p target 을 가리킨다. */
            static Target readTarget( const string& target )
            {
                Target read{};
                int32  bagSlot = 0;
                if ( StringUtil::parseInt( target, bagSlot ) )
                    read._bagSlot = bagSlot;
                else
                    read._equipSlot = target;
                return read;
            }

            /** @brief `equipment.unequip <object> <slot>` */
            static DevCommandResult runUnequip( const vector<string>& listArgument )
            {
                const expected<CharacterEquipmentComponent*, DevCommandFailure> equipment = findEquipment( listArgument[0] );
                if ( equipment.has_value() == false )
                    return unexpected( equipment.error() );
                return reply( "Unequip", ( *equipment )->unequipItem( listArgument[1] ) );
            }

            /** @brief `equipment.socket <object> <slot or bag slot> <gemBagSlot> <socket>` */
            static DevCommandResult runSocket( const vector<string>& listArgument )
            {
                int32 gemSlot = 0;
                int32 socket  = 0;
                if ( StringUtil::parseInt( listArgument[2], gemSlot ) == false || StringUtil::parseInt( listArgument[3], socket ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<CharacterEquipmentComponent*, DevCommandFailure> equipment = findEquipment( listArgument[0] );
                if ( equipment.has_value() == false )
                    return unexpected( equipment.error() );
                const Target target = readTarget( listArgument[1] );
                return reply( "Socket", ( *equipment )->socketItem( target._equipSlot, target._bagSlot, gemSlot, socket ) );
            }

            /** @brief `equipment.unsocket <object> <slot or bag slot> <socket>` */
            static DevCommandResult runUnsocket( const vector<string>& listArgument )
            {
                int32 socket = 0;
                if ( StringUtil::parseInt( listArgument[2], socket ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<CharacterEquipmentComponent*, DevCommandFailure> equipment = findEquipment( listArgument[0] );
                if ( equipment.has_value() == false )
                    return unexpected( equipment.error() );
                const Target target = readTarget( listArgument[1] );
                return reply( "Unsocket", ( *equipment )->unsocketItem( target._equipSlot, target._bagSlot, socket ) );
            }

            /** @brief `equipment.enhance <object> <slot or bag slot>` — 강화 굴림의 결과는 감시 값 `Equipment.LastEnhance` 로 본다. */
            static DevCommandResult runEnhance( const vector<string>& listArgument )
            {
                const expected<CharacterEquipmentComponent*, DevCommandFailure> equipment = findEquipment( listArgument[0] );
                if ( equipment.has_value() == false )
                    return unexpected( equipment.error() );
                const Target target = readTarget( listArgument[1] );
                return reply( "Enhance", ( *equipment )->enhanceItem( target._equipSlot, target._bagSlot ) );
            }

            /** @brief `equipment.reroll <object> <slot or bag slot> <lockedCount>` */
            static DevCommandResult runReroll( const vector<string>& listArgument )
            {
                int32 lockedCount = 0;
                if ( StringUtil::parseInt( listArgument[2], lockedCount ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<CharacterEquipmentComponent*, DevCommandFailure> equipment = findEquipment( listArgument[0] );
                if ( equipment.has_value() == false )
                    return unexpected( equipment.error() );
                const Target target = readTarget( listArgument[1] );
                return reply( "Reroll", ( *equipment )->rerollItem( target._equipSlot, target._bagSlot, lockedCount ) );
            }

            /** @brief `equipment.evolve <object> <slot or bag slot> <item>` */
            static DevCommandResult runEvolve( const vector<string>& listArgument )
            {
                const expected<CharacterEquipmentComponent*, DevCommandFailure> equipment = findEquipment( listArgument[0] );
                if ( equipment.has_value() == false )
                    return unexpected( equipment.error() );
                const Target target = readTarget( listArgument[1] );
                return reply( "Evolve", ( *equipment )->evolveItem( target._equipSlot, target._bagSlot, listArgument[2] ) );
            }

            /** @brief `equipment.devolve <object> <slot or bag slot>` */
            static DevCommandResult runDevolve( const vector<string>& listArgument )
            {
                const expected<CharacterEquipmentComponent*, DevCommandFailure> equipment = findEquipment( listArgument[0] );
                if ( equipment.has_value() == false )
                    return unexpected( equipment.error() );
                const Target target = readTarget( listArgument[1] );
                return reply( "Devolve", ( *equipment )->devolveItem( target._equipSlot, target._bagSlot ) );
            }

            /** @brief `equipment.disassemble <object> <bagSlot>` */
            static DevCommandResult runDisassemble( const vector<string>& listArgument )
            {
                int32 bagSlot = 0;
                if ( StringUtil::parseInt( listArgument[1], bagSlot ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<CharacterEquipmentComponent*, DevCommandFailure> equipment = findEquipment( listArgument[0] );
                if ( equipment.has_value() == false )
                    return unexpected( equipment.error() );
                return reply( "Disassemble", ( *equipment )->disassembleItem( bagSlot ) );
            }

            /** @brief `equipment.drop <object> <bagSlot>` — 가방 칸의 아이템 하나를 월드에 버린다(귀속 아이템은 거절). */
            static DevCommandResult runDrop( const vector<string>& listArgument )
            {
                int32 bagSlot = 0;
                if ( StringUtil::parseInt( listArgument[1], bagSlot ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<CharacterEquipmentComponent*, DevCommandFailure> equipment = findEquipment( listArgument[0] );
                if ( equipment.has_value() == false )
                    return unexpected( equipment.error() );
                return reply( "Drop", ( *equipment )->dropItem( bagSlot, 1 ) );
            }

            /** @brief `equipment.sort <object>`: 가방을 정렬한다(인벤토리 화면의 정렬과 같은 명령 함수 `sortItems`). */
            static DevCommandResult runSort( const vector<string>& listArgument )
            {
                const expected<CharacterEquipmentComponent*, DevCommandFailure> equipment = findEquipment( listArgument[0] );
                if ( equipment.has_value() == false )
                    return unexpected( equipment.error() );
                const EquipmentResult result = toResult( ( *equipment )->sortItems() );
                if ( result.has_value() == false )
                    return unexpected( result.error() );
                return DevCommandReply::okFormat( "sorted the bag of %#", listArgument[0] );
            }
        };
    } // namespace

    SW_DEV_COMMAND( EquipmentGive, "equipment.give", "equipment.give <object> <item>", "Put a new item instance in a character's equipment bag", &CharacterEquipmentComponentDevCommandsInternal::runGive );
    SW_DEV_COMMAND( EquipmentEquip, "equipment.equip", "equipment.equip <object> <bagSlot> [slot]", "Wear the item instance of a bag slot (what it displaces goes to the bag)",
                    &CharacterEquipmentComponentDevCommandsInternal::runEquip );
    SW_DEV_COMMAND( ItemPickUp, "item.pickup", "item.pickup <character> <worldItem>", "Pick a world item stack up into a character's equipment bag (refused when it does not all fit)",
                    &CharacterEquipmentComponentDevCommandsInternal::runPickUp );
    SW_DEV_COMMAND( ItemSpawn, "item.spawn", "item.spawn <prefab> <item> <count> <x> <y> <z>", "Drop a world item stack from a pickup prefab at a world position",
                    &CharacterEquipmentComponentDevCommandsInternal::runSpawn );
    SW_DEV_COMMAND( EquipmentDye, "equipment.dye", "equipment.dye <object> <slot> <parameter> <number or option> | equipment.dye <object> <slot> <parameter> <r> <g> <b> [a]",
                    "Change one customization value (dye) of the item instance worn in a slot", &CharacterEquipmentComponentDevCommandsInternal::runDye );
    SW_DEV_COMMAND( EquipmentSort, "equipment.sort", "equipment.sort <object>", "Sort a character's equipment bag (stacks merge)", &CharacterEquipmentComponentDevCommandsInternal::runSort );
    SW_DEV_COMMAND( EquipmentUnequip, "equipment.unequip", "equipment.unequip <object> <slot>", "Take off what a slot wears into the bag", &CharacterEquipmentComponentDevCommandsInternal::runUnequip );
    SW_DEV_COMMAND( EquipmentSocket, "equipment.socket", "equipment.socket <object> <slot or bag slot> <gemBagSlot> <socket>", "Put an ability item from the bag into a socket of the target equipment",
                    &CharacterEquipmentComponentDevCommandsInternal::runSocket );
    SW_DEV_COMMAND( EquipmentUnsocket, "equipment.unsocket", "equipment.unsocket <object> <slot or bag slot> <socket>", "Take the ability item out of a socket into the bag",
                    &CharacterEquipmentComponentDevCommandsInternal::runUnsocket );
    SW_DEV_COMMAND( EquipmentEnhance, "equipment.enhance", "equipment.enhance <object> <slot or bag slot>", "Try one enhancement step on the target equipment (materials, gold, roll)",
                    &CharacterEquipmentComponentDevCommandsInternal::runEnhance );
    SW_DEV_COMMAND( EquipmentReroll, "equipment.reroll", "equipment.reroll <object> <slot or bag slot> <lockedCount>", "Reroll the gear options of the target equipment, keeping the first locked lines (gold)",
                    &CharacterEquipmentComponentDevCommandsInternal::runReroll );
    SW_DEV_COMMAND( EquipmentDisassemble, "equipment.disassemble", "equipment.disassemble <object> <bagSlot>", "Turn the equipment of a bag slot into its salvage materials",
                    &CharacterEquipmentComponentDevCommandsInternal::runDisassemble );
    SW_DEV_COMMAND( EquipmentEvolve, "equipment.evolve", "equipment.evolve <object> <slot or bag slot> <item>", "Evolve the target equipment into an item (condition item and materials from the bag)",
                    &CharacterEquipmentComponentDevCommandsInternal::runEvolve );
    SW_DEV_COMMAND( EquipmentDevolve, "equipment.devolve", "equipment.devolve <object> <slot or bag slot>", "Revert the target equipment to the item it evolved from",
                    &CharacterEquipmentComponentDevCommandsInternal::runDevolve );
    SW_DEV_COMMAND( EquipmentDrop, "equipment.drop", "equipment.drop <object> <bagSlot>", "Drop one item of a bag slot into the world (refused for bound items)", &CharacterEquipmentComponentDevCommandsInternal::runDrop );
} // namespace sw
