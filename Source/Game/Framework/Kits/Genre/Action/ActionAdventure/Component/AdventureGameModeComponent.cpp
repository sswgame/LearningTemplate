#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/Component/AdventureGameModeComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagRegistry.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Save/AutosaveController.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    AdventureGameModeComponent::AdventureGameModeComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _pRegions{}
        , _pCooking{}
        , _pRecipes{}
        , _pAreas{}
        , _pWorldMap{}
        , _pDungeonCatalog{}
        , _pVillagerCatalog{}
        , _pElementTable{}
        , _villagers{}
        , _graph{}
        , _worldMap{}
        , _dungeonState{}
        , _crafter{}
        , _elements{}
        , _pQuests{}
        , _pendingArea{}
        , _pendingBoss{}
        , _pendingCheckpoint{}
        , _listElementEvent{}
        , _listDungeonEvent{}
        , _listWalletEvent{}
        , _listHealthEvent{}
        , _bUseQueued{ SW_FALSE }
        , _bCookQueued{ SW_FALSE }
        , _bTorchQueued{ SW_FALSE }
        , _bPowerNextQueued{ SW_FALSE }
        , _bPowerUseQueued{ SW_FALSE }
        , _bStowQueued{ SW_FALSE }
        , _bSwapOrbRewardQueued{ SW_FALSE }
        , _bSprintHeld{ SW_FALSE }
        , _bSenseHeld{ SW_FALSE }
    {
    }

    AdventureGameModeComponent::~AdventureGameModeComponent() = default;

    bool AdventureGameModeComponent::startGame()
    {
        const bool bWorldBound   = followBoundCatalog( _pRegions );
        const bool bCookingBound = bWorldBound && followBoundCatalog( _pCooking ) && followBoundCatalog( _pRecipes );
        if ( bCookingBound == false )
            return false;
        const bool bAreasBound = loadRequired( _areaDataPath, _pAreas ) && loadRequired( _worldMapPath, _pWorldMap );
        if ( bAreasBound == false || loadRequired( _dungeonPath, _pDungeonCatalog ) == false )
            return false; // 까닭은 받기가 남겼다
        if ( loadRequired( _villagerSchedulePath, _pVillagerCatalog ) == false || loadRequired( _elementTablePath, _pElementTable ) == false )
            return false;
        if ( _shadowRules.validate() == false )
            return false; // 까닭은 검증이 남겼다
        _crafter.emplace( *_pRecipes );
        _elements = makeElementGrid();
        if ( _elements.has_value() == false )
            return false; // 까닭은 격자가 남겼다
        // 방 그래프 · 탑 · 던전 진행은 공유 에셋의 사본에 쌓는다(에셋을 바꾸면 다른 판이 오염된다).
        _graph = *_pAreas;
        _graph.resetState();
        optional<AdventureWorldMap>     worldMap     = makeWorldMap();
        optional<AdventureDungeonState> dungeonState = makeDungeonState();
        if ( worldMap.has_value() == false || dungeonState.has_value() == false )
            return false; // 에셋을 받은 뒤라 없을 수 없다
        _worldMap.emplace( std::move( *worldMap ) );
        _dungeonState.emplace( std::move( *dungeonState ) );
        if ( _pQuests == nullptr )
        {
            BoundAssetRef<QuestCatalog> quests;
            if ( followBoundCatalog( quests ) == false )
                return false;
            _pQuests = quests.snapshot();
        }
        const AdventureRegionDef* const pStart = _pRegions->find( _startRegion );
        if ( pStart == nullptr )
        {
            SW_LOG_ERROR_ID( "Adventure.NoStartRegion", "Adventure: start region '%#' is not in the region catalog - the game does not open", _startRegion.c_str() );
            return false;
        }
        if ( GameStateComponent::openOnOwner( *this, GameStateDesc{} ) == nullptr )
            return false;
        const GameObject* const pPlayerState    = requirePlayerState();
        const bool              bQuestLogOpened = pPlayerState != nullptr && PlayerComponentUtil::openOn<QuestLogComponent>( *pPlayerState, *_pQuests ) != nullptr;
        if ( bQuestLogOpened == false || PlayerComponentUtil::requireOn<WalletComponent>( *pPlayerState ) == nullptr )
            return false; // 까닭은 찾기가 남겼다
        if ( _campaign.initialize( _vitalsSettings, _startRegion.key() ) == false )
            return false;
        placePlayer( pStart->_respawn );
        _orbReward           = AdventureOrbReward::HeartContainer;
        _commandMove         = float2{ 0.0f, 0.0f };
        _facing              = FacingDirection::Right;
        _currentRegion       = hashed_string{};
        _pendingEncounter    = hashed_string{};
        _encounterRegion     = hashed_string{};
        _fallCount           = 0;
        _openedTreasureCount = 0;
        _dishEffect          = hashed_string{};
        _dishTier            = 0;
        _dishRemaining.clear();
        _bUseQueued           = SW_FALSE;
        _bCookQueued          = SW_FALSE;
        _bTorchQueued         = SW_FALSE;
        _bPowerNextQueued     = SW_FALSE;
        _bPowerUseQueued      = SW_FALSE;
        _bStowQueued          = SW_FALSE;
        _bSwapOrbRewardQueued = SW_FALSE;
        _bSprintHeld          = SW_FALSE;
        _bSenseHeld           = SW_FALSE;
        _shadowWorld          = AdventureShadowWorld{};
        _relicState.reset( *_pRegions, _relicRules );
        return restartVillagers();
    }

    bool AdventureGameModeComponent::restartVillagers()
    {
        return _villagers.initialize( *_pVillagerCatalog, ScheduleSimulationRules{}, _relicState.computeScheduleMinute( _relicRules ) );
    }

    void AdventureGameModeComponent::updateVillagers()
    {
        const int32 minute = _relicState.computeScheduleMinute( _relicRules );
        if ( minute < _villagers.getMinute() )
        {
            (void)restartVillagers(); // 실패 까닭은 일정 시스템이 남긴다
            return;
        }
        _villagers.advanceTo( minute );
    }

    void AdventureGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "Adventure.Started", "[Adventure] the game opens at (%#, %#) - the player input arrives as commands (move, use)", _playerPosition._x, _playerPosition._y );
    }

    bool AdventureGameModeComponent::submitPlayerInput( const PlayerCommand& command )
    {
        if ( isStarted() == false )
            return false;
        _commandMove = command._move;
        if ( command._bUse )
            _bUseQueued = SW_TRUE;
        if ( command._bCook )
            _bCookQueued = SW_TRUE;
        if ( command._bTorch )
            _bTorchQueued = SW_TRUE;
        if ( command._bPowerNext )
            _bPowerNextQueued = SW_TRUE;
        if ( command._bPowerUse )
            _bPowerUseQueued = SW_TRUE;
        if ( command._bStow )
            _bStowQueued = SW_TRUE;
        if ( command._bSwapOrbReward )
            _bSwapOrbRewardQueued = SW_TRUE;
        _bSprintHeld = command._bSprint ? SW_TRUE : SW_FALSE;
        _bSenseHeld  = command._bSense ? SW_TRUE : SW_FALSE;
        return true;
    }

    void AdventureGameModeComponent::placePlayer( const float2& position )
    {
        _playerPosition = position;
        _shorePosition  = position;
        _relicState.land();
    }

    bool AdventureGameModeComponent::isWaterAt( const float2& position ) const
    {
        const bool bInsideX = _waterMin._x <= position._x && position._x < _waterMax._x;
        const bool bInsideY = _waterMin._y <= position._y && position._y < _waterMax._y;
        if ( bInsideX && bInsideY )
            return true;
        const optional<int2> cell = findElementCell( position );
        return cell.has_value() && _elements->getMaterial( *cell ) == AdventureMaterial::Water;
    }

    void AdventureGameModeComponent::updateBody( GameSeconds frameTime, const AdventureRegionCatalog& regions, GameStateComponent& state )
    {
        AdventureVitals&               vitals       = _campaign.getVitals();
        const bool                     bRested      = vitals.isStaminaExhausted() == false;
        const bool                     bSprintAsked = _bSprintHeld == SW_TRUE && _commandMove.getLength() > 0.0f;
        AdventureRelicState::BodyInput body;
        body._bInWater                 = isWaterAt( _playerPosition );
        body._bSprint                  = bSprintAsked && bRested && _encounterRegion.empty();
        AdventureStaminaAction action  = _relicState.chooseStaminaAction( body );
        const float32          scale   = action == &AdventureStaminaActions::_sprint ? _sprintSpeedScale : 1.0f;
        const bool             bPushed = movePlayer( _commandMove * scale, frameTime.count(), regions, state );
        body._bClimbing                = bPushed && bRested;
        if ( body._bClimbing )
            action = &AdventureStaminaActions::_climb;
        const AdventureStaminaResult result = vitals.updateStamina( action, frameTime );

        const optional<int2>           cell = findElementCell( _playerPosition );
        AdventureRelicState::LiftInput lift;
        lift._bCanGlide = vitals.isStaminaExhausted() == false;
        lift._bClimbing = body._bClimbing && lift._bCanGlide;
        lift._bUpdraft  = cell.has_value() && _elements->hasUpdraft( *cell );
        _relicState.updateAltitude( _relicRules, _playerPosition, lift, frameTime.count() );
        if ( result == AdventureStaminaResult::Drown )
        {
            SW_LOG_INFO_ID( "Adventure.Drowned", "[Adventure] the player ran out of stamina in the water and is back on the shore" );
            if ( vitals.isDowned() )
                handlePlayerDowned( regions );
            else
                placePlayer( _shorePosition );
            return;
        }
        if ( isWaterAt( _playerPosition ) == false )
            _shorePosition = _playerPosition;
    }

    bool AdventureGameModeComponent::movePlayer( const float2& move, float32 deltaTime, const AdventureRegionCatalog& regions, GameStateComponent& state )
    {
        FacingDirectionInfo::turnByAxisX( _facing, move._x );
        const float2 offset = move * ( _moveSpeed * _moveSpeedScale * _relicState.computeSpeedScale( _relicRules ) ) * deltaTime;
        return movePlayerBy( offset, regions, state );
    }

    void AdventureGameModeComponent::shovePlayer( const float2& offset )
    {
        GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        if ( _pRegions.get() == nullptr || pState == nullptr )
            return;
        (void)movePlayerBy( offset, *_pRegions, *pState ); // 막히면 그 자리다 — 회피는 기어오르지 않는다
    }

    bool AdventureGameModeComponent::movePlayerBy( const float2& offset, const AdventureRegionCatalog& regions, GameStateComponent& state )
    {
        const float2 next = _playerPosition + offset;
        if ( _relicState.isBlocked( _playerPosition, next ) )
            return true;
        if ( _shadowRules.isMoveBlocked( _shadowWorld.getLayer(), _playerPosition, next ) )
            return false; // 지금 겹에만 선 벽 — 오르지 못한다
        if ( const AdventureBarrierDef* const pBarrier = regions.findClosedBarrier( _playerPosition, next, state.getFlags() ) )
        {
            if ( state.getFlags().hasFlag( pBarrier->_toolFlag ) == false )
                return false; // 여는 도구가 없다
            state.getFlags().setFlag( pBarrier->_flag );
            SW_LOG_INFO_ID( "Adventure.BarrierOpened", "[Adventure] opened '%#'", pBarrier->_id.c_str() );
        }
        if ( _encounterRegion.empty() == false )
        {
            // 전투 중에는 게이트가 닫힌다 — 그 지역 경계 안에 묶는다.
            const AdventureRegionDef* const pArena = regions.find( _encounterRegion );
            if ( pArena != nullptr )
            {
                _playerPosition = next.clamped( pArena->_min, pArena->_max );
                return false;
            }
        }
        // 지역이 땅이다 — 지역 밖으로는 가지 않는다(축마다 따로 봐서 벽을 따라 미끄러진다).
        if ( regions.findAt( next ) != nullptr )
            _playerPosition = next;
        else if ( regions.findAt( float2{ next._x, _playerPosition._y } ) != nullptr )
            _playerPosition._x = next._x;
        else if ( regions.findAt( float2{ _playerPosition._x, next._y } ) != nullptr )
            _playerPosition._y = next._y;
        return false;
    }

    void AdventureGameModeComponent::updateRegion( const AdventureRegionCatalog& regions, GameStateComponent& state, QuestLog& questLog )
    {
        const AdventureRegionDef* const pRegion = regions.findAt( _playerPosition );
        if ( pRegion == nullptr || pRegion->_id == _currentRegion )
            return;
        _currentRegion         = pRegion->_id;
        _pendingEncounter      = hashed_string{};
        const bool bFirstVisit = _campaign.enterRegion( *pRegion, questLog, state.getFlags() );
        _pendingArea           = pRegion->_id;
        SW_LOG_INFO_ID( "Adventure.RegionEntered", "[Adventure] entered '%#'%#", pRegion->_name, bFirstVisit ? " for the first time" : "" );
        discoverRegionShrine( *pRegion );
        const bool bEncounterFree = _encounterRegion.empty() && pRegion->hasEncounter();
        if ( bEncounterFree && pRegion->isEncounterCleared( state.getFlags() ) == false )
            _pendingEncounter = pRegion->_id;
    }

    const AdventureRegionDef* AdventureGameModeComponent::openEncounter()
    {
        const AdventureRegionCatalog* const pRegions = findRegions();
        const AdventureRegionDef* const     pRegion  = pRegions != nullptr ? pRegions->find( _pendingEncounter ) : nullptr;
        _pendingEncounter                            = hashed_string{};
        if ( pRegion != nullptr )
            _encounterRegion = pRegion->_id;
        return pRegion;
    }

    void AdventureGameModeComponent::announceBoss()
    {
        _pendingBoss = _encounterRegion;
    }

    bool AdventureGameModeComponent::applyPlayerDamage( int32 quarters )
    {
        const AdventureRegionCatalog* const pRegions = findRegions();
        if ( pRegions == nullptr )
            return false;
        int32      taken    = quarters;
        const bool bGuarded = quarters > 0 && _dishTier > 0 && _dishEffect == _guardEffect;
        if ( bGuarded )
            taken = quarters > _dishTier ? quarters - _dishTier : 1; // 막아도 4분의 1 하트는 든다
        const int32 maskGuard = _relicState.computeGuardQuarters( _relicRules );
        if ( taken > 0 && maskGuard > 0 )
            taken = taken > maskGuard ? taken - maskGuard : 1;
        if ( _campaign.getVitals().applyDamage( taken ) == false )
            return false;
        handlePlayerDowned( *pRegions );
        return true;
    }

    void AdventureGameModeComponent::finishEncounter()
    {
        const AdventureRegionCatalog* const pRegions          = findRegions();
        GameStateComponent* const           pState            = GameStateComponent::findOnOwner( *this );
        QuestLogComponent* const            pQuestLog         = findOnPlayerState<QuestLogComponent>();
        WalletComponent* const              pWallet           = findOnPlayerState<WalletComponent>();
        const AdventureRegionDef* const     pRegion           = pRegions != nullptr ? pRegions->find( _encounterRegion ) : nullptr;
        const bool                          bWorldFound       = pRegion != nullptr && pState != nullptr;
        const bool                          bPlayerStateFound = pQuestLog != nullptr && pWallet != nullptr;
        if ( bWorldFound == false || bPlayerStateFound == false )
            return;
        _campaign.clearEncounter( *pRegion, pQuestLog->requireQuestLog(), pState->getFlags() );
        completeShrine( *pRegion );
        _encounterRegion = hashed_string{};
        applyQuestEvents( pQuestLog->requireQuestLog(), *pWallet ); // 끝난 퀘스트와 그 보상이 같은 걸음에 보인다
    }

    void AdventureGameModeComponent::grantReward( const hashed_string& rewardID, int32 amount, const hashed_string& sourceID )
    {
        WalletComponent* const pWallet = findOnPlayerState<WalletComponent>();
        if ( pWallet == nullptr )
            return;
        InventoryComponent* const pBag     = findOnPlayerState<InventoryComponent>();
        const bool                bBagOpen = pBag != nullptr && pBag->isOpen();
        if ( bBagOpen && pBag->requireInventory().getCatalog().find( rewardID ) != nullptr )
        {
            const int32 added = pBag->requireInventory().addItem( rewardID, amount );
            if ( added < amount )
                SW_LOG_WARNING_ID( "Adventure.BagFull", "'%#' gives %# of '%#', but only %# fit in the bag", sourceID.c_str(), amount, rewardID.c_str(), added );
            return;
        }
        _campaign.applyReward( rewardID, amount, pWallet->getWallet(), pWallet->getCurrency(), sourceID.c_str() );
    }

    void AdventureGameModeComponent::cookAtCamp( const AdventureRegionDef& region )
    {
        InventoryComponent* const pBag     = findOnPlayerState<InventoryComponent>();
        const bool                bAtCamp  = region._camp.isSet() && float2::isWithinDistance( region._camp._position, _playerPosition, _useRadius );
        const bool                bBagOpen = pBag != nullptr && pBag->isOpen();
        const bool                bPotSet  = _pCooking != nullptr && _crafter.has_value();
        const bool                bReady   = bBagOpen && bPotSet;
        if ( bAtCamp == false || bReady == false )
            return;
        Inventory&              bag     = pBag->requireInventory();
        const AdventureCooking& cooking = *_pCooking;
        // 고르는 화면이 없는 입력이라 냄비에는 가방 앞 칸부터 재료를 상한까지 넣는다.
        vector<hashed_string> listIngredient;
        for ( int32 slotIndex = 0; slotIndex < bag.getSlotCount(); ++slotIndex )
        {
            const InventorySlot& slot           = bag.getSlot( slotIndex );
            const bool           bIngredient    = slot._count > 0 && bag.getCatalog().findFragment<AdventureIngredientFragment>( slot._itemID ) != nullptr;
            int32                remainingCount = bIngredient ? slot._count : 0;
            while ( remainingCount > 0 && static_cast<int32>( listIngredient.size() ) < cooking.getMaxIngredientCount() )
            {
                listIngredient.push_back( slot._itemID );
                --remainingCount;
            }
        }
        AdventureCooking::Dish    dish;
        const AdventureCookResult result = cooking.cook( listIngredient, bag, *_crafter, *_pRecipes, 0, dish );
        if ( result != AdventureCookResult::Ok )
        {
            SW_LOG_INFO_ID( "Adventure.CookRefused", "[Adventure] cooking at '%#' did not work (result %#, %# ingredients)", region._camp._id.c_str(), static_cast<int32>( result ),
                            listIngredient.size() );
            return;
        }
        if ( bag.consumeItem( dish._itemID, 1 ) == false )
        {
            SW_LOG_ERROR_ID( "Adventure.DishMissing", "Adventure: the cooked dish '%#' is not in the bag - cook() puts it there", dish._itemID.c_str() );
            return;
        }
        const int32 healed = _campaign.getVitals().heal( dish._heartQuarters );
        if ( dish._effectTier > 0 )
        {
            _dishEffect = dish._effect;
            _dishTier   = dish._effectTier;
            _dishRemaining.start( dish._duration );
        }
        SW_LOG_INFO_ID( "Adventure.Cooked", "[Adventure] ate '%#' at '%#' - healed %# quarters, effect '%#' tier %#", dish._itemID.c_str(), region._camp._id.c_str(), healed, dish._effect.c_str(),
                        dish._effectTier );
    }

    optional<AdventureWorldMap> AdventureGameModeComponent::makeWorldMap() const
    {
        if ( _pWorldMap == nullptr )
            return nullopt; // 열리기 전이다(받기가 까닭을 남겼다)
        optional<AdventureWorldMap> worldMap{ *_pWorldMap };
        worldMap->resetState();
        return worldMap;
    }

    optional<AdventureDungeonState> AdventureGameModeComponent::makeDungeonState() const
    {
        if ( _pDungeonCatalog == nullptr )
            return nullopt;
        optional<AdventureDungeonState> dungeonState;
        dungeonState.emplace( *_pDungeonCatalog );
        return dungeonState;
    }

    int32 AdventureGameModeComponent::getDiscoveredAreaCount() const
    {
        int32 discoveredCount = 0;
        for ( const AreaDef& area : _graph.getAreas() )
        {
            if ( _graph.isDiscovered( area._id ) )
                ++discoveredCount;
        }
        return discoveredCount;
    }

    void AdventureGameModeComponent::visitArea()
    {
        const AreaDef* const pArea = _graph.findAreaAt( _playerPosition );
        if ( pArea != nullptr && _graph.isVisited( pArea->_id ) == false )
            (void)_graph.enterArea( pArea->_id );
    }

    void AdventureGameModeComponent::discoverRegionShrine( const AdventureRegionDef& region )
    {
        if ( _worldMap.has_value() && _worldMap->discoverShrine( region._id ) )
            SW_LOG_INFO_ID( "Adventure.ShrineFound", "[Adventure] found the shrine of '%#'", region._name );
    }

    void AdventureGameModeComponent::completeShrine( const AdventureRegionDef& region )
    {
        if ( _worldMap.has_value() && _worldMap->completeShrine( region._id ) )
            SW_LOG_INFO_ID( "Adventure.ShrineCompleted", "[Adventure] completed the shrine of '%#' - %# orb(s) held", region._name, _worldMap->getOrbCount() );
    }

    void AdventureGameModeComponent::exchangeOrbsAtCamp()
    {
        if ( _worldMap.has_value() == false )
            return;
        const AdventureExchangeResult result = _worldMap->exchangeOrbs( _orbReward, _campaign.getVitals() );
        if ( result == AdventureExchangeResult::NotEnoughOrbs )
            return;
        SW_LOG_INFO_ID( "Adventure.OrbsExchanged", "[Adventure] exchanged shrine orbs at the camp for '%#' (result %#) - hearts %#, stamina %#, orbs left %#", EnumNameCache::getEnumName( _orbReward ),
                        static_cast<int32>( result ), _campaign.getVitals().getHeartCount(), _campaign.getVitals().getStaminaMax(), _worldMap->getOrbCount() );
    }

    void AdventureGameModeComponent::searchRuins( const AdventureRegionDef& region, GameStateComponent& state )
    {
        const bool                       bCleared  = region.hasEncounter() == false || region.isEncounterCleared( state.getFlags() );
        const AdventureDungeonDef* const pDungeon  = _pDungeonCatalog != nullptr ? _pDungeonCatalog->find( region._id ) : nullptr;
        const bool                       bSearched = bCleared && pDungeon != nullptr && _dungeonState.has_value();
        if ( bSearched == false )
            return;
        // 곁에 장치가 있으면 그것이 먼저다. 결과(풀린 플래그)는 회로의 다음 스텝이 낸다(`updateDungeonState`).
        const AdventureDungeonState::DeviceUse deviceUse = _dungeonState->useDevice( pDungeon->_id, _playerPosition, _useRadius, state.getFlags() );
        if ( deviceUse._pDevice != nullptr )
        {
            if ( deviceUse._bUsed )
                SW_LOG_INFO_ID( "Adventure.DeviceUsed", "[Adventure] 던전 '%#' 의 장치 '%#' 를 움직였다", pDungeon->_id.c_str(), deviceUse._pDevice->_id.c_str() );
            else
                SW_LOG_INFO_ID( "Adventure.DeviceNeedsTool", "[Adventure] 던전 '%#' 의 장치 '%#' 는 도구가 있어야 움직인다", pDungeon->_id.c_str(), deviceUse._pDevice->_id.c_str() );
            return;
        }
        // 쓰기 한 번에 상자 하나다(고르는 화면이 없는 입력이라 정의 순서로 연다).
        for ( const AdventureTreasureDef& treasure : pDungeon->_listTreasure )
        {
            ItemStackList reward;
            if ( _dungeonState->openTreasure( pDungeon->_id, treasure._id, state.getFlags(), reward ) == false )
                continue;
            ++_openedTreasureCount;
            const int32 revealedCount = _dungeonState->revealMap( pDungeon->_id, _graph );
            SW_LOG_INFO_ID( "Adventure.TreasureOpened", "[Adventure] opened '%#' of dungeon '%#' (%# of '%#') - %# rooms appear on the map", treasure._id.c_str(), pDungeon->_id.c_str(),
                            treasure._count, treasure._item.c_str(), revealedCount );
            for ( const ItemStack& stack : reward.getItems() )
            {
                grantReward( stack._itemID, stack._count, treasure._id ); // 상자 알림은 위 로그가 알렸고 다음 걸음의 `updateDungeonState` 가 비운다
            }
            return;
        }
    }

    void AdventureGameModeComponent::updateDungeonState( GameSeconds frameTime, GameStateComponent& state )
    {
        if ( _dungeonState.has_value() == false )
            return;
        _dungeonState->update( frameTime, state.getFlags() );
        _listDungeonEvent.clear();
        _dungeonState->pollEvents( _listDungeonEvent );
        for ( const AdventureDungeonEvent& event : _listDungeonEvent )
        {
            if ( event._type == AdventureDungeonEventType::DeviceActivated )
                SW_LOG_INFO_ID( "Adventure.DeviceActivated", "[Adventure] 던전 '%#' 의 장치 회로 '%#' 가 풀렸다", event._dungeon.c_str(), event._id.c_str() );
        }
    }

    optional<AdventureElementGrid> AdventureGameModeComponent::makeElementGrid() const
    {
        const int32                    width  = MathUtil::roundToInt<int32>( ( _grassMax._x - _grassMin._x ) / _elementCellSize );
        const int32                    height = MathUtil::roundToInt<int32>( ( _grassMax._y - _grassMin._y ) / _elementCellSize );
        optional<AdventureElementGrid> grid   = AdventureElementGrid::make( width, height, _pElementTable.snapshot() );
        if ( grid.has_value() == false )
            return grid;
        grid->setWind( int2{ _windX, _windZ } );
        for ( int32 cellY = 0; cellY < height; ++cellY )
        {
            for ( int32 cellX = 0; cellX < width; ++cellX )
            {
                grid->setMaterial( int2{ cellX, cellY }, AdventureMaterial::Grass );
            }
        }
        const AdventureRegionCatalog* const pRegions = findRegions();
        if ( pRegions == nullptr )
            return grid;
        for ( const AdventureRegionDef& region : pRegions->getAll() )
        {
            for ( const AdventureCellDef& def : region._listCell )
            {
                const float2 local    = ( def._position - _grassMin ) * ( 1.0f / _elementCellSize );
                const bool   bInsideX = 0.0f <= local._x && local._x < static_cast<float32>( width );
                const bool   bInsideY = 0.0f <= local._y && local._y < static_cast<float32>( height );
                if ( bInsideX == false || bInsideY == false )
                {
                    SW_LOG_ERROR_ID( "Adventure.CellOutsideGrass", "Adventure: <Cell at=\"%#,%#\"> of region '%#' is outside the grass patch", def._position._x, def._position._y,
                                     region._id.c_str() );
                    return nullopt;
                }
                const int2 cell{ MathUtil::floorToIntClamped<int32>( local._x, 0, width - 1 ), MathUtil::floorToIntClamped<int32>( local._y, 0, height - 1 ) };
                grid->setMaterial( cell, def._material );
            }
        }
        return grid;
    }

    optional<int2> AdventureGameModeComponent::findElementCell( const float2& position ) const
    {
        if ( _elements.has_value() == false )
            return nullopt;
        const float2 local    = ( position - _grassMin ) * ( 1.0f / _elementCellSize );
        const int32  lastX    = _elements->getWidth() - 1;
        const int32  lastY    = _elements->getHeight() - 1;
        const bool   bInsideX = 0.0f <= local._x && local._x < static_cast<float32>( lastX + 1 );
        const bool   bInsideY = 0.0f <= local._y && local._y < static_cast<float32>( lastY + 1 );
        if ( bInsideX == false || bInsideY == false )
            return nullopt;
        return int2{ MathUtil::floorToIntClamped<int32>( local._x, 0, lastX ), MathUtil::floorToIntClamped<int32>( local._y, 0, lastY ) };
    }

    void AdventureGameModeComponent::torchAhead()
    {
        const float2         offset{ static_cast<float32>( FacingDirectionInfo::getStepX( _facing ) ), static_cast<float32>( FacingDirectionInfo::getStepY( _facing ) ) };
        const optional<int2> cell = findElementCell( _playerPosition + offset * _elementCellSize );
        if ( cell.has_value() == false )
            return;
        const bool bChanged = _elements->applyFire( *cell );
        SW_LOG_INFO_ID( "Adventure.Torched", "[Adventure] torched cell (%#, %#) - %#", cell->_x, cell->_y, bChanged ? "it caught fire" : "nothing burns there" );
    }

    void AdventureGameModeComponent::updateElements( GameSeconds frameTime )
    {
        if ( _elements.has_value() == false )
            return;
        const int32 stepCount = _elements->update( frameTime );
        _listElementEvent.clear();
        _elements->pollEvents( _listElementEvent );
        const optional<int2> standingCell = findElementCell( _playerPosition );
        const bool           bStanding    = standingCell.has_value() && _relicState.getAltitude() <= 0.0f; // 기류를 타고 떠 있으면 데지 않는다
        const bool           bHurt        = stepCount > 0 && bStanding && ( _elements->isBurning( *standingCell ) || _elements->isCharged( *standingCell ) );
        if ( bHurt )
            (void)applyPlayerDamage( _burnQuarters );
    }

    void AdventureGameModeComponent::updateDish( float32 deltaTime )
    {
        if ( _dishTier <= 0 )
            return;
        (void)_dishRemaining.update( GameSeconds{ deltaTime } ); // 남았는지는 아래 isActive 로 본다
        if ( _dishRemaining.isActive() )
            return;
        _dishEffect = hashed_string{};
        _dishTier   = 0;
        _dishRemaining.clear();
    }

    void AdventureGameModeComponent::interactWithSite( const AdventureRegionDef& region, GameStateComponent& state, QuestLog& questLog )
    {
        if ( _shadowRules._bUseCrossesPortal && _shadowWorld.isAtPortal( _shadowRules, _playerPosition ) )
        {
            shiftWorld( state );
            return;
        }
        const float32 radiusSquared = _useRadius * _useRadius;
        const auto    isNear        = [this, radiusSquared]( const AdventureSiteDef& site )
        {
            return site.isSet() && float2::getDistanceSquared( site._position, _playerPosition ) <= radiusSquared;
        };
        if ( isNear( region._beacon ) )
        {
            if ( _campaign.lightBeacon( region, questLog, state.getFlags() ) )
            {
                SW_LOG_INFO_ID( "Adventure.BeaconLit", "[Adventure] lit beacon '%#' in '%#'", region._beacon._id.c_str(), region._name );
                const optional<int32> revealedCount = _worldMap->activateTower( region._beacon._id, _graph ); // 봉화가 탑이면 그 지역의 방이 지도에 드러난다
                if ( revealedCount.has_value() )
                    SW_LOG_INFO_ID( "Adventure.TowerWoken", "[Adventure] tower '%#' woke - %# rooms appear on the map", region._beacon._id.c_str(), *revealedCount );
            }
            return;
        }
        if ( isNear( region._camp ) && _campaign.restAtCamp( region ) )
        {
            _pendingCheckpoint = region._camp._id;
            SW_LOG_INFO_ID( "Adventure.Rested", "[Adventure] rested at camp '%#' - health full, rising here after a fall", region._camp._id.c_str() );
            exchangeOrbsAtCamp();
            return;
        }
        if ( greetNPC() )
            return;
        searchRuins( region, state );
    }

    bool AdventureGameModeComponent::greetNPC()
    {
        for ( int32 villagerIndex = 0; villagerIndex < getVillagerCount(); ++villagerIndex )
        {
            if ( float2::isWithinDistance( computeVillagerPosition( villagerIndex ), _playerPosition, _useRadius ) == false )
                continue;
            SW_LOG_INFO_ID( "Adventure.Greeted", "[Adventure] spoke with '%#' (day %#, %#)", _villagers.getNPCID( villagerIndex ).c_str(), _relicState.getDay(),
                            _relicState.isNight( _relicRules ) ? "night" : "daytime" );
            return true;
        }
        return false;
    }

    float2 AdventureGameModeComponent::computeForward() const
    {
        return float2{ static_cast<float32>( FacingDirectionInfo::getStepX( _facing ) ), static_cast<float32>( FacingDirectionInfo::getStepY( _facing ) ) };
    }

    bool AdventureGameModeComponent::hasMetalGear() const
    {
        static constexpr HashedNameLiteral kMetalTag{ "Metal" };
        const GameObject* const            pPlayer = findPlayerState();
        const InventoryComponent* const    pBag    = pPlayer != nullptr ? pPlayer->getComponent<InventoryComponent>() : nullptr;
        if ( pBag == nullptr || pBag->isOpen() == false )
            return false;
        const Inventory& bag = pBag->requireInventory();
        for ( int32 slotIndex = 0; slotIndex < bag.getSlotCount(); ++slotIndex )
        {
            const InventorySlot& slot  = bag.getSlot( slotIndex );
            const ItemDef* const pItem = slot._count > 0 ? bag.getCatalog().find( slot._itemID ) : nullptr;
            if ( pItem != nullptr && pItem->hasTagUnder( TagRegistry::requireNative( kMetalTag ) ) )
                return true;
        }
        return false;
    }

    void AdventureGameModeComponent::usePower( const AdventureRegionCatalog& regions, GameStateComponent& state )
    {
        // 부적 없이 어둠에 들어온 모습은 능력을 쓰지 못한다(신들의 트라이포스의 토끼). 돌아갈 거울만 쓴다
        if ( _shadowWorld.isTransformed() && _relicState.getPower() != AdventurePower::Mirror )
        {
            SW_LOG_INFO_ID( "Adventure.PowerTransformed", "[Adventure] power %# does nothing in the transformed shape", EnumNameCache::getEnumName( _relicState.getPower() ) );
            return;
        }
        const AdventureRelicState::UseResult useResult = _relicState.usePower( _relicRules, _playerPosition, computeForward() );
        SW_LOG_INFO_ID( "Adventure.Power", "[Adventure] power %# - result %# ('%#')", EnumNameCache::getEnumName( _relicState.getPower() ), EnumNameCache::getEnumName( useResult._result ), useResult._propID.c_str() );
        if ( useResult._result == AdventureRelicResult::MirrorRequested )
        {
            shiftWorld( state );
            return;
        }
        if ( useResult._result == AdventureRelicResult::IceRequested )
        {
            if ( isWaterAt( useResult._point ) == false )
                return;
            const optional<int2> cell = findElementCell( useResult._point );
            if ( cell.has_value() && _elements->getMaterial( *cell ) == AdventureMaterial::Water )
                (void)_elements->applyIce( *cell ); // 언 칸은 전기를 끊는다
            _relicState.raisePillar( useResult._point );
            return;
        }
        if ( useResult._result == AdventureRelicResult::BombBurst )
        {
            const optional<int2> cell = findElementCell( useResult._point );
            if ( cell.has_value() )
                (void)_elements->applyFire( *cell );
            if ( float2::isWithinDistance( useResult._point, _playerPosition, _relicRules._bombRadius ) )
                (void)applyPlayerDamage( _relicRules._bombDamageQuarters );
            return;
        }
        const bool bHomeward = useResult._result == AdventureRelicResult::SongPlayed && useResult._propID == hashed_string( EnumNameCache::getEnumName( AdventureSong::Homeward ) );
        if ( bHomeward == false )
            return;
        if ( const AdventureRegionDef* const pRespawn = regions.find( _campaign.getRespawnRegion() ) )
        {
            placePlayer( pRespawn->_respawn );
            _currentRegion = hashed_string{}; // 옮긴 자리의 진입을 다음 걸음이 처리한다
        }
    }

    void AdventureGameModeComponent::shiftWorld( const GameStateComponent& state )
    {
        const bool                bHasCharm = _shadowRules._charmFlag.isValid() == false || state.getFlags().hasFlag( _shadowRules._charmFlag );
        const AdventureWorldShift shift     = _shadowWorld.shift( _shadowRules, _playerPosition, bHasCharm );
        SW_LOG_INFO_ID( "Adventure.WorldShift", "[Adventure] world shift - %# (now %#)", EnumNameCache::getEnumName( shift ), EnumNameCache::getEnumName( _shadowWorld.getLayer() ) );
    }

    void AdventureGameModeComponent::updateShadowWorld( float32 deltaTime, GameStateComponent& state )
    {
        if ( const AdventureShadowFragmentDef* const pFragment = _shadowWorld.collectFragment( _shadowRules, _playerPosition ) )
        {
            SW_LOG_INFO_ID( "Adventure.FragmentCollected", "[Adventure] 조각 '%#' 를 모았다 (%# / %#)", pFragment->_id.c_str(), _shadowWorld.getFragmentCount(),
                            static_cast<int32>( _shadowRules._listFragment.size() ) );
            if ( _shadowWorld.hasAllFragments( _shadowRules ) )
                state.getFlags().setFlag( _shadowRules._charmFlag ); // `validate` 가 깃발이 있음을 보았다
        }
        const bool  bHasCharm = _shadowRules._charmFlag.isValid() == false || state.getFlags().hasFlag( _shadowRules._charmFlag );
        const int32 drained   = _shadowWorld.update( _shadowRules, _playerPosition, deltaTime, bHasCharm );
        if ( drained > 0 )
            (void)applyPlayerDamage( drained ); // 쓰러지면 `handlePlayerDowned` 가 빛 세계에서 일으킨다
        if ( _shadowRules._shadowFlag.isValid() == false )
            return;
        // 깃발은 겹이 바뀐 걸음에만 쓴다(콘텐츠가 이 깃발로 모습을 바꾼다)
        if ( _shadowWorld.isShadow() != state.getFlags().hasFlag( _shadowRules._shadowFlag ) )
        {
            if ( _shadowWorld.isShadow() )
                state.getFlags().setFlag( _shadowRules._shadowFlag );
            else
                (void)state.getFlags().clearFlag( _shadowRules._shadowFlag );
        }
    }

    optional<string> AdventureGameModeComponent::getWorldLayerName() const
    {
        return string( EnumNameCache::getEnumName( _shadowWorld.getLayer() ) );
    }

    void AdventureGameModeComponent::updateRelicState( float32 deltaTime, const AdventureRegionCatalog& regions, GameStateComponent& state )
    {
        const AdventureRelicState::StepResult tick = _relicState.update( _relicRules, regions, _playerPosition, computeForward(), deltaTime, hasMetalGear() );
        if ( tick._bStruckPlayer )
        {
            SW_LOG_INFO_ID( "Adventure.LightningHit", "[Adventure] lightning struck the metal the player carries" );
            (void)applyPlayerDamage( _relicRules._lightningQuarters );
        }
        if ( tick._bStruckGround )
        {
            const optional<int2> cell = findElementCell( tick._groundStrikePoint );
            if ( cell.has_value() )
                (void)_elements->applyElectric( *cell );
        }
        if ( tick._bLooped )
            SW_LOG_INFO_ID( "Adventure.TimeLooped", "[Adventure] the days ran out - the world returns to the first day (%# loops)", _relicState.getLoopCount() );
        for ( const AdventureRegionDef& region : regions.getAll() )
        {
            for ( const AdventurePuzzleDef& plate : region._listPlate )
            {
                if ( state.getFlags().hasFlag( plate._flag ) )
                    continue;
                const optional<int2> cell       = findElementCell( plate._position );
                bool                 bSolvedNow = false;
                switch ( plate._type )
                {
                    case AdventurePuzzleType::Weight:
                    {
                        bSolvedNow = _relicState.isPlateWeighed( plate, _playerPosition );
                        break;
                    }
                    case AdventurePuzzleType::Burn:
                    {
                        bSolvedNow = cell.has_value() && _elements->isBurning( *cell );
                        break;
                    }
                    case AdventurePuzzleType::Charge:
                    {
                        bSolvedNow = cell.has_value() && _elements->isCharged( *cell );
                        break;
                    }
                    case AdventurePuzzleType::Race:
                    {
                        bSolvedNow = _relicState.updateRace( plate, _playerPosition );
                        break;
                    }
                }
                if ( bSolvedNow == false )
                    continue;
                state.getFlags().setFlag( plate._flag );
                if ( plate._toolFlag.isValid() )
                    state.getFlags().setFlag( plate._toolFlag );
                SW_LOG_INFO_ID( "Adventure.PlateSolved", "[Adventure] solved '%#' - %# gold", plate._id.c_str(), plate._gold );
                if ( plate._gold > 0 )
                    grantReward( hashed_string( AdventureCampaign::kRewardGold ), plate._gold, plate._id );
            }
        }
    }

    optional<string> AdventureGameModeComponent::getPowerName() const
    {
        return string( EnumNameCache::getEnumName( _relicState.getPower() ) );
    }

    optional<string> AdventureGameModeComponent::getMaskName() const
    {
        return string( EnumNameCache::getEnumName( _relicState.getMask() ) );
    }

    optional<string> AdventureGameModeComponent::getOrbRewardName() const
    {
        return string( EnumNameCache::getEnumName( _orbReward ) );
    }

    optional<float32> AdventureGameModeComponent::findPropX( const hashed_string& propID ) const
    {
        const AdventurePropState* const pProp = _relicState.findProp( propID );
        if ( pProp == nullptr )
            return nullopt;
        return pProp->_position._x;
    }

    optional<float32> AdventureGameModeComponent::findNPCPositionX( const hashed_string& npcID ) const
    {
        const optional<int32> villagerIndex = _villagers.findNPCIndex( npcID );
        if ( villagerIndex.has_value() == false )
            return nullopt;
        return computeVillagerPosition( *villagerIndex )._x;
    }

    void AdventureGameModeComponent::handlePlayerDowned( const AdventureRegionCatalog& regions )
    {
        _encounterRegion = hashed_string{};
        ++_fallCount;
        GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        if ( _fallFlag.isValid() && pState != nullptr )
            (void)pState->getFlags().addFlag( _fallFlag, 1 ); // 판 깃발이라 목표 디렉터의 조건식이 읽는다
        const AdventureRegionDef* pRespawn = regions.find( _campaign.getRespawnRegion() );
        if ( pRespawn == nullptr ) // 일어설 지역이 표에서 빠진 판(확장 팩을 끈 판)은 시작 지역에서 일어선다
        {
            pRespawn = regions.find( _startRegion );
            _campaign.setRespawnRegion( _startRegion.key() );
        }
        if ( pRespawn != nullptr )
            placePlayer( pRespawn->_respawn );
        _currentRegion = hashed_string{}; // 일어선 자리의 진입을 다음 틱이 다시 처리한다
        _shadowWorld.returnToLight();     // 일어설 자리는 빛 세계의 것이다
        if ( _campaign.getVitals().revive() == false )
            SW_LOG_ERROR_ID( "Adventure.CannotRise", "Adventure: the player could not rise - the vitals settings were refused" );
        SW_LOG_INFO_ID( "Adventure.Fell", "[Adventure] the player fell and rises in '%#'", _campaign.getRespawnRegion().c_str() );
    }

    void AdventureGameModeComponent::reconcileWithRegions( const AdventureRegionCatalog& regions )
    {
        if ( _encounterRegion.empty() == false && regions.find( _encounterRegion ) == nullptr )
            _encounterRegion = hashed_string{}; // 게이트를 연다 — 전투 쪽도 빠진 지역의 싸움을 닫는다. 서 있던 지역 · 기다리는 전투는 다음 걸음의 진입 · 열기가 다시 정한다
        if ( regions.find( _campaign.getRespawnRegion() ) == nullptr )
        {
            SW_LOG_WARNING_ID( "Adventure.RespawnRegionGone", "Adventure: the loaded game rises in region '%#', which is not in the region catalog (expansion off?) - rising in '%#' instead",
                               _campaign.getRespawnRegion().c_str(), _startRegion.c_str() );
            _campaign.setRespawnRegion( _startRegion.key() );
        }
        if ( regions.findAt( _playerPosition ) != nullptr )
            return;
        const AdventureRegionDef* const pRespawn = regions.find( _campaign.getRespawnRegion() );
        if ( pRespawn == nullptr )
            return;
        SW_LOG_WARNING_ID( "Adventure.PlayerOutsideRegions", "Adventure: the loaded player stands at (%#, %#), outside every region (expansion off?) - moved to the respawn point of '%#'",
                           _playerPosition._x, _playerPosition._y, pRespawn->_id.c_str() );
        placePlayer( pRespawn->_respawn );
    }

    void AdventureGameModeComponent::updateGame( GameSeconds frameTime )
    {
        const float32                       deltaTime         = frameTime.count();
        const AdventureRegionCatalog* const pRegions          = findRegions();
        GameStateComponent* const           pState            = GameStateComponent::findOnOwner( *this );
        QuestLogComponent* const            pQuestLog         = findOnPlayerState<QuestLogComponent>();
        WalletComponent* const              pWallet           = findOnPlayerState<WalletComponent>();
        const bool                          bWorldFound       = pRegions != nullptr && pState != nullptr;
        const bool                          bPlayerStateFound = pQuestLog != nullptr && pWallet != nullptr;
        if ( bWorldFound == false || bPlayerStateFound == false )
            return;
        const bool bUse       = _bUseQueued == SW_TRUE;
        const bool bCook      = _bCookQueued == SW_TRUE;
        _bUseQueued           = SW_FALSE;
        const bool bTorch     = _bTorchQueued == SW_TRUE;
        _bCookQueued          = SW_FALSE;
        _bTorchQueued         = SW_FALSE;
        const bool bPowerNext = _bPowerNextQueued == SW_TRUE;
        const bool bPowerUse  = _bPowerUseQueued == SW_TRUE;
        _bPowerNextQueued     = SW_FALSE;
        _bPowerUseQueued      = SW_FALSE;
        if ( _bStowQueued == SW_TRUE )
            _relicState.toggleStow();
        _bStowQueued = SW_FALSE;
        if ( _bSwapOrbRewardQueued == SW_TRUE && _encounterRegion.empty() ) // 전투 중에는 받을 그릇을 바꾸지 않는다
            _orbReward = _orbReward == AdventureOrbReward::HeartContainer ? AdventureOrbReward::StaminaVessel : AdventureOrbReward::HeartContainer;
        _bSwapOrbRewardQueued = SW_FALSE;
        updateBody( frameTime, *pRegions, *pState );
        visitArea();
        updateRegion( *pRegions, *pState, pQuestLog->requireQuestLog() );
        updateDish( deltaTime );
        if ( bTorch && _encounterRegion.empty() )
            torchAhead();
        updateElements( frameTime );
        if ( bPowerNext )
            _relicState.cyclePower();
        if ( bPowerUse && _encounterRegion.empty() )
            usePower( *pRegions, *pState );
        updateRelicState( deltaTime, *pRegions, *pState );
        updateShadowWorld( deltaTime, *pState );
        updateDungeonState( frameTime, *pState );
        updateVillagers();
        const bool bAnyPress = bUse || bCook;
        if ( bAnyPress && _encounterRegion.empty() )
        {
            if ( const AdventureRegionDef* const pRegion = pRegions->find( _currentRegion ) )
            {
                if ( bUse )
                    interactWithSite( *pRegion, *pState, pQuestLog->requireQuestLog() );
                if ( bCook )
                    cookAtCamp( *pRegion );
            }
        }

        // 알림 그릇은 프레임마다 비운다 — 퀘스트 보상은 여기서 주고, 지갑 · 체력 알림은 소리로 알린다.
        applyQuestEvents( pQuestLog->requireQuestLog(), *pWallet );
        _listWalletEvent.clear();
        pWallet->getWallet().pollEvents( _listWalletEvent );
        for ( const WalletEvent& event : _listWalletEvent )
        {
            if ( event._delta > 0 )
                getSoundQueue().queueEvent( _coinSound );
        }
        _listHealthEvent.clear();
        _campaign.getVitals().pollHealthEvents( _listHealthEvent );
        for ( const HealthEvent& event : _listHealthEvent )
        {
            getSoundQueue().queueEvent( _arrEventSound[event._type] );
        }
    }

    void AdventureGameModeComponent::applyQuestEvents( QuestLog& questLog, WalletComponent& wallet )
    {
        const int32 completedCount = _campaign.applyQuestEvents( questLog.takeEvents(), wallet.getWallet(), wallet.getCurrency() );
        if ( completedCount <= 0 )
            return;
        getSoundQueue().queueEvent( _questSound );
        SW_LOG_INFO_ID( "Adventure.QuestCompleted", "[Adventure] %# quest(s) completed - gold %#, hearts %#", completedCount, wallet.getWallet().getBalance( wallet.getCurrency() ),
                        _campaign.getVitals().getHeartCount() );
    }

    bool AdventureGameModeComponent::tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        float3 focus = float3::fromHorizontal( _playerPosition ); // 지역 표 · 자리는 절대 자리다
        focus._y     = _relicState.getAltitude();
        return tryMakeCameraFocus( focus, outFocusObject, outFocusPosition );
    }

    bool AdventureGameModeComponent::isUniqueInScene() const
    {
        const GameObjectManager* const pManager = findManager();
        return pManager != nullptr && pManager->getComponentRegistry().findUnique<AdventureGameModeComponent>() == this;
    }

    optional<string> AdventureGameModeComponent::findUniqueCurrentRegion() const
    {
        if ( isUniqueInScene() == false )
            return nullopt;
        return string( _currentRegion.c_str() );
    }

    optional<string> AdventureGameModeComponent::findUniqueRespawnRegion() const
    {
        if ( isUniqueInScene() == false )
            return nullopt;
        return string( getRespawnRegion().c_str() );
    }

    bool AdventureGameModeComponent::hasPendingSpawn() const
    {
        return _pendingArea.empty() == false || _pendingBoss.empty() == false || _pendingCheckpoint.empty() == false;
    }

    void AdventureGameModeComponent::onFlush( GameObjectManager& /*manager*/, bool /*bRespawnViews*/ )
    {
        // 모습은 디버그 그리기뿐이라 세울 오브젝트가 없다. 자동 저장 관리자는 게임 스레드 전용이라 틱에서 쌓은 요청을 여기서 낸다.
        if ( AutosaveController* const pAutosave = GameInstanceSubsystem::findSubsystem<AutosaveController>() )
        {
            if ( _pendingArea.empty() == false )
                pAutosave->requestSave( AutosaveTrigger::AreaChanged, _pendingArea );
            if ( _pendingBoss.empty() == false )
                pAutosave->requestSave( AutosaveTrigger::BeforeBoss, _pendingBoss );
            if ( _pendingCheckpoint.empty() == false )
                pAutosave->reachCheckpoint( _pendingCheckpoint );
        }
        _pendingArea       = hashed_string{};
        _pendingBoss       = hashed_string{};
        _pendingCheckpoint = hashed_string{};
    }

    void AdventureGameModeComponent::serializeGameState( StateIO& io )
    {
        // 다음 걸음이 읽는 지역 · 전투 · 남은 입력까지 싣는다. 키 복원 · 리플레이가 전투 중간에서 기록과 같게 잇는다(전투 쪽 상태는 전투를 도는 컴포넌트가 싣는다).
        // 판 상태(퀘스트 · 깃발 · 지갑)는 같은 오브젝트의 판 상태가 싣는다. 지금 표에 없는 지역(확장 팩을 끈 판)은 `reconcileWithRegions` 가 닫는다.
        io.header( kStateFormat );
        if ( io.isOk() == false )
            return;
        // 판 진행 · 자리 · 입력 · 방향 · 지역 · 전투 · 쓰러진 수 · 요리 상태 · 누름은 상태 칸이다(`GameModeComponent::serializeState`). 풀밭 격자는 리플렉션 밖 값이라 여기서 싣는다.
        // 열린 판만 쓰고 읽는다. 열리지 않은 판은 격자가 없어 어느 쪽이든 거절이다.
        if ( io.optionalValue( _elements, [this]
        { return makeElementGrid(); } ) == false )
            return;
        // 탑 · 사당 · 던전 진행은 같은 카탈로그로 새로 만들어 읽고, 방 그래프는 방문 · 발견한 방 id 로 싣는다(열린 상자 · 장치 플래그는 판 상태의 깃발이 싣는다).
        const bool bWorldRead = io.optionalValue( _worldMap, [this]
        { return makeWorldMap(); } );
        if ( bWorldRead == false || io.optionalValue( _dungeonState, [this]
        { return makeDungeonState(); } ) == false )
            return;
        AreaGraph::Progress progress = _graph.captureProgress(); // 읽을 때는 아래 줄이 덮는다
        progress.serializeLists( io );
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        _graph = *_pAreas; // 다시 읽힌 방 정의가 이긴다
        _graph.restoreProgress( progress );
        // 앞 판이 이번 프레임에 쌓은 자동 저장 알림은 되돌린 판의 것이 아니다.
        _pendingArea       = hashed_string{};
        _pendingBoss       = hashed_string{};
        _pendingCheckpoint = hashed_string{};
        if ( const AdventureRegionCatalog* const pRegions = findRegions() )
            reconcileWithRegions( *pRegions );
    }
} // namespace sw
