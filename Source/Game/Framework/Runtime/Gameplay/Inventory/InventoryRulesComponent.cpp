#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryRulesComponent.h"

#include "Core/Log/LogOnce.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    SW_COMPONENT_STATE_CODEC( InventoryRulesComponent )

    InventoryRulesComponent::InventoryRulesComponent( GameObject& owner )
        : Component{ owner }
        , _tier{ 0 }
    {
        setCanEverTick( true );
    }

    InventoryRulesComponent::~InventoryRulesComponent() = default;

    void InventoryRulesComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        applyNow();
    }

    void InventoryRulesComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        applyNow();
    }

    void InventoryRulesComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.end();
    }

    const Inventory* InventoryRulesComponent::findBag() const
    {
        const CharacterEquipmentComponent* const pEquipment = getOwner().getComponent<CharacterEquipmentComponent>();
        if ( pEquipment != nullptr )
            return pEquipment->isStarted() ? &pEquipment->requireBag() : nullptr;
        const InventoryComponent* const pInventory = getOwner().getComponent<InventoryComponent>();
        return pInventory != nullptr && pInventory->isOpen() ? &pInventory->requireInventory() : nullptr;
    }

    InventoryRules InventoryRulesComponent::makeAppliedRules() const
    {
        InventoryRules                 rules    = _rules;
        const GameObjectManager* const pManager = getOwner().getManager();
        const auto                     apply    = [pManager]( const hashed_string& optionID, bool& inoutbRule )
        {
            const optional<int32> value = ContentRulesComponent::readRule( pManager, optionID );
            if ( value.has_value() )
                inoutbRule = *value != 0;
        };
        // 틱마다 도는 이름은 한 번만 intern 한다
        static const hashed_string s_slotLimitOption( kSlotLimitOption );
        static const hashed_string s_weightLimitOption( kWeightLimitOption );
        static const hashed_string s_durabilityOption( kDurabilityOption );
        apply( s_slotLimitOption, rules._bSlotLimit );
        apply( s_weightLimitOption, rules._bWeightLimit );
        apply( s_durabilityOption, rules._bDurability );
        return rules;
    }

    void InventoryRulesComponent::applyBag( const InventoryRules& rules )
    {
        CharacterEquipmentComponent* const pEquipment = getOwner().getComponent<CharacterEquipmentComponent>();
        if ( pEquipment != nullptr )
        {
            if ( pEquipment->isStarted() == false )
                return; // 시작 전이면 다음 틱에 건다
            // 낀 가방(배낭)의 칸은 누적하지 않고 매번 낀 것에서 다시 센다 — 바꿔 끼기 · 불러오기에서 어긋나지 않는다.
            static const hashed_string s_bagSlotStat( kBagSlotStat );
            const int32                wornSlots = static_cast<int32>( pEquipment->requireEquipment().sumStat( s_bagSlotStat ) );
            (void)pEquipment->applyBagRules( rules, pEquipment->getBaseBagSlotCount() + _bonusSlots + wornSlots );
            return;
        }
        InventoryComponent* const pInventory = getOwner().getComponent<InventoryComponent>();
        if ( pInventory == nullptr || pInventory->isOpen() == false )
            return;
        Inventory& bag = pInventory->requireInventory();
        bag.applyRules( rules );
        (void)bag.resize( pInventory->getOpenedSlotCount() + _bonusSlots ); // `addBagSlots` 가 음수 칸 수를 거른다
    }

    void InventoryRulesComponent::applyNow()
    {
        const InventoryRules rules = makeAppliedRules();
        applyBag( rules );
        const Inventory* const pBag = findBag();
        if ( pBag == nullptr )
            return;
        float32                                  carried    = pBag->computeWeight();
        const CharacterEquipmentComponent* const pEquipment = getOwner().getComponent<CharacterEquipmentComponent>();
        if ( pEquipment != nullptr )
        {
            for ( const EquipmentSlot& slot : pEquipment->requireEquipment().getSlots() )
            {
                const ItemDef* const pDef = slot._item.isEmpty() ? nullptr : pBag->getCatalog().find( slot._item._itemID );
                carried += pDef != nullptr ? pDef->_weight : 0.0f;
            }
        }
        const float32 maxWeight      = pBag->getMaxWeight();
        const bool    bWeightCounted = rules._bWeightLimit && maxWeight > 0.0f;
        _tier                        = bWeightCounted ? _rules.findTier( carried / maxWeight ) : 0;
        syncEffect();
    }

    void InventoryRulesComponent::syncEffect()
    {
        AbilitySystemComponent* const pAbility = getOwner().getComponent<AbilitySystemComponent>();
        if ( pAbility == nullptr )
            return;
        static const hashed_string s_effectSource( kEffectSource );
        const hashed_string        wanted = _tier > 0 ? _rules._listTier[static_cast<size_t>( _tier - 1 )]._effect : hashed_string{};
        for ( const EncumbranceTier& tier : _rules._listTier )
        {
            if ( tier._effect == wanted )
                continue;
            const ActiveEffectHandle handle = pAbility->effects().findFromSource( tier._effect, s_effectSource );
            if ( handle.isValid() )
                (void)pAbility->removeActiveEffect( handle );
        }
        if ( wanted.empty() || pAbility->effects().findFromSource( wanted, s_effectSource ).isValid() )
            return;
        AbilityEffectSpec outgoing = pAbility->makeOutgoingSpecByID( wanted, 1 );
        if ( outgoing.isValid() == false )
        {
            SW_LOG_ERROR_ONCE_ID( "InventoryRules.UnknownEffect", "InventoryRules on '%#': the ability catalog has no encumbrance effect '%#'", getOwner().getName().c_str(), wanted.c_str() );
            return;
        }
        outgoing._context._sourceName = s_effectSource;
        (void)pAbility->applyEffectSpecToSelf( outgoing );
    }

    bool InventoryRulesComponent::addBagSlots( int32 delta )
    {
        const Inventory* const pBag = findBag();
        if ( pBag == nullptr || pBag->getSlotCount() + delta < 0 )
            return false;
        _bonusSlots += delta;
        applyBag( makeAppliedRules() );
        return true;
    }

    int32 InventoryRulesComponent::countSlots() const
    {
        const Inventory* const pBag = findBag();
        return pBag != nullptr ? pBag->getSlotCount() : 0;
    }

    int32 InventoryRulesComponent::countOverflow() const
    {
        const Inventory* const pBag = findBag();
        return pBag != nullptr ? static_cast<int32>( pBag->getOverflow().size() ) : 0;
    }
} // namespace sw
