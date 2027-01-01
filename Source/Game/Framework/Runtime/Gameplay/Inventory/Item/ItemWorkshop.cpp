#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemWorkshop.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

namespace sw
{
    namespace
    {
        struct ItemWorkshopInternal
        {
            /** @brief 대상이 없을 때의 까닭입니다. */
            static InventoryCommandResult explainMissingTarget( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot )
            {
                const InventorySlot* const pHeld = equipSlot.empty() ? bag.findFilledSlot( bagSlot ) : equipment.findEquipped( equipSlot );
                if ( pHeld != nullptr )
                    return InventoryCommandResult::Refused; // 서버 개체(`findTarget` 이 거른다) — 여기서 바꿔도 다음 지갑 반영이 되돌린다
                const bool bKnownSlot = equipSlot.empty() ? 0 <= bagSlot && bagSlot < bag.getSlotCount() : equipment.hasSlot( equipSlot );
                return bKnownSlot ? InventoryCommandResult::EmptySlot : InventoryCommandResult::InvalidSlot;
            }

            /** @brief 대상의 개체 상태를 @p updated 의 것으로 바꿉니다. 검사를 지난 대상이라 실패하지 않는다. */
            [[nodiscard]] static bool writeTarget( Inventory& bag, Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, const InventorySlot& updated )
            {
                return equipSlot.empty() ? bag.setSlotInstance( bagSlot, updated ) : equipment.setEquippedInstance( equipSlot, updated );
            }

            /** @brief 칸 @p slot 이 재료 @p itemID 로 쓸 수 있는 칸이면 그 칸입니다. 개체 상태가 있는 칸과 가방에 든 대상 자신은 아닙니다. */
            static const InventorySlot* findMaterialSlot( const Inventory& bag, int32 slot, const hashed_string& itemID, int32 targetBagSlot )
            {
                const InventorySlot* pSlot = slot != targetBagSlot ? bag.findFilledSlot( slot ) : nullptr;
                if ( pSlot == nullptr || pSlot->_itemID != itemID )
                    return nullptr;
                return pSlot->hasInstanceState() ? nullptr : pSlot;
            }

            /** @brief 재료로 쓸 수 있는 개수입니다. */
            static int32 countMaterial( const Inventory& bag, const hashed_string& itemID, int32 targetBagSlot )
            {
                int32 count = 0;
                for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
                {
                    const InventorySlot* pSlot = findMaterialSlot( bag, slot, itemID, targetBagSlot );
                    if ( pSlot != nullptr )
                        count += pSlot->_count;
                }
                return count;
            }

            /** @brief `countMaterial` 로 확인한 재료를 뒤쪽 칸부터 씁니다. */
            static void consumeMaterials( Inventory& bag, const ItemStackList& materials, int32 targetBagSlot )
            {
                for ( const ItemStack& material : materials.getItems() )
                {
                    int32 left = material._count;
                    for ( int32 slot = bag.getSlotCount() - 1; slot >= 0 && left > 0; --slot )
                    {
                        if ( findMaterialSlot( bag, slot, material._item.key(), targetBagSlot ) != nullptr )
                            left -= bag.takeFromSlot( slot, left )._count;
                    }
                }
            }

            static InventorySlot makePiece( const hashed_string& itemID, int32 count )
            {
                InventorySlot piece;
                piece._itemID = itemID;
                piece._count  = count;
                return piece;
            }

            static void appendPieces( const ItemStackList& items, vector<InventorySlot>& outListPiece )
            {
                for ( const ItemStack& item : items.getItems() )
                {
                    outListPiece.push_back( makePiece( item._item.key(), item._count ) );
                }
            }

            /** @brief 비용을 셀 가방입니다. 가방에 든 대상 자신은 재료가 아니다. */
            static Inventory makeCostBag( const Inventory& bag, const hashed_string& equipSlot, int32 bagSlot )
            {
                Inventory costBag = bag;
                if ( equipSlot.empty() )
                    (void)costBag.takeFromSlot( bagSlot, 1 );
                return costBag;
            }

