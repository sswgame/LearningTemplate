#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/CitySimulation.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/GridTopologyIO.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        struct CitySimulationInternal
        {
            static constexpr float32 kMaxFrameCatchUp     = 5.0f; ///< 빨리 감기에서도 한 프레임에 따라잡는 모의 시간의 끝(초)
            static constexpr int32   kDistanceScoreWeight = 100;
            static constexpr int32   kRowScoreWeight      = 10;

            static constexpr uint32 kMinTileStateBytes     = 13; ///< 칸 하나의 최소 바이트 — 건물(4) + 도로 번호(4) + 매력(2) + 지형(1) + 도로(1) + 구역(1)
            static constexpr uint32 kMinBuildingStateBytes = 40; ///< 건물 하나의 상태가 최소한 차지하는 바이트 수(개수 상한 계산용)
            static constexpr uint32 kMinWalkerStateBytes   = 56; ///< 일꾼 하나의 상태가 최소한 차지하는 바이트 수(개수 상한 계산용)

            /** @brief 노동을 나누는 순서입니다. 물, 식량 사슬, 나머지 순이며 값이 작을수록 먼저입니다. */
            static int32 computeLaborPriority( const CityCatalog& catalog, const CityBuildingDef& def )
            {
                if ( def._type == CityBuildingType::Service && catalog.getServiceRows()[static_cast<size_t>( def._serviceIndex )]._bLaborFirst )
                    return 0;
                const bool bStorageLikeBuilding = def._type == CityBuildingType::Producer || def._type == CityBuildingType::Storage || def._type == CityBuildingType::Market;
                if ( bStorageLikeBuilding )
                    return 1;
                return 2;
            }

            /** @brief 저장된 행 id 목록을 지금 카탈로그의 행 번호로 옮긴 표입니다(없는 행은 -1). 쓸 때는 지금 행을 그대로 쓴다. */
            template <typename TDef>
            static vector<int32> serializeRows( StateIO& io, const vector<TDef>& listDef )
            {
                vector<hashed_string> listID;
                for ( const TDef& def : listDef )
                {
                    listID.push_back( def._id );
                }
                io.list( listID, sizeof( uint32 ), [&io]( hashed_string& id )
                { io.value( id ); } );
                vector<int32> listIndex;
                for ( const hashed_string& id : listID )
                {
                    const optional<size_t> index = VectorUtil::findIndexBy<&TDef::_id>( listDef, id );
                    listIndex.push_back( index.has_value() ? static_cast<int32>( *index ) : constant::InvalidIndex::kInt32 );
                }
                return listIndex;
            }

            static int32 computeChebyshevDistance( const int2& tile, const int2& origin, int32 size )
            {
                const int32 dx = tile._x < origin._x ? origin._x - tile._x : ( tile._x >= origin._x + size ? tile._x - ( origin._x + size - 1 ) : 0 );
                const int32 dy = tile._y < origin._y ? origin._y - tile._y : ( tile._y >= origin._y + size ? tile._y - ( origin._y + size - 1 ) : 0 );
                return MathUtil::max( dx, dy );
            }

            /** @brief 한 사람 더 받으려는 집이 바라는 물자 재고를 반환합니다(두 달치). */
            static int32 computeStockTarget( int32 population, int32 goodsPerFourPeople )
            {
                return MathUtil::max( 2, ( population + 3 ) / 4 * goodsPerFourPeople * 2 );
            }

            /**
             * @brief 읽은 건물 하나를 봅니다. 살아 있는 건물은 정의를 바로 찌르고(`storage._pDef->_type`), 발밑을 격자 번호로 바로 바꾼다(`demolish`) — 정의가 없거나 격자 밖이면 범위 밖이다.
             */
            [[nodiscard]] static bool isBuildingValid( const CitySimulation::Building& building, const CityCatalog& catalog, const GridTopology& topology )
            {
                if ( building._bAlive > SW_TRUE )
                    return false;
                if ( building._bAlive == SW_FALSE )
                    return true;
                if ( building._pDef == nullptr )
                    return false;
                const CityBuildingDef& def         = *building._pDef;
                const bool             bPlaceValid = topology.isRectInside( building._origin, int2{ def._size, def._size } ) && ( building.hasRoadAccess() ? topology.isInside( building._accessTile ) : building._accessTile == int2{ constant::InvalidIndex::kInt32, constant::InvalidIndex::kInt32 } );
                const bool             bTimeValid  = 0.0f <= building._productionProgress && 0.0f <= building._evolveTimer && 0.0f <= building._devolveTimer; // 간격 시계(Countdown)는 늦음을 음수로 싣는다
                const bool             bJobValid   = 0.0f <= building._efficiency && building._efficiency <= 1.0f && 0 <= building._assignedWorkers && building._assignedWorkers <= def._workers && 0 <= building._activeWalkerCount;
                const int32            levelCount  = static_cast<int32>( catalog.getHouseLevels().size() );
                const bool             bHouseValid = building.isHouse() ? 0 <= building._level && ( building._level == 0 || building._level < levelCount ) && 0 <= building._population : building._level == 0 && building._population == 0;
                return bPlaceValid && bTimeValid && bJobValid && bHouseValid;
            }

            /** @brief 읽은 타일과 건물이 서로 맞는지 봅니다. 타일의 번호는 건물 목록을 바로 찌르고, 살아 있는 건물의 발밑은 모두 그 건물을 가리킵니다. */
            [[nodiscard]] static bool isEveryTileValid( const vector<CitySimulation::Tile>& listTile, const vector<CitySimulation::Building>& listBuilding, const GridTopology& topology )
            {
                const int32 buildingCount = static_cast<int32>( listBuilding.size() );
                for ( const CitySimulation::Tile& tile : listTile )
                {
                    const bool bIndexValid = constant::InvalidIndex::kInt32 <= tile._buildingIndex && tile._buildingIndex < buildingCount && ( tile._buildingIndex < 0 || listBuilding[static_cast<size_t>( tile._buildingIndex )]._bAlive != SW_FALSE );
                    // 도로 위에는 건물을 짓지 못한다(`placeBuilding`).
                    const bool bComponentValid = constant::InvalidIndex::kInt32 <= tile._roadComponent && tile._roadComponent < static_cast<int32>( listTile.size() ); // 조각 수만큼 공급망 표를 잡는다
                    const bool bRoadValid      = tile._bRoad <= SW_TRUE && bComponentValid && ( tile._bRoad == SW_FALSE || tile._buildingIndex < 0 );
                    if ( bIndexValid == false || bRoadValid == false )
                        return false;
                }
                int32 footprintSum = 0;
                for ( int32 buildingIndex = 0; buildingIndex < buildingCount; ++buildingIndex )
                {
                    const CitySimulation::Building& building = listBuilding[static_cast<size_t>( buildingIndex )];
                    if ( building._bAlive == SW_FALSE )
                        continue;
                    const int32 size           = building._pDef->_size;
                    const auto  isOwnFootprint = [&]( int32 cellX, int32 cellY )
                    { return listTile[topology.toOffset( cellX, cellY )]._buildingIndex == buildingIndex; };
                    if ( GridTopology::isEveryCellInRect( building._origin, int2{ size, size }, isOwnFootprint ) == false )
                        return false;
                    footprintSum += size * size;
                }
                // 발밑이 모두 맞고 건물을 가리키는 타일 수가 발밑의 합이면, 남의 발밑 밖에서 건물을 가리키는 타일은 없다.
                const int32 occupiedCount = ContainerUtil::countIf( listTile, []( const CitySimulation::Tile& tile )
                { return tile._buildingIndex >= 0; } );
                return occupiedCount == footprintSum;
            }

            /**
             * @brief 읽은 일꾼 하나를 봅니다. 살아 있는 일꾼의 집과 목적지는 살아 있는 건물이다(`demolish` 가 함께 지운다). 집은 `startReturn` 이 바로 찌른다.
             * @details 진행은 걸음마다 1 을 빼 1 아래이다. 터무니없는 값은 `updateWalkers` 의 고리가 끝나지 않는다(1e30 - 1 == 1e30).
             */
            [[nodiscard]] static bool isWalkerValid( const CityWalker& walker, const vector<CitySimulation::Building>& listBuilding, const GridTopology& topology )
            {
                if ( walker._bAlive == SW_FALSE )
                    return true;
                const bool bHomeAlive       = walker._homeBuilding >= 0 && listBuilding[static_cast<size_t>( walker._homeBuilding )]._bAlive != SW_FALSE;
                const bool bTargetAlive     = walker._targetBuilding < 0 || listBuilding[static_cast<size_t>( walker._targetBuilding )]._bAlive != SW_FALSE;
                const bool bTilesValid      = topology.isInside( walker._tile ) && topology.isInside( walker._nextTile ) && ( walker._previousTile == int2{ constant::InvalidIndex::kInt32, constant::InvalidIndex::kInt32 } || topology.isInside( walker._previousTile ) );
                const bool bLinksValid      = bHomeAlive && bTargetAlive && bTilesValid;
                const bool bProgressInvalid = walker._progress < 0.0f || 1.0f <= walker._progress;
                if ( bLinksValid == false || bProgressInvalid )
                    return false;
                for ( const int2& tile : walker._listPath )
                {
                    if ( topology.isInside( tile ) == false )
                        return false;
                }
                for ( const int2& tile : walker._listVisited )
                {
                    if ( topology.isInside( tile ) == false )
                        return false;
                }
                return true;
            }
        };
    } // namespace

    CitySimulation::CitySimulation( const CityCatalog& catalog, int32 width, int32 height, Wallet& wallet )
        : _listTile{}
        , _listBuilding{}
        , _listWalker{}
        , _eventBuffer{}
        , _roadSearch{}
        , _pCatalog{ &catalog }
        , _pWallet{ &wallet }
        , _settings{ catalog.getRules() }
        , _floodFertility{ _settings._floodFertilityStart }
        , _topology{ width, height }
        , _land{}
        , _bDesirabilityDirty{ SW_TRUE }
    {
        _listTile.assign( static_cast<size_t>( _topology.getCellCount() ), Tile{} );
        _stepTimer = FixedStepTimer( _settings._fixedStep, CitySimulationInternal::kMaxFrameCatchUp );
        _random.setSeed( _settings._randomSeed );
        _disasterRandom.setSeed( _settings._randomSeed + 1u );
    }

    optional<CitySimulation> CitySimulation::make( const CityCatalog& catalog, int32 width, int32 height, Wallet& wallet )
    {
        if ( width < 1 || height < 1 )
        {
            SW_LOG_ERROR_ID( "CitySimulation.CitySimulationRefusedMapSize", "CitySimulation: refused map size %#x%# (needs >= 1 in both)", width, height );
            return nullopt;
        }
        if ( ConfigRangeUtil::validateRanges( catalog.getRules(), "CitySimulation" ) == false )
            return nullopt;
        optional<CitySimulation> city;
        city.emplace( CitySimulation( catalog, width, height, wallet ) );
        return city;
    }

    optional<int32> CitySimulation::findTerrainIndex( const hashed_string& id ) const
    {
        return _pCatalog->findTerrainIndex( id );
    }

    bool CitySimulation::isTerrainBlocked( const Tile& tile ) const
    {
        return _pCatalog->getTerrainRows()[tile._terrain]._bBlocked;
    }

    void CitySimulation::setTerrain( int32 x, int32 y, int32 terrainIndex )
    {
        const optional<size_t> tileIndex = _topology.findOffset( x, y );
        if ( tileIndex.has_value() == false )
            return;
        SW_ASSERT( 0 <= terrainIndex && static_cast<size_t>( terrainIndex ) < _pCatalog->getTerrainRows().size() );
        _listTile[*tileIndex]._terrain = static_cast<uint8>( terrainIndex );
    }

    const CitySimulation::Tile* CitySimulation::findTile( int32 x, int32 y ) const
    {
        const optional<size_t> tileIndex = _topology.findOffset( x, y );
        return tileIndex.has_value() ? &_listTile[*tileIndex] : nullptr;
    }

    const CitySimulation::Building* CitySimulation::findBuildingAt( int32 x, int32 y ) const
    {
        const Tile* pTile = findTile( x, y );
        return pTile != nullptr && pTile->_buildingIndex >= 0 ? &_listBuilding[static_cast<size_t>( pTile->_buildingIndex )] : nullptr;
    }

    bool CitySimulation::isRoad( int32 x, int32 y ) const
    {
        const Tile* pTile = findTile( x, y );
        return pTile != nullptr && pTile->_bRoad != SW_FALSE;
    }

    int32 CitySimulation::getRoadComponent( const int2& tile ) const
    {
        const Tile* pTile = findTile( tile._x, tile._y );
        return pTile != nullptr ? pTile->_roadComponent : constant::InvalidIndex::kInt32;
    }

    // ------------------------------------------------------------------------------
    // 건설
    // ------------------------------------------------------------------------------
    void CitySimulation::claimLand( LandRegistry& land, const int2& origin )
    {
        _land.link( land, origin, hashed_string( "CityBuilder" ) );
    }

    CityPlaceResult CitySimulation::placeRoad( int32 x, int32 y )
    {
        const optional<size_t> tileIndex = _topology.findOffset( x, y );
        if ( tileIndex.has_value() == false )
            return CityPlaceResult::OutOfBounds;
        Tile&      tile          = _listTile[*tileIndex];
        const bool bTileOccupied = tile._bRoad != SW_FALSE || tile._buildingIndex >= 0 || _land.isUsable( x, y ) == false;
        if ( bTileOccupied )
            return CityPlaceResult::Occupied;
        if ( isTerrainBlocked( tile ) )
            return CityPlaceResult::BadTerrain;
        if ( _pWallet->trySpend( _settings._currency, _pCatalog->getRoadCost() ) == false )
            return CityPlaceResult::NotEnoughMoney;
        (void)_land.claimRect( x, y, x, y, LandTraversal::Walkable ); // 위에서 이미 확인했다
        tile._bRoad  = SW_TRUE;
        _bRoadsDirty = SW_TRUE;
        return CityPlaceResult::Ok;
    }

    int32 CitySimulation::placeRoadLine( const int2& from, const int2& to )
    {
        int32 placedCount = 0;
        int2  cursor      = from;
        placedCount += placeRoad( cursor._x, cursor._y ) == CityPlaceResult::Ok ? 1 : 0;
        while ( cursor._x != to._x )
        {
            cursor._x += to._x > cursor._x ? 1 : -1;
            placedCount += placeRoad( cursor._x, cursor._y ) == CityPlaceResult::Ok ? 1 : 0;
        }
        while ( cursor._y != to._y )
        {
            cursor._y += to._y > cursor._y ? 1 : -1;
            placedCount += placeRoad( cursor._x, cursor._y ) == CityPlaceResult::Ok ? 1 : 0;
        }
        return placedCount;
    }

    CityPlaceResult CitySimulation::placeBuilding( const hashed_string& buildingID, int32 x, int32 y )
    {
        const CityBuildingDef* pDef = _pCatalog->findBuilding( buildingID );
        if ( pDef == nullptr )
            return CityPlaceResult::UnknownBuilding;
        // 범위를 먼저 확인한다. 발밑 일부만 맵 밖이어도 "땅이 나쁘다" 가 아니라 "범위 밖" 으로 처리한다.
        const CityPlaceResult checked = validateFootprint( *pDef, x, y );
        if ( checked != CityPlaceResult::Ok )
            return checked;
        if ( _pWallet->trySpend( _settings._currency, pDef->_cost ) == false )
            return CityPlaceResult::NotEnoughMoney;
        (void)occupy( *pDef, x, y );
        return CityPlaceResult::Ok;
    }

    CityPlaceResult CitySimulation::validateFootprint( const CityBuildingDef& def, int32 x, int32 y ) const
    {
        if ( _topology.isRectInside( int2{ x, y }, int2{ def._size, def._size } ) == false )
            return CityPlaceResult::OutOfBounds;
        for ( int32 dy = 0; dy < def._size; ++dy )
        {
            for ( int32 dx = 0; dx < def._size; ++dx )
            {
                const Tile* pTile              = findTile( x + dx, y + dy );
                const bool  bFootprintOccupied = pTile->_bRoad != SW_FALSE || pTile->_buildingIndex >= 0 || _land.isUsable( x + dx, y + dy ) == false;
                if ( bFootprintOccupied )
                    return CityPlaceResult::Occupied;
                if ( isTerrainBlocked( *pTile ) )
                    return CityPlaceResult::BadTerrain;
                if ( def.needsTerrain() && pTile->_terrain != def._terrainIndex )
                    return CityPlaceResult::BadTerrain;
            }
        }
        return CityPlaceResult::Ok;
    }

    int32 CitySimulation::occupy( const CityBuildingDef& def, int32 x, int32 y )
    {
        (void)_land.claimRect( x, y, x + def._size - 1, y + def._size - 1, LandTraversal::Blocking ); // 부르는 쪽이 타일마다 확인했다

        // 허문 슬롯을 다시 쓴다. 타일이 가리키는 번호가 바뀌지 않도록 목록에서 지우지 않는다.
        const int32 index = VectorUtil::findIndexBy<&Building::_bAlive, int32>( _listBuilding, SW_FALSE ).value_or( static_cast<int32>( _listBuilding.size() ) );
        if ( index == static_cast<int32>( _listBuilding.size() ) )
            _listBuilding.push_back( Building{} );
        Building& building = _listBuilding[static_cast<size_t>( index )];
        building           = Building{};
        building._pDef     = &def;
        building._origin   = int2{ x, y };
        building._walkerTimer.start( def._walkerInterval ); // 첫 일꾼 · 첫 이민도 한 간격 뒤다
        building._immigrationTimer.start( _settings._immigrationInterval );
        building._listLastServed.assign( _pCatalog->getServiceRows().size(), nullopt );
        GridTopology::forEachCellInRect( building._origin, int2{ def._size, def._size }, [&]( int32 cellX, int32 cellY )
        { _listTile[_topology.toOffset( cellX, cellY )]._buildingIndex = index; } );
        refreshAccess( building );
        _bDesirabilityDirty = SW_TRUE;
        return index;
    }

    // ------------------------------------------------------------------------------
    // 구역
    // ------------------------------------------------------------------------------
    CityPlaceResult CitySimulation::placeZone( const hashed_string& zoneID, int32 x, int32 y )
    {
        const optional<int32> zoneIndex = _pCatalog->findZoneIndex( zoneID );
        if ( zoneIndex.has_value() == false )
            return CityPlaceResult::UnknownBuilding;
        const optional<size_t> tileIndex = _topology.findOffset( x, y );
        if ( tileIndex.has_value() == false )
            return CityPlaceResult::OutOfBounds;
        Tile&       tile      = _listTile[*tileIndex];
        const uint8 zoneValue = static_cast<uint8>( *zoneIndex + 1 );
        const bool  bOccupied = tile._bRoad != SW_FALSE || tile._buildingIndex >= 0 || tile._zone == zoneValue || _land.isUsable( x, y ) == false;
        if ( bOccupied )
            return CityPlaceResult::Occupied;
        if ( isTerrainBlocked( tile ) )
            return CityPlaceResult::BadTerrain;
        if ( _pWallet->trySpend( _settings._currency, _pCatalog->getZones()[static_cast<size_t>( *zoneIndex )]._cost ) == false )
            return CityPlaceResult::NotEnoughMoney;
        tile._zone = zoneValue;
        return CityPlaceResult::Ok;
    }

    int32 CitySimulation::getZonedTileCount() const
    {
        return ContainerUtil::countIf( _listTile, []( const Tile& tile )
        { return tile._zone != 0; } );
    }

    int32 CitySimulation::computeJobCount() const
    {
        int32 jobs = 0;
        for ( const Building& building : _listBuilding )
        {
            jobs += building._bAlive != SW_FALSE && building.isHouse() == false ? building._pDef->_workers : 0;
        }
        return jobs;
    }

    int32 CitySimulation::computeZoneDemand( int32 zoneIndex ) const
    {
        const CityZoneDef& zone      = _pCatalog->getZones()[static_cast<size_t>( zoneIndex )];
        const int32        workforce = static_cast<int32>( static_cast<float32>( getPopulation() ) * _settings._workerRatio );
        switch ( zone._demand )
        {
            case CityZoneDemand::Residential:
            {
                return computeJobCount() + zone._baseDemand - workforce;
            }
            case CityZoneDemand::Commercial:
            {
                int32 count = 0;
                for ( const Building& building : _listBuilding )
                {
                    count += building._bAlive != SW_FALSE && building._pDef->_id == zone._building ? 1 : 0;
                }
                return getPopulation() + zone._baseDemand - count * zone._perBuilding;
            }
            case CityZoneDemand::Industrial:
            {
                return workforce + zone._baseDemand - computeJobCount();
            }
        }
        return 0;
    }

    void CitySimulation::developZones()
    {
        const vector<CityZoneDef>& listZone = _pCatalog->getZones();
        for ( size_t zoneIndex = 0; zoneIndex < listZone.size(); ++zoneIndex )
        {
            if ( computeZoneDemand( static_cast<int32>( zoneIndex ) ) <= 0 )
                continue;
            const CityBuildingDef& def       = *_pCatalog->findBuilding( listZone[zoneIndex]._building ); // 카탈로그 로드가 있는 건물인지 보았다
            const uint8            zoneValue = static_cast<uint8>( zoneIndex + 1 );
            bool                   bBuilt    = false;
            for ( int32 y = 0; y < _topology._height && bBuilt == false; ++y )
            {
                for ( int32 x = 0; x < _topology._width && bBuilt == false; ++x )
                {
                    if ( _listTile[_topology.toOffset( x, y )]._zone != zoneValue )
                        continue; // 칠하지 않은 칸이 거의 다라 먼저 거른다
                    if ( validateFootprint( def, x, y ) != CityPlaceResult::Ok )
                        continue;
                    const auto isZoned = [this, zoneValue]( int32 cellX, int32 cellY )
                    { return _listTile[_topology.toOffset( cellX, cellY )]._zone == zoneValue; };
                    Building probe;
                    probe._pDef   = &def;
                    probe._origin = int2{ x, y };
                    refreshAccess( probe );
                    const bool bEligible = GridTopology::isEveryCellInRect( probe._origin, int2{ def._size, def._size }, isZoned ) && probe.hasRoadAccess();
                    if ( bEligible == false )
                        continue;
                    _eventBuffer.push( CityEvent{ static_cast<int32>( zoneIndex ), occupy( def, x, y ), CityEvent::Type::ZoneDeveloped } );
                    bBuilt = true;
                }
            }
        }
    }

    // ------------------------------------------------------------------------------
    // 공급망
    // ------------------------------------------------------------------------------
    void CitySimulation::computeUtilities()
    {
        const vector<CityUtilityDef>& listUtility  = _pCatalog->getUtilities();
        const size_t                  utilityCount = listUtility.size();
        _utilityShortageCount                      = 0;
        _listUtilityOk.clear();
        if ( utilityCount == 0 )
            return;
        vector<float32>& listSupply = _listUtilitySupply;
        vector<float32>& listDemand = _listUtilityDemand;
        listSupply.assign( static_cast<size_t>( _roadComponentCount ) * utilityCount, 0.0f );
        listDemand.assign( listSupply.size(), 0.0f );
        for ( const Building& building : _listBuilding )
        {
            const int32 component = building._bAlive != SW_FALSE ? getRoadComponent( building._accessTile ) : constant::InvalidIndex::kInt32;
            if ( component < 0 )
                continue;
            const size_t first = static_cast<size_t>( component ) * utilityCount;
            if ( building.isHouse() )
            {
                for ( size_t utility = 0; utility < utilityCount; ++utility )
                {
                    listDemand[first + utility] += static_cast<float32>( building._population ) * listUtility[utility]._perPerson;
                }
            }
            else if ( building._pDef->_utilityIndex >= 0 && building._efficiency > 0.0f )
            {
                listSupply[first + static_cast<size_t>( building._pDef->_utilityIndex )] += static_cast<float32>( building._pDef->_supply ) * building._efficiency;
            }
        }
        _listUtilityOk.assign( listSupply.size(), SW_FALSE );
        for ( size_t index = 0; index < listSupply.size(); ++index )
        {
            const bool bOk        = listSupply[index] > 0.0f && listSupply[index] >= listDemand[index];
            _listUtilityOk[index] = bOk ? SW_TRUE : SW_FALSE;
            _utilityShortageCount += bOk == false && listDemand[index] > 0.0f ? 1 : 0;
        }
    }

    bool CitySimulation::isHouseSupplied( const Building& house, int32 utilityIndex ) const
    {
        const int32 component = getRoadComponent( house._accessTile );
        if ( component < 0 )
            return false;
        const size_t index = static_cast<size_t>( component ) * _pCatalog->getUtilities().size() + static_cast<size_t>( utilityIndex );
        return index < _listUtilityOk.size() && _listUtilityOk[index] != SW_FALSE;
    }

    // ------------------------------------------------------------------------------
    // 재난
    // ------------------------------------------------------------------------------
    void CitySimulation::rollDisasters()
    {
        const vector<CityDisasterDef>& listDisaster = _pCatalog->getDisasters();
        for ( size_t index = 0; index < listDisaster.size(); ++index )
        {
            const CityDisasterDef& disaster = listDisaster[index];
            const bool             bArmed   = disaster._monthlyChance > 0.0f && getPopulation() >= disaster._minPopulation;
            if ( bArmed && _disasterRandom.nextRange( 0.0f, 1.0f ) < disaster._monthlyChance )
                (void)strikeDisaster( static_cast<int32>( index ) );
        }
    }

    bool CitySimulation::strikeDisaster( int32 disasterIndex )
    {
        const CityDisasterDef* const pDisaster = VectorUtil::findAt( _pCatalog->getDisasters(), disasterIndex );
        if ( pDisaster == nullptr )
            return false;
        vector<int32> listTarget;
        for ( int32 index = 0; index < static_cast<int32>( _listBuilding.size() ); ++index )
        {
            if ( _listBuilding[static_cast<size_t>( index )]._bAlive != SW_FALSE )
                listTarget.push_back( index );
        }
        if ( listTarget.empty() )
            return false;
        const int32 center     = listTarget[static_cast<size_t>( _disasterRandom.nextInt( 0, static_cast<int32>( listTarget.size() ) - 1 ) )];
        const int2  origin     = _listBuilding[static_cast<size_t>( center )]._origin;
        const int32 size       = _listBuilding[static_cast<size_t>( center )]._pDef->_size;
        int32       casualties = 0;
        for ( const int32 index : listTarget )
        {
            Building&  building   = _listBuilding[static_cast<size_t>( index )];
            const bool bSpared    = CitySimulationInternal::computeChebyshevDistance( building._origin, origin, size ) > pDisaster->_radius;
            const bool bProtected = building.isHouse() && isHouseServed( building, pDisaster->_preventedServiceIndex );
            if ( bSpared || bProtected )
                continue;
            const int32 lost = MathUtil::min( building._population, static_cast<int32>( MathUtil::ceil( static_cast<float32>( building._population ) * pDisaster->_casualtyRatio ) ) );
            building._population -= lost;
            casualties += lost;
            if ( pDisaster->_bDestroys )
            {
                casualties += building._population; // 무너진 집에 남은 사람도 잃는다
                (void)demolish( building._origin._x, building._origin._y );
            }
        }
        ++_disasterCount;
        _casualtyCount += casualties;
        _eventBuffer.push( CityEvent{ casualties, center, CityEvent::Type::Disaster } );
        return true;
    }

    bool CitySimulation::demolish( int32 x, int32 y )
    {
        const optional<size_t> tileIndex = _topology.findOffset( x, y );
        if ( tileIndex.has_value() == false )
            return false;
        Tile& tile = _listTile[*tileIndex];
        if ( tile._bRoad != SW_FALSE )
        {
            tile._bRoad  = SW_FALSE;
            _bRoadsDirty = SW_TRUE;
            _land.releaseRect( x, y, x, y );
            return true;
        }
        if ( tile._buildingIndex < 0 )
        {
            const bool bZoned = tile._zone != 0;
            tile._zone        = 0;
            return bZoned;
        }
        const int32 index    = tile._buildingIndex;
        Building&   building = _listBuilding[static_cast<size_t>( index )];
        GridTopology::forEachCellInRect( building._origin, int2{ building._pDef->_size, building._pDef->_size },
                                         [this]( int32 cellX, int32 cellY )
        { _listTile[_topology.toOffset( cellX, cellY )]._buildingIndex = constant::InvalidIndex::kInt32; } );
        _land.releaseRect( building._origin._x, building._origin._y, building._origin._x + building._pDef->_size - 1, building._origin._y + building._pDef->_size - 1 );
        building._bAlive     = SW_FALSE;
        building._population = 0;
        // 집의 일꾼 수도 함께 내린다. 허문 창고로 가던 수레만 지우면 생산자가 수레가 아직 길에 있다고 보고 다시는 내보내지 않는다.
        for ( CityWalker& walker : _listWalker )
        {
            if ( walker._homeBuilding == index || walker._targetBuilding == index )
                removeWalker( walker );
        }
        _bDesirabilityDirty = SW_TRUE;
        return true;
    }

    void CitySimulation::refreshAccess( Building& building ) const
    {
        // 둘레 한 셀 안의 도로를 찾는다(대각선은 제외). 집은 파라오처럼 두 셀 안이면 된다.
        building._accessTile  = int2{ constant::InvalidIndex::kInt32, constant::InvalidIndex::kInt32 };
        const int32 size      = building._pDef->_size;
        const int32 reach     = building.isHouse() ? 2 : 1;
        int32       bestScore = 1 << 30;
        for ( int32 y = building._origin._y - reach; y < building._origin._y + size + reach; ++y )
        {
            for ( int32 x = building._origin._x - reach; x < building._origin._x + size + reach; ++x )
            {
                if ( isRoad( x, y ) == false )
                    continue;
                const bool bInsideX     = building._origin._x <= x && x < building._origin._x + size;
                const bool bInsideY     = building._origin._y <= y && y < building._origin._y + size;
                const bool bNotEntrance = building.isHouse() == false && bInsideX == false && bInsideY == false;
                if ( bNotEntrance )
                    continue; // 대각선 모서리는 입구가 아니다
                const int32 score = CitySimulationInternal::computeChebyshevDistance( int2{ x, y }, building._origin, size ) * CitySimulationInternal::kDistanceScoreWeight + y * CitySimulationInternal::kRowScoreWeight + x;
                if ( score < bestScore )
                {
                    bestScore            = score;
                    building._accessTile = int2{ x, y };
                }
            }
        }
    }

    void CitySimulation::computeRoadComponents()
    {
        for ( Tile& tile : _listTile )
        {
            tile._roadComponent = constant::InvalidIndex::kInt32;
        }
        // 도로 조각마다 너비 우선 탐색을 한다. 큐는 길 찾기와 같은 재사용 스크래치를 쓰고, 조각 번호가 타일의 "봤다" 표시를 겸한다.
        int32 component = 0;
        for ( int32 y = 0; y < _topology._height; ++y )
        {
            for ( int32 x = 0; x < _topology._width; ++x )
            {
                Tile& seed = _listTile[static_cast<size_t>( _topology.toIndex( x, y ) )];
                if ( seed._bRoad == SW_FALSE || seed._roadComponent >= 0 )
                    continue;
                seed._roadComponent = component;
                _roadSearch.begin( _topology.getCellCount() );
                _roadSearch.visit( _topology.toIndex( x, y ), constant::InvalidIndex::kInt32 );
                while ( _roadSearch.hasNext() )
                {
                    const int32 index = _roadSearch.popNext();
                    const int2  tile  = _topology.toCell( index );
                    for ( int32 direction = 0; direction < GridTopology::kOrthogonalCount; ++direction )
                    {
                        const int2 next = GridTopology::getNeighbor( tile, direction );
                        if ( isRoad( next._x, next._y ) == false )
                            continue;
                        Tile& nextTile = _listTile[static_cast<size_t>( _topology.toIndex( next ) )];
                        if ( nextTile._roadComponent >= 0 )
                            continue;
                        nextTile._roadComponent = component;
                        _roadSearch.visit( _topology.toIndex( next ), index );
                    }
                }
                ++component;
            }
        }
        _roadComponentCount = component;
        for ( Building& building : _listBuilding )
        {
            if ( building._bAlive != SW_FALSE )
                refreshAccess( building );
        }
        // 도로가 끊겨 지금 타일이 도로가 아닌 일꾼은 사라진다.
        for ( CityWalker& walker : _listWalker )
        {
            if ( isRoad( walker._tile._x, walker._tile._y ) == false )
                removeWalker( walker );
        }
        _bRoadsDirty = SW_FALSE;
    }

    void CitySimulation::computeDesirability()
    {
        for ( Tile& tile : _listTile )
        {
            tile._desirability = 0;
        }
        for ( const Building& building : _listBuilding )
        {
            if ( building._bAlive == SW_FALSE || building._pDef->_desirability == 0 )
                continue;
            const int32 radius = building._pDef->_desirabilityRadius;
            const int32 size   = building._pDef->_size;
            for ( int32 y = building._origin._y - radius; y < building._origin._y + size + radius; ++y )
            {
                for ( int32 x = building._origin._x - radius; x < building._origin._x + size + radius; ++x )
                {
                    const optional<size_t> tileIndex = _topology.findOffset( x, y );
                    if ( tileIndex.has_value() == false )
                        continue;
                    // 발밑과 바로 둘레는 다 받고, 반경 끝으로 갈수록 줄어든다.
                    const int32 distance = CitySimulationInternal::computeChebyshevDistance( int2{ x, y }, building._origin, size );
                    const int32 value    = building._pDef->_desirability * ( radius + 1 - MathUtil::max( 0, distance - 1 ) ) / ( radius + 1 );
                    Tile&       tile     = _listTile[*tileIndex];
                    tile._desirability   = static_cast<int16>( tile._desirability + value );
                }
            }
        }
        _bDesirabilityDirty = SW_FALSE;
    }

    // ------------------------------------------------------------------------------
    // 시간
    // ------------------------------------------------------------------------------
    float32 CitySimulation::update( GameSeconds frameTime, float32 timeScale )
    {
        constexpr int32                 kMaxStepsPerFrame = 1024; // 한 프레임 상한이 5 초라 빨리 감기는 수백 걸음을 낸다. 배속 값이 깨져도 한 프레임이 끝없이 돌지 않게 그보다 넉넉히 자른다
        const FixedStepTimer::StepRange stepRange         = _stepTimer.consumeScaled( frameTime, timeScale, kMaxStepsPerFrame );
        for ( const StepSeconds stepTime : stepRange )
        {
            stepFixed( stepTime );
        }
        return static_cast<float32>( stepRange.getCount() ) * _stepTimer.getStep().count();
    }

    void CitySimulation::stepFixed( StepSeconds step )
    {
        const float32 deltaTime = step.count();
        _stepCount.advance();
        if ( _bRoadsDirty != SW_FALSE )
            computeRoadComponents();
        if ( _bDesirabilityDirty != SW_FALSE )
            computeDesirability();
        assignLabor();
        computeUtilities();
        updateBuildings( deltaTime );
        updateWalkers( deltaTime );
        updateHouses( deltaTime );
        VectorUtil::removeIf( _listWalker, []( const CityWalker& walker )
        { return walker._bAlive == SW_FALSE; } );
    }

    void CitySimulation::assignLabor()
    {
        _workforce      = static_cast<int32>( static_cast<float32>( getPopulation() ) * _settings._workerRatio );
        _employed       = 0;
        int32 remaining = _workforce;
        _listOpenStorage.clear();
        for ( int32 priority = 0; priority < 3; ++priority )
        {
            for ( int32 buildingIndex = 0; buildingIndex < static_cast<int32>( _listBuilding.size() ); ++buildingIndex )
            {
                Building&  building           = _listBuilding[static_cast<size_t>( buildingIndex )];
                const bool bSkipLaborBuilding = building._bAlive == SW_FALSE || building.isHouse() || CitySimulationInternal::computeLaborPriority( *_pCatalog, *building._pDef ) != priority;
                if ( bSkipLaborBuilding )
                    continue;
                const int32 needed = building._pDef->_workers;
                // 길이 없으면 일꾼이 오지 못한다. 반경 서비스(우물)는 길이 없어도 된다.
                const bool bReachable     = building.hasRoadAccess() || building._pDef->_delivery == CityDelivery::Radius;
                building._assignedWorkers = bReachable ? MathUtil::min( needed, remaining ) : 0;
                remaining -= building._assignedWorkers;
                _employed += building._assignedWorkers;
                building._efficiency = bReachable ? ( needed > 0 ? static_cast<float32>( building._assignedWorkers ) / static_cast<float32>( needed ) : 1.0f ) : 0.0f;
                if ( building._pDef->_type == CityBuildingType::Storage && building._efficiency > 0.0f )
                    _listOpenStorage.push_back( buildingIndex ); // 창고는 모두 같은 차례라 번호 순서다
            }
        }
    }

    void CitySimulation::updateBuildings( float32 deltaTime )
    {
        for ( int32 buildingIndex = 0; buildingIndex < static_cast<int32>( _listBuilding.size() ); ++buildingIndex )
        {
            Building&  building          = _listBuilding[static_cast<size_t>( buildingIndex )];
            const bool bInactiveBuilding = building._bAlive == SW_FALSE || building.isHouse() || building._efficiency <= 0.0f;
            if ( bInactiveBuilding )
                continue;
            const CityBuildingDef& def = *building._pDef;
            switch ( def._type )
            {
                case CityBuildingType::Service:
                {
                    if ( def._delivery == CityDelivery::Radius )
                    {
                        // 반경 안의 집에 항상 준다(파라오의 우물). 집의 왼쪽 아래 칸이 반경 안이면 받는다.
                        const int2 first{ building._origin._x - def._range, building._origin._y - def._range };
                        const int2 size{ def._size + def._range * 2, def._size + def._range * 2 };
                        GridTopology::forEachCellInRect( first, size, [&]( int32 x, int32 y )
                        {
                            const Tile* pTile = findTile( x, y );
                            if ( pTile == nullptr || pTile->_buildingIndex < 0 )
                                return;
                            Building& house = _listBuilding[static_cast<size_t>( pTile->_buildingIndex )];
                            if ( house.isHouse() && house._origin == int2{ x, y } )
                                house._listLastServed[static_cast<size_t>( def._serviceIndex )] = _stepCount;
                        } );
                        break;
                    }
                    const bool bCanSendWalker = building._activeWalkerCount == 0 && building.hasRoadAccess();
                    if ( building._walkerTimer.updateRepeat( GameSeconds{ deltaTime * building._efficiency }, def._walkerInterval, bCanSendWalker ) )
                        spawnRoamer( buildingIndex, CityWalkerType::Service );
                    break;
                }
                case CityBuildingType::Producer:
                {
                    // 범람원 농장은 해마다의 범람이, 다른 땅은 반쯤의 비옥함이 생산량을 정한다.
                    const bool    bFlood    = def.needsTerrain() && _pCatalog->getTerrainRows()[static_cast<size_t>( def._terrainIndex )]._bFlood;
                    const float32 fertility = bFlood ? _floodFertility : 1.0f;
                    building._productionProgress += deltaTime * building._efficiency * fertility / def._production.toSecondsFloat32();
                    if ( building._productionProgress >= 1.0f && def._listGood.empty() == false )
                    {
                        building._productionProgress -= 1.0f;
                        building._stock.addItem( def._listGood.front(), def._productionAmount );
                    }
                    const bool bShouldSpawnCart = building._activeWalkerCount == 0 && building._stock.isEmpty() == false && building.hasRoadAccess();
                    if ( bShouldSpawnCart )
                        spawnCart( buildingIndex );
                    break;
                }
                case CityBuildingType::Market:
                {
                    // 사 오기: 같은 도로망의 창고에서 파는 물자마다 상한의 일정 비율까지 사 온다.
                    const int32 component = getRoadComponent( building._accessTile );
                    const int32 perGood   = def._listGood.empty() ? 0 : def._capacity / static_cast<int32>( def._listGood.size() );
                    for ( const hashed_string& goodID : def._listGood )
                    {
                        if ( component < 0 )
                            break; // 도로망에 닿지 않은 시장은 살 곳이 없다 — 창고를 훑지 않는다
                        int32 want = perGood - building._stock.getItemCount( goodID );
                        for ( const int32 storageIndex : _listOpenStorage )
                        {
                            if ( want <= 0 )
                                break;
                            Building& storage = _listBuilding[static_cast<size_t>( storageIndex )];
                            if ( getRoadComponent( storage._accessTile ) != component )
                                continue;
                            const int32 moved = MathUtil::min( want, storage._stock.getItemCount( goodID ) );
                            if ( moved > 0 && storage._stock.moveItemTo( building._stock, goodID, moved ) )
                                want -= moved;
                        }
                    }
                    const bool bCanSendTrader = building._activeWalkerCount == 0 && building._stock.isEmpty() == false && building.hasRoadAccess();
                    if ( building._walkerTimer.updateRepeat( GameSeconds{ deltaTime * building._efficiency }, def._walkerInterval, bCanSendTrader ) )
                        spawnRoamer( buildingIndex, CityWalkerType::Trader );
                    break;
                }
                default: // 스스로 돌아가는 일이 없는 건물
                {
                    break;
                }
            }
        }
    }

    // ------------------------------------------------------------------------------
    // 일꾼
    // ------------------------------------------------------------------------------
    void CitySimulation::spawnRoamer( int32 buildingIndex, CityWalkerType type )
    {
        Building&  building = _listBuilding[static_cast<size_t>( buildingIndex )];
        CityWalker walker;
        walker._type         = type;
        walker._service      = building._pDef->_serviceIndex;
        walker._homeBuilding = buildingIndex;
        walker._tile         = building._accessTile;
        walker._nextTile     = building._accessTile;
        walker._stepsLeft    = building._pDef->_range;
        walker._listVisited.push_back( walker._tile );
        ++building._activeWalkerCount;
        _listWalker.push_back( walker );
        serveAround( _listWalker.back() );
    }

    void CitySimulation::spawnCart( int32 buildingIndex )
    {
        Building&                building = _listBuilding[static_cast<size_t>( buildingIndex )];
        const vector<ItemStack>& listItem = building._stock.getItems();
        if ( listItem.empty() )
            return;
        const hashed_string   goodID       = listItem.front()._item.key();
        const int32           amount       = listItem.front()._count;
        const int32           component    = getRoadComponent( building._accessTile );
        const optional<int32> foundStorage = findStorageFor( goodID, component, building._accessTile, 1 );
        if ( foundStorage.has_value() == false )
            return;
        const int32 storage = *foundStorage;
        CityWalker  walker;
        if ( tryGetRoadPath( building._accessTile, _listBuilding[static_cast<size_t>( storage )]._accessTile, walker._listPath ) == false )
            return;
        const int32 load = MathUtil::min( amount, computeStorageFree( _listBuilding[static_cast<size_t>( storage )] ) );
        if ( load <= 0 || building._stock.removeItem( goodID, load ) == false )
            return;
        walker._type           = CityWalkerType::Cart;
        walker._homeBuilding   = buildingIndex;
        walker._targetBuilding = storage;
        walker._cargoGood      = goodID;
        walker._cargoAmount    = load;
        walker._tile           = building._accessTile;
        walker._nextTile       = building._accessTile;
        ++building._activeWalkerCount;
        _listBuilding[static_cast<size_t>( storage )]._incomingCargo += load;
        _listWalker.push_back( walker );
    }

    int32 CitySimulation::computeStorageFree( const Building& storage )
    {
        return storage._pDef->_capacity - storage._stock.getTotalCount() - storage._incomingCargo;
    }

    optional<int32> CitySimulation::findStorageFor( const hashed_string& goodID, int32 roadComponent, const int2& from, int32 amount ) const
    {
        optional<int32> best;
        int32           bestDistance = 1 << 30;
        if ( roadComponent < 0 )
            return best;
        for ( const int32 buildingIndex : _listOpenStorage )
        {
            const Building& storage   = _listBuilding[static_cast<size_t>( buildingIndex )];
            const bool      bRejected = getRoadComponent( storage._accessTile ) != roadComponent || VectorUtil::contains( storage._pDef->_listGood, goodID ) == false;
            const int32     distance  = GridTopology::getManhattanDistance( storage._accessTile, from );
            const bool      bNoGain   = distance >= bestDistance || computeStorageFree( storage ) < amount;
            if ( bRejected || bNoGain )
                continue;
            bestDistance = distance;
            best         = buildingIndex;
        }
        return best;
    }

    bool CitySimulation::tryGetRoadPath( const int2& from, const int2& to, vector<int2>& outListPath ) const
    {
        outListPath.clear();
        const bool bNoRoadConnection = isRoad( from._x, from._y ) == false || isRoad( to._x, to._y ) == false || getRoadComponent( from ) != getRoadComponent( to );
        if ( bNoRoadConnection )
            return false;
        // 타일 표시, 부모, 큐는 재사용 스크래치에 둔다. 일꾼을 내보낼 때마다 W x H 를 새로 할당하지 않기 위해서다.
        const int32 goal = _topology.toIndex( to );
        _roadSearch.begin( _topology.getCellCount() );
        _roadSearch.visit( _topology.toIndex( from ), constant::InvalidIndex::kInt32 );
        while ( _roadSearch.hasNext() )
        {
            const int32 index = _roadSearch.popNext();
            if ( index == goal )
                break;
            const int2 tile = _topology.toCell( index );
            for ( int32 direction = 0; direction < GridTopology::kOrthogonalCount; ++direction )
            {
                const int2 next = GridTopology::getNeighbor( tile, direction );
                if ( isRoad( next._x, next._y ) )
                    _roadSearch.visit( _topology.toIndex( next ), index );
            }
        }
        if ( _roadSearch.isVisited( goal ) == false )
            return false;
        // 목적지부터 시작 타일 직전까지 담는다. 맨 뒤가 다음 타일이라 걸음마다 `pop_back` 으로 꺼낸다(앞에서 지우면 걸음마다 경로 길이만큼 옮긴다).
        for ( int32 index = goal; _roadSearch.getParent( index ) >= 0; index = _roadSearch.getParent( index ) )
        {
            outListPath.push_back( _topology.toCell( index ) );
        }
        return true;
    }

    void CitySimulation::updateWalkers( float32 deltaTime )
    {
        for ( CityWalker& walker : _listWalker )
        {
            if ( walker._bAlive == SW_FALSE )
                continue;
            walker._progress += deltaTime * _settings._walkerSpeed;
            while ( walker._progress >= 1.0f && walker._bAlive != SW_FALSE )
            {
                walker._progress -= 1.0f;
                stepWalker( walker );
            }
        }
    }

    void CitySimulation::stepWalker( CityWalker& walker )
    {
        // 다음 타일에 닿았으면 그 타일에서 할 일을 하고, 그다음 타일을 고른다.
        walker._previousTile = walker._tile;
        walker._tile         = walker._nextTile;
        if ( isRoad( walker._tile._x, walker._tile._y ) == false )
        {
            removeWalker( walker );
            return;
        }
        if ( walker._bReturning == SW_FALSE && walker._type != CityWalkerType::Cart )
            serveAround( walker );

        if ( walker._type == CityWalkerType::Cart || walker._bReturning != SW_FALSE )
        {
            if ( walker._listPath.empty() )
            {
                // 다 왔다. 수레는 창고에 내리고, 돌아가는 일꾼은 집에 들어간다.
                if ( walker._type == CityWalkerType::Cart && walker._targetBuilding >= 0 )
                {
                    Building& storage = _listBuilding[static_cast<size_t>( walker._targetBuilding )];
                    if ( storage._bAlive != SW_FALSE )
                    {
                        storage._stock.addItem( walker._cargoGood, walker._cargoAmount );
                        _eventBuffer.push( CityEvent{ walker._cargoAmount, walker._targetBuilding, CityEvent::Type::GoodsDelivered } );
                    }
                }
                removeWalker( walker );
                return;
            }
            walker._nextTile = walker._listPath.back();
            walker._listPath.pop_back();
            return;
        }

        // 돌아다니기: 걸음을 다 쓰면 돌아간다.
        if ( --walker._stepsLeft <= 0 )
        {
            startReturn( walker );
            return;
        }
        // 갈림길에서는 안 가 본 도로 중에서 시드 난수로 고른다(파라오의 순회 일꾼처럼). 나갈 때마다 다른 쪽으로 가므로 시간이 지나면 고루 닿는다.
        int2  arrCandidate[4];
        int32 candidateCount = 0;
        for ( int32 pass = 0; pass < 2 && candidateCount == 0; ++pass )
        {
            for ( int32 direction = 0; direction < GridTopology::kOrthogonalCount; ++direction )
            {
                const int2 next = GridTopology::getNeighbor( walker._tile, direction );
                if ( isRoad( next._x, next._y ) == false || next == walker._previousTile )
                    continue;
                const bool bVisited = VectorUtil::contains( walker._listVisited, next );
                if ( pass == 0 && bVisited )
                    continue; // 첫 바퀴는 안 가 본 타일만 고른다
                arrCandidate[candidateCount++] = next;
            }
        }
        int2 best = candidateCount > 0 ? arrCandidate[_random.nextInt( 0, candidateCount - 1 )] : walker._previousTile;
        if ( isRoad( best._x, best._y ) == false )
            best = walker._tile; // 혼자 놓인 도로 타일이라 제자리에 있는다
        walker._nextTile = best;
        walker._listVisited.push_back( best );
    }

    void CitySimulation::startReturn( CityWalker& walker )
    {
        const Building& home = _listBuilding[static_cast<size_t>( walker._homeBuilding )];
        walker._bReturning   = SW_TRUE;
        if ( home._bAlive == SW_FALSE || tryGetRoadPath( walker._tile, home._accessTile, walker._listPath ) == false )
        {
            if ( walker._tile == home._accessTile && home._bAlive != SW_FALSE )
            {
                walker._listPath.clear(); // 이미 집 앞이다
            }
            else
            {
                removeWalker( walker );
                return;
            }
        }
        walker._nextTile = walker._tile;
        if ( walker._listPath.empty() == false )
        {
            walker._nextTile = walker._listPath.back();
            walker._listPath.pop_back();
        }
    }

    void CitySimulation::removeWalker( CityWalker& walker )
    {
        if ( walker._bAlive == SW_FALSE )
            return;
        walker._bAlive = SW_FALSE;
        if ( 0 <= walker._homeBuilding && walker._homeBuilding < static_cast<int32>( _listBuilding.size() ) )
        {
            Building& home          = _listBuilding[static_cast<size_t>( walker._homeBuilding )];
            home._activeWalkerCount = MathUtil::max( 0, home._activeWalkerCount - 1 );
        }
        if ( walker._type == CityWalkerType::Cart && walker._targetBuilding >= 0 )
            _listBuilding[static_cast<size_t>( walker._targetBuilding )]._incomingCargo -= walker._cargoAmount;
    }

    void CitySimulation::serveAround( CityWalker& walker )
    {
        const int32 reach = _settings._serviceReach;
        for ( int32 y = walker._tile._y - reach; y <= walker._tile._y + reach; ++y )
        {
            for ( int32 x = walker._tile._x - reach; x <= walker._tile._x + reach; ++x )
            {
                const Tile* pTile = findTile( x, y );
                if ( pTile == nullptr || pTile->_buildingIndex < 0 )
                    continue;
                Building& house = _listBuilding[static_cast<size_t>( pTile->_buildingIndex )];
                if ( house.isHouse() == false || house._population <= 0 )
                    continue;
                if ( walker._type == CityWalkerType::Service && walker._service >= 0 )
                {
                    house._listLastServed[static_cast<size_t>( walker._service )] = _stepCount;
                    continue;
                }
                if ( walker._type != CityWalkerType::Trader )
                    continue;
                // 상인은 시장 재고에서 집이 바라는 만큼(두 달치까지) 판다.
                Building&   market = _listBuilding[static_cast<size_t>( walker._homeBuilding )];
                const int32 target = CitySimulationInternal::computeStockTarget( house._population, _settings._goodsPerFourPeople );
                for ( const hashed_string& goodID : market._pDef->_listGood )
                {
                    const int32 want = MathUtil::min( target - house._stock.getItemCount( goodID ), market._stock.getItemCount( goodID ) );
                    if ( want > 0 )
                        (void)market._stock.moveItemTo( house._stock, goodID, want ); // want 는 시장 재고 이하이므로 항상 성공한다
                }
            }
        }
    }

    float2 CitySimulation::computeWalkerPosition( const CityWalker& walker )
    {
        const float32 alpha = MathUtil::clamp( walker._progress, 0.0f, 1.0f );
        return float2{ static_cast<float32>( walker._tile._x ) + 0.5f + static_cast<float32>( walker._nextTile._x - walker._tile._x ) * alpha,
                       static_cast<float32>( walker._tile._y ) + 0.5f + static_cast<float32>( walker._nextTile._y - walker._tile._y ) * alpha };
    }

    // ------------------------------------------------------------------------------
    // 집
    // ------------------------------------------------------------------------------
    bool CitySimulation::isHouseServed( const Building& house, int32 serviceIndex ) const
    {
        const bool bKnown = 0 <= serviceIndex && static_cast<size_t>( serviceIndex ) < house._listLastServed.size();
        if ( bKnown == false )
            return false;
        const optional<CityStepCount>& lastServed = house._listLastServed[static_cast<size_t>( serviceIndex )];
        return lastServed.has_value() && _stepCount.getElapsedSince( *lastServed, _stepTimer.getStep() ).count() <= _settings._serviceDuration.toSecondsFloat32();
    }

    bool CitySimulation::hasReachedHouseLevel( const Building& house, int32 level ) const
    {
        const CityHouseLevelDef* pLevel = _pCatalog->findHouseLevel( level );
        if ( pLevel == nullptr )
            return false;
        for ( const int32 serviceIndex : pLevel->_listServiceIndex )
        {
            if ( isHouseServed( house, serviceIndex ) == false )
                return false;
        }
        for ( const int32 utilityIndex : pLevel->_listUtilityIndex )
        {
            if ( isHouseSupplied( house, utilityIndex ) == false )
                return false;
        }
        for ( const hashed_string& goodID : pLevel->_listRequiredGood )
        {
            if ( house._stock.getItemCount( goodID ) <= 0 )
                return false;
        }
        const Tile* pTile = findTile( house._origin._x, house._origin._y );
        return pTile != nullptr && pTile->_desirability >= pLevel->_minDesirability;
    }

    void CitySimulation::updateHouses( float32 deltaTime )
    {
        // 사람이 오는 조건은 일자리가 남거나 실업이 적고, 집에 빈 자리가 있는 것이다.
        const int32     jobs        = computeJobCount();
        const float32   evolveDelay = _settings._evolveDelay.toSecondsFloat32(); // 누적기 _evolveTimer 가 float 라 한 번만 되돌린다
        const bool      bAttractive = _workforce < jobs + _settings._immigrationJobMargin || ( _workforce > 0 && static_cast<float32>( _workforce - _employed ) / static_cast<float32>( _workforce ) < _settings._immigrationMaxIdleRatio );
        Building* const pBuilding   = _listBuilding.data();
        // 읽는 것: 카탈로그 · 설정 · 타일의 쾌적도(이 단계에 아무도 쓰지 않는다). 쓰는 것: 제 집. 알림은 번호 순서로 모아 끝난 뒤 이 스레드가 넣는다.
        const auto updateHouse = [this, pBuilding, deltaTime, evolveDelay, bAttractive]( uint32 index, vector<CityEvent>& outListEvent )
        {
            Building& house = pBuilding[index];
            if ( house._bAlive == SW_FALSE || house.isHouse() == false )
                return;
            const CityHouseLevelDef* pLevel   = _pCatalog->findHouseLevel( house._level );
            const int32              capacity = pLevel != nullptr ? pLevel->_population : 0;
            house._population                 = MathUtil::min( house._population, capacity ); // 내려간 집에서 사람이 떠난다
            const bool bCanImmigrate          = house.hasRoadAccess() && bAttractive && house._population < capacity;
            if ( bCanImmigrate && house._immigrationTimer.updateRepeat( GameSeconds{ deltaTime }, _settings._immigrationInterval, true ) )
                ++house._population;
            if ( house._population <= 0 )
                return;

            const bool bCanEvolve = hasReachedHouseLevel( house, house._level + 1 );
            house._evolveTimer    = bCanEvolve ? house._evolveTimer + deltaTime : 0.0f;
            if ( house._evolveTimer >= evolveDelay )
            {
                ++house._level;
                house._evolveTimer = 0.0f;
                outListEvent.push_back( CityEvent{ house._level, static_cast<int32>( index ), CityEvent::Type::HouseEvolved } );
                return;
            }
            const bool bLosing  = house._level > 0 && hasReachedHouseLevel( house, house._level ) == false;
            house._devolveTimer = bLosing ? house._devolveTimer + deltaTime : 0.0f;
            if ( house._devolveTimer >= evolveDelay )
            {
                --house._level;
                house._devolveTimer = 0.0f;
                outListEvent.push_back( CityEvent{ house._level, static_cast<int32>( index ), CityEvent::Type::HouseDevolved } );
            }
        };
        constexpr uint32        kBuildingPerBlock = 32;
        const vector<CityEvent> listEvent         = TaskSubsystem::parallelCollect<CityEvent>( GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), static_cast<uint32>( _listBuilding.size() ), kBuildingPerBlock, updateHouse );
        for ( const CityEvent& event : listEvent )
        {
            _eventBuffer.push( event );
        }
    }

    void CitySimulation::settleMonth( bool bNewYear )
    {
        int32 income = 0;
        for ( Building& house : _listBuilding )
        {
            const bool bSkipHouse = house._bAlive == SW_FALSE || house.isHouse() == false || house._population <= 0;
            if ( bSkipHouse )
                continue;
            // 먹기: 가진 물자마다 네 사람에 하나를 먹는다.
            const int32           need = ( house._population + 3 ) / 4 * _settings._goodsPerFourPeople;
            vector<hashed_string> listGood;
            house._stock.getItemIDs( listGood );
            for ( const hashed_string& goodID : listGood )
            {
                // 재고가 0 이면 false 를 반환한다. 먹을 것이 없을 뿐이다
                (void)house._stock.removeItem( goodID, MathUtil::min( need, house._stock.getItemCount( goodID ) ) );
            }
            // 세금: 세리가 다녀간 집만 낸다.
            const CityHouseLevelDef*      pLevel      = _pCatalog->findHouseLevel( house._level );
            const vector<CityServiceDef>& listService = _pCatalog->getServiceRows();
            bool                          bTax        = false;
            for ( size_t serviceIndex = 0; serviceIndex < listService.size(); ++serviceIndex )
            {
                bTax = bTax || ( listService[serviceIndex]._bTax && isHouseServed( house, static_cast<int32>( serviceIndex ) ) );
            }
            if ( pLevel != nullptr && bTax )
                income += house._population * pLevel->_taxPerPerson;
        }
        _wageDebt += static_cast<float32>( _employed ) * _settings._wagePerWorkerPerMonth;
        const int32 wages = static_cast<int32>( _wageDebt );
        _wageDebt -= static_cast<float32>( wages );
        // 결산에서 돈이 모자라면 빚이 된다(임금은 미룰 수 없다).
        if ( income > wages )
            _pWallet->add( _settings._currency, income - wages );
        else if ( income < wages )
            _pWallet->charge( _settings._currency, wages - income );
        _monthIncome = income - wages + settleTrades();
        _eventBuffer.push( CityEvent{ _monthIncome, nullopt, CityEvent::Type::MonthEnded } );

        if ( bNewYear )
        {
            // 범람: 해마다 다르다(40 % ... 100 %). 범람원 농장의 다음 한 해 생산량을 정한다.
            _floodFertility = _random.nextRange( _settings._floodFertilityMin, _settings._floodFertilityMax );
            _eventBuffer.push( CityEvent{ static_cast<int32>( _floodFertility * constant::ratio::kPercent<float32> ), nullopt, CityEvent::Type::Flood } );
        }
        rollDisasters();
        developZones();
    }

    bool CitySimulation::stepTrade()
    {
        const vector<CityTradeDef>& listTrade = _pCatalog->getTrades();
        for ( const CityTradeDef& trade : listTrade )
        {
            if ( VectorUtil::contains( _listOpenTrade, trade._id ) )
                continue;
            _listOpenTrade.push_back( trade._id );
            return true;
        }
        _listOpenTrade.clear();
        return listTrade.empty() == false;
    }

    int32 CitySimulation::settleTrades()
    {
        int32 money = 0;
        for ( const CityTradeDef& trade : _pCatalog->getTrades() )
        {
            if ( VectorUtil::contains( _listOpenTrade, trade._id ) == false )
                continue;
            const bool bExport   = trade._direction == CityTradeDirection::Export;
            int32      remaining = trade._amount;
            for ( Building& storage : _listBuilding )
            {
                const bool bUsable = remaining > 0 && storage._bAlive != SW_FALSE && storage._pDef->_type == CityBuildingType::Storage &&
                                     VectorUtil::contains( storage._pDef->_listGood, trade._good );
                if ( bUsable == false )
                    continue;
                int32 moved = 0;
                if ( bExport )
                {
                    moved = MathUtil::min( remaining, storage._stock.getItemCount( trade._good ) );
                    if ( moved > 0 && storage._stock.removeItem( trade._good, moved ) == false )
                        moved = 0;
                }
                else
                {
                    // 수입은 빚을 지지 않는다 — 지갑이 낼 수 있는 만큼만 받는다.
                    const int64 balance    = _pWallet->getBalance( _settings._currency );
                    const int64 affordable = trade._price > 0 ? MathUtil::max( balance, int64{ 0 } ) / trade._price : remaining;
                    moved                  = MathUtil::min( remaining, computeStorageFree( storage ) );
                    moved                  = static_cast<int32>( MathUtil::min( static_cast<int64>( moved ), affordable ) );
                    if ( moved > 0 )
                        storage._stock.addItem( trade._good, moved );
                }
                if ( moved <= 0 )
                    continue;
                remaining -= moved;
                _tradeUnitCount += moved;
                const int32 value = moved * trade._price;
                if ( value > 0 && bExport )
                    _pWallet->add( _settings._currency, value );
                else if ( value > 0 )
                    _pWallet->charge( _settings._currency, value );
                money += bExport ? value : -value;
            }
        }
        return money;
    }

    // ------------------------------------------------------------------------------
    // 평가
    // ------------------------------------------------------------------------------
    int32 CitySimulation::getPopulation() const
    {
        int32 population = 0;
        for ( const Building& building : _listBuilding )
        {
            population += building._bAlive != SW_FALSE && building.isHouse() ? building._population : 0;
        }
        return population;
    }

    float32 CitySimulation::computeCultureCoverage() const
    {
        vector<int32> listCulture; // 문화 서비스의 행 번호
        for ( size_t serviceIndex = 0; serviceIndex < _pCatalog->getServiceRows().size(); ++serviceIndex )
        {
            if ( _pCatalog->getServiceRows()[serviceIndex]._bCulture )
                listCulture.push_back( static_cast<int32>( serviceIndex ) );
        }
        int32 covered = 0;
        int32 total   = 0;
        for ( const Building& house : _listBuilding )
        {
            if ( house._bAlive == SW_FALSE || house.isHouse() == false )
                continue;
            total += house._population;
            const bool bCovered = listCulture.empty() == false && VectorUtil::allOf( listCulture, [this, &house]( int32 serviceIndex )
            { return isHouseServed( house, serviceIndex ); } );
            if ( bCovered )
                covered += house._population;
        }
        return total > 0 ? static_cast<float32>( covered ) / static_cast<float32>( total ) : 0.0f;
    }

    float32 CitySimulation::computeAverageHouseLevel() const
    {
        int32 weighted = 0;
        int32 total    = 0;
        for ( const Building& house : _listBuilding )
        {
            if ( house._bAlive == SW_FALSE || house.isHouse() == false )
                continue;
            weighted += house._level * house._population;
            total += house._population;
        }
        return total > 0 ? static_cast<float32>( weighted ) / static_cast<float32>( total ) : 0.0f;
    }

    // ------------------------------------------------------------------------------
    // 상태 쓰기와 읽기(핫 리로드, 세이브)
    // ------------------------------------------------------------------------------
    void CitySimulation::serializeState( StateIO& io )
    {
        // 지도 크기는 설정이 정한다 — 저장된 크기로 읽어 같은 좌표에 옮긴다. 줄어 밖에 건물 · 도로가 남으면 거절하고, 늘어난 칸은 지금 지형 그대로다(감사 A-6).
        const GridTopology savedTopology = GridTopologyIO::serializeSize( io, _topology );
        // 땅 · 서비스는 행 번호로 든다 — 행 id 를 앞에 적어, 행이 늘거나 자리가 바뀐 카탈로그(다시 읽기 · 패치)에서 지금 번호로 옮긴다. 없어진 땅은 거절하고 없어진 서비스는 버린다.
        const vector<int32> listTerrainRow = CitySimulationInternal::serializeRows( io, _pCatalog->getTerrainRows() );
        const vector<int32> listServiceRow = CitySimulationInternal::serializeRows( io, _pCatalog->getServiceRows() );
        const vector<int32> listZoneRow    = CitySimulationInternal::serializeRows( io, _pCatalog->getZones() );
        // 칸마다 건물(4) + 도로 번호(4) + 매력(2) + 지형(1) + 도로(1) + 구역(1)
        GridTopologyIO::serializeCells(
            io, _topology, savedTopology, _listTile, CitySimulationInternal::kMinTileStateBytes,
            [&listTerrainRow, &listZoneRow]( StateIO& tileIO, Tile& tile )
        {
            tileIO.value( tile._buildingIndex );
            tileIO.value( tile._roadComponent );
            tileIO.value( tile._desirability );
            tileIO.value( tile._terrain );
            const bool bTerrainKnown = tile._terrain < listTerrainRow.size() && listTerrainRow[tile._terrain] >= 0;
            if ( tileIO.isReading() && tileIO.validate( bTerrainKnown ) )
                tile._terrain = static_cast<uint8>( listTerrainRow[tile._terrain] );
            tileIO.flag( tile._bRoad );
            tileIO.value( tile._zone );
            // 없어진 구역의 칠은 지운다(땅과 달리 칠은 잃어도 건물이 남는다).
            const bool bZoneRead = tileIO.isReading() && tileIO.validate( tile._zone <= listZoneRow.size() );
            if ( bZoneRead && tile._zone > 0 )
                tile._zone = static_cast<uint8>( listZoneRow[static_cast<size_t>( tile._zone - 1 )] + 1 );
        },
            []( const Tile& tile )
        { return tile._buildingIndex == constant::InvalidIndex::kInt32 && tile._bRoad == SW_FALSE; } );
        io.list( _listBuilding, CitySimulationInternal::kMinBuildingStateBytes, [&]( Building& building )
        {
            io.reference( building._pDef, [this]( const hashed_string& defID )
            { return _pCatalog->findBuilding( defID ); } );
            io.value( building._stock );
            io.value( building._origin );
            io.value( building._accessTile );
            io.value( building._efficiency );
            io.value( building._walkerTimer );
            io.value( building._productionProgress );
            vector<optional<CityStepCount>> listLastServed( _pCatalog->getServiceRows().size(), nullopt );
            for ( size_t savedIndex = 0; savedIndex < listServiceRow.size(); ++savedIndex )
            {
                optional<CityStepCount> lastServed = io.isWriting() ? building._listLastServed[savedIndex] : nullopt;
                io.value( lastServed );
                if ( listServiceRow[savedIndex] >= 0 )
                    listLastServed[static_cast<size_t>( listServiceRow[savedIndex] )] = lastServed;
            }
            if ( io.isReading() )
                building._listLastServed = std::move( listLastServed );
            io.value( building._evolveTimer );
            io.value( building._devolveTimer );
            io.value( building._immigrationTimer );
            io.value( building._assignedWorkers );
            io.value( building._activeWalkerCount );
            io.value( building._level );
            io.value( building._population );
            io.flag( building._bAlive );
            if ( io.isReading() && io.isOk() )
                io.validate( CitySimulationInternal::isBuildingValid( building, *_pCatalog, _topology ) );
        } );
        if ( io.isReading() && io.isOk() )
            io.validate( CitySimulationInternal::isEveryTileValid( _listTile, _listBuilding, _topology ) );
        const int32 buildingCount = static_cast<int32>( _listBuilding.size() );
        const auto  serializeTile = [&]( int2& tile )
        { io.value( tile ); };
        io.list( _listWalker, CitySimulationInternal::kMinWalkerStateBytes, [&]( CityWalker& walker )
        {
            io.list( walker._listPath, sizeof( int32 ) * 2, serializeTile );
            io.list( walker._listVisited, sizeof( int32 ) * 2, serializeTile );
            io.value( walker._cargoGood );
            io.value( walker._tile );
            io.value( walker._previousTile );
            io.value( walker._nextTile );
            io.value( walker._progress );
            io.value( walker._homeBuilding );
            io.value( walker._targetBuilding );
            io.value( walker._stepsLeft );
            io.value( walker._cargoAmount );
            io.enumValue( walker._type );
            io.value( walker._service );
            const bool bServiceInRange = constant::InvalidIndex::kInt32 <= walker._service && walker._service < static_cast<int32>( listServiceRow.size() );
            const bool bServiceRead    = io.isReading() && io.validate( bServiceInRange );
            if ( bServiceRead && walker._service >= 0 )
                walker._service = listServiceRow[static_cast<size_t>( walker._service )];
            io.flag( walker._bReturning );
            io.flag( walker._bAlive );
            const bool bHomeInRange   = constant::InvalidIndex::kInt32 <= walker._homeBuilding && walker._homeBuilding < buildingCount;
            const bool bTargetInRange = constant::InvalidIndex::kInt32 <= walker._targetBuilding && walker._targetBuilding < buildingCount;
            const bool bLinksInRange  = bHomeInRange && bTargetInRange && 0 <= walker._cargoAmount;
            if ( io.validate( bLinksInRange ) && io.isReading() )
                io.validate( CitySimulationInternal::isWalkerValid( walker, _listBuilding, _topology ) );
        } );
        io.reflected( *this );           // 도시 수 칸 · 걸음 타이머 · 난수 — 칸마다의 범위는 `PROPERTY( Min · Max )` 가 지킨다. 타일 · 건물 · 일꾼은 크기 맞춤 · 정의 포인터 · 행 번호 옮기기가 든 손 본문이다.
        io.validate( _wageDebt < 1.0f ); // 임금 빚은 정수 부분을 달마다 내어 1 아래이다(열린 상한이라 칸의 Max 로 적지 않는다)
        if ( io.isReading() == false )
            return;
        // 서비스를 받은 걸음은 지금 걸음보다 뒤일 수 없다(`getElapsedSince` 가 뒤 걸음에서 멈춘다).
        for ( const Building& building : _listBuilding )
        {
            for ( const optional<CityStepCount>& lastServed : building._listLastServed )
            {
                io.validate( lastServed.has_value() == false || *lastServed <= _stepCount );
            }
        }
        _eventBuffer.clear();
        _listUtilityOk.clear(); // 다음 걸음이 다시 센다
        _utilityShortageCount = 0;
        if ( io.isOk() )
            restoreDerivedCounts();
    }

    void CitySimulation::restoreDerivedCounts()
    {
        _roadComponentCount = 0;
        for ( const Tile& tile : _listTile )
        {
            _roadComponentCount = MathUtil::max( _roadComponentCount, tile._roadComponent + 1 );
        }
        for ( Building& building : _listBuilding )
        {
            building._incomingCargo = 0;
        }
        for ( const CityWalker& walker : _listWalker )
        {
            const bool bCart = walker._bAlive != SW_FALSE && walker._type == CityWalkerType::Cart && walker._targetBuilding >= 0;
            if ( bCart )
                _listBuilding[static_cast<size_t>( walker._targetBuilding )]._incomingCargo += walker._cargoAmount;
        }
    }
} // namespace sw
