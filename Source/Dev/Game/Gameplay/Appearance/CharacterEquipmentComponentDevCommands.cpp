/**
 * @file CharacterEquipmentComponentDevCommands.cpp
 * @brief 장비(`CharacterEquipmentComponent`)의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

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

            /** @brief 이름이 @p objectName 인 오브젝트의 장비에 @p command 를 넣습니다(인벤토리 화면과 같은 명령 길, `applyCommand`). */
            static EquipmentResult applyToEquipment( const string& objectName, const InventoryCommand& command )
            {
                const expected<CharacterEquipmentComponent*> equipment = AutomationTarget::findStartedComponentInActiveScene<CharacterEquipmentComponent>( objectName );
                if ( equipment.has_value() == false )
                    return DevCommandFailure::make( equipment.error() );
                const optional<InventoryCommandResult> result = ( *equipment )->applyCommand( command );
                if ( result.has_value() == false )
                    return DevCommandFailure::make( kReadOnlyReply );
                return *result;
            }

            /** @brief `equipment.give <object> <item>` — 가방에 새 아이템 인스턴스 하나를 넣는다. */
            static DevCommandResult runGive( const vector<string>& listArgument )
            {
                InventoryCommand command{};
                command._kind                = InventoryCommandKind::Give;
                command._itemID              = hashed_string( listArgument[1] );
                command._count               = 1;
                const EquipmentResult result = applyToEquipment( listArgument[0], command );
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
                InventoryCommand command{};
                command._kind                = InventoryCommandKind::Equip;
                command._fromSlot            = bagSlot;
                command._equipSlot           = listArgument.size() == 3 ? hashed_string( listArgument[2] ) : hashed_string{};
                const EquipmentResult result = applyToEquipment( listArgument[0], command );
                if ( result.has_value() == false )
                    return unexpected( result.error() );
                if ( *result != InventoryCommandResult::Ok )
                    return DevCommandFailure::makeFormat( "could not equip bag slot %# (%#)", listArgument[1], getEnumName( *result ) );
                return DevCommandReply::okFormat( "equipped bag slot %#", listArgument[1] );
            }

            /** @brief `item.pickup <character> <worldItem>` — 월드 아이템의 조각을 캐릭터 가방에 모두 넣고 그 오브젝트를 없앤다. 다 들어가지 않으면 그대로 둔다(가방 가득). */
            static DevCommandResult runPickUp( const vector<string>& listArgument )
            {
                InventoryCommand command{};
                command._kind                = InventoryCommandKind::PickUp;
                command._pickupName          = hashed_string( listArgument[1] );
                const EquipmentResult result = applyToEquipment( listArgument[0], command );
                if ( result.has_value() == false )
                    return unexpected( result.error() );
                if ( *result == InventoryCommandResult::InvalidSlot )
                    return DevCommandFailure::makeFormat( "no object named '%#' with a PickupComponent", listArgument[1] );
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
                GameObjectManager* const pManager = game::getSubsystem<SceneSubsystem>().findActiveObjectManager();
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
                const AppearanceDatabase*          pDatabase  = game::findSubsystem<AppearanceDatabase>();
                const CustomizationSchemaDef*      pSchema    = pWorn != nullptr && pDatabase != nullptr ? pDatabase->findItemSchema( pWorn->_itemID ) : nullptr;
                const CustomizationParamDef*       pParam     = pSchema != nullptr ? pSchema->findParameter( hashed_string( listArgument[2] ) ) : nullptr;
                if ( pParam == nullptr )
                    return DevCommandFailure::makeFormat( "the item in '%#' has no customization parameter '%#'", listArgument[1], listArgument[2] );
                CustomizationValue value;
                value._parameter       = pParam->_name;
                const size_t valueSize = listArgument.size() - 3;
                bool         bRead     = false;
                if ( pParam->_kind == CustomizationKind::Slider )
                {
                    bRead = valueSize == 1 && StringUtil::parseFloat( listArgument[3], value._number._x );
                }
                else if ( pParam->_kind == CustomizationKind::Color )
                {
                    value._number._w = 1.0f;
                    bRead            = ( valueSize == 3 || valueSize == 4 ) && StringUtil::parseFloat( listArgument[3], value._number._x ) &&
                                       StringUtil::parseFloat( listArgument[4], value._number._y ) && StringUtil::parseFloat( listArgument[5], value._number._z ) &&
                                       ( valueSize == 3 || StringUtil::parseFloat( listArgument[6], value._number._w ) );
                }
                else
                {
                    value._option = hashed_string( listArgument[3] );
                    bRead         = valueSize == 1 && pParam->findOption( value._option ) != nullptr;
                }
                InventoryCommand command{};
                command._kind                = InventoryCommandKind::SetCustomization;
                command._equipSlot           = slot;
                command._value               = value;
                const EquipmentResult result = bRead ? applyToEquipment( listArgument[0], command ) : EquipmentResult( InventoryCommandResult::Refused );
                if ( result.has_value() == false )
                    return unexpected( result.error() );
                if ( *result != InventoryCommandResult::Ok )
                    return DevCommandFailure::makeFormat( "parameter '%#' does not take that value (slider: one number, color: r g b [a], choice: an option name)", listArgument[2] );
                return DevCommandReply::okFormat( "%# dyed", listArgument[2] );
            }

            /** @brief @p command 를 넣고 `Ok` 가 아니면 명령 종류와 결과 이름으로 실패를 답합니다. */
            static DevCommandResult runAndReply( const string& objectName, const InventoryCommand& command )
            {
                const EquipmentResult result = applyToEquipment( objectName, command );
                if ( result.has_value() == false )
                    return unexpected( result.error() );
                if ( *result != InventoryCommandResult::Ok )
                    return DevCommandFailure::makeFormat( "%# refused (%#)", getEnumName( command._kind ), getEnumName( *result ) );
                return DevCommandReply::okFormat( "%# done", getEnumName( command._kind ) );
            }

            /** @brief 대상 인자입니다 — 수면 가방 칸(`_toSlot`), 아니면 장비 칸 이름(`_equipSlot`). */
            static void setTarget( InventoryCommand& command, const string& target )
            {
                int32 bagSlot = 0;
                if ( StringUtil::parseInt( target, bagSlot ) )
                    command._toSlot = bagSlot;
                else
                    command._equipSlot = hashed_string( target );
            }

            /** @brief `equipment.unequip <object> <slot>` */
            static DevCommandResult runUnequip( const vector<string>& listArgument )
            {
                InventoryCommand command{};
                command._kind      = InventoryCommandKind::Unequip;
                command._equipSlot = hashed_string( listArgument[1] );
                return runAndReply( listArgument[0], command );
            }

            /** @brief `equipment.socket <object> <slot|bagSlot> <gemBagSlot> <socket>` */
            static DevCommandResult runSocket( const vector<string>& listArgument )
            {
                InventoryCommand command{};
                command._kind = InventoryCommandKind::Socket;
                setTarget( command, listArgument[1] );
                if ( StringUtil::parseInt( listArgument[2], command._fromSlot ) == false || StringUtil::parseInt( listArgument[3], command._count ) == false )
                    return DevCommandFailure::invalidArguments();
                return runAndReply( listArgument[0], command );
            }

            /** @brief `equipment.enhance|devolve <object> <slot|bagSlot>` — 대상만 받는다. 강화 굴림의 결과는 감시 값 `Equipment.LastEnhance` 로 본다. */
            template <InventoryCommandKind kKind>
            static DevCommandResult runOnTarget( const vector<string>& listArgument )
            {
                InventoryCommand command{};
                command._kind = kKind;
                setTarget( command, listArgument[1] );
                return runAndReply( listArgument[0], command );
            }

            /** @brief `equipment.unsocket <object> <slot|bagSlot> <socket>` · `equipment.reroll <object> <slot|bagSlot> <lockedCount>` — 대상과 수 하나(`_count`)를 받는다. */
            template <InventoryCommandKind kKind>
            static DevCommandResult runOnTargetWithCount( const vector<string>& listArgument )
            {
                InventoryCommand command{};
                command._kind = kKind;
                setTarget( command, listArgument[1] );
                if ( StringUtil::parseInt( listArgument[2], command._count ) == false )
                    return DevCommandFailure::invalidArguments();
                return runAndReply( listArgument[0], command );
            }

            /** @brief `equipment.evolve <object> <slot|bagSlot> <item>` */
            static DevCommandResult runEvolve( const vector<string>& listArgument )
            {
                InventoryCommand command{};
                command._kind   = InventoryCommandKind::Evolve;
                command._itemID = hashed_string( listArgument[2] );
                setTarget( command, listArgument[1] );
                return runAndReply( listArgument[0], command );
            }

            /** @brief `equipment.disassemble <object> <bagSlot>` */
            static DevCommandResult runDisassemble( const vector<string>& listArgument )
            {
                InventoryCommand command{};
                command._kind = InventoryCommandKind::Disassemble;
                if ( StringUtil::parseInt( listArgument[1], command._fromSlot ) == false )
                    return DevCommandFailure::invalidArguments();
                return runAndReply( listArgument[0], command );
            }

            /** @brief `equipment.drop <object> <bagSlot>` — 가방 칸의 아이템 하나를 월드에 버린다(귀속 아이템은 거절). */
            static DevCommandResult runDrop( const vector<string>& listArgument )
            {
                InventoryCommand command{};
                command._kind  = InventoryCommandKind::Drop;
                command._count = 1;
                if ( StringUtil::parseInt( listArgument[1], command._fromSlot ) == false )
                    return DevCommandFailure::invalidArguments();
                return runAndReply( listArgument[0], command );
            }

            /** @brief `equipment.sort <object>`: 가방을 정렬한다(인벤토리 화면의 정렬과 같은 명령 길, `applyCommand`). */
            static DevCommandResult runSort( const vector<string>& listArgument )
            {
                InventoryCommand command{};
                command._kind                = InventoryCommandKind::Sort;
                const EquipmentResult result = applyToEquipment( listArgument[0], command );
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
    SW_DEV_COMMAND( EquipmentDye, "equipment.dye", "equipment.dye <object> <slot> <parameter> <number|option> | equipment.dye <object> <slot> <parameter> <r> <g> <b> [a]",
                    "Change one customization value (dye) of the item instance worn in a slot", &CharacterEquipmentComponentDevCommandsInternal::runDye );
    SW_DEV_COMMAND( EquipmentSort, "equipment.sort", "equipment.sort <object>", "Sort a character's equipment bag (stacks merge)", &CharacterEquipmentComponentDevCommandsInternal::runSort );
    SW_DEV_COMMAND( EquipmentUnequip, "equipment.unequip", "equipment.unequip <object> <slot>", "Take off what a slot wears into the bag", &CharacterEquipmentComponentDevCommandsInternal::runUnequip );
    SW_DEV_COMMAND( EquipmentSocket, "equipment.socket", "equipment.socket <object> <slot|bagSlot> <gemBagSlot> <socket>", "Put an ability item from the bag into a socket of the target equipment",
                    &CharacterEquipmentComponentDevCommandsInternal::runSocket );
    SW_DEV_COMMAND( EquipmentUnsocket, "equipment.unsocket", "equipment.unsocket <object> <slot|bagSlot> <socket>", "Take the ability item out of a socket into the bag",
                    &CharacterEquipmentComponentDevCommandsInternal::runOnTargetWithCount<InventoryCommandKind::Unsocket> );
    SW_DEV_COMMAND( EquipmentEnhance, "equipment.enhance", "equipment.enhance <object> <slot|bagSlot>", "Try one enhancement step on the target equipment (materials, gold, roll)",
                    &CharacterEquipmentComponentDevCommandsInternal::runOnTarget<InventoryCommandKind::Enhance> );
    SW_DEV_COMMAND( EquipmentReroll, "equipment.reroll", "equipment.reroll <object> <slot|bagSlot> <lockedCount>", "Reroll the gear options of the target equipment, keeping the first locked lines (gold)",
                    &CharacterEquipmentComponentDevCommandsInternal::runOnTargetWithCount<InventoryCommandKind::Reroll> );
    SW_DEV_COMMAND( EquipmentDisassemble, "equipment.disassemble", "equipment.disassemble <object> <bagSlot>", "Turn the equipment of a bag slot into its salvage materials",
                    &CharacterEquipmentComponentDevCommandsInternal::runDisassemble );
    SW_DEV_COMMAND( EquipmentEvolve, "equipment.evolve", "equipment.evolve <object> <slot|bagSlot> <item>", "Evolve the target equipment into an item (condition item and materials from the bag)",
                    &CharacterEquipmentComponentDevCommandsInternal::runEvolve );
    SW_DEV_COMMAND( EquipmentDevolve, "equipment.devolve", "equipment.devolve <object> <slot|bagSlot>", "Revert the target equipment to the item it evolved from",
                    &CharacterEquipmentComponentDevCommandsInternal::runOnTarget<InventoryCommandKind::Devolve> );
    SW_DEV_COMMAND( EquipmentDrop, "equipment.drop", "equipment.drop <object> <bagSlot>", "Drop one item of a bag slot into the world (refused for bound items)", &CharacterEquipmentComponentDevCommandsInternal::runDrop );
} // namespace sw
