#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/EquipmentCondition.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/DependencyGraph.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/StringUtil.h"

#include "Engine/Gameplay/Behavior/ConditionRegistry.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 장착 조건가 읽는 판정 상태입니다. */
        struct EquipmentConditionState
        {
            const vector<EquipmentSlot>* _pSlots{};
            const ItemCatalog*           _pCatalog{};
            const IEquipmentSetLookup*   _pSetLookup{};
            hashed_string                _bodyType;
            int32                        _selfSlotIndex{};
        };

        struct EquipmentConditionContextKey
        {
            using Type                      = const EquipmentConditionState;
            static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "EQUP" );
        };

        struct EquipmentConditionInternal
        {
            static bool isSetComplete( const GameplayContext& context, const ConditionNameParams& args )
            {
                const EquipmentConditionState* pState = context.find<EquipmentConditionContextKey>();
                return pState != nullptr && pState->_pSetLookup != nullptr && pState->_pSetLookup->computeProgress( args._name, *pState->_pSlots, pState->_bodyType ).isComplete();
            }

            static bool hasSetPieces( const GameplayContext& context, const EquipmentSetPiecesParams& args )
            {
                const EquipmentConditionState* pState = context.find<EquipmentConditionContextKey>();
                return pState != nullptr && pState->_pSetLookup != nullptr && pState->_pSetLookup->computeProgress( args._set, *pState->_pSlots, pState->_bodyType )._equippedCount >= args._pieces;
            }

            /** @brief 자기 슬롯과 숨김 슬롯을 빼고, 다른 장비 하나가 태그를 가지고 있으면 참입니다. */
            static bool hasEquippedTag( const GameplayContext& context, const ConditionTagParams& args )
            {
                const EquipmentConditionState* pState = context.find<EquipmentConditionContextKey>();
                if ( pState == nullptr )
                    return false;
                const vector<EquipmentSlot>& slots = *pState->_pSlots;
                for ( size_t slotIndex = 0; slotIndex < slots.size(); ++slotIndex )
                {
                    const EquipmentSlot& slot      = slots[slotIndex];
                    const bool           bSkipSlot = static_cast<int32>( slotIndex ) == pState->_selfSlotIndex || slot._item.isEmpty() || slot._bSuppressed == SW_TRUE;
                    if ( bSkipSlot )
                        continue;
                    const ItemDef* pDef = pState->_pCatalog->find( slot._item._itemID );
                    if ( pDef != nullptr && pDef->hasTagUnder( args._tag ) )
                        return true;
                }
                return false;
            }
            /** @brief 조건이 있는 아이템 @p fromIndex 의 조건을 채울 수 있는, 조건이 있는 아이템 목록입니다. */
            static void collectEdges( const vector<ItemDef>& items, size_t fromIndex, const IEquipmentSetLookup* pSetLookup, vector<size_t>& outTargets )
            {
                outTargets.clear();
                const ItemDef&        from = items[fromIndex];
                vector<hashed_string> setItems;
                for ( const EquipmentCondition& condition : from._equipConditions )
                {
                    const bool bSetCondition = condition._kind == EquipmentConditionKind::SetComplete || condition._kind == EquipmentConditionKind::SetPieces;
                    setItems.clear();
                    if ( bSetCondition && pSetLookup != nullptr )
                        pSetLookup->collectSetItems( condition._uniqueID, setItems );
                    for ( size_t toIndex = 0; toIndex < items.size(); ++toIndex )
                    {
                        const ItemDef& to = items[toIndex];
                        if ( toIndex == fromIndex || to.hasEquipConditions() == false )
                            continue;
                        bool bEdge = false;
                        if ( bSetCondition )
                            bEdge = VectorUtil::contains( setItems, to._id );
                        else if ( condition._kind == EquipmentConditionKind::EquippedTag )
                            bEdge = to.hasTagUnder( condition._tag );
                        if ( bEdge )
                            outTargets.push_back( toIndex );
                    }
                }
            }
        };
    } // namespace

    SW_CONDITION( setComplete, ConditionNameParams, &EquipmentConditionInternal::isSetComplete );
    SW_CONDITION( setPieces, EquipmentSetPiecesParams, &EquipmentConditionInternal::hasSetPieces );
    SW_CONDITION( equippedTag, ConditionTagParams, &EquipmentConditionInternal::hasEquippedTag );

    bool EquipmentCondition::isMet( const EquipmentCondition& condition, const vector<EquipmentSlot>& slots, int32 selfSlotIndex, const ItemCatalog& catalog,
                                    const IEquipmentSetLookup* pSetLookup, const EquipmentCharacterContext& context )
    {
        const EquipmentConditionState state{ &slots, &catalog, pSetLookup, context._bodyType, selfSlotIndex };
        GameplayContext               world;
        world.set<EquipmentConditionContextKey>( &state );
        world.set<SubjectTagsSlot>( &context._tags );
        world.set<BodyShapeContextKey>( &context._bodyShape );
        world.set<BodyTypeContextKey>( &context._bodyType );
        return condition._expr.evaluate( world );
    }

    bool EquipmentCondition::tryGetConditionCycle( const ItemCatalog& catalog, const IEquipmentSetLookup* pSetLookup, vector<hashed_string>& outCycles )
    {
        // 간선은 조건이 있는 아이템끼리만 생긴다 — 조건이 있는 아이템을 후보로 순환을 찾는다.
        outCycles.clear();
        const vector<ItemDef>& items = catalog.getAll();
        DependencyGraph        graph{ static_cast<uint32>( items.size() ) };
        vector<uint32>         candidates;
        vector<size_t>         targets;
        for ( size_t index = 0; index < items.size(); ++index )
        {
            if ( items[index].hasEquipConditions() == false )
                continue;
            candidates.push_back( static_cast<uint32>( index ) );
            EquipmentConditionInternal::collectEdges( items, index, pSetLookup, targets );
            for ( const size_t target : targets )
            {
                graph.addDependency( static_cast<uint32>( index ), static_cast<uint32>( target ) );
            }
        }
        for ( const uint32 index : graph.findCycle( candidates ) )
        {
            outCycles.push_back( items[index]._id );
        }
        return outCycles.empty() == false;
    }
} // namespace sw