            /** @brief 대상이 @p targetID 로 가는, 지금 맞는 분기입니다. 강화 단계가 레벨 조건이다. */
            static const EvolutionDef* findEvolution( const Inventory& bag, const InventorySlot& target, const Inventory& costBag, const hashed_string& targetID )
            {
                const ItemDef* const pDef = bag.getCatalog().find( target._itemID );
                if ( pDef == nullptr )
                    return nullptr;
                EvolutionContext context;
                context._level = target._enhanceLevel;
                return EvolutionDef::findChoice( pDef->_listEvolution, context, targetID, &costBag );
            }

            /** @brief @p target 을 @p itemID 아이템으로 바꾼 칸입니다. 새 아이템이 지금 상태를 받지 못하면 없음입니다. */
            static optional<InventorySlot> makeForm( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, const InventorySlot& target,
                                                     const hashed_string& itemID )
            {
                const ItemCatalog&    catalog = bag.getCatalog();
                const ItemDef* const  pOld    = catalog.find( target._itemID );
                const ItemDef* const  pNew    = catalog.find( itemID );
                const bool            bKnown  = pOld != nullptr && pNew != nullptr;
                vector<hashed_string> listSocketed; // 칸 종류는 id 로 가린다(품질은 형태와 무관하다)
                for ( const InventorySlot::SocketedItem& socketed : target._listSocketed )
                {
                    listSocketed.push_back( socketed._itemID );
                }
                if ( bKnown == false || ItemWorkshop::canHoldForm( catalog, *pOld, *pNew, listSocketed, target._enhanceLevel ) == false )
                    return nullopt;
                if ( equipSlot.empty() == false && equipment.evaluateEquip( equipSlot, itemID ) != EquipResult::Ok )
                    return nullopt;
                InventorySlot form = target;
                form._itemID       = itemID;
                form._durability   = pNew->_maxDurability;
                form._damage       = 0.0f;
                form._listDetachedPart.clear();
                (void)form.setCustomization( CustomizationValueSet{} ); // 빈 집합은 늘 받는다
                return form;
            }

            /** @brief 대상 자리에 @p form 을 둡니다. 가방 대상은 비운 자리(@p bagSlot)에, 낀 대상은 장비 칸에. */
            [[nodiscard]] static bool placeForm( Inventory& bag, Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, const InventorySlot& form )
            {
                if ( equipSlot.empty() )
                    return bag.restoreSlot( bagSlot, form );
                vector<InventorySlot> listRemoved;
                if ( equipment.equip( equipSlot, form, listRemoved ) != EquipResult::Ok )
                    return false;
                // 첫째는 바뀌기 앞의 장비라 사라진다. 새 형태 때문에 조건이 깨진 나머지는 가방으로 간다.
                for ( size_t index = 1; index < listRemoved.size(); ++index )
                {
                    bag.addStackOrOverflow( listRemoved[index] );
                }
                return true;
            }

