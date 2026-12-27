#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Component/CityBuilderGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

namespace sw
{
    CityBuilderGameModeComponent::CityBuilderGameModeComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _pCatalog{}
        , _city{}
        , _cityEventToken{}
        , _listStepEvent{}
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
        markViewChanged();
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
        markViewChanged();
        return result;
    }

    bool CityBuilderGameModeComponent::submitDemolish( const int2& tile )
    {
        if ( isStarted() == false || requireCity().demolish( tile._x, tile._y ) == false )
            return false;
        _demolishCount.add();
        markViewChanged();
        return true;
    }

    bool CityBuilderGameModeComponent::submitTradeStep()
    {
        return isStarted() && requireCity().stepTrade();
    }

    CityPlaceResult CityBuilderGameModeComponent::submitPlaceZone( const hashed_string& zoneID, const int2& tile )
    {
        if ( isStarted() == false )
            return CityPlaceResult::OutOfBounds;
        const CityPlaceResult result = requireCity().placeZone( zoneID, tile._x, tile._y );
        if ( result == CityPlaceResult::Ok )
            markViewChanged(); // 칠한 빈 칸에 구역 표시가 선다
        return result;
    }

    bool CityBuilderGameModeComponent::submitDisaster()
    {
        if ( isStarted() == false )
            return false;
        const int32 count = static_cast<int32>( _pCatalog->getDisasters().size() );
        return count > 0 && strikeDisaster( requireCity().getDisasterCount() % count );
    }

    bool CityBuilderGameModeComponent::submitDisaster( const hashed_string& disasterID )
    {
        if ( isStarted() == false )
            return false;
        const optional<int32> index = VectorUtil::findIndexBy<&CityDisasterDef::_id, int32>( _pCatalog->getDisasters(), disasterID );
        return index.has_value() && strikeDisaster( *index );
    }

    bool CityBuilderGameModeComponent::strikeDisaster( int32 index )
    {
        if ( requireCity().strikeDisaster( index ) == false )
            return false;
        markViewChanged();
        return true;
    }

    optional<int32> CityBuilderGameModeComponent::findZoneDemand( CityZoneDemand demand ) const
    {
        if ( _city.has_value() == false )
            return nullopt;
        const vector<CityZoneDef>& listZone = _pCatalog->getZones();
        for ( size_t index = 0; index < listZone.size(); ++index )
        {
            if ( listZone[index]._demand == demand )
                return _city->computeZoneDemand( static_cast<int32>( index ) );
        }
        return nullopt;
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
        if ( _city->makeEventPoller().claim( _cityEventToken ) == false )
            return false; // 이 디렉터의 표뿐이라 일어날 수 없다 — 둘째 소비자가 생기면 게이트가 어서션을 남긴다
        _listStepEvent.clear();
        _buildCount.reset();
        _demolishCount.reset();
        markViewChanged();
        return true;
    }

    void CityBuilderGameModeComponent::collectStepEvents()
    {
        _listStepEvent.clear(); // pollEvents 는 뒤에 붙인다
        requireCity().makeEventPoller().takeAll( _cityEventToken, _listStepEvent );
        bool bEvolved = false;
        for ( const CityEvent& event : _listStepEvent )
        {
            // 달 결산의 구역 개발 · 재난은 명령 없이 배치를 바꾼다 — 뷰가 다시 세운다.
            if ( event._kind == CityEvent::Kind::ZoneDeveloped || event._kind == CityEvent::Kind::Disaster )
                markViewChanged();
            bEvolved = bEvolved || event._kind == CityEvent::Kind::HouseEvolved;
        }
        if ( bEvolved )
            getSoundQueue().queueEvent( _evolvedSound ); // 한 걸음에 여럿이 올라도 소리는 한 번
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
