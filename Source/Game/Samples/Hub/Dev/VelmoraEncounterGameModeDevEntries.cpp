#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Samples/Hub/Velmora/VelmoraEncounterGameModeComponent.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kVelmoraEncounterField{};
        template <>
        constexpr PrivateField<&VelmoraEncounterGameModeComponent::_phase> kVelmoraEncounterField<struct Phase>{};
        template <>
        constexpr PrivateField<&VelmoraEncounterGameModeComponent::_weaponItem> kVelmoraEncounterField<struct WeaponItem>{};
        template <>
        constexpr PrivateField<&GameModeComponent::_playerState> kVelmoraEncounterField<struct PlayerState>{};
    } // namespace

    /**
     * @struct VelmoraEncounterGameModeDevEntries
     * @brief `VelmoraEncounterGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct VelmoraEncounterGameModeDevEntries final : DevEntryExtension<VelmoraEncounterGameModeDevEntries, VelmoraEncounterGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Velmora.Phase", Tooltip = "VelmoraPhase name of the region fight" )
        VelmoraPhase getPhase() const { return kVelmoraEncounterField<Phase>.read( getTarget() ); }
        FUNCTION( Watch = "Velmora.Alive", Tooltip = "Living enemies in the Velmora region fight" )
        int32 getAliveEnemyCount() const { return getTarget().getRoom().getAliveEnemyCount(); }
        /** @brief 다음 공격 입력이 먹으면 true 입니다 — 쿨다운이 끝났고 걸음을 기다리는 공격도 없다. */
        FUNCTION( Watch = "Velmora.AttackReady", Tooltip = "1 once the Velmora player's attack cooldown has run out (the next attack press lands)" )
        bool isAttackReady() const { return getTarget().getRoom().isAttackReady() && ReflectedFieldRead::read<bool>( getTarget(), "_bAttackQueued" ) == false; }
        /** @brief 가방의 무기에 남은 내구도입니다. 부서져 없으면 0 이고, 가방이 없으면(판이 열리지 않음) 값이 없습니다. */
        FUNCTION( Watch = "Velmora.WeaponDurability", Tooltip = "Durability left on the Velmora player's weapon; 0 while bare-handed" )
        optional<float32> findWeaponDurability() const
        {
            const GameObject* const         pPlayer = getTarget().findPlayerState();
            const InventoryComponent* const pBag    = pPlayer != nullptr ? pPlayer->getComponent<InventoryComponent>() : nullptr;
            if ( pBag == nullptr || pBag->isOpen() == false )
                return nullopt;
            const Inventory&      bag  = pBag->requireInventory();
            const optional<int32> slot = bag.findFirstSlot( kVelmoraEncounterField<WeaponItem>.read( getTarget() ).key() );
            return slot.has_value() ? bag.getSlot( *slot )._durability : 0.0f;
        }
        FUNCTION( Watch = "Velmora.Targeting", Tooltip = "AdventureTargetingState name of the Velmora player's lock-on" )
        AdventureTargetingState getTargetingState() const { return getTarget().getTargeting().getState(); }
        /** @brief 가방의 무기를 @p amount 만큼 닳립니다. 닳릴 무기가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "velmora.wear", Tooltip = "Wear the player's weapon down by this durability; fails while bare-handed" )
        bool wearWeapon( float32 amount )
        {
            GameObjectManager* const pManager = getTarget().findMutableManager();
            GameObject* const        pState   = pManager != nullptr ? pManager->resolveGameObject( kVelmoraEncounterField<PlayerState>.read( getTarget() ) ) : nullptr;
            InventoryComponent*      pBag     = pState != nullptr ? pState->getComponent<InventoryComponent>() : nullptr;
            if ( pBag == nullptr || pBag->isOpen() == false )
                return false;
            Inventory&            bag  = pBag->requireInventory();
            const optional<int32> slot = bag.findFirstSlot( kVelmoraEncounterField<WeaponItem>.read( getTarget() ).key() );
            if ( slot.has_value() == false )
                return false;
            (void)bag.reduceSlotDurability( *slot, amount ); // 부서졌는지는 감시 값이 0 으로 답한다
            return true;
        }
    };
} // namespace sw

#include "VelmoraEncounterGameModeDevEntries.cpp.gen.inl"
