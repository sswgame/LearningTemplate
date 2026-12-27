#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmLifeGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmInteractionPointComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmVillageGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LifeSkillComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct FarmLifeGameModeComponentInternal
        {
            static constexpr int32 kMinutesPerHour = 60;

            /** @brief 가공 장치가 세는 게임 시각(분)입니다. */
            static int32 computeMinute( const WorldClock& clock )
            {
                return clock.getDay() * FarmLifeState::kMinutesPerDay + static_cast<int32>( clock.getHour() * static_cast<float32>( kMinutesPerHour ) );
            }

            static void logBagFull( const hashed_string& itemID ) { SW_LOG_INFO_ID( "FarmLife.BagFull", "[Farm] 가방에 %# 을(를) 담을 자리가 없다", itemID.c_str() ); }
        };
    } // namespace

    FarmLifeGameModeComponent::FarmLifeGameModeComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _pLife{}
        , _pRecipes{}
    {
    }

    FarmLifeGameModeComponent::~FarmLifeGameModeComponent() = default;

    bool FarmLifeGameModeComponent::startGame()
    {
        if ( acquireRequired( _lifeDataPath, _pLife ) == false || acquireRequired( _recipeDataPath, _pRecipes ) == false )
            return false;
        const ReputationComponent* const pReputation = findOnPlayerState<ReputationComponent>();
        if ( pReputation != nullptr && pReputation->isOpen() )
        {
            for ( const FarmAnimalDef& animal : _pLife->getAnimals() )
            {
                if ( pReputation->requireReputation().hasRequiredActivities( animal._id, { BondRules::kPetActivity, BondRules::kFeedActivity } ) == false )
                    return false;
            }
        }
        _state = FarmLifeState{};
        return true;
    }

    void FarmLifeGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( kStateFormat ); // 진행은 상태 칸 `_state` 가 싣는다
        if ( io.isOk() == false )
            return;
        io.end();
    }

    void FarmLifeGameModeComponent::updateGame( GameSeconds frameTime )
    {
        const GameStateComponent* const    pState = GameStateComponent::findOnOwner( *this );
        const FarmGameModeComponent* const pFarm  = getOwner().getComponent<FarmGameModeComponent>();
        if ( pState == nullptr || pFarm == nullptr )
            return;
        advanceDay( pState->getClock().getDay(), pState->getClock().getSeasonName() );
        _state.updateFishing( frameTime.count() );

        // 낚시터 · 광산에서 걸어 나가면 끝난다
        const bool bBusy = _state._fishLine.isActive() || _state._mineFloor > 0;
        if ( bBusy == false )
            return;
        const FarmInteractionPointComponent* const pSpot = findSpot( pFarm->getPlayerPosition()._value );
        if ( pSpot == nullptr || pSpot->getKind() != FarmInteractionPointKind::Fishing )
            _state.cancelFishing();
        if ( pSpot == nullptr || pSpot->getKind() != FarmInteractionPointKind::Mine )
            _state.leaveMine();
    }

    void FarmLifeGameModeComponent::advanceDay( int32 day, const hashed_string& season )
    {
        if ( day <= _state._lastDay )
            return;
        const bool  bNewGame = _state._lastDay < 0;
        const int32 days     = day - _state._lastDay;
        _state._lastDay      = day;
        if ( bNewGame )
            return;
        _state.advanceAnimals( *_pLife );
        _state.advanceTrees( *_pLife, season, days ); // 나무는 날짜로 자라 시계를 건너뛴 날도 센다
        LifeSkillComponent* const pLifeSkill = findOnPlayerState<LifeSkillComponent>();
        if ( pLifeSkill != nullptr )
            pLifeSkill->recoverEnergy( FarmLifeState::kMinutesPerDay / FarmLifeGameModeComponentInternal::kMinutesPerHour );
        const ReputationComponent* const pReputation = findOnPlayerState<ReputationComponent>();
        if ( pReputation != nullptr && pReputation->isOpen() )
            _state.advanceFamily( _pLife->getFamily(), pReputation->requireReputation(), day );
        FarmGameModeComponent* const pFarm = getOwner().getComponent<FarmGameModeComponent>();
        if ( pFarm != nullptr && _state._spouse.empty() == false )
            pFarm->waterTiles( _pLife->getFamily()._spouseWaterCount );
    }

    bool FarmLifeGameModeComponent::interact( const float3& position )
    {
        const FarmInteractionPointComponent* const pSpot      = findSpot( position );
        const GameStateComponent* const            pRead      = GameStateComponent::findOnOwner( *this );
        Inventory* const                           pBag       = findBag();
        const bool                                 bNoContext = pSpot == nullptr || pRead == nullptr;
        if ( bNoContext || pBag == nullptr )
            return false;
        const hashed_string& spotID = pSpot->getSpotID();
        const FlagName&      flag   = pSpot->getRequiredFlag();
        if ( flag.isValid() && pRead->getFlags().hasFlag( flag ) == false )
        {
            SW_LOG_INFO_ID( "FarmLife.SpotLocked", "[Farm] %# 은(는) 아직 열리지 않았다", spotID.c_str() );
            return false;
        }
        const WorldClock&   clock  = pRead->getClock();
        const int32         day    = clock.getDay();
        const hashed_string season = clock.getSeasonName();
        switch ( pSpot->getKind() )
        {
            case FarmInteractionPointKind::Forage:
            {
                const optional<hashed_string> item = _state.peekForage( *_pLife, spotID, day, season, _seed );
                if ( item.has_value() == false )
                    return false;
                const int32 count = computeYield( LifeSkillKind::Gathering );
                if ( pBag->hasRoomFor( *item, count ) == false )
                {
                    FarmLifeGameModeComponentInternal::logBagFull( *item );
                    return false;
                }
                (void)pBag->addItem( *item, count ); // 위에서 자리를 봤다
                _state.markForaged( spotID, day );
                gainLifeXP( LifeSkillKind::Gathering );
                SW_LOG_INFO_ID( "FarmLife.Foraged", "[Farm] %# 을(를) 땄다", item->c_str() );
                return true;
            }
            case FarmInteractionPointKind::Fishing:
            {
                if ( _state._fishLine.isActive() == false )
                {
                    const FarmGameModeComponent* const pFarm = getOwner().getComponent<FarmGameModeComponent>();
                    return _state.castLine( *_pLife, season, clock.getWholeHour(), pFarm != nullptr && pFarm->isRaining(), _seed );
                }
                const optional<hashed_string> fish = _state.reelIn( *pBag, computeYield( LifeSkillKind::Fishing ) );
                if ( fish.has_value() == false )
                {
                    if ( _state._fishLine.isOpen() )
                        FarmLifeGameModeComponentInternal::logBagFull( _state._fish );
                    return false;
                }
                gainLifeXP( LifeSkillKind::Fishing );
                SW_LOG_INFO_ID( "FarmLife.FishCaught", "[Farm] %# 을(를) 낚았다", fish->c_str() );
                return true;
            }
            case FarmInteractionPointKind::Mine:
            {
                return useMine( spotID, day, *pBag );
            }
            case FarmInteractionPointKind::Machine:
            case FarmInteractionPointKind::Kitchen:
            {
                const int32 minute = FarmLifeGameModeComponentInternal::computeMinute( clock );
                if ( _state.findMachine( spotID ) != nullptr )
                {
                    const LifeSkillKind skill = pSpot->getKind() == FarmInteractionPointKind::Kitchen ? LifeSkillKind::Cooking : LifeSkillKind::Processing;
                    if ( _state.collectMachine( *_pRecipes, spotID, *pBag, minute, computeYield( skill ) - 1 ) == false )
                        return false;
                    gainLifeXP( skill );
                    return true;
                }
                return _state.startMachine( *_pRecipes, spotID, *pBag, minute );
            }
            case FarmInteractionPointKind::Animal:
            {
                const FarmAnimalDef* const pAnimal     = _pLife->findAnimal( spotID );
                ReputationComponent* const pReputation = findOnPlayerState<ReputationComponent>();
                const bool                 bMissing    = pAnimal == nullptr || pReputation == nullptr;
                if ( bMissing || pReputation->isOpen() == false )
                    return false;
                const FarmTendResult result = _state.tendAnimal( *pAnimal, pReputation->requireReputation(), *pBag, day, computeYield( LifeSkillKind::Taming ) - 1 );
                SW_LOG_INFO_ID( "FarmLife.Tended", "[Farm] %#: %#", spotID.c_str(), getEnumName( result ) );
                if ( result == FarmTendResult::Nothing )
                    return false;
                gainLifeXP( LifeSkillKind::Taming );
                return true;
            }
            case FarmInteractionPointKind::Project:
            {
                const FarmProjectDef* const pProject = _pLife->findProject( spotID );
                GameStateComponent* const   pState   = GameStateComponent::findOnOwner( *this );
                if ( pProject == nullptr || _state.donate( *pProject, *pBag ) == false )
                    return false;
                if ( _state.isProjectDone( *pProject ) )
                {
                    pState->getFlags().setFlag( pProject->_flag );
                    SW_LOG_INFO_ID( "FarmLife.ProjectDone", "[Farm] 마을 복구 %# 완료", spotID.c_str() );
                }
                return true;
            }
            case FarmInteractionPointKind::Stall:
            {
                return buyFromStall( spotID, *pBag );
            }
            case FarmInteractionPointKind::Orchard:
            {
                if ( _state.findTree( spotID ) == nullptr )
                    return _state.plantTree( *_pLife, spotID, *pBag );
                const int32 picked = _state.harvestTree( *_pLife, spotID, *pBag );
                if ( picked <= 0 )
                    return false;
                gainLifeXP( LifeSkillKind::Gathering );
                SW_LOG_INFO_ID( "FarmLife.TreeHarvested", "[Farm] %# 에서 열매 %#개를 땄다", spotID.c_str(), picked );
                return true;
            }
            case FarmInteractionPointKind::Mailbox:
            {
                const optional<hashed_string> letter = _state.readLetter( *_pLife, pRead->getFlags(), *pBag );
                if ( letter.has_value() == false )
                    return false;
                SW_LOG_INFO_ID( "FarmLife.LetterRead", "[Farm] 편지 %# 을(를) 읽었다", letter->c_str() );
                return true;
            }
            case FarmInteractionPointKind::Fair:
            {
                const FarmFairDef* const  pFair  = _pLife->findFair( spotID );
                GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
                if ( pFair == nullptr || pState->getFlags().hasFlag( pFair->_flag ) )
                    return false;
                const FarmFairResult result = FarmLifeState::enterFair( *pFair, _state._heldItem, *pBag, season, clock.getDayOfSeason(), clock.getWholeHour() );
                SW_LOG_INFO_ID( "FarmLife.FairEntry", "[Farm] 품평회 %#: %#", spotID.c_str(), getEnumName( result ) );
                if ( result != FarmFairResult::Won )
                    return false;
                pState->getFlags().setFlag( pFair->_flag );
                return true;
            }
        }
        return false;
    }

    int32 FarmLifeGameModeComponent::computeYield( LifeSkillKind kind ) const
    {
        const LifeSkillComponent* const pLifeSkill = findOnPlayerState<LifeSkillComponent>();
        return pLifeSkill != nullptr ? 1 + pLifeSkill->getYieldBonus( kind ) : 1;
    }

    void FarmLifeGameModeComponent::gainLifeXP( LifeSkillKind kind )
    {
        LifeSkillComponent* const pLifeSkill = findOnPlayerState<LifeSkillComponent>();
        if ( pLifeSkill != nullptr && pLifeSkill->gain( kind, _lifeXPPerAction ) > 0 )
            SW_LOG_INFO_ID( "FarmLife.LifeLevelUp", "[Farm] %# 생활 레벨 %#", getEnumName( kind ), pLifeSkill->getLevel( kind ) );
    }

    bool FarmLifeGameModeComponent::useMine( const hashed_string& spotID, int32 day, Inventory& bag )
    {
        const FarmMineDef& mine = _pLife->getMine();
        if ( _state._mineFloor == 0 )
        {
            _state.enterMine( mine );
            SW_LOG_INFO_ID( "FarmLife.MineEntered", "[Farm] %# %#층에 들어갔다", spotID.c_str(), _state._mineFloor );
            return true;
        }
        if ( _state.descend( mine ) )
        {
            SW_LOG_INFO_ID( "FarmLife.MineDescended", "[Farm] %#층으로 내려갔다", _state._mineFloor );
            return true;
        }
        FarmGameModeComponent* const    pFarm   = getOwner().getComponent<FarmGameModeComponent>();
        const GameStateComponent* const pState  = GameStateComponent::findOnOwner( *this );
        const optional<hashed_string>   ore     = _state.peekOre( *_pLife, day, _seed );
        const bool                      bNoRock = pFarm == nullptr || pState == nullptr || ore.has_value() == false;
        if ( bNoRock )
            return false;
        // 자리가 없으면 바위도 기력도 그대로다. 층의 바위 수가 정해져 있어 깨고 버리면 되돌릴 수 없다
        const int32 count = computeYield( LifeSkillKind::Gathering );
        if ( ore->empty() == false && bag.hasRoomFor( *ore, count ) == false )
        {
            FarmLifeGameModeComponentInternal::logBagFull( *ore );
            return false;
        }
        const bool  bSharp = _sharpPickaxeFlag.isValid() && pState->getFlags().hasFlag( _sharpPickaxeFlag );
        const int32 cost   = bSharp ? ( mine._stamina + 1 ) / 2 : mine._stamina;
        if ( pFarm->tryUseStamina( cost ) == false )
            return false;
        const optional<FarmRockHit> hit = _state.hitRock( *_pLife, day, _seed );
        if ( hit.has_value() == false )
            return false;
        (void)bag.addItem( hit->_ore, count ); // 위에서 자리를 봤다
        gainLifeXP( LifeSkillKind::Gathering );
        SW_LOG_INFO_ID( "FarmLife.RockBroken", "[Farm] %# 을(를) 캤다%#", hit->_ore.c_str(), hit->_bLadderFound ? " - 사다리를 찾았다" : "" );
        return true;
    }

    bool FarmLifeGameModeComponent::buyFromStall( const hashed_string& itemID, Inventory& bag )
    {
        const FarmGameModeComponent* const pFarm   = getOwner().getComponent<FarmGameModeComponent>();
        WalletComponent* const             pWallet = findOnPlayerState<WalletComponent>();
        if ( pFarm == nullptr || pWallet == nullptr )
            return false;
        for ( const FarmStockDef& stock : _pLife->getStocks() )
        {
            if ( stock._item.key() != itemID )
                continue;
            const bool bNoRoom = bag.hasRoomFor( itemID, 1 ) == false;
            if ( bNoRoom || pWallet->getWallet().trySpend( pFarm->getCurrency(), stock._price ) == false )
                return false;
            (void)bag.addItem( itemID, 1 ); // 위에서 자리를 봤다
            SW_LOG_INFO_ID( "FarmLife.Bought", "[Farm] %# 을(를) 샀다 (%#G)", itemID.c_str(), stock._price );
            return true;
        }
        return false;
    }

    bool FarmLifeGameModeComponent::gift( const float3& position )
    {
        const FarmVillageGameModeComponent* const pVillage    = getOwner().getComponent<FarmVillageGameModeComponent>();
        const GameStateComponent* const           pState      = GameStateComponent::findOnOwner( *this );
        ReputationComponent* const                pReputation = findOnPlayerState<ReputationComponent>();
        Inventory* const                          pBag        = findBag();
        if ( pBag == nullptr )
            return false;
        const optional<hashed_string> npc = pVillage != nullptr ? pVillage->findVillagerNear( position ) : optional<hashed_string>{};
        if ( npc.has_value() == false )
            return eatHeld( *pBag );
        const bool bNoOwner = pState == nullptr || pReputation == nullptr;
        if ( bNoOwner || pReputation->isOpen() == false )
            return false;
        const FarmGiftResult result = _state.give( _pLife->getFamily(), *npc, _state._heldItem, pReputation->requireReputation(), *pBag, pState->getClock().getDay() );
        SW_LOG_INFO_ID( "FarmLife.Gift", "[Farm] %# 에게 %#: %#", npc->c_str(), _state._heldItem.c_str(), getEnumName( result ) );
        return result != FarmGiftResult::Refused;
    }

    bool FarmLifeGameModeComponent::eatHeld( Inventory& bag )
    {
        FarmGameModeComponent* const pFarm = getOwner().getComponent<FarmGameModeComponent>();
        if ( pFarm == nullptr )
            return false;
        const optional<int32> stamina = FarmLifeState::eat( *_pLife, _state._heldItem, bag );
        if ( stamina.has_value() == false )
            return false;
        pFarm->restoreStamina( *stamina );
        SW_LOG_INFO_ID( "FarmLife.Ate", "[Farm] %# 을(를) 먹었다 (기력 +%#)", _state._heldItem.c_str(), *stamina );
        return true;
    }

    void FarmLifeGameModeComponent::cycleHeld()
    {
        const Inventory* const pBag = findBag();
        if ( pBag == nullptr )
            return;
        vector<hashed_string> listItem;
        for ( int32 slot = 0; slot < pBag->getSlotCount(); ++slot )
        {
            const InventorySlot& stack = pBag->getSlot( slot );
            if ( stack.isEmpty() == false )
                (void)VectorUtil::addUnique( listItem, stack._itemID );
        }
        if ( listItem.empty() )
        {
            _state._heldItem = hashed_string{};
            return;
        }
        const optional<size_t> current = VectorUtil::findIndex( listItem, _state._heldItem );
        _state._heldItem               = listItem[current.has_value() ? ( *current + 1 ) % listItem.size() : 0];
        SW_LOG_INFO_ID( "FarmLife.Held", "[Farm] 손에 든 것: %#", _state._heldItem.c_str() );
    }

    int32 FarmLifeGameModeComponent::findItemCount( const hashed_string& itemID ) const
    {
        const Inventory* const pBag = findBag();
        return pBag != nullptr ? pBag->getItemCount( itemID ) : 0;
    }

    int32 FarmLifeGameModeComponent::findItemQuality( const hashed_string& itemID ) const
    {
        const Inventory* const pBag    = findBag();
        const ItemDef* const   pItem   = pBag != nullptr ? pBag->getCatalog().find( itemID ) : nullptr;
        int32                  quality = kNoItemQuality;
        for ( int32 slot = 0; pItem != nullptr && slot < pBag->getSlotCount(); ++slot )
        {
            const InventorySlot& stack = pBag->getSlot( slot );
            if ( stack.isEmpty() == false && stack._itemID == itemID )
                quality = MathUtil::max( quality, pItem->computeQuality( stack._quality ) );
        }
        return quality;
    }

    int32 FarmLifeGameModeComponent::findTreeProduceCount( const hashed_string& spotID ) const
    {
        const FarmOrchardTreeState* const pTree = _state.findTree( spotID );
        return pTree != nullptr ? pTree->_produceCount : 0;
    }

    int32 FarmLifeGameModeComponent::getUnreadLetterCount() const
    {
        const GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        return pState != nullptr && _pLife != nullptr ? _state.countUnreadLetters( *_pLife, pState->getFlags() ) : 0;
    }

    int32 FarmLifeGameModeComponent::getProjectsDone() const
    {
        if ( _pLife == nullptr )
            return 0;
        int32 count = 0;
        for ( const FarmProjectDef& project : _pLife->getProjects() )
        {
            count += _state.isProjectDone( project ) ? 1 : 0;
        }
        return count;
    }

    bool FarmLifeGameModeComponent::giveItem( const hashed_string& itemID, int32 count )
    {
        Inventory* const pBag = findBag();
        return pBag != nullptr && pBag->addItem( itemID, count ) == count;
    }

    bool FarmLifeGameModeComponent::holdItem( const hashed_string& itemID )
    {
        if ( findItemCount( itemID ) <= 0 )
            return false;
        _state._heldItem = itemID;
        return true;
    }

    bool FarmLifeGameModeComponent::gotoSpot( const hashed_string& spotID )
    {
        FarmGameModeComponent* const pFarm = getOwner().getComponent<FarmGameModeComponent>();
        if ( pFarm == nullptr )
            return false;
        for ( const GameObjectHandle handle : _listSpot )
        {
            const FarmInteractionPointComponent* const pSpot = findOn<FarmInteractionPointComponent>( handle );
            AbsolutePosition                           position;
            const bool                                 bWanted = pSpot != nullptr && pSpot->getSpotID() == spotID;
            if ( bWanted && pFarm->tryGetObjectPosition( handle, position ) )
            {
                pFarm->setFarmerPosition( float3{ position._value._x, 0.0f, position._value._z } );
                return true;
            }
        }
        return false;
    }

    bool FarmLifeGameModeComponent::setBond( const hashed_string& factionID, int32 value )
    {
        ReputationComponent* const pReputation = findOnPlayerState<ReputationComponent>();
        if ( pReputation == nullptr || pReputation->isOpen() == false )
            return false;
        pReputation->requireReputation().setValue( factionID, value );
        return true;
    }

    const FarmInteractionPointComponent* FarmLifeGameModeComponent::findSpot( const float3& position ) const
    {
        const FarmGameModeComponent* const   pFarm    = getOwner().getComponent<FarmGameModeComponent>();
        const FarmInteractionPointComponent* pNearest = nullptr;
        float32                              nearest  = _spotReach;
        for ( const GameObjectHandle handle : _listSpot )
        {
            AbsolutePosition spot;
            if ( pFarm == nullptr || pFarm->tryGetObjectPosition( handle, spot ) == false )
                continue;
            const float32 distance = float3::getHorizontalDistance( position, spot._value );
            if ( distance <= nearest )
            {
                pNearest = findOn<FarmInteractionPointComponent>( handle );
                nearest  = distance;
            }
        }
        return pNearest;
    }

    Inventory* FarmLifeGameModeComponent::findBag()
    {
        InventoryComponent* const pBag = findOnPlayerState<InventoryComponent>();
        return pBag != nullptr && pBag->isOpen() ? &pBag->requireInventory() : nullptr;
    }

    const Inventory* FarmLifeGameModeComponent::findBag() const
    {
        const GameObject* const         pPlayerState = findPlayerState();
        const InventoryComponent* const pBag         = pPlayerState != nullptr ? pPlayerState->getComponent<InventoryComponent>() : nullptr;
        return pBag != nullptr && pBag->isOpen() ? &pBag->requireInventory() : nullptr;
    }
} // namespace sw
