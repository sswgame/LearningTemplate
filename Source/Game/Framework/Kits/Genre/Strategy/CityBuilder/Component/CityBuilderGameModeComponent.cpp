#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Component/CityBuilderGameModeComponent.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

namespace sw
{
    namespace
    {
        struct CityBuilderGameModeComponentInternal
        {
            static constexpr float32 kPercent = 100.0f; ///< 비율 → 백분율(로그)
        };
    } // namespace
} // namespace sw

namespace sw
{
    CityBuilderGameModeComponent::CityBuilderGameModeComponent()
        : _pCatalog{}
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
        const CityPlaceResult result = _city.placeRoad( tile._x, tile._y );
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
        const CityPlaceResult result = _city.placeBuilding( buildingID, tile._x, tile._y );
        if ( result != CityPlaceResult::Ok )
            return result;
        _buildCount.add();
        markLayoutChanged();
        return result;
    }

    bool CityBuilderGameModeComponent::submitDemolish( const int2& tile )
    {
        if ( isStarted() == false || _city.demolish( tile._x, tile._y ) == false )
            return false;
        _demolishCount.add();
        markLayoutChanged();
        return true;
    }

    bool CityBuilderGameModeComponent::submitTimeInput( GameSpeedCommand command )
    {
        if ( isStarted() == false )
            return false;
        _speed.applyCommand( command );
        return true;
    }

    optional<int64> CityBuilderGameModeComponent::findMoney() const
    {
        const Wallet* const pCityWallet = findCityWallet();
        if ( pCityWallet == nullptr )
            return nullopt;
        return pCityWallet->getBalance( _city.getCurrency() );
    }

    void CityBuilderGameModeComponent::logStatus() const
    {
        constexpr float32                    kPercent    = CityBuilderGameModeComponentInternal::kPercent;
        [[maybe_unused]] const Wallet* const pCityWallet = findCityWallet();
        SW_LOG_INFO_ID( "City.Status", "[City] pop %# · money $%# · workers %#/%# · avg house level %# · culture %#%% · fertility %#%%", _city.getPopulation(),
                        pCityWallet != nullptr ? pCityWallet->getBalance( _city.getCurrency() ) : 0, _city.getEmployed(), _city.getWorkforce(), _city.computeAverageHouseLevel(),
                        static_cast<int32>( _city.computeCultureCoverage() * kPercent ), static_cast<int32>( _city.getFloodFertility() * kPercent ) );
    }

    bool CityBuilderGameModeComponent::acquireCatalog()
    {
        return acquireRequired( _cityDataPath, _pCatalog ) && _speed.initialize( _speedRange ); // 까닭은 남았다
    }

    bool CityBuilderGameModeComponent::beginCity()
    {
        if ( _city.claimEvents( _cityEventLease ) == false )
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
        _city.pollEvents( _cityEventLease, _listStepEvent );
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
