/**
 * @file InventoryRulesComponent.cpp
 * @brief 같은 오브젝트의 가방(장비 컴포넌트 또는 `InventoryComponent`)에 게임의 가방 규칙과 칸 수를 걸고, 과적 단계의 이펙트를 맞춥니다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Log/LogOnce.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryRules.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class InventoryRulesComponent
     * @brief 가방 규칙을 게임 데이터로 적는 자리입니다. 컴포넌트가 없는 가방은 기본 규칙(칸 · 무게 제한, 내구도 켬, 과적 없음)입니다.
     * @details 칸 수는 가방 주인이 적은 수에 `_bonusSlots`(구매 · 성장)와 낀 장비의 `bagSlots` 를 더한 값이다.과적 단계는 가방과 낀 장비의 무게를 가방의 최대 무게로
     *          나눈 비율로 고르고, 그 단계의 이펙트 하나만 같은 오브젝트의 어빌리티 시스템에 건다(불러온 뒤에 걸려 있으면 다시 걸지 않는다).
     */
    REFLECT( Category = "Framework", DisplayName = "Inventory Rules", Tooltip = "Data rules of the bag on this object: slot and weight limits, durability, encumbrance tiers, extra slots" )
    class InventoryRulesComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( InventoryRulesComponent );

        static constexpr bool kStateBytesRoot = true;
        /** @brief 과적 이펙트의 출처 이름입니다. */
        static constexpr const utf8* kEffectSource = "Encumbrance";
        /** @brief 낀 장비가 가방 칸을 늘리는 능력치 이름입니다(`<Stats bagSlots="4"/>`). */
        static constexpr const utf8* kBagSlotStat = "bagSlots";
        /** @brief 콘텐츠 규칙(`ContentRulesComponent`)이 이 id 를 선언하면 그 값(0 끔)이 규칙의 켜고 끄기를 대신합니다. */
        static constexpr const utf8* kSlotLimitOption   = "inventory.slotLimit";
        static constexpr const utf8* kWeightLimitOption = "inventory.weightLimit";
        static constexpr const utf8* kDurabilityOption  = "inventory.durability";

        explicit InventoryRulesComponent( GameObject& owner );
        ~InventoryRulesComponent() override;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 더한 칸 수(`_bonusSlots`)만 싣습니다(`io.reflected`). 규칙은 데이터에서 다시 읽습니다. */
        SW_DECLARE_STATE_IO_IN_PLACE();

        /** @brief 칸 수를 @p delta 만큼 늘리거나 줄입니다. 가방이 없거나 결과가 음수이면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Inventory", DevCommand )
        bool addBagSlots( int32 delta );
        /** @brief 규칙을 가방에 걸고 과적 이펙트를 맞춥니다. 틱이 부르고, 테스트 · 도구는 바로 부를 수 있습니다. */
        void applyNow();

        void                  setRules( const InventoryRules& rules ) { _rules = rules; }
        const InventoryRules& getRules() const { return _rules; }

        /** @brief 지금 과적 단계입니다(0 은 과적 아님). */
        FUNCTION( Watch = "Inventory.EncumbranceTier", Tooltip = "Current encumbrance tier of the bag on target (0: not encumbered)" )
        int32 getEncumbranceTier() const { return _tier; }
        /** @brief 가방의 지금 칸 수입니다. 가방이 없으면 0 입니다. */
        FUNCTION( Watch = "Inventory.SlotCount", Tooltip = "Slot count of the bag on target" )
        int32 countSlots() const;
        /** @brief 자리가 없어 넘친 아이템 칸 수입니다. */
        FUNCTION( Watch = "Inventory.OverflowCount", Tooltip = "Item stacks of the bag on target that did not fit into a slot" )
        int32 countOverflow() const;

    private:
        /** @brief 같은 오브젝트의 시작한 가방입니다. 없으면 nullptr 입니다. */
        const Inventory* findBag() const;
        /** @brief 데이터 규칙에 게임 옵션의 켜고 끄기를 덮은 규칙입니다. */
        InventoryRules makeAppliedRules() const;
        /** @brief 가방에 규칙과 칸 수를 겁니다. */
        void applyBag( const InventoryRules& rules );
        /** @brief 지금 단계의 이펙트만 걸려 있게 합니다. */
        void syncEffect();

    private:
        PROPERTY( Category = "Inventory", DisplayName = "Rules" )
        InventoryRules _rules{};
        PROPERTY( RuntimeState )
        int32 _bonusSlots{ 0 };
        PROPERTY( NoSave )
        int32 _tier;
    };

    namespace
    {
        const StatefulComponentAutoRegister<InventoryRulesComponent> s_inventoryRulesStateRegistration{ "InventoryRulesComponent" };
    } // namespace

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
        const auto                     apply    = [pManager]( const utf8* pOptionID, bool& inoutbRule )
        {
            const optional<int32> value = ContentRulesComponent::readRule( pManager, hashed_string( pOptionID ) );
            if ( value.has_value() )
                inoutbRule = *value != 0;
        };
        apply( kSlotLimitOption, rules._bSlotLimit );
        apply( kWeightLimitOption, rules._bWeightLimit );
        apply( kDurabilityOption, rules._bDurability );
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
            const int32 wornSlots = static_cast<int32>( pEquipment->requireEquipment().sumStat( hashed_string( kBagSlotStat ) ) );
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
        const hashed_string source( kEffectSource );
        const hashed_string wanted = _tier > 0 ? _rules._listTier[static_cast<size_t>( _tier - 1 )]._effect : hashed_string{};
        for ( const EncumbranceTier& tier : _rules._listTier )
        {
            if ( tier._effect == wanted )
                continue;
            const ActiveEffectHandle handle = pAbility->findActiveEffectFromSource( tier._effect, source );
            if ( handle.isValid() )
                (void)pAbility->removeActiveEffect( handle );
        }
        if ( wanted.empty() || pAbility->findActiveEffectFromSource( wanted, source ).isValid() )
            return;
        AbilityEffectSpec outgoing = pAbility->makeOutgoingSpecByID( wanted, 1 );
        if ( outgoing.isValid() == false )
        {
            SW_LOG_ERROR_ONCE_ID( "InventoryRules.UnknownEffect", "InventoryRules on '%#': the ability catalog has no encumbrance effect '%#'", getOwner().getName().c_str(), wanted.c_str() );
            return;
        }
        outgoing._context._sourceName = source;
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

#include "InventoryRulesComponent.cpp.gen.inl"