            /** @brief 가방 칸 @p gemSlot 의 아이템을 대상의 어빌리티 칸 @p socket 에 끼울 수 있는지입니다. 이미 끼운 칸이면 바꿔 끼운다. 개체 상태가 있는 것(강화 · 꾸미기 · 서버 개체)은 끼우면 그 상태를 잃으므로 `Refused` 입니다. */
            static InventoryCommandResult evaluateSocket( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, int32 gemSlot, int32 socket )
            {
                const InventorySlot* pTarget = ItemWorkshop::findTarget( bag, equipment, equipSlot, bagSlot );
                if ( pTarget == nullptr )
                    return ItemWorkshopInternal::explainMissingTarget( bag, equipment, equipSlot, bagSlot );
                const ItemDef* pDef = bag.getCatalog().find( pTarget->_itemID );
                if ( pDef == nullptr || pDef->_listSocket.empty() )
                    return InventoryCommandResult::NotUsable;
                const bool bSocketInRange = 0 <= socket && socket < static_cast<int32>( pDef->_listSocket.size() );
                const bool bKnownGemSlot  = 0 <= gemSlot && gemSlot < bag.getSlotCount();
                const bool bTargetItself  = equipSlot.empty() && gemSlot == bagSlot;
                const bool bGemSlotUsable = bKnownGemSlot && bTargetItself == false;
                if ( bSocketInRange == false || bGemSlotUsable == false )
                    return InventoryCommandResult::InvalidSlot;
                const InventorySlot* pGem = bag.findFilledSlot( gemSlot );
                if ( pGem == nullptr )
                    return InventoryCommandResult::EmptySlot;
                const ItemDef* pGemDef = bag.getCatalog().find( pGem->_itemID );
                // 칸에는 겹침 키(id · 품질)만 남는다(`InventorySlot::SocketedItem`) — 개체 상태가 있는 것(서버 개체 포함)은 끼우면 그 상태를 잃으므로 받지 않는다
                const bool bFits = pGemDef != nullptr && pGem->hasInstanceState() == false && pDef->canSocket( socket, *pGemDef );
                if ( bFits == false )
                    return InventoryCommandResult::Refused;
                return InventoryCommandResult::Ok;
            }

            static InventoryCommandResult evaluateUnsocket( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, int32 socket )
            {
                const InventorySlot* pTarget = ItemWorkshop::findTarget( bag, equipment, equipSlot, bagSlot );
                if ( pTarget == nullptr )
                    return ItemWorkshopInternal::explainMissingTarget( bag, equipment, equipSlot, bagSlot );
                const InventorySlot::SocketedItem socketed = pTarget->getSocketed( socket );
                if ( socketed.isEmpty() )
                    return InventoryCommandResult::EmptySlot;
                return bag.hasRoomFor( socketed._itemID, 1, socketed._quality ) ? InventoryCommandResult::Ok : InventoryCommandResult::NoRoom;
            }
        };
    } // namespace

    const InventorySlot* ItemWorkshop::findTarget( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot )
    {
        const InventorySlot* const pTarget = equipSlot.empty() ? bag.findFilledSlot( bagSlot ) : equipment.findEquipped( equipSlot );
        return pTarget != nullptr && pTarget->isServerItem() == false ? pTarget : nullptr; // 서버 개체는 서버만 바꾼다
    }

    InventoryCommandResult ItemWorkshop::socket( Inventory& bag, Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, int32 gemSlot, int32 socket )
    {
        const InventoryCommandResult checked = ItemWorkshopInternal::evaluateSocket( bag, equipment, equipSlot, bagSlot, gemSlot, socket );
        if ( checked != InventoryCommandResult::Ok )
            return checked;
        ScopedRollback<Inventory> rollback{ bag };
        InventorySlot             updated = *findTarget( bag, equipment, equipSlot, bagSlot );
        const InventorySlot       gem     = bag.takeFromSlot( gemSlot, 1 );
        if ( bag.addStack( updated.replaceSocketed( socket, gem ) ) == false ) // 있던 것이 품질째 돌아온다(없었으면 빈 칸이라 늘 들어간다)
            return InventoryCommandResult::NoRoom;
        if ( ItemWorkshopInternal::writeTarget( bag, equipment, equipSlot, bagSlot, updated ) == false )
            return InventoryCommandResult::InvalidSlot;
        rollback.commit();
        return InventoryCommandResult::Ok;
    }

