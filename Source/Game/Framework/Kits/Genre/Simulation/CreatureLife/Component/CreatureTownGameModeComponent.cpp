#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/CreatureLife/Component/CreatureTownGameModeComponent.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    CreatureTownGameModeComponent::CreatureTownGameModeComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _pItemCatalog{}
        , _pCatalog{}
        , _pQuestCatalog{}
        , _pFriendshipCatalog{}
        , _town{}
        , _listTownEvent{}
        , _townRevision{ 0 }
    {
    }

    CreatureTownGameModeComponent::~CreatureTownGameModeComponent() = default;

    void CreatureTownGameModeComponent::serializeGameState( StateIO& io )
    {
        if ( _town.has_value() == false )
        {
            SW_LOG_ERROR_ID( "CreatureTown.StateNeedsTown", "[CreatureTown] state read or written before the town is open - refused" );
            io.fail();
            return;
        }
        const bool           bReading     = io.isReading();
        GameStateComponent*  pState       = bReading ? GameStateComponent::findOnOwner( *this ) : nullptr;
        ReputationComponent* pReputation  = bReading ? findOnPlayerState<ReputationComponent>() : nullptr;
        QuestLogComponent*   pQuestLog    = bReading ? findOnPlayerState<QuestLogComponent>() : nullptr;
        const bool           bStatesFound = pState != nullptr && pReputation != nullptr && pQuestLog != nullptr;
        if ( bReading && bStatesFound == false )
        {
            io.fail();
            return;
        }
        io.header( kStateFormat );
        if ( io.isOk() == false )
            return;
        io.section( CreatureTown::kStateFormat, [&]( StateIO& bodyIO )
        {
            if ( bReading == false ) // 본문 입구는 바깥과 같은 방향이다 — 위에서 찾은 상태는 읽을 때만 있다
            {
                bodyIO.value( *_town );
                return;
            }
            optional<CreatureTown> read = makeTown( *pState, *pReputation, *pQuestLog );
            if ( bodyIO.validate( read.has_value() ) == false )
                return; // 까닭은 마을이 남겼다
            bodyIO.value( *read );
            if ( bodyIO.isOk() )
                _town = std::move( read ); // 읽다 어긋나면 열린 마을을 그대로 둔다
        } );
        io.end();
        if ( io.isReading() && io.isOk() )
            ++_townRevision;
    }

    optional<CreatureTown> CreatureTownGameModeComponent::makeTown( GameStateComponent& state, ReputationComponent& reputation, QuestLogComponent& questLog ) const
    {
        optional<CreatureTown> town = CreatureTown::make( *_pCatalog, reputation.requireReputation(), questLog.requireQuestLog(), state.getClock(), _townSize, _townSize );
        // 땅은 오브젝트를 놓기 전에 빌린다(`CreatureTown::claimLand`). 열기와 읽기가 같은 길이라 복원한 마을도 빌린다.
        if ( town.has_value() && town->claimLand( state.getLand(), _landOrigin ) == false )
        {
            SW_LOG_ERROR_ID( "CreatureTown.LandTaken", "[CreatureTown] the %#x%# town is outside the shared land or used by another kit - the town cannot start", _townSize, _townSize );
            return nullopt;
        }
        return town;
    }

    bool CreatureTownGameModeComponent::startGame()
    {
        _town.reset();
        // 셋 모두 본다 — 첫 오류에서 멈추면 씬을 고칠 때마다 하나씩 드러난다.
        // 일지 · 평판은 처음 열 때의 카탈로그를 계속 빌린다(`initialize` 는 첫 호출만 듣는다) — 판을 다시 열 때 새 판으로 바꾸면 빌린 쪽이 사라진 카탈로그를 가리킨다.
        const bool bCreaturesLoaded  = acquireRequired( _creatureDataPath, _pCatalog );
        const bool bQuestsLoaded     = _pQuestCatalog != nullptr || acquireRequiredSnapshot( _questDataPath, _pQuestCatalog );
        const bool bFriendshipLoaded = _pFriendshipCatalog != nullptr || acquireRequiredSnapshot( _friendshipDataPath, _pFriendshipCatalog );
        const bool bItemsLoaded      = acquireBoundCatalog( _pItemCatalog );
        const bool bCatalogsLoaded   = bCreaturesLoaded && bQuestsLoaded && bFriendshipLoaded && bItemsLoaded;
        if ( bCatalogsLoaded == false )
            return false;
        GameStateComponent* pState = GameStateComponent::findOnOwner( *this );
        if ( pState == nullptr || pState->isInitialized() == false )
        {
            SW_LOG_ERROR_ID( "CreatureTown.StateNotOpen", "[CreatureTown] the town cannot start - no game mode in front of it on this object opened the shared state" );
            return false;
        }
        // 지갑은 열기가 없다 — 마을 업그레이드이 쓰므로 판을 열 때 있는지 본다.
        const GameObject* const pPlayerState = requirePlayerState();
        if ( pPlayerState == nullptr || PlayerComponentUtil::requireOn<WalletComponent>( *pPlayerState ) == nullptr )
            return false; // 까닭은 찾기가 남겼다
        QuestLogComponent*   pQuestLog   = PlayerComponentUtil::openOn<QuestLogComponent>( *pPlayerState, *_pQuestCatalog );
        ReputationComponent* pReputation = PlayerComponentUtil::openOn<ReputationComponent>( *pPlayerState, *_pFriendshipCatalog );
        InventoryDesc        bagSettings;
        bagSettings._slotCount          = _bagSlotCount;
        InventoryComponent* pBag        = PlayerComponentUtil::openOn<InventoryComponent>( *pPlayerState, *_pItemCatalog, bagSettings );
        const bool          bLogsOpened = pQuestLog != nullptr && pReputation != nullptr && pBag != nullptr;
        if ( bLogsOpened == false )
            return false;
        _town = makeTown( *pState, *pReputation, *pQuestLog );
        if ( _town.has_value() == false )
            return false; // 까닭은 마을이 남겼다
        // 업그레이드 오브젝트가 없거나 마을 밖이면 영영 사지 못한다. 데이터 오류라 판을 열 때 멈춘다.
        bool bUpgradeInTown = _upgradeHabitat.empty() || _listUpgradeObject.empty() == false;
        for ( const CreatureTownPlacement& placement : _listUpgradeObject )
        {
            bUpgradeInTown = bUpgradeInTown && _town->findObject( placement._x, placement._y ) != nullptr;
        }
        if ( bUpgradeInTown == false )
        {
            SW_LOG_ERROR_ID( "CreatureTown.UpgradeOutsideTown", "[CreatureTown] 업그레이드 서식지 '%#' 의 오브젝트가 없거나 마을 밖에 있습니다 - 씬의 업그레이드 배치와 마을 크기를 확인하세요", _upgradeHabitat.c_str() );
            return false;
        }
        if ( pState->isFreshGame() && placeObjects( _listStartObject ) == false )
            return false;
        _town->pollEvents( _listTownEvent ); // 시작 배치가 이룬 서식지는 새 소식이 아니다
        ++_townRevision;
        return true;
    }

    bool CreatureTownGameModeComponent::submitTalk( const hashed_string& speciesID )
    {
        if ( isStarted() == false )
            return false;
        CreatureTown&                town   = requireTown();
        const CreatureInteractResult result = town.talkTo( speciesID );
        SW_LOG_INFO_ID( "CreatureTown.Talk", "[CreatureTown] talk to '%#': %# (friendship %#)", speciesID.c_str(), getEnumName( result ), town.getFriendship( speciesID ) );
        return result == CreatureInteractResult::Ok;
    }

    bool CreatureTownGameModeComponent::submitGift( const hashed_string& speciesID, const hashed_string& itemID )
    {
        InventoryComponent* const pBag = isStarted() ? findOnPlayerState<InventoryComponent>() : nullptr;
        if ( pBag == nullptr )
            return false;
        CreatureTown&                town   = requireTown();
        const CreatureInteractResult result = town.giveGift( speciesID, itemID, pBag->requireInventory() );
        SW_LOG_INFO_ID( "CreatureTown.Gift", "[CreatureTown] gift '%#' to '%#': %# (friendship %# '%#')", itemID.c_str(), speciesID.c_str(), getEnumName( result ), town.getFriendship( speciesID ),
                        town.getFriendshipTier( speciesID ).c_str() );
        return result == CreatureInteractResult::Ok;
    }

    bool CreatureTownGameModeComponent::submitDeliver( const hashed_string& itemID )
    {
        InventoryComponent* const pBag = isStarted() ? findOnPlayerState<InventoryComponent>() : nullptr;
        if ( pBag == nullptr )
            return false;
        const int32 givenCount = requireTown().deliverItem( itemID, pBag->requireInventory().getItemCount( itemID ), pBag->requireInventory() );
        SW_LOG_INFO_ID( "CreatureTown.Deliver", "[CreatureTown] delivered %# of '%#' to the requests", givenCount, itemID.c_str() );
        return 0 < givenCount;
    }

    bool CreatureTownGameModeComponent::submitUseAbility( const hashed_string& speciesID, const hashed_string& abilityID, int32 x, int32 y )
    {
        InventoryComponent* const pBag = isStarted() ? findOnPlayerState<InventoryComponent>() : nullptr;
        if ( pBag == nullptr )
            return false;
        CreatureTown&               town   = requireTown();
        const CreatureAbilityResult result = town.useAbility( speciesID, abilityID, x, y, pBag->requireInventory() );
        if ( result == CreatureAbilityResult::Ok )
            ++_townRevision; // 셀의 오브젝트가 바뀌었다
        SW_LOG_INFO_ID( "CreatureTown.UseAbility", "[CreatureTown] '%#' uses '%#' on (%#, %#): %# (%# uses left)", speciesID.c_str(), abilityID.c_str(), x, y, getEnumName( result ),
                        town.countAbilityUsesLeft( speciesID, abilityID ) );
        return result == CreatureAbilityResult::Ok;
    }

    bool CreatureTownGameModeComponent::submitBuildHouse( int32 x, int32 y, int32 capacity )
    {
        if ( isStarted() == false )
            return false;
        CreatureTown&         town       = requireTown();
        const optional<int32> houseIndex = town.placeHouse( x, y, capacity );
        if ( houseIndex.has_value() == false )
        {
            SW_LOG_INFO_ID( "CreatureTown.HouseRefused", "[CreatureTown] no house at (%#, %#): the cell is blocked", x, y );
            return false;
        }
        const int32 movedCount = town.assignHomeless();
        ++_townRevision; // 집 오브젝트가 놓였다
        SW_LOG_INFO_ID( "CreatureTown.HouseBuilt", "[CreatureTown] house %# built at (%#, %#): %# moved in (%# houses)", *houseIndex, x, y, movedCount, town.getHouses().size() );
        return true;
    }

    void CreatureTownGameModeComponent::updateGame( GameSeconds /*frameTime*/ )
    {
        GameStateComponent* pState            = GameStateComponent::findOnOwner( *this );
        QuestLogComponent*  pQuestLog         = findOnPlayerState<QuestLogComponent>();
        WalletComponent*    pWallet           = findOnPlayerState<WalletComponent>();
        const bool          bPlayerStateFound = pQuestLog != nullptr && pWallet != nullptr;
        if ( pState == nullptr || bPlayerStateFound == false )
            return;
        CreatureTown&       town     = requireTown();
        const WorldClock&   clock    = pState->getClock();
        const WeatherState* pWeather = pState->findWeather();
        const hashed_string weather  = pWeather != nullptr ? pWeather->getCurrent() : _fixedWeatherID;
        for ( const WorldClockEvent& clockEvent : pState->getClockEvents() )
        {
            if ( clockEvent._type == WorldClockEvent::Type::HourChanged )
            {
                if ( 0 < town.attractVisitorsAt( clock.getDay(), clockEvent._value, clock.getDayPhase(), weather ) )
                    ++_townRevision;
            }
            else if ( clockEvent._type == WorldClockEvent::Type::DayChanged )
            {
                town.advanceDay();
            }
        }
        startOfferedRequests( pQuestLog->requireQuestLog() );
        // 앞 디렉터가 이번 틱에 번 돈도 여기서 보인다 — 같은 오브젝트에서 먼저 돈다.
        buyUpgrade( *pWallet, clock.getDay() );
        reportTownEvents( clock.getDay() );
    }

    void CreatureTownGameModeComponent::reportTownEvents( int32 day )
    {
        using Type = CreatureTownEvent::Type;
        _listTownEvent.clear();
        requireTown().pollEvents( _listTownEvent );
        for ( const CreatureTownEvent& event : _listTownEvent )
        {
            getSoundQueue().queueEvent( _arrEventSound[event._type] );
            switch ( event._type )
            {
                case Type::HabitatFormed:
                {
                    SW_LOG_INFO_ID( "CreatureTown.HabitatFormed", "[CreatureTown] habitat '%#' stands", event._id.c_str() );
                    break;
                }
                case Type::HabitatLost:
                {
                    SW_LOG_INFO_ID( "CreatureTown.HabitatLost", "[CreatureTown] habitat '%#' is gone", event._id.c_str() );
                    break;
                }
                case Type::CreatureArrived:
                {
                    SW_LOG_INFO_ID( "CreatureTown.CreatureMovedIn", "[CreatureTown] '%#' moved in on day %#", event._id.c_str(), day );
                    break;
                }
                case Type::FriendshipTierChanged:
                {
                    SW_LOG_INFO_ID( "CreatureTown.FriendshipTier", "[CreatureTown] friendship of '%#' is '%#' now (%#)", event._id.c_str(), event._detail.c_str(), event._value );
                    break;
                }
                case Type::RequestCompleted:
                {
                    SW_LOG_INFO_ID( "CreatureTown.RequestCompleted", "[CreatureTown] the request '%#' of '%#' is done", event._detail.c_str(), event._id.c_str() );
                    break;
                }
                case Type::AbilityUsed:
                {
                    SW_LOG_INFO_ID( "CreatureTown.AbilityUsed", "[CreatureTown] '%#' worked on cell %#", event._id.c_str(), event._value );
                    break;
                }
                case Type::AppealTierChanged:
                {
                    SW_LOG_INFO_ID( "CreatureTown.AppealTier", "[CreatureTown] the town is '%#' now", event._detail.c_str() );
                    break;
                }
                case Type::Count:
                {
                    break;
                }
            }
        }
    }

    bool CreatureTownGameModeComponent::placeObjects( const vector<CreatureTownPlacement>& listPlacement )
    {
        vector<CreatureObjectCell> listCell;
        listCell.reserve( listPlacement.size() );
        for ( const CreatureTownPlacement& placement : listPlacement )
        {
            listCell.push_back( CreatureObjectCell{ placement._object.key(), placement._x, placement._y } );
        }
        vector<size_t> listRefused;
        requireTown().setObjects( listCell, listRefused ); // 서식지는 다 놓은 뒤 한 번만 맞춘다
        for ( const size_t refusedIndex : listRefused )
        {
            const CreatureTownPlacement& placement = listPlacement[refusedIndex];
            SW_LOG_ERROR_ID( "CreatureTown.PlacementRefused", "[CreatureTown] object '%#' at (%#, %#) was refused - check the scene layout and the town size", placement._object.c_str(), placement._x, placement._y );
        }
        return listRefused.empty();
    }

    void CreatureTownGameModeComponent::startOfferedRequests( const QuestLog& questLog )
    {
        // 부탁을 받아도 생물 목록은 그대로다(호감도 · 일지만 바뀐다) — 도는 동안 안전하다.
        CreatureTown& town = requireTown();
        for ( const TownCreature& creature : town.getCreatures() )
        {
            const CreatureSpeciesDef* const pSpecies = _pCatalog->findSpecies( creature._speciesID );
            if ( pSpecies == nullptr )
                continue;
            for ( const hashed_string& request : pSpecies->_listRequest )
            {
                // 실패한 부탁은 재도전 정책(`QuestLog::evaluateStart`)이 받아 주면 다시 청한다
                const QuestStatus status  = questLog.getStatus( request );
                const bool        bOffers = status == QuestStatus::NotStarted || status == QuestStatus::Failed;
                if ( bOffers && town.startRequest( creature._speciesID, request ) == CreatureRequestResult::Ok )
                    SW_LOG_INFO_ID( "CreatureTown.RequestStarted", "[CreatureTown] '%#' asks for '%#'", creature._speciesID.c_str(), request.c_str() );
            }
        }
    }

    void CreatureTownGameModeComponent::buyUpgrade( WalletComponent& wallet, int32 day )
    {
        CreatureTown& town          = requireTown();
        const bool    bWantsUpgrade = _upgradeHabitat.empty() == false && town.countHabitats( _upgradeHabitat.key() ) == 0 && wallet.getWallet().canAfford( wallet.getCurrency(), _upgradePrice );
        if ( bWantsUpgrade == false )
            return;
        // 셀이 모두 받고 하나라도 바뀔 때만 산다. 남의 땅이거나 이미 같은 물건이 놓였는데 서식지가 서지 않으면(먼저 맞는 다른 서식지), 사도 서식지가 없어 틱마다 다시 치른다.
        bool bChangesTown = false;
        for ( const CreatureTownPlacement& placement : _listUpgradeObject )
        {
            if ( town.canSetObject( placement._x, placement._y, placement._object.key() ) == false )
                return;
            const hashed_string* const pTileObject = town.findObject( placement._x, placement._y );
            bChangesTown                           = bChangesTown || ( pTileObject != nullptr && *pTileObject != placement._object.key() );
        }
        if ( bChangesTown == false || wallet.getWallet().trySpend( wallet.getCurrency(), _upgradePrice ) == false )
            return;
        (void)placeObjects( _listUpgradeObject ); // 놓기 전에 모든 셀이 받는 것을 보았다
        ++_townRevision;
        SW_LOG_INFO_ID( "CreatureTown.UpgradeBought", "[CreatureTown] '%#' built on day %#", _upgradeHabitat.c_str(), day );
    }
} // namespace sw
