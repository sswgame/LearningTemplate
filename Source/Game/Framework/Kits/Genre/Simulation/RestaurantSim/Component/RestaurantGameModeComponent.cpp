#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/RestaurantSim/Component/RestaurantGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

namespace sw
{
    namespace
    {
        struct RestaurantGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "RSGM" };

            static constexpr const utf8* kCookName   = "cook"; ///< 직원 이름(레벨 오름 알림의 id)
            static constexpr const utf8* kServerName = "server";

            /** @brief 씬이 단계를 적지 않은 판은 줄 없는 카탈로그입니다(평판 값만 센다). */
            static const ReputationCatalog& getReputationCatalog( const ReputationCatalog* pScene )
            {
                return pScene != nullptr ? *pScene : ReputationCatalog::getEmpty();
            }
        };
    } // namespace

    RestaurantGameModeComponent::RestaurantGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _pRecipes{}
        , _pShops{}
        , _pItemCatalog{}
        , _pReputationCatalog{}
        , _reputation{}
        , _pantry{}
        , _simulation{}
        , _listEvent{}
    {
    }

    RestaurantGameModeComponent::~RestaurantGameModeComponent() = default;

    RestaurantSimulation RestaurantGameModeComponent::makeSimulation( const hashed_string& currency )
    {
        RestaurantRules rules = _settings;
        rules._currency       = currency;
        return RestaurantSimulation{ *_pCatalog, *_pRecipes, *_pItemCatalog, *_pShops, _wallet, *_reputation, _clock, *_pantry, rules };
    }

    bool RestaurantGameModeComponent::startGame()
    {
        _simulation.reset(); // 시작이 실패하면 식당이 없는 채로 둔다
        const bool bCatalogsBound = acquireBoundCatalog( _pCatalog ) && acquireBoundCatalog( _pRecipes ) && acquireBoundCatalog( _pItemCatalog );
        if ( bCatalogsBound == false || acquireRequired( _shops.path(), _pShops ) == false )
            return false;
        const ShopDef* const pShop    = _pShops->find( _shop );
        const bool           bHasMenu = _listIngredient.empty() == false && _pCatalog->getDishes().empty() == false;
        if ( pShop == nullptr || bHasMenu == false )
        {
            SW_LOG_ERROR_ID( "Restaurant.SetupIncomplete", "Restaurant game mode: ingredients (%#), dishes (%#) and a known shop ('%#') are all required - the restaurant does not open", _listIngredient.size(),
                             _pCatalog->getDishes().size(), _shop.c_str() );
            return false;
        }
        for ( const DishDef& dish : _pCatalog->getDishes() )
        {
            const RecipeDef* const pRecipe = _pRecipes->find( dish._recipeID );
            if ( pRecipe == nullptr || pRecipe->_listTagInput.empty() )
                continue;
            // 식재료 원가 장부(`_stock`)는 id 로만 뺀다. 넘기면 태그 재료 없이 요리가 나간다
            SW_LOG_ERROR_ID( "Restaurant.TagInputUnsupported", "[Restaurant] 요리 '%#' 의 레시피 '%#' 은 태그 재료를 쓸 수 없습니다", dish._id.c_str(), pRecipe->_id.c_str() );
            return false;
        }
        WorldClockRules clockSettings;
        clockSettings._startHour = static_cast<float32>( _pCatalog->getOpenHour() );
        _pantry.emplace( *_pItemCatalog, _pantrySlotCount ); // 식당은 위에서 비워 빌린 주소가 없다. 슬롯 수의 범위는 `PROPERTY( Min )` 가 거른다
        if ( _clock.initialize( clockSettings ) == false )
            return false;
        if ( _reputationCatalog.empty() == false && acquireRequired( _reputationCatalog.path(), _pReputationCatalog ) == false )
            return false;
        _reputation.emplace( RestaurantGameModeComponentInternal::getReputationCatalog( _pReputationCatalog.get() ) );
        RestaurantSimulation& simulation = _simulation.emplace( makeSimulation( pShop->_currency ) );
        if ( _startGold > 0 )
            _wallet.add( simulation.getCurrency(), _startGold );
        for ( const hashed_string& station : _listStation )
        {
            simulation.setStationCount( station, simulation.countStations( station ) + 1 );
        }
        for ( int32 cookIndex = 0; cookIndex < _cookCount; ++cookIndex )
        {
            (void)simulation.hireStaff( hashed_string( RestaurantGameModeComponentInternal::kCookName ), StaffRole::Cook, _dailyWage ); // 번호는 쓰지 않는다
        }
        for ( int32 serverIndex = 0; serverIndex < _serverCount; ++serverIndex )
        {
            (void)simulation.hireStaff( hashed_string( RestaurantGameModeComponentInternal::kServerName ), StaffRole::Server, _dailyWage );
        }
        return true;
    }

    void RestaurantGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "Restaurant.Started", "[Restaurant] %# gold, %# days to make %# profit - the input arrives as commands (buy, price, open, next day)", getGold(), _dayCount, _targetProfit );
    }

    int32 RestaurantGameModeComponent::getGold() const
    {
        return _simulation.has_value() ? static_cast<int32>( _wallet.getBalance( _simulation->getCurrency() ) ) : 0;
    }

    hashed_string RestaurantGameModeComponent::findDishStation( int32 dishIndex ) const
    {
        const DishDef* const pDish = isStarted() ? VectorUtil::findAt( _pCatalog->getDishes(), dishIndex ) : nullptr;
        if ( pDish == nullptr )
            return hashed_string{};
        const RecipeDef* const pRecipe = _pRecipes->find( pDish->_recipeID );
        return pRecipe != nullptr ? pRecipe->_station : hashed_string{};
    }

    int32 RestaurantGameModeComponent::getFirstStationCount() const
    {
        return _simulation.has_value() ? _simulation->countStations( findDishStation( 0 ) ) : 0;
    }

    bool RestaurantGameModeComponent::submitAddStation( int32 dishIndex )
    {
        const hashed_string station = findDishStation( dishIndex );
        const bool          bCanAdd = _phase == RestaurantPhase::Prepare && station.empty() == false;
        const bool          bPaid   = bCanAdd && ( _stationPrice <= 0 || _wallet.trySpend( requireSimulation().getCurrency(), _stationPrice ) );
        if ( bPaid == false )
            return false;
        RestaurantSimulation& simulation = requireSimulation();
        simulation.setStationCount( station, simulation.countStations( station ) + 1 );
        _totalProfit -= _stationPrice; // 들인 돈도 장사의 비용이다
        getSoundQueue().queueEvent( _stationSound );
        SW_LOG_INFO_ID( "Restaurant.StationAdded", "[Restaurant] %# '%#' stations, %# gold left", simulation.countStations( station ), station.c_str(), getGold() );
        return true;
    }

    int32 RestaurantGameModeComponent::getFirstMenuPrice() const
    {
        if ( isStarted() == false || _pCatalog->getDishes().empty() )
            return 0;
        return static_cast<int32>( requireSimulation().getMenuPrice( _pCatalog->getDishes().front()._id ) );
    }

    bool RestaurantGameModeComponent::submitBuy( int32 ingredientIndex )
    {
        const bool                       bMarketOpen = isStarted() && ( _phase == RestaurantPhase::Prepare || _phase == RestaurantPhase::Open );
        const CatalogKey<ItemDef>* const pIngredient = bMarketOpen ? VectorUtil::findAt( _listIngredient, ingredientIndex ) : nullptr;
        if ( pIngredient == nullptr )
            return false;
        const hashed_string& itemID = pIngredient->key();
        const ShopResult     result = requireSimulation().buyIngredient( _shop, itemID, _buyCount );
        if ( result != ShopResult::Ok )
        {
            SW_LOG_INFO_ID( "Restaurant.BuyRefused", "[Restaurant] could not buy %# '%#' (result %#)", _buyCount, itemID.c_str(), static_cast<int32>( result ) );
            return false;
        }
        getSoundQueue().queueEvent( _buySound );
        SW_LOG_INFO_ID( "Restaurant.Bought", "[Restaurant] bought %# '%#', %# gold left", _buyCount, itemID.c_str(), getGold() );
        return true;
    }

    bool RestaurantGameModeComponent::submitPriceChange( int32 dishIndex, int32 steps )
    {
        const bool           bMenuOpen = isStarted() && _phase == RestaurantPhase::Prepare;
        const DishDef* const pDish     = bMenuOpen ? VectorUtil::findAt( _pCatalog->getDishes(), dishIndex ) : nullptr;
        if ( pDish == nullptr )
            return false;
        const hashed_string&  dishID     = pDish->_id;
        RestaurantSimulation& simulation = requireSimulation();
        return simulation.setMenuPrice( dishID, simulation.getMenuPrice( dishID ) + static_cast<int64>( steps ) * _priceStep );
    }

    bool RestaurantGameModeComponent::submitOpen()
    {
        if ( isStarted() == false || _phase != RestaurantPhase::Prepare )
            return false;
        requireSimulation().openDay( _weather );
        _phase = RestaurantPhase::Open;
        getSoundQueue().queueEvent( _openSound );
        SW_LOG_INFO_ID( "Restaurant.Opened", "[Restaurant] day %# is open", _day );
        return true;
    }

    bool RestaurantGameModeComponent::submitToggleDish( int32 dishIndex )
    {
        const bool           bMenuOpen = isStarted() && _phase == RestaurantPhase::Prepare;
        const DishDef* const pDish     = bMenuOpen ? VectorUtil::findAt( _pCatalog->getDishes(), dishIndex ) : nullptr;
        if ( pDish == nullptr )
            return false;
        RestaurantSimulation& simulation = requireSimulation();
        const bool            bOnMenu    = simulation.isDishOnMenu( pDish->_id ) == false;
        const bool            bChanged   = simulation.setDishOnMenu( pDish->_id, bOnMenu );
        SW_LOG_INFO_ID( "Restaurant.MenuToggled", "[Restaurant] dish '%#' is %# the menu now", pDish->_id.c_str(), bOnMenu ? "on" : "off" );
        return bChanged;
    }

    bool RestaurantGameModeComponent::submitHire()
    {
        if ( isStarted() == false || _phase != RestaurantPhase::Prepare )
            return false;
        RestaurantSimulation& simulation = requireSimulation();
        (void)simulation.hireStaff( hashed_string( RestaurantGameModeComponentInternal::kCookName ), StaffRole::Cook, _dailyWage );
        SW_LOG_INFO_ID( "Restaurant.StaffHired", "[Restaurant] a cook is hired: %# cooks, %# servers", simulation.countHiredStaff( StaffRole::Cook ), simulation.countHiredStaff( StaffRole::Server ) );
        return true;
    }

    bool RestaurantGameModeComponent::submitFire()
    {
        if ( isStarted() == false || _phase != RestaurantPhase::Prepare )
            return false;
        RestaurantSimulation&      simulation = requireSimulation();
        const vector<StaffMember>& listStaff  = simulation.getStaff();
        for ( int32 staffIndex = static_cast<int32>( listStaff.size() ) - 1; staffIndex >= 0; --staffIndex )
        {
            const StaffMember& staff = listStaff[static_cast<size_t>( staffIndex )];
            if ( staff._bHired == SW_FALSE )
                continue;
            if ( simulation.countHiredStaff( staff._role ) <= 1 )
                return false; // 그 역할의 마지막 직원은 내보내지 않는다 — 식당이 멈춘다
            const bool bFired = simulation.fireStaff( staffIndex );
            SW_LOG_INFO_ID( "Restaurant.StaffFired", "[Restaurant] staff %# is fired: %# cooks, %# servers", staffIndex, simulation.countHiredStaff( StaffRole::Cook ), simulation.countHiredStaff( StaffRole::Server ) );
            return bFired;
        }
        return false;
    }

    bool RestaurantGameModeComponent::submitReserve( int32 typeIndex )
    {
        const CustomerTypeDef* const pType = isStarted() && _phase == RestaurantPhase::Open ? VectorUtil::findAt( _pCatalog->getCustomerTypes(), typeIndex ) : nullptr;
        if ( pType == nullptr )
            return false;
        const optional<uint32> customerID = requireSimulation().admitCustomer( pType->_id );
        if ( customerID.has_value() )
            SW_LOG_INFO_ID( "Restaurant.Reserved", "[Restaurant] a reserved '%#' guest (#%#) arrives", pType->_id.c_str(), *customerID );
        return customerID.has_value();
    }

    bool RestaurantGameModeComponent::submitSupply( int32 ingredientIndex )
    {
        const bool                       bSupplyOpen = isStarted() && _phase == RestaurantPhase::Prepare && _supplyDay != _day;
        const CatalogKey<ItemDef>* const pIngredient = bSupplyOpen ? VectorUtil::findAt( _listIngredient, ingredientIndex ) : nullptr;
        if ( pIngredient == nullptr )
            return false;
        const int32 addedCount = requireSimulation().addIngredient( pIngredient->key(), _supplyCount, 0 );
        if ( addedCount <= 0 )
            return false; // 창고가 가득 찼다 — 오늘 받은 것으로 치지 않는다
        _supplyDay = _day;
        SW_LOG_INFO_ID( "Restaurant.Supplied", "[Restaurant] the supply gave %# '%#'", addedCount, pIngredient->c_str() );
        return true;
    }

    int32 RestaurantGameModeComponent::getFirstDishOnMenu() const
    {
        if ( isStarted() == false || _pCatalog->getDishes().empty() )
            return 0;
        return requireSimulation().isDishOnMenu( _pCatalog->getDishes().front()._id ) ? 1 : 0;
    }

    optional<int32> RestaurantGameModeComponent::findStaffCount() const
    {
        if ( _simulation.has_value() == false )
            return nullopt;
        return _simulation->countHiredStaff( StaffRole::Cook ) + _simulation->countHiredStaff( StaffRole::Server ) + _simulation->countHiredStaff( StaffRole::Cashier );
    }

    optional<int32> RestaurantGameModeComponent::findFirstBuyPrice() const
    {
        if ( isStarted() == false )
            return nullopt;
        return _simulation->getMarket().computeBuyPrice( _shop, _listIngredient.front().key() ); // 열린 판은 재료가 하나 이상이다
    }

    optional<int32> RestaurantGameModeComponent::findFirstEarliestExpiry() const
    {
        if ( isStarted() == false )
            return nullopt;
        return _simulation->getStock().findEarliestExpiry( _listIngredient.front().key() );
    }

    bool RestaurantGameModeComponent::submitNextDay()
    {
        if ( isMatchInProgress() == false || _phase != RestaurantPhase::Closed )
            return false;
        _clock.advanceToHour( static_cast<float32>( _pCatalog->getOpenHour() ) ); // 다음 날 여는 시각
        requireSimulation().advanceDay();
        _reputation->advanceDay();
        reportEvents();
        ++_day;
        _phase = RestaurantPhase::Prepare;
        return true;
    }

    bool RestaurantGameModeComponent::isDayOver() const
    {
        const RestaurantSimulation& simulation = requireSimulation();
        if ( simulation.isPastClosing() == false )
            return false;
        return ContainerUtil::containsIf( simulation.getCustomers(), []( const RestaurantCustomer& customer )
        { return customer._state != CustomerState::Paid && customer._state != CustomerState::Left; } ) == false;
    }

    void RestaurantGameModeComponent::closeDay()
    {
        RestaurantDaySummary summary;
        requireSimulation().closeDay( summary );
        _totalProfit += summary._profit;
        SW_LOG_INFO_ID( "Restaurant.DayClosed", "[Restaurant] day %#: served %#, revenue %#, profit %# (total %#)", _day, summary._served, summary._revenue, summary._profit, _totalProfit );
        _phase = RestaurantPhase::Closed;
        if ( _day < _dayCount )
        {
            getSoundQueue().queueEvent( _closeSound );
            return;
        }
        finishMatch( _targetProfit <= _totalProfit ? MatchResult::Win : MatchResult::Lose );
        if ( _targetProfit <= _totalProfit )
            SW_LOG_INFO_ID( "Restaurant.Victory", "[Restaurant] the target %# is reached", _targetProfit );
        else
            SW_LOG_INFO_ID( "Restaurant.Defeat", "[Restaurant] the target %# is not reached", _targetProfit );
    }

    void RestaurantGameModeComponent::reportEvents()
    {
        _listEvent.clear();
        requireSimulation().pollEvents( _listEvent );
        for ( const RestaurantEvent& event : _listEvent )
        {
            getSoundQueue().queueEvent( _arrEventSound[event._kind] );
            if ( event._kind == RestaurantEvent::Kind::StaffLevelUp )
                SW_LOG_INFO_ID( "Restaurant.StaffLevelUp", "[Restaurant] a '%#' reached level %#", event._id.c_str(), event._value );
            else if ( event._kind == RestaurantEvent::Kind::IngredientSpoiled )
                SW_LOG_INFO_ID( "Restaurant.IngredientSpoiled", "[Restaurant] %# '%#' spoiled", event._value, event._id.c_str() );
        }
    }

    void RestaurantGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( _phase != RestaurantPhase::Open )
            return; // 준비 · 결산은 명령이 진행한다
        requireSimulation().update( frameTime, _minutesPerSecond );
        reportEvents();
        if ( isDayOver() )
            closeDay();
    }

    void RestaurantGameModeComponent::collectExtraResult( vector<MinigameResultValue>& outListValue ) const
    {
        MinigameResultValue::addMoney( outListValue, _totalProfit );
    }

    void RestaurantGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( RestaurantGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 날 · 이익 합 · 단계 · 시계 · 지갑은 상태 칸이다(`GameModeComponent::serializeState`). 식당은 같은 카탈로그 · 설정으로 연 뒤에 읽는다(키트 계약) — 빌리는 창고 · 평판을 먼저 읽는다.
        if ( io.validateFilled( _simulation ) == false )
            return;
        const bool bBorrowed = io.optionalValue( _pantry, [this]()
        { return optional<Inventory>{
              Inventory{ *_pItemCatalog, _pantrySlotCount }
 }; } ) &&
                               io.optionalValue( _reputation, [this]()
        { return optional<ReputationState>{ ReputationState{ RestaurantGameModeComponentInternal::getReputationCatalog( _pReputationCatalog.get() ) } }; } );
        if ( bBorrowed == false )
            return;
        if ( io.isWriting() )
        {
            io.value( *_simulation );
        }
        else
        {
            RestaurantSimulation read = makeSimulation( _simulation->getCurrency() ); // 새로 지은 식당에 읽고 다 읽었을 때만 바꾼다
            io.value( read );
            if ( io.isOk() == false )
                return;
            _simulation = std::move( read );
        }
        io.end();
        io.validate( io.isWriting() || ( _day <= _dayCount && ( _phase == RestaurantPhase::Open ) == _simulation->isOpen() ) );
    }
} // namespace sw
