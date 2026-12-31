#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmInteractionPointComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmLifeGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmVillageGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/BondRules.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kFarmLifeField{};
        template <>
        constexpr PrivateField<&FarmLifeGameModeComponent::_state> kFarmLifeField<struct State>{};
        template <>
        constexpr PrivateField<&FarmLifeGameModeComponent::_pLife> kFarmLifeField<struct Life>{};
        template <>
        constexpr PrivateField<&FarmLifeGameModeComponent::_listSpot> kFarmLifeField<struct Spot>{};
        template <>
        constexpr PrivateField<&GameModeComponent::_playerState> kFarmLifeField<struct PlayerState>{};
        template <>
        constexpr PrivateField<&FarmGameModeComponent::_playerPosition> kFarmLifeField<struct FarmerPosition>{};
    } // namespace

    /**
     * @struct FarmLifeGameModeDevEntries
     * @brief `FarmLifeGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct FarmLifeGameModeDevEntries final : DevEntryExtension<FarmLifeGameModeDevEntries, FarmLifeGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "FarmLife.FishCaught", Tooltip = "Fish caught this game" )
        int32 getFishCaught() const { return getState()._fishCaught; }
        FUNCTION( Watch = "FarmLife.Foraged", Tooltip = "Forage picked this game" )
        int32 getForagedCount() const { return getState()._foragedCount; }
        FUNCTION( Watch = "FarmLife.MineDeepest", Tooltip = "Deepest mine floor reached" )
        int32 getMineDeepest() const { return getState()._mineDeepest; }
        FUNCTION( Watch = "FarmLife.Products", Tooltip = "Animal products collected this game" )
        int32 getProductCount() const { return getState()._productCount; }
        FUNCTION( Watch = "FarmLife.ProjectsDone", Tooltip = "Village projects whose materials are all delivered" )
        int32 getProjectsDone() const
        {
            if ( getLife() == nullptr )
                return 0;
            int32 count = 0;
            for ( const FarmProjectDef& project : getLife()->getProjects() )
            {
                count += getState().isProjectDone( project ) ? 1 : 0;
            }
            return count;
        }
        FUNCTION( Watch = "FarmLife.Dating", Tooltip = "Villager the farmer is dating" )
        hashed_string getDating() const { return getState()._datingNPC; }
        FUNCTION( Watch = "FarmLife.Spouse", Tooltip = "Villager the farmer married" )
        hashed_string getSpouse() const { return getState()._spouse; }
        FUNCTION( Watch = "FarmLife.Children", Tooltip = "Children in the family" )
        int32 getChildCount() const { return getState()._childCount; }
        FUNCTION( Watch = "FarmLife.ItemQuality", Tooltip = "Highest quality among the bag stacks of the item named by key (-1 without the item)" )
        int32 findItemQuality( const hashed_string& itemID ) const
        {
            const Inventory* const pBag    = ReflectedMethod<const Inventory*()>::call( getTarget(), "findBag" );
            const ItemDef* const   pItem   = pBag != nullptr ? pBag->getCatalog().find( itemID ) : nullptr;
            int32                  quality = FarmLifeGameModeComponent::kNoItemQuality;
            for ( int32 slot = 0; pItem != nullptr && slot < pBag->getSlotCount(); ++slot )
            {
                const InventorySlot& stack = pBag->getSlot( slot );
                if ( stack.isEmpty() == false && stack._itemID == itemID )
                    quality = MathUtil::max( quality, pItem->computeQuality( stack._quality ) );
            }
            return quality;
        }
        FUNCTION( Watch = "FarmLife.TreeProduce", Tooltip = "Produce hanging on the tree at the orchard spot named by key" )
        int32 findTreeProduceCount( const hashed_string& spotID ) const
        {
            const FarmOrchardTreeState* const pTree = getState().findTree( spotID );
            return pTree != nullptr ? pTree->_produceCount : 0;
        }
        FUNCTION( Watch = "FarmLife.UnreadLetters", Tooltip = "Letters that arrived in the mailbox and are not read yet" )
        int32 getUnreadLetterCount() const
        {
            const GameStateComponent* const pState = GameStateComponent::findOnOwner( getTarget() );
            return pState != nullptr && getLife() != nullptr ? getState().countUnreadLetters( *getLife(), pState->getFlags() ) : 0;
        }
        /** @brief 개발 명령 `farm.give <object> <item> <count>` — 가방에 넣습니다. */
        FUNCTION( DevCommand = "farm.give", Tooltip = "Put items into the bag" )
        bool giveItem( const hashed_string& itemID, int32 count )
        {
            Inventory* const pBag = ReflectedMethod<Inventory*()>::call( getTarget(), "findMutableBag" );
            return pBag != nullptr && pBag->addItem( itemID, count ) == count;
        }
        /** @brief 개발 명령 `farm.hold <object> <item>` — 가방의 아이템을 손에 듭니다. */
        FUNCTION( DevCommand = "farm.hold", Tooltip = "Hold an item of the bag" )
        bool holdItem( const hashed_string& itemID )
        {
            if ( getTarget().findItemCount( itemID ) <= 0 )
                return false;
            kFarmLifeField<State>.edit( getTarget() )._heldItem = itemID;
            return true;
        }
        /** @brief 개발 명령 `farm.goto <object> <spot id>` — 농부를 그 지점에 세웁니다. */
        FUNCTION( DevCommand = "farm.goto", Tooltip = "Move the farmer onto a spot" )
        bool gotoSpot( const hashed_string& spotID )
        {
            FarmGameModeComponent* const   pFarm    = getTarget().getOwner().getComponent<FarmGameModeComponent>();
            const GameObjectManager* const pManager = getTarget().findManager();
            if ( pFarm == nullptr || pManager == nullptr )
                return false;
            for ( const GameObjectHandle handle : kFarmLifeField<Spot>.read( getTarget() ) )
            {
                const GameObject* const                    pObject = pManager->resolveGameObject( handle );
                const FarmInteractionPointComponent* const pSpot   = pObject != nullptr ? pObject->getComponent<FarmInteractionPointComponent>() : nullptr;
                AbsolutePosition                           position;
                const bool                                 bWanted = pSpot != nullptr && pSpot->getSpotID() == spotID;
                if ( bWanted && pFarm->tryGetObjectPosition( handle, position ) )
                {
                    kFarmLifeField<FarmerPosition>.edit( *pFarm ) = float3{ position._value._x, 0.0f, position._value._z };
                    return true;
                }
            }
            return false;
        }
        /** @brief 개발 명령 `farm.bond <object> <villager> <value>` — 호감도를 정합니다. */
        FUNCTION( DevCommand = "farm.bond", Tooltip = "Set a villager's affinity" )
        bool setBond( const hashed_string& factionID, int32 value )
        {
            GameObjectManager* const pManager    = getTarget().findMutableManager();
            GameObject* const        pState      = pManager != nullptr ? pManager->resolveGameObject( kFarmLifeField<PlayerState>.read( getTarget() ) ) : nullptr;
            ReputationComponent*     pReputation = pState != nullptr ? pState->getComponent<ReputationComponent>() : nullptr;
            if ( pReputation == nullptr || pReputation->isOpen() == false )
                return false;
            pReputation->requireReputation().setValue( factionID, value );
            return true;
        }

    private:
        const FarmLifeState&                  getState() const { return kFarmLifeField<State>.read( getTarget() ); }
        const BoundAssetRef<FarmLifeCatalog>& getLife() const { return kFarmLifeField<Life>.read( getTarget() ); }
    };
} // namespace sw

#include "FarmLifeGameModeDevEntries.cpp.gen.inl"