    InventoryCommandResult ItemWorkshop::unsocket( Inventory& bag, Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, int32 socket )
    {
        const InventoryCommandResult checked = ItemWorkshopInternal::evaluateUnsocket( bag, equipment, equipSlot, bagSlot, socket );
        if ( checked != InventoryCommandResult::Ok )
            return checked;
        ScopedRollback<Inventory> rollback{ bag };
        InventorySlot             updated = *findTarget( bag, equipment, equipSlot, bagSlot );
        if ( bag.addStack( updated.replaceSocketed( socket, InventorySlot{} ) ) == false )
            return InventoryCommandResult::NoRoom;
        if ( ItemWorkshopInternal::writeTarget( bag, equipment, equipSlot, bagSlot, updated ) == false )
            return InventoryCommandResult::InvalidSlot;
        rollback.commit();
        return InventoryCommandResult::Ok;
    }

    optional<int32> ItemWorkshop::findFreeSocket( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, int32 gemSlot )
    {
        const InventorySlot* pTarget     = findTarget( bag, equipment, equipSlot, bagSlot );
        const ItemDef*       pDef        = pTarget != nullptr ? bag.getCatalog().find( pTarget->_itemID ) : nullptr;
        const int32          socketCount = pDef != nullptr ? static_cast<int32>( pDef->_listSocket.size() ) : 0;
        for ( int32 socket = 0; socket < socketCount; ++socket )
        {
            const bool bFree = pTarget->getSocketed( socket ).isEmpty();
            if ( bFree && ItemWorkshopInternal::evaluateSocket( bag, equipment, equipSlot, bagSlot, gemSlot, socket ) == InventoryCommandResult::Ok )
                return socket;
        }
        return nullopt;
    }

    optional<int32> ItemWorkshop::findLastFilledSocket( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot )
    {
        const InventorySlot* pTarget     = findTarget( bag, equipment, equipSlot, bagSlot );
        const int32          filledCount = pTarget != nullptr ? static_cast<int32>( pTarget->_listSocketed.size() ) : 0;
        for ( int32 socket = filledCount - 1; socket >= 0; --socket )
        {
            if ( pTarget->getSocketed( socket ).isEmpty() == false )
                return socket;
        }
        return nullopt;
    }

    const EnhanceLevelDef* ItemWorkshop::findNextEnhanceLevel( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot )
    {
        const InventorySlot* pTarget = findTarget( bag, equipment, equipSlot, bagSlot );
        if ( pTarget == nullptr )
            return nullptr;
        const ItemDef* pDef = bag.getCatalog().find( pTarget->_itemID );
        return pDef != nullptr ? bag.getCatalog().findEnhanceLevel( *pDef, pTarget->_enhanceLevel + 1 ) : nullptr;
    }

    optional<float32> ItemWorkshop::findEnhanceChancePercent( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot )
    {
        const EnhanceLevelDef* const pLevel = findNextEnhanceLevel( bag, equipment, equipSlot, bagSlot );
        if ( pLevel == nullptr )
            return nullopt;
        return pLevel->computeChance( findTarget( bag, equipment, equipSlot, bagSlot )->_enhanceFailCount ) * constant::ratio::kPercent<float32>;
    }

    InventoryCommandResult ItemWorkshop::evaluateEnhance( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot )
    {
        if ( findTarget( bag, equipment, equipSlot, bagSlot ) == nullptr )
            return ItemWorkshopInternal::explainMissingTarget( bag, equipment, equipSlot, bagSlot );
        const EnhanceLevelDef* pLevel = findNextEnhanceLevel( bag, equipment, equipSlot, bagSlot );
        if ( pLevel == nullptr )
            return InventoryCommandResult::NotUsable; // 강화 표가 없거나 마지막 단계다
        const int32 targetBagSlot = equipSlot.empty() ? bagSlot : InventoryCommand::kNoSlot;
        for ( const ItemStack& material : pLevel->_materials.getItems() )
        {
            if ( ItemWorkshopInternal::countMaterial( bag, material._item.key(), targetBagSlot ) < material._count )
                return InventoryCommandResult::InvalidCount;
        }
        return InventoryCommandResult::Ok;
    }

