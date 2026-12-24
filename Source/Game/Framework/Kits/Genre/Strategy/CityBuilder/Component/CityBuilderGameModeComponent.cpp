#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Component/CityBuilderGameModeComponent.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

namespace sw
{
    CityBuilderGameModeComponent::CityBuilderGameModeComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _pCatalog{}
        , _city{}
        , _cityEventLease{}
        , _listStepEvent{}
        , _layoutRevision{ 0 }
        , _buildCount{}
        , _demolishCount{}
    {
    }

    CityBuilderGameModeComponent::~CityBuilderGameModeComponent() = default;

    CityPlaceResult CityBuilderGameModeComponent::submitPlaceRoad( const int2& tile )
    {
        if ( isStarted() == false )
            return CityPlaceResult::OutOfBounds;
        const CityPlaceResult result = requireCity().placeRoad( tile._x, tile._y );
        if ( result != CityPlaceResult::Ok )
            return result;
        _buildCount.add();
        markLayoutChanged();
        return result;
    }

    CityPlaceResult CityBuilderGameModeComponent::submitPlaceBuilding( const hashed_string& buildingID, const int2& tile )
    {
        if ( isStarted() == false )
            return CityPlaceResult::OutOfBounds;
        const CityPlaceResult result = requireCity().placeBuilding( buildingID, tile._x, tile._y );
        if ( result != CityPlaceResult::Ok )
            return result;
        _buildCount.add();
        markLayoutChanged();
        return result;
    }

    bool CityBuilderGameModeComponent::submitDemolish( const int2& tile )
    {
        if ( isStarted() == false || requireCity().demolish( tile._x, tile._y ) == false )
            return false;
        _demolishCount.add();
        markLayoutChanged();
        return true;
    }

    bool CityBuilderGameModeComponent::submitTradeStep()
    {
        return isStarted() && requireCity().stepTrade();
    }

    bool CityBuilderGameModeComponent::submitTimeInput( GameSpeedCommand command )
    {
        return _speed.submitCommand( isStarted(), command );
    }

    optional<int64> CityBuilderGameModeComponent::findMoney() const
    {
        const Wallet* const pCityWallet = findCityWallet();
        if ( pCityWallet == nullptr || _city.has_value() == false )
            return nullopt;
        return pCityWallet->getBalance( _city->getCurrency() );
    }

    void CityBuilderGameModeComponent::logStatus() const
    {
        constexpr float32     kPercent = constant::ratio::kPercent<float32>;
        const CitySimulation& city     = requireCity();
        SW_LOG_INFO_ID( "City.Status", "[City] pop %# · money $%# · workers %#/%# · avg house level %# · culture %#%% · fertility %#%%", city.getPopulation(),
                        findMoney().value_or( 0 ), city.getEmployed(), city.getWorkforce(), city.computeAverageHouseLevel(),
                        static_cast<int32>( city.computeCultureCoverage() * kPercent ), static_cast<int32>( city.getFloodFertility() * kPercent ) );
    }

    bool CityBuilderGameModeComponent::acquireCatalog()
    {
        _city.reset();                                                                          // 다시 여는 판이 앞 판의 도시를 쥐지 않게 먼저 비운다. 열지 못하면 열리지 않은 채로 남는다
        return acquireRequired( _cityDataPath, _pCatalog ) && _speed.initialize( _speedRange ); // 까닭은 남았다
    }

    bool CityBuilderGameModeComponent::beginCity( CitySimulation&& city )
    {
        _city.emplace( std::move( city ) );
        if ( _city->acquireEventPoller().claim( _cityEventLease ) == false )
            return false; // 이 디렉터의 표뿐이라 일어날 수 없다 — 둘째 소비자가 생기면 게이트가 어서션을 남긴다
        _listStepEvent.clear();
        _buildCount.reset();
        _demolishCount.reset();
        markLayoutChanged();
        return true;
    }

    void CityBuilderGameModeComponent::collectStepEvents()
    {
        _listStepEvent.clear(); // pollEvents 는 뒤에 붙인다
        requireCity().acquireEventPoller().moveAllTo( _cityEventLease, _listStepEvent );
    }

    void CityBuilderGameModeComponent::settleMonths( CitySimulation& city, const vector<WorldClockEvent>& listClockEvent )
    {
        for ( size_t index = 0; index < listClockEvent.size(); ++index )
        {
            if ( listClockEvent[index]._kind != WorldClockEvent::Kind::DayChanged )
                continue;
            bool bNewYear = false;
            for ( size_t next = index + 1; next < listClockEvent.size() && listClockEvent[next]._kind != WorldClockEvent::Kind::DayChanged; ++next )
            {
                bNewYear = bNewYear || listClockEvent[next]._kind == WorldClockEvent::Kind::YearChanged;
            }
            city.settleMonth( bNewYear );
        }
    }
} // namespace sw
