#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmAutoFarmerAIComponent.h"

#include "Core/Container/StructRows.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmGameModeComponent.h"
#include "Game/Framework/Runtime/Character/AI/BehaviorTree.h"
#include "Game/Framework/Runtime/Character/AI/Blackboard.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

namespace sw
{
    /** @brief `farm.walkUpTo` 의 칸입니다. 칸 아래(−Z) 통로로 갔다가 위(+Z)를 보며 걸어 들어갑니다. */
    REFLECT()
    struct FarmWalkUpToParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Blackboard key of the stand spot below the tile" )
        hashed_string _key{};
        PROPERTY( Required, Min = 0.0, Units = m, Tooltip = "Counts as standing on the spot inside this distance" )
        float32 _tolerance{ 0.0f };
        PROPERTY( Required, Min = 0.0, Units = m, Tooltip = "How far below the stand spot the farmer steps back, to walk up into it facing up" )
        float32 _approachBack{ 0.0f };
    };

    namespace
    {
        /**
         * @brief 칸에 할 일마다의 블랙보드 키입니다. 멤버 하나가 일 하나이고 선언 순서가 칸 하나를 가르는 순서다(거둘 것 → 물 → 심기 → 갈기, `StructRows`).
         * @details `FarmAutoFarmerAIComponentInternal` 밖에 둔다 — 안긴 형식의 멤버 기본값은 감싼 형식이 끝나기 전에는 상수로 만들 수 없다.
         */
        struct FarmAutoFarmerTileJobKeys
        {
            BlackboardKey<float3> _harvest{ "HarvestTile" };
            BlackboardKey<float3> _water{ "WaterTile" };
            BlackboardKey<float3> _sow{ "SowTile" };
            BlackboardKey<float3> _till{ "TillTile" };
        };

        struct FarmAutoFarmerAIComponentInternal
        {
            static constexpr float32 kShopFrontOffset = 1.8f; ///< 가게 앞면(1.4 m)과 몸 반지름 밖

            /** @brief 지친 것으로 보는 체력 · 시각입니다(이보다 적거나 늦으면 출하하고 잔다). */
            static constexpr int32   kTiredStamina = 8;
            static constexpr float32 kTiredHour    = 22.0f;

            using TileJobKeys = FarmAutoFarmerTileJobKeys;
            using TileJobRows = StructRows<TileJobKeys, BlackboardKey<float3>>;
            static constexpr TileJobKeys kTileJobKeys{};

            /** @brief 손에 든 도구의 참거짓 키입니다(`FarmTool` 순서). */
            static constexpr BlackboardKey<bool> kArrHoldingKey[] = { { "HoldingHoe" }, { "HoldingWateringCan" }, { "HoldingSeeds" }, { "HoldingHand" } };

            static constexpr BlackboardKey<bool>    kFarmReadyKey{ "FarmReady" };
            static constexpr BlackboardKey<float32> kActionTimerKey{ "ActionTimer" };       ///< 트리가 두고 감각이 줄인다(행동 간격)
            static constexpr BlackboardKey<float32> kBuyRemainingKey{ "BuyRemaining" };     ///< 트리가 두고 줄인다(가게에서 이어서 살 개수)
            static constexpr BlackboardKey<int32>   kSeedCountAtBuyKey{ "SeedCountAtBuy" }; ///< 트리가 `SelectedSeedCount` 를 베껴 둔다
            static constexpr BlackboardKey<float3>  kStandPositionKey{ "StandPosition" };   ///< 트리가 일 칸 자리를 베껴 둔다
            static constexpr BlackboardKey<float3>  kPlayerPositionKey{ "PlayerPosition" };
            static constexpr BlackboardKey<bool>    kFacingUpKey{ "FacingUp" };
            static constexpr BlackboardKey<bool>    kNearShopKey{ "NearShop" };
            static constexpr BlackboardKey<int32>   kStaminaKey{ "Stamina" };
            static constexpr BlackboardKey<bool>    kTiredKey{ "Tired" };
            static constexpr BlackboardKey<int32>   kProduceCountKey{ "ProduceCount" };
            static constexpr BlackboardKey<int32>   kSelectedSeedCountKey{ "SelectedSeedCount" };
            static constexpr BlackboardKey<bool>    kSeedSelectedKey{ "SeedSelected" };
            static constexpr BlackboardKey<bool>    kHasSeedKey{ "HasSeed" };
            static constexpr BlackboardKey<bool>    kCanAffordSeedKey{ "CanAffordSeed" };
            static constexpr BlackboardKey<float3>  kShipSpotKey{ "ShipSpot" };
            static constexpr BlackboardKey<float3>  kShopSpotKey{ "ShopSpot" };

            /** @brief 이번 계절에 자라는 씨앗의 순번입니다(가진 것 먼저). 없으면 없음입니다. */
            static optional<int32> findSeasonalSeed( const CropCatalog& catalog, const Inventory& bag, const vector<hashed_string>& listSeed, const hashed_string& season )
            {
                optional<int32> seasonalSeed;
                for ( int32 seedIndex = 0; seedIndex < static_cast<int32>( listSeed.size() ); ++seedIndex )
                {
                    const CropDef* pCrop = catalog.findCropBySeed( listSeed[static_cast<size_t>( seedIndex )] );
                    if ( pCrop == nullptr || pCrop->canGrowIn( season ) == false )
                        continue;
                    if ( seasonalSeed.has_value() == false || bag.getItemCount( pCrop->_seedItem ) > 0 )
                        seasonalSeed = seedIndex;
                    if ( bag.getItemCount( pCrop->_seedItem ) > 0 )
                        break;
                }
                return seasonalSeed;
            }

            /** @brief 가방에 든 수확물의 수입니다. */
            static int32 countProduce( const CropCatalog& catalog, const Inventory& bag )
            {
                int32 produceCount = 0;
                for ( const CropDef& crop : catalog.getCrops() )
                {
                    produceCount += bag.getItemCount( crop._produceItem );
                }
                return produceCount;
            }

            /**
             * @brief 칸을 칸 순서로 훑어 일마다 첫 칸의 선 자리(칸 아래 한 칸)를 적고, 그 일의 칸이 없으면 키를 지웁니다.
             * @details 칸 하나는 한 일로만 센다(거둘 것 → 물 → 심기 → 갈기 순서로 처음 맞는 것). 트리가 일의 우선순위대로 키를 물으므로
             *          "가장 급한 일의 첫 칸" 을 고르는 것과 같다. 갈기는 갈린 칸이 @p cultivateLimit 보다 적고 이번 계절 씨앗이 있을 때만 센다.
             */
            static void writeTileJob( const FarmField& field, const WorldOrigin& origin, int32 cultivateLimit, bool bHasSeasonalSeed, bool bHasSeed, Blackboard& blackboard )
            {
                // 갈린 칸 수는 갈기를 셀 때만 쓴다(씨앗이 없으면 밭 전체를 한 번 더 훑지 않는다).
                const int32                             cultivatedCount = bHasSeasonalSeed ? static_cast<int32>( field.getTilledCount() ) : 0;
                const span<const BlackboardKey<float3>> listJobKey      = TileJobRows::view( kTileJobKeys );
                bool                                    arrFound[TileJobRows::kCount]{};
                size_t                                  foundCount = 0;
                for ( int32 y = 0; y < field.getHeight() && foundCount < TileJobRows::kCount; ++y ) // 네 일이 다 찼으면 남은 칸을 보지 않는다
                {
                    for ( int32 x = 0; x < field.getWidth(); ++x )
                    {
                        const FarmField::Tile* pTile              = field.findTile( x, y );
                        const bool             bCanSow            = pTile->_bTilled != SW_FALSE && pTile->hasCrop() == false && bHasSeed;
                        const bool             bCanCultivate      = pTile->_bTilled == SW_FALSE && cultivatedCount < cultivateLimit && bHasSeasonalSeed;
                        BlackboardKey<float3> TileJobKeys::* pJob = nullptr; // 이 칸에 할 일(없으면 null)
                        if ( pTile->_bReady != SW_FALSE || pTile->_bWithered != SW_FALSE )
                            pJob = &TileJobKeys::_harvest;
                        else if ( pTile->hasCrop() && pTile->_bWatered == SW_FALSE )
                            pJob = &TileJobKeys::_water;
                        else if ( bCanSow )
                            pJob = &TileJobKeys::_sow;
                        else if ( bCanCultivate )
                            pJob = &TileJobKeys::_till;
                        if ( pJob == nullptr )
                            continue;
                        const size_t jobIndex = TileJobRows::getIndex( kTileJobKeys, pJob );
                        if ( arrFound[jobIndex] )
                            continue;
                        arrFound[jobIndex] = true;
                        ++foundCount;
                        blackboard.set( listJobKey[jobIndex], origin.toLocal( FarmGameModeComponent::computeTileCenter( x, y ) + float3{ 0.0f, 0.0f, -1.0f } ) );
                    }
                }
                for ( size_t jobIndex = 0; jobIndex < listJobKey.size(); ++jobIndex )
                {
                    if ( arrFound[jobIndex] == false )
                        blackboard.clearValue( listJobKey[jobIndex] );
                }
            }

            /** @brief `farm.walkUpTo` 입니다. 섰고 위를 보면 멈추고 성공, 아니면 걸으며 실패합니다(뒤따르는 도구 쓰기를 돌리지 않는다). 트리 데이터가 이름으로 부른다. */
            static ActionResult taskWalkUpTo( ActionContext& context, const FarmWalkUpToParams& params )
            {
                using Internal                     = FarmAutoFarmerAIComponentInternal;
                AIControllerComponent* pController = context._world.find<AIControllerSlot>();
                const Blackboard*      pBlackboard = context._world.find<BlackboardContextKey>();
                const optional<float3> spot        = pBlackboard != nullptr ? pBlackboard->findPositionByName( params._key ) : nullopt;
                const optional<float3> position    = pBlackboard != nullptr ? pBlackboard->get( Internal::kPlayerPositionKey ) : nullopt;
                const optional<bool>   facingUp    = pBlackboard != nullptr ? pBlackboard->get( Internal::kFacingUpKey ) : nullopt;
                const bool             bCannotWalk = context._bAborted == SW_TRUE || pController == nullptr || spot.has_value() == false || position.has_value() == false || facingUp.has_value() == false;
                if ( bCannotWalk )
                    return ActionResult::Failed;
                const bool bOnSpot = float3::getHorizontalDistance( *position, *spot ) <= params._tolerance;
                if ( *facingUp && bOnSpot )
                {
                    pController->stopMoving();
                    return ActionResult::Succeeded;
                }
                // 칸 아래 통로(같은 X 줄, 선 자리보다 아래)에 있으면 위로 걸어 들어가고, 아니면(자리에 섰는데 다른 쪽을 보는 것도) 통로 아래로 먼저 간다.
                const bool bInLane = bOnSpot == false && MathUtil::abs( position->_x - spot->_x ) <= params._tolerance && position->_z <= spot->_z;
                if ( bInLane )
                    pController->moveTo( *spot );
                else
                    pController->moveTo( *spot - float3{ 0.0f, 0.0f, params._approachBack } );
                return ActionResult::Failed;
            }
        };
    } // namespace

    FarmAutoFarmerAIComponent::FarmAutoFarmerAIComponent( GameObject& owner )
        : AIControllerComponent{ owner }
        , _gameMode{}
    {
        using Internal = FarmAutoFarmerAIComponentInternal;
        requireBehaviorTree();
        Blackboard& blackboard = getBlackboard();
        for ( const BlackboardKey<float3>& key : Internal::TileJobRows::view( Internal::kTileJobKeys ) )
        {
            blackboard.declare( key );
        }
        for ( const BlackboardKey<bool>& key : Internal::kArrHoldingKey )
        {
            blackboard.declare( key );
        }
        blackboard.declare( Internal::kFarmReadyKey, Internal::kActionTimerKey, Internal::kBuyRemainingKey, Internal::kSeedCountAtBuyKey, Internal::kStandPositionKey,
                            Internal::kPlayerPositionKey, Internal::kFacingUpKey, Internal::kNearShopKey, Internal::kStaminaKey, Internal::kTiredKey, Internal::kProduceCountKey,
                            Internal::kSelectedSeedCountKey, Internal::kSeedSelectedKey, Internal::kHasSeedKey, Internal::kCanAffordSeedKey, Internal::kShipSpotKey, Internal::kShopSpotKey );
        // 트리가 읽고 고치는 칸의 처음 값이다(행동 간격 타이머 · 가게에서 이어서 살 개수).
        blackboard.set( Internal::kActionTimerKey, 0.0f );
        blackboard.set( Internal::kBuyRemainingKey, 0.0f );
        blackboard.set( Internal::kSeedCountAtBuyKey, 0 );
    }

    void FarmAutoFarmerAIComponent::updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn )
    {
        using Internal                          = FarmAutoFarmerAIComponentInternal;
        Blackboard&                  blackboard = getBlackboard();
        const GameObjectManager*     pManager   = pawn.findManager();
        const FarmGameModeComponent* pGameMode  = pManager != nullptr ? GameModeComponent::resolve<FarmGameModeComponent>( *pManager, _gameMode ) : nullptr;
        const GameStateComponent*    pState     = pGameMode != nullptr ? GameStateComponent::findOnOwner( *pGameMode ) : nullptr;
        const GameObject*            pPlayer    = pGameMode != nullptr ? pGameMode->findPlayerState() : nullptr;
        const InventoryComponent*    pBag       = pPlayer != nullptr ? pPlayer->getComponent<InventoryComponent>() : nullptr;
        const WalletComponent*       pWallet    = pPlayer != nullptr ? pPlayer->getComponent<WalletComponent>() : nullptr;
        const bool                   bReady     = pState != nullptr && pBag != nullptr && pWallet != nullptr && pGameMode->isStarted();
        blackboard.set( Internal::kFarmReadyKey, bReady );
        if ( bReady == false )
            return;
        const optional<float32> actionTimer = blackboard.get( Internal::kActionTimerKey );
        SW_ASSERT( actionTimer.has_value() && "the constructor seeds ActionTimer and nothing clears it" );
        blackboard.set( Internal::kActionTimerKey, *actionTimer - context._deltaTime.count() );

        const FarmGameModeComponent& gameMode = *pGameMode;
        const Inventory&             bag      = pBag->requireInventory();
        const CropCatalog&           catalog  = gameMode.getCropCatalog();
        const vector<hashed_string>& listSeed = gameMode.getSeeds();
        blackboard.set( Internal::kPlayerPositionKey, pManager->getWorldOrigin().toLocal( gameMode.getPlayerPosition() ) ); // 블랙보드의 자리는 씬 자리다(원점 이동이 옮긴다)
        blackboard.set( Internal::kFacingUpKey, gameMode.getFacing()._z > 0.5f );
        blackboard.set( Internal::kNearShopKey, gameMode.isNearShop() );
        blackboard.set( Internal::kStaminaKey, gameMode.getStamina() );
        blackboard.set( Internal::kTiredKey, gameMode.getStamina() < Internal::kTiredStamina || gameMode.getHourOfDay() >= Internal::kTiredHour || gameMode.getDayStarted() < pState->getClock().getDay() );
        blackboard.set( Internal::kProduceCountKey, Internal::countProduce( catalog, bag ) );
        blackboard.set( Internal::kSelectedSeedCountKey, listSeed.empty() ? 0 : bag.getItemCount( listSeed[static_cast<size_t>( gameMode.getSelectedSeedIndex() )] ) );
        for ( size_t toolIndex = 0; toolIndex < SW_COUNT_OF( Internal::kArrHoldingKey ); ++toolIndex )
        {
            blackboard.set( Internal::kArrHoldingKey[toolIndex], static_cast<size_t>( gameMode.getTool() ) == toolIndex );
        }

        // 이번 계절 씨앗(가진 것 먼저) — 디렉터의 고른 씨앗이 다르면 트리가 다음 씨앗을 누른다(판단마다 한 칸).
        const optional<int32> seasonalSeed  = Internal::findSeasonalSeed( catalog, bag, listSeed, pState->getClock().getSeasonName() );
        const CropDef*        pSeasonalCrop = seasonalSeed.has_value() ? catalog.findCropBySeed( listSeed[static_cast<size_t>( *seasonalSeed )] ) : nullptr;
        const bool            bHasSeed      = seasonalSeed.has_value() && bag.getItemCount( listSeed[static_cast<size_t>( *seasonalSeed )] ) > 0;
        blackboard.set( Internal::kSeedSelectedKey, seasonalSeed.has_value() == false || gameMode.getSelectedSeedIndex() == *seasonalSeed );
        blackboard.set( Internal::kHasSeedKey, bHasSeed );
        blackboard.set( Internal::kCanAffordSeedKey, pSeasonalCrop != nullptr && pWallet->getWallet().canAfford( gameMode.getCurrency(), pSeasonalCrop->_seedPrice ) );
        Internal::writeTileJob( gameMode.getField(), pManager->getWorldOrigin(), _cultivateLimit, seasonalSeed.has_value(), bHasSeed, blackboard );
        blackboard.set( Internal::kShipSpotKey, pManager->getWorldOrigin().toLocal( gameMode.getShippingBinPosition() + float3{ -1.0f, 0.0f, 0.0f } ) );
        blackboard.set( Internal::kShopSpotKey, pManager->getWorldOrigin().toLocal( gameMode.getShopPosition() + float3{ FarmAutoFarmerAIComponentInternal::kShopFrontOffset, 0.0f, 0.0f } ) ); // 가게 앞면(1.4 m)과 몸 반지름 밖
    }

    // 자동 농부 트리 데이터(`ai/harvest_valley/auto_farmer.bt.xml`)가 `task` 속성으로 가리키는 이름이다.
    SW_GAME_ACTION( FarmWalkUpTo, "farm.walkUpTo", FarmWalkUpToParams, &FarmAutoFarmerAIComponentInternal::taskWalkUpTo );
    SW_GAME_BLACKBOARD_ACTION_KEYS( FarmWalkUpTo, "farm.walkUpTo", FarmWalkUpToParams, BlackboardActionKeys::KeyParam::make<FarmWalkUpToParams, &FarmWalkUpToParams::_key>( BlackboardKeyRequirement::Vector ) );
} // namespace sw

#include "FarmAutoFarmerAIComponent.cpp.gen.inl"