    InventoryCommandResult ItemWorkshop::enhance( Inventory& bag, Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, DeterministicRandom32& random, EnhanceResult& outResult )
    {
        const InventoryCommandResult checked = evaluateEnhance( bag, equipment, equipSlot, bagSlot );
        if ( checked != InventoryCommandResult::Ok )
            return checked;
        const EnhanceLevelDef& level   = *findNextEnhanceLevel( bag, equipment, equipSlot, bagSlot );
        InventorySlot          updated = *findTarget( bag, equipment, equipSlot, bagSlot );
        ItemWorkshopInternal::consumeMaterials( bag, level._materials, equipSlot.empty() ? bagSlot : InventoryCommand::kNoSlot );

        const EnhanceResult result = rollEnhance( level, random, updated._enhanceLevel, updated._enhanceFailCount );
        if ( result == EnhanceResult::Destroyed )
        {
            const bool bDestroyed = equipSlot.empty() ? bag.takeFromSlot( bagSlot, 1 ).isEmpty() == false : equipment.destroyEquipped( equipSlot, bag );
            if ( bDestroyed == false )
                return InventoryCommandResult::InvalidSlot;
            vector<InventorySlot> listReturned;
            updated.appendSocketedPieces( listReturned );
            for ( const InventorySlot& returned : listReturned )
            {
                bag.addStackOrOverflow( returned );
            }
        }
        else if ( ItemWorkshopInternal::writeTarget( bag, equipment, equipSlot, bagSlot, updated ) == false )
        {
            return InventoryCommandResult::InvalidSlot;
        }
        outResult = result;
        return InventoryCommandResult::Ok;
    }

    InventoryCommandResult ItemWorkshop::evaluateReroll( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, int32 lockedCount )
    {
        const InventorySlot* const pTarget = findTarget( bag, equipment, equipSlot, bagSlot );
        if ( pTarget == nullptr )
            return ItemWorkshopInternal::explainMissingTarget( bag, equipment, equipSlot, bagSlot );
        const ItemDef* const pDef = bag.getCatalog().find( pTarget->_itemID );
        if ( pDef == nullptr || pDef->_optionCount <= 0 )
            return InventoryCommandResult::NotUsable;
        // 전부 잠그면 값만 치르고 아무것도 바뀌지 않는다.
        const bool bValidLock = 0 <= lockedCount && lockedCount <= static_cast<int32>( pTarget->_listRoll.size() ) && lockedCount < pDef->_optionCount;
        return bValidLock ? InventoryCommandResult::Ok : InventoryCommandResult::InvalidCount;
    }

    InventoryCommandResult ItemWorkshop::reroll( Inventory& bag, Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, int32 lockedCount, DeterministicRandom32& random )
    {
        const InventoryCommandResult checked = evaluateReroll( bag, equipment, equipSlot, bagSlot, lockedCount );
        if ( checked != InventoryCommandResult::Ok )
            return checked;
        InventorySlot  updated = *findTarget( bag, equipment, equipSlot, bagSlot );
        const ItemDef& def     = *bag.getCatalog().find( updated._itemID );
        ItemOptionDef::reroll( def._listChoice, def._optionCount, lockedCount, random, updated._listRoll );
        return ItemWorkshopInternal::writeTarget( bag, equipment, equipSlot, bagSlot, updated ) ? InventoryCommandResult::Ok : InventoryCommandResult::InvalidSlot;
    }

    void ItemWorkshop::collectEvolveTargets( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, vector<hashed_string>& outListTarget )
    {
        outListTarget.clear();
        const InventorySlot* const pTarget = findTarget( bag, equipment, equipSlot, bagSlot );
        const ItemDef* const       pDef    = pTarget != nullptr ? bag.getCatalog().find( pTarget->_itemID ) : nullptr;
        if ( pDef == nullptr )
            return;
        for ( const EvolutionDef& evolution : pDef->_listEvolution )
        {
            if ( evaluateEvolve( bag, equipment, equipSlot, bagSlot, evolution._targetID ) == InventoryCommandResult::Ok )
                (void)VectorUtil::addUnique( outListTarget, evolution._targetID ); // 이미 있으면 그대로다
        }
    }

