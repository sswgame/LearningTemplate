#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `item.give` 의 칸입니다(`item.give(potion, 3)`). */
    REFLECT()
    struct ItemGiveActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Item id in the bag's item catalog" )
        hashed_string _item{};
        PROPERTY( Min = 1, Tooltip = "Count; all of it goes into the bag, or is kept in the quest log until there is room" )
        int32 _count{ 1 };
    };

    /** @brief `money.add` 의 칸입니다(`money.add(100)` · `money.add(-30, Token)`). */
    REFLECT()
    struct MoneyAddActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Amount; a negative amount is spent and fails when the wallet holds less" )
        int32 _amount{ 0 };
        PROPERTY( Tooltip = "Currency; empty means the wallet's own currency" )
        hashed_string _currency{};
    };

    /** @brief `loot.grant` 의 칸입니다(`loot.grant(chests.loot.xml, small_chest)`). */
    REFLECT()
    struct LootGrantActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Loot catalog (*.loot.xml)" )
        AssetRef<LootCatalog> _catalog{};
        PROPERTY( Required, Tooltip = "Table id in the LootCatalog" )
        hashed_string _table{};
        PROPERTY( Min = 1, Tooltip = "Seed of the roll when the world has no server seed" )
        uint32 _seed{ 1 };
    };

    namespace
    {
        /**
         * @brief 대상 플레이어의 가방 · 지갑에 주는 동작입니다. 서버(와 혼자 하는 게임)만 하고, 주는 것과 양은 데이터가 정한다(클라이언트가 보낸 값이 없다).
         * @details 가방 · 지갑은 대상 자신이나 그 폰을 조종하는 오브젝트의 것이다(`IItemCollector::findForTarget` · `WalletComponent::findForObject`).
         *          "한 번만" 은 부르는 쪽(퀘스트 단계 · 한 번짜리 볼륨)이 지킨다.
         *          가방에 자리가 없는 아이템은 대상의 일지에 보관해(`QuestLog::getHeldItems`) 잃지 않는다. 일지가 없으면 아무것도 주지 않고 실패다.
         */
        struct InventoryGameActionsInternal
        {
            /** @brief @p items 를 @p user 의 일지에 모두 보관합니다. 일지가 없거나 하나라도 담지 못하면 아무것도 보관하지 않고 false 입니다. */
            static bool holdUntilRoom( const GameObject& user, const GameObjectManager& manager, const ItemStackList& items )
            {
                QuestLogComponent* const pQuests = PlayerConditions::findQuestLog( user, &manager );
                if ( pQuests == nullptr || pQuests->isOpen() == false )
                    return false;
                ItemStackList held = pQuests->requireQuestLog().getHeldItems(); // 모두 아니면 아무것도
                for ( const ItemStack& item : items.getItems() )
                {
                    if ( held.addItem( item._item.key(), item._count ) == false )
                        return false;
                }
                pQuests->requireQuestLog().getHeldItems() = std::move( held );
                return true;
            }

            static ActionResult runGiveItem( ActionContext& context, const ItemGiveActionParams& params )
            {
                const GameObject* const pTarget = GameplayAuthorityInfo::findActionTarget( context, GameplayAuthority::Server );
                if ( pTarget == nullptr )
                    return ActionResult::Failed;
                IItemCollector* const    pBag     = IItemCollector::findForTarget( *pTarget );
                const ItemCatalog* const pCatalog = pBag != nullptr ? pBag->findItemCatalog() : nullptr;
                if ( pCatalog == nullptr )
                    return ActionResult::Failed; // 가방이 없거나 아직 열리지 않았다
                // 가방은 모르는 id 도 한 칸짜리로 받는다 — 데이터의 오타가 없는 아이템을 만들지 않게 여기서 본다
                if ( pCatalog->find( params._item ) == nullptr )
                {
                    SW_LOG_ERROR_ID( "InventoryActions.UnknownItem", "item.give: 아이템 카탈로그에 '%#' 이 없습니다", params._item.c_str() );
                    return ActionResult::Failed;
                }
                if ( pBag->receiveItem( params._item, params._count ) == ItemGrantResult::Granted )
                    return ActionResult::Succeeded;
                ItemStackList item;
                const bool    bHeld = item.addItem( params._item, params._count ) && holdUntilRoom( *pTarget, *pTarget->getManager(), item );
                return bHeld ? ActionResult::Succeeded : ActionResult::Failed;
            }

            /** @brief 지갑에 더하거나(양수) 지갑에서 씁니다(음수). 모자라면 빚을 내지 않고 실패입니다. */
            static ActionResult runAddMoney( ActionContext& context, const MoneyAddActionParams& params )
            {
                const GameObjectManager* const pManager = GameplayAuthorityInfo::findServerWorld( context );
                if ( pManager == nullptr )
                    return ActionResult::Failed;
                const GameObject* const pTarget = GameplayAuthorityInfo::findActionTarget( context, GameplayAuthority::Server );
                WalletComponent* const  pWallet = WalletComponent::findForObject( pManager, *pTarget );
                if ( pWallet == nullptr )
                    return ActionResult::Failed;
                const hashed_string currency = params._currency.empty() ? pWallet->getCurrency() : params._currency;
                const int64         amount   = params._amount;
                const bool          bDone    = amount >= 0 ? pWallet->getWallet().add( currency, amount ) : pWallet->getWallet().trySpend( currency, -amount );
                return bDone ? ActionResult::Succeeded : ActionResult::Failed;
            }

            /** @brief 전리품 표를 한 번 굴려 아이템은 가방(자리가 없으면 보관함)에, 통화는 지갑에 줍니다. 통화를 받을 수 없거나 아이템을 둘 곳이 없으면 아무것도 주지 않습니다. */
            static ActionResult runGrantLoot( ActionContext& context, const LootGrantActionParams& params )
            {
                GameObjectManager* const pManager = GameplayAuthorityInfo::findServerWorld( context );
                if ( pManager == nullptr )
                    return ActionResult::Failed;
                const GameObject* const pTarget  = GameplayAuthorityInfo::findActionTarget( context, GameplayAuthority::Server );
                const auto              pCatalog = params._catalog.load();
                if ( pCatalog == nullptr )
                    return ActionResult::Failed;

                GameplayContext lootContext; // 줄의 `when` 은 받는 플레이어의 상태를 본다
                PlayerConditions::fill( *pTarget, pManager, lootContext );
                // shortcut: 서버가 아닌 월드에서 같은 갱신에 같은 대상에게 같은 표를 두 번 굴리면 결과가 같다. 그런 데이터가 생기면 대상마다 굴린 수를 저장해 섞는다.
                const uint32          salt = DeterministicRandom32::deriveSeed( static_cast<uint32>( pManager->getRunningUpdateCount() ), static_cast<uint32>( pTarget->getObjectID() ) );
                DeterministicRandom32 random( DeterministicRandom32::deriveSeed( WorldSeed::makeForWorld( *pManager, params._seed ).getValue(), salt ) );
                ItemStackList         items;
                Wallet                money;
                if ( pCatalog->roll( params._table, &lootContext, random, items, money ) == false )
                {
                    SW_LOG_ERROR_ID( "InventoryActions.UnknownLootTable", "loot.grant: 전리품 카탈로그에 표 '%#' 이 없습니다", params._table.c_str() );
                    return ActionResult::Failed;
                }

                // 통화를 먼저 모두 따져 보고, 가방이 다 받은 뒤에 지갑에 넣는다(반만 주지 않는다)
                WalletComponent* const pWallet = WalletComponent::findForObject( pManager, *pTarget );
                for ( const WalletBalance& balance : money.getBalances() )
                {
                    if ( pWallet == nullptr || pWallet->getWallet().canAdd( balance._currency, balance._amount ) == false )
                        return ActionResult::Failed;
                }
                if ( items.getItems().empty() == false )
                {
                    vector<InventorySlot> listStack;
                    listStack.reserve( items.getItems().size() );
                    for ( const ItemStack& item : items.getItems() )
                    {
                        InventorySlot stack{};
                        stack._itemID = item._item.key();
                        stack._count  = item._count;
                        listStack.push_back( std::move( stack ) );
                    }
                    IItemCollector* const pBag = IItemCollector::findForTarget( *pTarget );
                    if ( pBag == nullptr )
                        return ActionResult::Failed;
                    const bool bReceived = pBag->receiveStacks( listStack ) == ItemGrantResult::Granted;
                    if ( bReceived == false && holdUntilRoom( *pTarget, *pManager, items ) == false )
                        return ActionResult::Failed;
                }
                for ( const WalletBalance& balance : money.getBalances() )
                {
                    (void)pWallet->getWallet().add( balance._currency, balance._amount ); // 위에서 `canAdd` 를 봤다
                }
                return ActionResult::Succeeded;
            }
        };
    } // namespace

    SW_GAME_ACTION( ItemGive, "item.give", ItemGiveActionParams, &InventoryGameActionsInternal::runGiveItem );
    SW_GAME_ACTION( MoneyAdd, "money.add", MoneyAddActionParams, &InventoryGameActionsInternal::runAddMoney );
    SW_GAME_ACTION( LootGrant, "loot.grant", LootGrantActionParams, &InventoryGameActionsInternal::runGrantLoot );
} // namespace sw

#include "InventoryGameActions.cpp.gen.inl"