    InventoryCommandResult ItemWorkshop::evaluateEvolve( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, const hashed_string& targetID )
    {
        const InventorySlot* const pTarget = findTarget( bag, equipment, equipSlot, bagSlot );
        if ( pTarget == nullptr )
            return ItemWorkshopInternal::explainMissingTarget( bag, equipment, equipSlot, bagSlot );
        const Inventory costBag = ItemWorkshopInternal::makeCostBag( bag, equipSlot, bagSlot );
        if ( ItemWorkshopInternal::findEvolution( bag, *pTarget, costBag, targetID ) == nullptr )
            return InventoryCommandResult::NotUsable;
        return ItemWorkshopInternal::makeForm( bag, equipment, equipSlot, *pTarget, targetID ).has_value() ? InventoryCommandResult::Ok : InventoryCommandResult::Refused;
    }

    InventoryCommandResult ItemWorkshop::evolve( Inventory& bag, Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot, const hashed_string& targetID )
    {
        const InventoryCommandResult checked = evaluateEvolve( bag, equipment, equipSlot, bagSlot, targetID );
        if ( checked != InventoryCommandResult::Ok )
            return checked;
        const InventorySlot       target  = *findTarget( bag, equipment, equipSlot, bagSlot );
        const EvolutionDef* const pChoice = ItemWorkshopInternal::findEvolution( bag, target, ItemWorkshopInternal::makeCostBag( bag, equipSlot, bagSlot ), targetID );
        InventorySlot             form    = *ItemWorkshopInternal::makeForm( bag, equipment, equipSlot, target, targetID );
        // 가방 대상은 비용을 빼기 전에 꺼낸다 — 자신이 재료로 사라지지 않게.
        const bool bTaken = equipSlot.empty() == false || bag.takeFromSlot( bagSlot, 1 ).isEmpty() == false;
        if ( bTaken == false || form._evolution.commit( *pChoice, target._itemID, &bag, true ) == false )
            return InventoryCommandResult::InvalidSlot; // 위의 검사를 지났으면 오지 않는다
        return ItemWorkshopInternal::placeForm( bag, equipment, equipSlot, bagSlot, form ) ? InventoryCommandResult::Ok : InventoryCommandResult::InvalidSlot;
    }

    InventoryCommandResult ItemWorkshop::evaluateDevolve( const Inventory& bag, const Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot )
    {
        const InventorySlot* const pTarget = findTarget( bag, equipment, equipSlot, bagSlot );
        if ( pTarget == nullptr )
            return ItemWorkshopInternal::explainMissingTarget( bag, equipment, equipSlot, bagSlot );
        if ( pTarget->_evolution.canRevert() == false )
            return InventoryCommandResult::NotUsable;
        const hashed_string& pastID = pTarget->_evolution._listPastForm.back();
        return ItemWorkshopInternal::makeForm( bag, equipment, equipSlot, *pTarget, pastID ).has_value() ? InventoryCommandResult::Ok : InventoryCommandResult::Refused;
    }

    InventoryCommandResult ItemWorkshop::devolve( Inventory& bag, Equipment& equipment, const hashed_string& equipSlot, int32 bagSlot )
    {
        const InventoryCommandResult checked = evaluateDevolve( bag, equipment, equipSlot, bagSlot );
        if ( checked != InventoryCommandResult::Ok )
            return checked;
        InventorySlot       target = *findTarget( bag, equipment, equipSlot, bagSlot );
        const hashed_string pastID = *target._evolution.revert();
        const InventorySlot form   = *ItemWorkshopInternal::makeForm( bag, equipment, equipSlot, target, pastID );
        const bool          bTaken = equipSlot.empty() == false || bag.takeFromSlot( bagSlot, 1 ).isEmpty() == false;
        if ( bTaken == false )
            return InventoryCommandResult::InvalidSlot;
        return ItemWorkshopInternal::placeForm( bag, equipment, equipSlot, bagSlot, form ) ? InventoryCommandResult::Ok : InventoryCommandResult::InvalidSlot;
    }

    InventoryCommandResult ItemWorkshop::evaluateDisassemble( const Inventory& bag, int32 bagSlot )
    {
        if ( bagSlot < 0 || bagSlot >= bag.getSlotCount() )
            return InventoryCommandResult::InvalidSlot;
        const InventorySlot* pSlot = bag.findFilledSlot( bagSlot );
        if ( pSlot == nullptr )
            return InventoryCommandResult::EmptySlot;
        if ( pSlot->isServerItem() )
            return InventoryCommandResult::Refused; // 분해로 사라지는 일은 서버만 한다
        const ItemDef* pDef = bag.getCatalog().find( pSlot->_itemID );
        return pDef != nullptr && pDef->_salvage.isEmpty() == false ? InventoryCommandResult::Ok : InventoryCommandResult::NotUsable;
    }

    InventoryCommandResult ItemWorkshop::disassemble( Inventory& bag, int32 bagSlot )
    {
        const InventoryCommandResult checked = evaluateDisassemble( bag, bagSlot );
        if ( checked != InventoryCommandResult::Ok )
            return checked;
        ScopedRollback<Inventory> rollback{ bag };
        const InventorySlot       piece = bag.takeFromSlot( bagSlot, 1 );
        const ItemDef&            def   = *bag.getCatalog().find( piece._itemID );
        vector<InventorySlot>     listOutput;
        ItemWorkshopInternal::appendPieces( def._salvage, listOutput );
        const EnhanceLevelDef* pLevel = bag.getCatalog().findEnhanceLevel( def, piece._enhanceLevel );
        if ( pLevel != nullptr )
            ItemWorkshopInternal::appendPieces( pLevel->_salvage, listOutput );
        piece.appendSocketedPieces( listOutput );
        if ( bag.addStacks( listOutput, rollback ) == false )
            return InventoryCommandResult::NoRoom;
        rollback.commit();
        return InventoryCommandResult::Ok;
    }

    EnhanceResult ItemWorkshop::rollEnhance( const EnhanceLevelDef& level, DeterministicRandom32& random, int32& inoutEnhanceLevel, int32& inoutFailCount )
    {
        EnhanceResult result = EnhanceResult::Success;
        if ( random.nextChance( level.computeChance( inoutFailCount ) ) )
        {
            ++inoutEnhanceLevel;
        }
        else if ( level._fail == EnhanceFailResult::Downgrade && inoutEnhanceLevel > 0 )
        {
            --inoutEnhanceLevel;
            result = EnhanceResult::Downgraded;
        }
        else
        {
            result = level._fail == EnhanceFailResult::Destroy ? EnhanceResult::Destroyed : EnhanceResult::Kept;
        }
        // 성공하면 누적을 비우고 실패하면 하나 더한다(파괴는 장비가 사라진다).
        inoutFailCount = result == EnhanceResult::Success ? 0 : inoutFailCount + 1;
        return result;
    }

    bool ItemWorkshop::canHoldForm( const ItemCatalog& catalog, const ItemDef& oldDef, const ItemDef& newDef, const vector<hashed_string>& listSocketed, int32 enhanceLevel )
    {
        if ( newDef._equipSlot != oldDef._equipSlot )
            return false;
        for ( size_t socket = 0; socket < listSocketed.size(); ++socket )
        {
            if ( listSocketed[socket].empty() )
                continue;
            const ItemDef* const pSocketed = catalog.find( listSocketed[socket] );
            if ( pSocketed == nullptr || newDef.canSocket( static_cast<int32>( socket ), *pSocketed ) == false )
                return false;
        }
        return enhanceLevel <= 0 || catalog.findEnhanceLevel( newDef, enhanceLevel ) != nullptr;
    }
} // namespace sw
