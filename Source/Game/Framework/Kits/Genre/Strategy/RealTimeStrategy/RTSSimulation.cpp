#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSSimulation.h"

#include "Core/Algorithm/NearestList.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCommand.h"
#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

namespace sw
{
    namespace
    {
        struct RTSSimulationInternal
        {
            static constexpr float32 kMinAgentSpeed       = 0.01f;
            static constexpr float32 kMobileTargetBias    = 10.0f;
            static constexpr float32 kExtractorTargetBias = 5.0f;
            static constexpr float32 kDefaultRallyOffset  = 10.0f;
            static constexpr float32 kIdleMobilePriority  = 100.0f;
            static constexpr float32 kStructurePriority   = 200.0f;
            static constexpr float32 kAirRepathDistance   = 0.25f;

            static constexpr float32 kWallPriorityPenalty  = 200.0f; ///< 자동 목표에서 성벽 · 성문을 건물보다 뒤에 둔다
            static constexpr float32 kMaxUnitExtent        = 4.5f;   ///< 버킷 조회에 더하는 몸 크기의 상한(건물 한 변의 절반)
            static constexpr float32 kPlacementRadiusScale = 0.9f;   ///< 건물 자리를 막는 지상 유닛의 반지름 비율(스치는 것은 놓게 한다)
            static constexpr uint32  kMinUnitStateBytes    = 128;    ///< 유닛 하나의 상태가 최소한 차지하는 바이트 수(개수 상한 계산용)
            static constexpr uint32  kMinOrderStateBytes   = 34;     ///< 명령 하나의 상태가 최소한 차지하는 바이트 수
            /**
             * @brief 한 걸음에 이웃을 미는 세기의 상한입니다(밀기 세기 × 걸음 길이 × 겹친 비율의 합 / 닿는 거리).
             * @details 모두가 같은 이동 전 자리를 읽고 함께 밀면 이웃이 많을수록 지나치게 밀어, 걸음마다 앞뒤로 떤다. 유닛 36 이 한 점에 몰리는 계산에서 상한이 없으면 이동의 절반이 뒤집혔고 1/3 이면 1% 아래였다.
             *          조작감 값이 아니라 적분이 발산하지 않는 한계라 데이터로 두지 않는다.
             */
            static constexpr float32 kMaxCrowdPush        = 1.0f / 3.0f;
            static constexpr uint32  kMinPlayerStateBytes = 27; ///< 플레이어 하나의 최소 바이트 — 시작 위치(12) + 보급(8) + 팀(4) + 알림 걸음 있음(1) + 깃발(2)

            static void serializeOrder( StateIO& io, const RTSCatalog* pCatalog, RTSOrder& order, vector<uint8>& outListFlowFieldOrder )
            {
                uint8 bFlowField = order._pFlowField != nullptr ? SW_TRUE : SW_FALSE;
                io.value( order._buildID );
                io.value( order._target );
                io.value( order._buildCell );
                io.value( order._targetUnit );
                io.value( order._arriveRadius );
                io.enumValue( order._type );
                io.flag( bFlowField );
                io.value( order._origin );
                io.validate( 0.0f <= order._arriveRadius );
                if ( io.isReading() )
                {
                    io.validate( order._buildID.empty() || pCatalog->find( order._buildID ) != nullptr );
                    outListFlowFieldOrder.push_back( bFlowField );
                }
            }

            static void serializeUnit( StateIO& io, const RTSCatalog* pCatalog, const RTSRules& settings, RTSUnit& unit, vector<uint8>& outListFlowFieldOrder )
            {
                io.reference( unit._pDef, [pCatalog]( const hashed_string& defID )
                { return pCatalog->find( defID ); } );
                uint32 orderCount = static_cast<uint32>( unit._listOrder.size() );
                io.serializeCount( kMinOrderStateBytes, orderCount );
                for ( uint32 orderIndex = 0; orderIndex < orderCount && io.isOk(); ++orderIndex )
                {
                    serializeOrder( io, pCatalog, io.isWriting() ? unit._listOrder[orderIndex] : unit._listOrder.emplace_back(), outListFlowFieldOrder );
                }
                uint32 productionCount = static_cast<uint32>( unit._listProduction.size() );
                io.serializeCount( sizeof( uint32 ), productionCount );
                if ( io.validate( productionCount <= static_cast<uint32>( settings._productionQueueMax ) ) == false )
                    return;
                for ( uint32 productionIndex = 0; productionIndex < productionCount; ++productionIndex )
                {
                    hashed_string productionID = io.isWriting() ? unit._listProduction[productionIndex] : hashed_string{};
                    io.value( productionID );
                    if ( io.isReading() )
                    {
                        if ( io.isOk() == false || io.validate( pCatalog->find( productionID ) != nullptr ) == false )
                            return;
                        unit._listProduction.push_back( productionID );
                    }
                }
                io.value( unit._position );
                io.value( unit._rallyPoint );
                io.value( unit._moveGoal );
                io.value( unit._cell );
                io.value( unit._id );
                io.value( unit._attackTarget );
                io.value( unit._harvester );
                io.value( unit._builder );
                io.value( unit._linkedResource );
                io.value( unit._hp );
                io.value( unit._cooldown._remaining );
                io.value( unit._buildProgress );
                io.value( unit._productionTimer );
                io.value( unit._gatherTimer );
                io.value( unit._owner );
                io.value( unit._resourceLeft );
                io.value( unit._cargoAmount );
                io.value( unit._supplyReserved );
                io.value( unit._kills );
                io.value( unit._cargoResource );
                io.validate( unit._cargoResource.empty() || pCatalog->getRules().hasResource( unit._cargoResource ) );
                io.enumValue( unit._gatherPhase );
                io.flag( unit._bAlive );
                io.flag( unit._bHasRally );
                io.flag( unit._bSupplyBlocked );
                io.value( unit._charge );
                io.enumValue( unit._stance );
                io.value( unit._container );
                io.flag( unit._bOpen );
                io.validate( unit._bAlive == SW_FALSE || unit._pDef != nullptr );
                if ( io.isReading() )
                {
                    // 경로와 흐름장은 싣지 않는다. 맨 앞 명령을 처음부터 다시 진행시키면 이 격자에서 경로를 다시 구한다.
                    unit._bOrderStarted = SW_FALSE;
                    unit._repathTimer.clear();
                }
            }

            static void serializePlayer( StateIO& io, const RTSCatalog* pCatalog, RTSSimulation::Player& player )
            {
                io.value( player._startPosition );
                io.value( player._supplyUsed );
                io.value( player._supplyCap );
                io.value( player._team );
                io.value( player._lastUnderAttackAlert );
                io.flag( player._bDefeated );
                io.flag( player._bHadBuilding );
                io.value( player._faction );
                io.list( player._listResearch, sizeof( uint32 ), [&io, pCatalog]( hashed_string& researchID )
                {
                    io.value( researchID );
                    if ( io.isReading() )
                    {
                        const RTSUnitDef* pDef = pCatalog->find( researchID );
                        io.validate( pDef != nullptr && pDef->_type == RTSUnitType::Research );
                    }
                } );
                io.value( player._blackout._remaining );
            }

            /**
             * @brief 읽은 유닛 하나가 슬롯 @p slot 에 놓일 수 있는지 봅니다. 주인은 `_listPlayer` 를 바로 찌르는 번호라 죽은 유닛도 범위 안이어야 합니다.
             * @details 살아 있는 유닛의 id 는 자기 슬롯과 세대를 가리켜야 `findUnit` 이 찾고, 건물과 자원의 셀은 격자 안이어야 놓였던 자리이다.
             */
            [[nodiscard]] static bool isUnitValid( const RTSUnit& unit, uint32 slot, uint32 generation, int32 playerCount, const NavGrid& grid )
            {
                const bool bOwnerValid = unit._owner == RTSSimulation::kNoOwner || ( 0 <= unit._owner && unit._owner < playerCount );
                const bool bFlagsValid = unit._bAlive <= SW_TRUE && unit._bHasRally <= SW_TRUE && unit._bSupplyBlocked <= SW_TRUE;
                const bool bSlotValid  = bOwnerValid && bFlagsValid && generation != 0;
                if ( bSlotValid == false )
                    return false;
                if ( unit._bAlive == SW_FALSE )
                    return true;
                const bool bIDValid       = unit._id.isValid() && unit._id.index() == slot && unit._id.generation() == generation;
                const bool bHPValid       = 0.0f <= unit._hp && unit._hp <= unit._pDef->_hp;
                const bool bProgressValid = 0.0f <= unit._buildProgress && unit._buildProgress <= 1.0f && 0.0f <= unit._productionTimer && 0.0f <= unit._gatherTimer && 0.0f <= unit._charge;
                const bool bAmountValid   = 0 <= unit._resourceLeft && 0 <= unit._cargoAmount && 0 <= unit._supplyReserved && 0 <= unit._kills;
                const bool bCellValid     = unit.isMobile() || grid.isInside( unit._cell );
                const bool bGateValid     = unit._bOpen == SW_FALSE || ( unit._bOpen == SW_TRUE && unit._pDef->_bGate );
                return bIDValid && bHPValid && bProgressValid && bAmountValid && bCellValid && bGateValid;
            }

            /** @brief 탄 유닛의 건물 · 수송이 살아 있고, 같은 편이며, 그 자신은 타고 있지 않은지 봅니다. */
            [[nodiscard]] static bool isContainerValid( const RTSUnit& unit, const PagedArray<RTSUnit, PagedArraySequence>& listUnit )
            {
                if ( unit._bAlive == SW_FALSE || unit.isContained() == false )
                    return true;
                if ( unit._container.index() >= listUnit.size() )
                    return false;
                const RTSUnit& container = listUnit[unit._container.index()];
                const bool     bSameUnit = container._bAlive != SW_FALSE && container._id == unit._container;
                return bSameUnit && container._owner == unit._owner && container.isContained() == false && container._pDef->_garrisonCapacity > 0;
            }

            /** @brief 읽은 빈 슬롯 목록을 봅니다. 겹치거나 살아 있는 슬롯을 내주면 `allocateUnit` 이 살아 있는 유닛을 덮어씁니다. */
            [[nodiscard]] static bool isFreeSlotListValid( const vector<uint32>& listFreeSlot, const PagedArray<RTSUnit, PagedArraySequence>& listUnit )
            {
                vector<uint8> listSeen( listUnit.size(), SW_FALSE );
                for ( const uint32 slot : listFreeSlot )
                {
                    const RTSUnit& unit       = listUnit[slot];
                    const bool     bSlotInUse = unit._bAlive != SW_FALSE || unit._id.isValid();
                    if ( listSeen[slot] != SW_FALSE || bSlotInUse )
                        return false;
                    listSeen[slot] = SW_TRUE;
                }
                return true;
            }

            /** @brief 읽은 플레이어 하나를 봅니다. 팀은 시야 표(`FogOfWar::repaint`)를 바로 찌르는 번호이고, 마지막 알림 걸음은 지금 걸음 @p now 보다 뒤일 수 없습니다. */
            [[nodiscard]] static bool isPlayerValid( const RTSSimulation::Player& player, int32 teamCount, RTSStepCount now )
            {
                const bool bTeamValid  = 0 <= player._team && player._team < teamCount;
                const bool bAlertValid = player._lastUnderAttackAlert.has_value() == false || *player._lastUnderAttackAlert <= now;
                return bTeamValid && bAlertValid && 0 <= player._supplyUsed && 0 <= player._supplyCap && player._bDefeated <= SW_TRUE && player._bHadBuilding <= SW_TRUE;
            }
        };
    } // namespace

    RTSSimulation::RTSSimulation( const RTSCatalog& catalog, int32 width, int32 height )
        : _grid{}
        , _airGrid{}
        , _waterGrid{}
        , _orderController{ *this }
        , _listUnit{}
        , _listGeneration{}
        , _freeSlot{}
        , _listPlayer{}
        , _eventBuffer{}
        , _listTerrainBlocked{}
        , _listWater{}
        , _economy{ *this }
        , _combat{ *this }
        , _garrison{ *this }
        , _vision{ *this }
        , _buckets{}
        , _listBuildingCountScratch{}
        , _pCatalog{ &catalog }
        , _settings{ catalog.getRules() }
        , _stepTimer{ _settings._fixedStep, constant::time::kDefaultMaxFrameSeconds }
        , _stepCount{}
        , _land{}
        , _winningTeam{ kNoTeam }
        , _landRevision{ 0 }
        , _mobileExtent{ 0.0f }
        , _bMatchOver{ SW_FALSE }
    {
        [[maybe_unused]] const bool bGroundGrid = _grid.initialize( width, height, 1.0f, float3{ 0.0f, 0.0f, 0.0f } );
        [[maybe_unused]] const bool bAirGrid    = _airGrid.initialize( width, height, 1.0f, float3{ 0.0f, 0.0f, 0.0f } );
        [[maybe_unused]] const bool bWaterGrid  = _waterGrid.initialize( width, height, 1.0f, float3{ 0.0f, 0.0f, 0.0f } );
        SW_ASSERT( bGroundGrid && bAirGrid && bWaterGrid ); // `tryEmplace` 가 거르는 크기다
        _waterGrid.setAreaCost( 0, 0, width - 1, height - 1, kNavBlockedCost );
        _listTerrainBlocked.assign( MathUtil::multiplySize( _grid.getWidth(), _grid.getHeight() ), SW_FALSE );
        _listWater.assign( _listTerrainBlocked.size(), SW_FALSE );
        _vision.reset( _grid.getWidth(), _grid.getHeight() );
        _buckets.initialize( _grid.getWidth(), _grid.getHeight(), _settings._bucketSize );
    }

    bool RTSSimulation::tryEmplace( optional<RTSSimulation>& outWorld, const RTSCatalog& catalog, int32 width, int32 height )
    {
        outWorld.reset();
        if ( ConfigRangeUtil::validateRanges( catalog.getRules(), "RTSSimulation" ) == false )
            return false;
        const bool bSizeOk = 1 <= width && 1 <= height && GridTopology::isValidSize( width, height );
        if ( bSizeOk == false )
        {
            SW_LOG_ERROR_ID( "RTSSimulation.RTSSimulationRefusedSizeX", "RTSSimulation: refused size %#x%# (both need 1 or more)", width, height );
            return false;
        }
        outWorld.emplace( catalog, width, height );
        return true;
    }

    void RTSSimulation::declareWinner( int32 team )
    {
        const bool bUnknownTeam = team < 0 || team >= _vision.getTeamCount();
        if ( _bMatchOver != SW_FALSE || bUnknownTeam )
            return;
        _winningTeam = team;
        _bMatchOver  = SW_TRUE;
    }

    optional<int32> RTSSimulation::getWinningTeam() const
    {
        return _winningTeam != kNoTeam ? optional<int32>( _winningTeam ) : nullopt;
    }

    void RTSSimulation::setTerrainBlocked( int32 x, int32 y, bool bBlocked )
    {
        if ( _grid.isInside( x, y ) == false )
            return;
        _listTerrainBlocked[static_cast<size_t>( _grid.computeIndex( int2{ x, y } ) )] = bBlocked ? SW_TRUE : SW_FALSE;
        _grid.setBlocked( x, y, bBlocked || isWater( x, y ) || _land.isBlocked( x, y ) );
    }

    void RTSSimulation::setWater( int32 x, int32 y )
    {
        if ( _grid.isInside( x, y ) == false )
            return;
        _listWater[static_cast<size_t>( _grid.computeIndex( int2{ x, y } ) )] = SW_TRUE;
        _grid.setBlocked( x, y, true );
        _waterGrid.setBlocked( x, y, false );
    }

    bool RTSSimulation::isWater( int32 x, int32 y ) const
    {
        return _grid.isInside( x, y ) && _listWater[static_cast<size_t>( _grid.computeIndex( int2{ x, y } ) )] != SW_FALSE;
    }

    const NavGrid& RTSSimulation::getDomainGrid( const RTSUnitDef& def ) const
    {
        if ( def._bAir )
            return _airGrid;
        return def._bNaval ? _waterGrid : _grid;
    }

    bool RTSSimulation::hasRequiredCoast( const hashed_string& buildingID, const int2& cell, int32 footprint ) const
    {
        if ( _pCatalog->needsCoast( buildingID ) == false )
            return true;
        return hasCellAround( cell, footprint, [this]( int32 x, int32 y )
        {
            return isWater( x, y );
        } );
    }

    bool RTSSimulation::isTerrainBlocked( int32 x, int32 y ) const
    {
        return _grid.isInside( x, y ) && _listTerrainBlocked[static_cast<size_t>( _grid.computeIndex( int2{ x, y } ) )] != SW_FALSE;
    }

    void RTSSimulation::claimLand( LandRegistry& land, const int2& origin )
    {
        _land.link( land, origin, hashed_string( "RealTimeStrategy" ) );
        rebuildGrid();
        _landRevision = _land.getRevision();
    }

    void RTSSimulation::rebuildGrid()
    {
        // 칠할 막힘을 먼저 다 구한 뒤 바뀐 칸만 쓴다. 지형 · 땅으로 칠하고 건물 발자국을 다시 덮으면 그대로인 건물 칸이 풀렸다 막히며 격자 리비전이 올라,
        // 땅이 이 월드와 상관없이 바뀌어도(다른 키트의 도로) 모든 흐름장이 다시 구해졌다.
        vector<uint8> listBlocked( _listTerrainBlocked.size(), SW_FALSE );
        for ( int32 y = 0; y < _grid.getHeight(); ++y )
        {
            for ( int32 x = 0; x < _grid.getWidth(); ++x )
            {
                const size_t index    = static_cast<size_t>( _grid.computeIndex( int2{ x, y } ) );
                const bool   bTerrain = _listTerrainBlocked[index] != SW_FALSE || _listWater[index] != SW_FALSE;
                listBlocked[index]    = ( bTerrain || _land.isBlocked( x, y ) ) ? SW_TRUE : SW_FALSE;
            }
        }
        for ( const RTSUnit& unit : _listUnit )
        {
            const bool bStaticBlocker = unit._bAlive != SW_FALSE && unit.isMobile() == false && unit._pDef->_bExtractor == SW_FALSE && unit._bOpen == SW_FALSE;
            if ( bStaticBlocker == false )
                continue;
            const int32 footprint = unit._pDef->_footprint;
            GridTopology::forEachCellInRect( unit._cell, int2{ footprint, footprint }, [&]( int32 x, int32 y )
            {
                if ( _grid.isInside( x, y ) )
                    listBlocked[static_cast<size_t>( _grid.computeIndex( int2{ x, y } ) )] = SW_TRUE;
            } );
        }
        for ( int32 y = 0; y < _grid.getHeight(); ++y )
        {
            for ( int32 x = 0; x < _grid.getWidth(); ++x )
            {
                _grid.setBlocked( x, y, listBlocked[static_cast<size_t>( _grid.computeIndex( int2{ x, y } ) )] != SW_FALSE ); // 같은 값이면 리비전이 오르지 않는다
            }
        }
    }

    int32 RTSSimulation::addPlayer( int32 team, Wallet& wallet, const float3& startPosition, const hashed_string& faction )
    {
        Player player;
        player._team          = MathUtil::max( 0, team );
        player._pWallet       = &wallet;
        player._startPosition = startPosition;
        player._faction       = faction;
        _listPlayer.push_back( player );
        _vision.ensureTeamCount( player._team + 1 );
        const int32 index = static_cast<int32>( _listPlayer.size() ) - 1;
        if ( faction.empty() == false )
            (void)grantResearch( index, faction ); // 진영 이름의 Research 가 있으면 시작 보너스다(AoE 문명 보너스). 없으면 유닛 제한만 쓴다
        return index;
    }

    // ------------------------------------------------------------------------------
    // 유닛 슬롯
    // ------------------------------------------------------------------------------
    RTSUnitID RTSSimulation::allocateUnit()
    {
        // 빈 슬롯은 마지막에 놓인 것부터 다시 나간다(LIFO). 유닛 id 가 그 순서를 따른다.
        const uint32 index = _freeSlot.reserve( _listUnit );
        if ( index < _listUnit.size() )
        {
            _listUnit[index] = RTSUnit{};
            return RTSUnitID::make( index, _listGeneration[index] );
        }
        _listUnit.emplace_back();
        _listGeneration.push_back( 1u );
        return RTSUnitID::make( index, 1u );
    }

    void RTSSimulation::freeDeadUnits()
    {
        for ( size_t index = 0; index < _listUnit.size(); ++index )
        {
            RTSUnit& unit = _listUnit[index];
            if ( unit._bAlive || unit._id.isValid() == false )
                continue;
            _orderController.releaseAllOrders( unit );
            unit._id = RTSUnitID{};
            ++_listGeneration[index];
            if ( _listGeneration[index] == 0 )
                _listGeneration[index] = 1;
            _freeSlot.push( static_cast<uint32>( index ) );
        }
    }

    const RTSUnit* RTSSimulation::findUnit( RTSUnitID unitID ) const
    {
        if ( unitID.isValid() == false || unitID.index() >= _listUnit.size() )
            return nullptr;
        const RTSUnit& unit = _listUnit[unitID.index()];
        return unit._bAlive && unit._id == unitID ? &unit : nullptr;
    }

    RTSUnit* RTSSimulation::findUnitMutable( RTSUnitID unitID )
    {
        return const_cast<RTSUnit*>( findUnit( unitID ) );
    }

    const RTSSimulation::Player* RTSSimulation::findPlayer( int32 player ) const
    {
        return VectorUtil::findAt( _listPlayer, player );
    }

    float3 RTSSimulation::computeFootprintCenter( const int2& cell, int32 footprint ) const
    {
        const float32 half = static_cast<float32>( footprint ) * 0.5f * _grid.getCellSize();
        return float3{ _grid.getOrigin()._x + static_cast<float32>( cell._x ) * _grid.getCellSize() + half, 0.0f,
                       _grid.getOrigin()._z + static_cast<float32>( cell._y ) * _grid.getCellSize() + half };
    }

    void RTSSimulation::placeFootprint( const RTSUnit& unit, bool bBlocked )
    {
        const int32 footprint = unit._pDef->_footprint;
        GridTopology::forEachCellInRect( unit._cell, int2{ footprint, footprint }, [&]( int32 x, int32 y )
        {
            if ( _grid.isInside( x, y ) == false )
                return;
            const bool bTerrain = isTerrainBlocked( x, y ) || isWater( x, y );
            _grid.setBlocked( x, y, bBlocked || bTerrain || _land.isBlocked( x, y ) );
        } );
    }

    RTSUnitID RTSSimulation::spawnUnit( const hashed_string& defID, int32 owner, const float3& position )
    {
        const RTSUnitDef* pDef          = _pCatalog->find( defID );
        const bool        bUnknownOwner = owner != kNoOwner && findPlayer( owner ) == nullptr;
        const bool        bNotPlaceable = pDef == nullptr || pDef->_type == RTSUnitType::Research; // 연구는 판에 놓이지 않는다
        if ( bNotPlaceable || bUnknownOwner )
            return RTSUnitID{};
        int2      cell = _grid.computeCell( position );
        RTSUnitID linkedResource{};
        if ( pDef->isMobile() == false )
        {
            if ( pDef->_bExtractor )
            {
                if ( canPlaceBuilding( defID, cell ) == false )
                    return RTSUnitID{};
                for ( const RTSUnit& other : _listUnit )
                {
                    const bool bNodeAtCell = other._bAlive && other.isResource() && other._pDef->_bNeedsExtractor && other._cell == cell;
                    if ( bNodeAtCell )
                        linkedResource = other._id;
                }
            }
            else
            {
                const auto isWalkable = [this]( int32 x, int32 y )
                { return _grid.isWalkable( x, y ); };
                const bool bNoRoom = GridTopology::isEveryCellInRect( cell, int2{ pDef->_footprint, pDef->_footprint }, isWalkable ) == false;
                if ( bNoRoom || overlapsOpenGate( cell, pDef->_footprint ) )
                    return RTSUnitID{};
            }
        }
        else
        {
            const NavGrid& domain                = getDomainGrid( *pDef );
            const bool     bNoWalkableCellNearby = domain.isWalkable( cell ) == false && domain.tryGetNearestWalkable( cell, 8, cell ) == false;
            if ( bNoWalkableCellNearby )
                return RTSUnitID{};
        }
        const int32 footprint = pDef->_footprint;
        if ( pDef->_type == RTSUnitType::Building && _land.claimRect( cell._x, cell._y, cell._x + footprint - 1, cell._y + footprint - 1, LandTraversal::Blocking ) == false )
            return RTSUnitID{};

        const RTSUnitID unitID = allocateUnit();
        RTSUnit&        unit   = _listUnit[unitID.index()];
        unit._id               = unitID;
        unit._pDef             = pDef;
        unit._owner            = pDef->_type == RTSUnitType::Resource ? kNoOwner : owner;
        unit._hp               = pDef->_hp;
        unit._resourceLeft     = pDef->_resourceAmount;
        unit._linkedResource   = linkedResource;
        _economy.applyResearch( unit );
        if ( pDef->isMobile() )
        {
            const bool bSnapped = getDomainGrid( *pDef ).isWalkable( _grid.computeCell( position ) ) == false;
            unit._position      = bSnapped ? _grid.computeCellCenter( cell ) : float3{ position._x, 0.0f, position._z };
            unit._agent.setPosition( unit._position );
        }
        else
        {
            unit._cell     = cell;
            unit._position = computeFootprintCenter( cell, pDef->_footprint );
            if ( pDef->_bExtractor == SW_FALSE )
                placeFootprint( unit, true );
            if ( pDef->_type == RTSUnitType::Building && owner != kNoOwner )
                _listPlayer[static_cast<size_t>( owner )]._bHadBuilding = SW_TRUE;
        }
        pushEvent( RTSEvent::Type::UnitCreated, unit._owner, unitID, pDef->_id );
        return unitID;
    }

    void RTSSimulation::killUnit( RTSUnit& unit, RTSUnitID killerID )
    {
        if ( unit._bAlive == SW_FALSE )
            return;
        unit._hp = 0.0f;
        // 무너지는 건물의 유닛은 빠져나오고(AoE), 격추 · 파괴된 수송의 유닛은 함께 죽는다(스타크래프트).
        if ( unit.isBuilding() )
        {
            (void)unloadAll( unit._id );
        }
        else
        {
            const vector<RTSUnitID> listPassenger = unit._listPassenger; // 죽으면서 목록에서 빠져 사본으로 돈다
            for ( const RTSUnitID passengerID : listPassenger )
            {
                if ( RTSUnit* pPassenger = findUnitMutable( passengerID ) )
                    killUnit( *pPassenger, killerID );
            }
        }
        _garrison.setContainer( unit, RTSUnitID{} );
        _orderController.releaseAllOrders( unit );
        unit._agent.stop();
        if ( unit.isMobile() == false && unit._pDef->_bExtractor == SW_FALSE )
            placeFootprint( unit, false ); // 정제소는 해당하지 않는다. 간헐천이 그 셀을 계속 막고 있다
        if ( unit._pDef->_type == RTSUnitType::Building )
            _land.releaseRect( unit._cell._x, unit._cell._y, unit._cell._x + unit._pDef->_footprint - 1, unit._cell._y + unit._pDef->_footprint - 1 );
        // 부서진 건물의 생산 대기열 비용은 돌려주지 않는다(스타크래프트와 같다).
        unit._bAlive = SW_FALSE;
        pushEvent( RTSEvent::Type::UnitDied, unit._owner, unit._id, unit._pDef->_id, 0, killerID );
    }

    // ------------------------------------------------------------------------------
    // 시간
    // ------------------------------------------------------------------------------
    float32 RTSSimulation::update( GameSeconds frameTime, float32 timeScale )
    {
        const int32 stepCount = beginFrame( frameTime, timeScale );
        for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            stepOnce();
        }
        return static_cast<float32>( stepCount ) * _stepTimer.getStep().count();
    }

    int32 RTSSimulation::beginFrame( GameSeconds frameTime, float32 timeScale )
    {
        // 다른 키트가 땅을 얻거나 반납했으면 땅 격자를 다시 칠한다. 흐름장은 격자 리비전이 바뀌면 스스로 다시 구한다.
        if ( _land.isBound() && _land.getRevision() != _landRevision )
        {
            rebuildGrid();
            _landRevision = _land.getRevision();
        }
        constexpr int32 kMaxStepsPerFrame = 256; // 배속 상한 × 한 프레임 상한(0.25 초)이 내는 걸음의 몇 배다. 배속 값이 깨져도 한 프레임이 끝없이 돌지 않게 자른다
        return _stepTimer.consumeScaled( frameTime, timeScale, kMaxStepsPerFrame ).getCount();
    }

    void RTSSimulation::stepOnce()
    {
        stepFixed( _stepTimer.getStep() );
    }

    void RTSSimulation::stepFixed( StepSeconds step )
    {
        _stepCount.advance();
        for ( Player& player : _listPlayer )
        {
            player._blackout.update( step );
        }
        {
            SW_PROFILE_SCOPE( "GT.RTS.step.flowField" );
            _orderController.refreshFlowField();
        }
        _economy.computeSupply();
        rebuildBuckets();
        const size_t unitCount = _listUnit.size(); // 이번 걸음에 생긴 유닛은 다음 걸음부터 처리한다
        {
            SW_PROFILE_SCOPE( "GT.RTS.step.units" );
            // 명령 · 전투는 한 스레드로 돈다 — 뒤 유닛이 앞 유닛이 입힌 피해를 읽어 순서가 결과다. 자리는 모두 걸음 시작의 것을 읽고, 이동은 반복이 끝난 뒤 워커로 나눈다(비싼 경로 탐색은 아래 `applyPathResults`).
            for ( size_t index = 0; index < unitCount; ++index )
            {
                RTSUnit& unit = _listUnit[index];
                if ( unit._bAlive )
                    updateUnit( unit, step );
            }
            SW_PROFILE_SCOPE( "GT.RTS.step.units.move" );
            _orderController.updateMovement( unitCount, step.count() );
        }
        {
            SW_PROFILE_SCOPE( "GT.RTS.step.paths" );
            _orderController.applyPathResults();
        }
        {
            SW_PROFILE_SCOPE( "GT.RTS.step.vision" );
            _vision.update( step );
        }
        updateDefeat();
        freeDeadUnits();
    }

    void RTSSimulation::updateUnit( RTSUnit& unit, StepSeconds step )
    {
        const float32 deltaTime = step.count();
        unit._cooldown.update( step );
        unit._repathTimer.update( step );
        if ( unit.isResource() )
            return;
        if ( unit.isContained() )
        {
            _garrison.updateContained( unit );
            return;
        }
        if ( unit.isBuilding() )
        {
            if ( unit.isConstructed() == false )
                return;
            _economy.updateProduction( unit, deltaTime );
            if ( unit._pDef->isSuperweapon() )
                _combat.updateCharge( unit, deltaTime );
            if ( unit._pDef->canAttack() && _economy.isPowered( unit ) )
            {
                if ( findUnit( unit._attackTarget ) == nullptr )
                    unit._attackTarget = _combat.selectAutoTarget( unit, unit.computeRange() );
                _combat.updateCombat( unit );
            }
            return;
        }
        _orderController.updateOrder( unit, deltaTime );
        if ( unit._bAlive == SW_FALSE || unit.isContained() )
            return;
        _combat.updateCombat( unit );
    }

    void RTSSimulation::updateDefeat()
    {
        if ( _bMatchOver != SW_FALSE )
            return;
        vector<int32>& listBuildingCount = _listBuildingCountScratch; // 걸음마다 불려 지역 목록이면 그만큼 할당한다
        listBuildingCount.assign( _listPlayer.size(), 0 );
        for ( const RTSUnit& unit : _listUnit )
        {
            const bool bCountsAsBuilding = unit._bAlive && unit._owner != kNoOwner && unit.isBuilding() && unit._pDef->_bWall == false;
            if ( bCountsAsBuilding )
                ++listBuildingCount[static_cast<size_t>( unit._owner )];
        }
        for ( size_t index = 0; index < _listPlayer.size(); ++index )
        {
            Player&    player            = _listPlayer[index];
            const bool bNotNewlyDefeated = player._bDefeated || player._bHadBuilding == SW_FALSE || listBuildingCount[index] > 0;
            if ( bNotNewlyDefeated )
                continue;
            player._bDefeated = SW_TRUE;
            pushEvent( RTSEvent::Type::PlayerDefeated, static_cast<int32>( index ), RTSUnitID{}, hashed_string{} );
        }
        int32       aliveTeam  = kNoTeam;
        int32       aliveCount = 0;
        const int32 teamCount  = _vision.getTeamCount();
        for ( int32 team = 0; team < teamCount; ++team )
        {
            for ( const Player& player : _listPlayer )
            {
                if ( player._team == team && player._bDefeated == SW_FALSE )
                {
                    aliveTeam = team;
                    ++aliveCount;
                    break;
                }
            }
        }
        // 남은 팀이 0 이면 마지막 팀들이 같은 걸음에 함께 탈락한 무승부다(이긴 팀 없이 끝난다).
        if ( teamCount > 1 && aliveCount <= 1 )
        {
            _winningTeam = aliveTeam;
            _bMatchOver  = SW_TRUE;
        }
    }

    // ------------------------------------------------------------------------------
    // 조회와 배치
    // ------------------------------------------------------------------------------
    void RTSSimulation::queryUnits( const float3& center, float32 radius, vector<RTSUnitID>& outListUnit ) const
    {
        collectUnitsNear( center, radius, RTSSimulationInternal::kMaxUnitExtent, outListUnit );
    }

    void RTSSimulation::collectUnitsNear( const float3& center, float32 radius, float32 maxExtent, vector<RTSUnitID>& outListUnit ) const
    {
        outListUnit.clear();
        _buckets.forEachSlotNear( _grid, center, radius + maxExtent,
                                  [&]( int32 slot )
        {
            const RTSUnit& unit = _listUnit[static_cast<size_t>( slot )];
            if ( unit._bAlive == SW_FALSE )
                return;
            const float32 distance = unit.isMobile() ? float3::getHorizontalDistance( center, unit._position ) - unit._pDef->_radius
                                                     : computeRectDistance( center, unit._cell, unit._pDef->_footprint );
            if ( distance <= radius )
                outListUnit.push_back( unit._id );
        } );
    }

    RTSUnitID RTSSimulation::pickUnit( const float3& position ) const
    {
        NearestList<RTSUnitID, 1> nearest; // 같은 점수면 슬롯이 앞선 쪽
        for ( const RTSUnit& unit : _listUnit )
        {
            if ( unit._bAlive == SW_FALSE || unit.isContained() )
                continue;
            float32 distance = unit.isMobile() ? float3::getHorizontalDistance( position, unit._position ) - unit._pDef->_radius
                                               : computeRectDistance( position, unit._cell, unit._pDef->_footprint );
            if ( distance > 0.0f )
                continue;
            // 유닛이 건물 위에 겹치면 유닛을 고른다(정제소는 간헐천보다 먼저 고른다).
            distance -= unit.isMobile() ? RTSSimulationInternal::kMobileTargetBias : ( unit._pDef->_bExtractor ? RTSSimulationInternal::kExtractorTargetBias : 0.0f );
            nearest.offer( distance, unit._id );
        }
        return nearest.getBest().has_value() ? *nearest.getBest() : RTSUnitID{};
    }

    bool RTSSimulation::overlapsOpenGate( const int2& cell, int32 footprint ) const
    {
        for ( const RTSUnit& unit : _listUnit )
        {
            if ( unit._bAlive == SW_FALSE || unit._bOpen == SW_FALSE )
                continue;
            if ( overlapsFootprint( cell, footprint, unit._cell, unit._pDef->_footprint ) )
                return true;
        }
        return false;
    }

    bool RTSSimulation::tryGetSpawnPosition( const RTSUnit& building, const NavGrid& grid, float3& outPosition ) const
    {
        const float3 toward    = building._bHasRally ? building._rallyPoint : float3{ building._position._x, 0.0f, building._position._z - RTSSimulationInternal::kDefaultRallyOffset };
        const int32  footprint = building._pDef->_footprint;
        for ( int32 ring = 1; ring <= 4; ++ring )
        {
            NearestList<float3, 1> nearest; // 같은 거리면 훑는 순서(행 우선)에서 앞선 칸
            for ( int32 y = building._cell._y - ring; y < building._cell._y + footprint + ring; ++y )
            {
                for ( int32 x = building._cell._x - ring; x < building._cell._x + footprint + ring; ++x )
                {
                    const bool bEdge = x == building._cell._x - ring || y == building._cell._y - ring || x == building._cell._x + footprint + ring - 1 ||
                                       y == building._cell._y + footprint + ring - 1;
                    if ( bEdge == false || grid.isWalkable( x, y ) == false )
                        continue;
                    const float3 center = grid.computeCellCenter( int2{ x, y } );
                    nearest.offer( float3::getHorizontalDistance( center, toward ), center );
                }
            }
            if ( nearest.getBest().has_value() )
            {
                outPosition = *nearest.getBest();
                return true;
            }
        }
        return false;
    }

    bool RTSSimulation::isEnemy( int32 playerA, int32 playerB ) const
    {
        const Player* pA = findPlayer( playerA );
        const Player* pB = findPlayer( playerB );
        return pA != nullptr && pB != nullptr && TeamAttitudeInfo::isHostileTeam( pA->_team, pB->_team );
    }

    float32 RTSSimulation::computeRectDistance( const float3& position, const int2& cell, int32 footprint ) const
    {
        const float32 cellSize = _grid.getCellSize();
        const float32 minX     = _grid.getOrigin()._x + static_cast<float32>( cell._x ) * cellSize;
        const float32 minZ     = _grid.getOrigin()._z + static_cast<float32>( cell._y ) * cellSize;
        const float32 size     = static_cast<float32>( footprint ) * cellSize;
        const float32 dx       = MathUtil::max( 0.0f, MathUtil::max( minX - position._x, position._x - ( minX + size ) ) );
        const float32 dz       = MathUtil::max( 0.0f, MathUtil::max( minZ - position._z, position._z - ( minZ + size ) ) );
        return float2{ dx, dz }.getLength();
    }

    float32 RTSSimulation::computeGap( const float3& position, const RTSUnit& target ) const
    {
        return target.isMobile() ? float3::getHorizontalDistance( position, target._position ) - target._pDef->_radius
                                 : computeRectDistance( position, target._cell, target._pDef->_footprint );
    }

    float32 RTSSimulation::computeEdgeDistance( const RTSUnit& unit, const RTSUnit& target ) const
    {
        if ( target.isMobile() == false )
            return computeRectDistance( unit._position, target._cell, target._pDef->_footprint ) - ( unit.isMobile() ? unit._pDef->_radius : 0.0f );
        if ( unit.isMobile() == false )
            return computeRectDistance( target._position, unit._cell, unit._pDef->_footprint ) - target._pDef->_radius;
        return float3::getHorizontalDistance( unit._position, target._position ) - unit._pDef->_radius - target._pDef->_radius;
    }

    bool RTSSimulation::isWithinReach( const RTSUnit& unit, const RTSUnit& target, float32 reach ) const
    {
        return computeEdgeDistance( unit, target ) <= reach;
    }

    void RTSSimulation::pushEvent( RTSEvent::Type type, int32 player, RTSUnitID unitID, const hashed_string& defID, int32 value, RTSUnitID otherID )
    {
        RTSEvent event;
        event._type   = type;
        event._player = player >= 0 ? optional<int32>( player ) : nullopt; // 유닛의 `_owner` 는 상태 칸이라 주인 없음이 -1 이다
        event._unit   = unitID;
        event._defID  = defID;
        event._value  = value;
        event._other  = otherID;
        if ( const RTSUnit* pUnit = findUnit( unitID ) )
            event._position = pUnit->_position;
        else if ( unitID.isValid() && unitID.index() < _listUnit.size() )
            event._position = _listUnit[unitID.index()]._position;
        _eventBuffer.push( event );
    }

    int64 RTSSimulation::getBalance( int32 player, const hashed_string& resource ) const
    {
        const Player* pPlayer = findPlayer( player );
        return pPlayer != nullptr ? pPlayer->_pWallet->getBalance( resource ) : 0;
    }

    int32 RTSSimulation::countUnits( int32 player, const hashed_string& defID, bool bIncludeUnfinished ) const
    {
        int32 count = 0;
        for ( const RTSUnit& unit : _listUnit )
        {
            const bool bCountsTowardTotal = unit._bAlive && unit._owner == player && unit._pDef->_id == defID && ( bIncludeUnfinished || unit.isConstructed() );
            if ( bCountsTowardTotal )
                ++count;
        }
        return count;
    }

    int32 RTSSimulation::countPlanned( int32 player, const hashed_string& defID ) const
    {
        int32 count = 0;
        for ( const RTSUnit& unit : _listUnit )
        {
            if ( unit._bAlive == SW_FALSE || unit._owner != player )
                continue;
            if ( unit._pDef->_id == defID )
                ++count;
            count += ContainerUtil::countIf( unit._listProduction, [&defID]( const hashed_string& queued )
            { return queued == defID; } );
            count += ContainerUtil::countIf( unit._listOrder, [&defID]( const RTSOrder& order )
            {
                const bool bBuildDef = order._type == RTSOrderType::Build && order._buildID == defID;
                return bBuildDef && order._targetUnit.isValid() == false;
            } );
        }
        return count;
    }

    bool RTSSimulation::canPlaceBuilding( const hashed_string& buildingID, const int2& cell, RTSUnitID ignoreUnit ) const
    {
        const RTSUnitDef* pDef = _pCatalog->find( buildingID );
        if ( pDef == nullptr || pDef->_type != RTSUnitType::Building )
            return false;
        const int32 footprint = pDef->_footprint;
        if ( _grid.isInside( cell ) == false || _grid.isInside( cell._x + footprint - 1, cell._y + footprint - 1 ) == false )
            return false;
        const int2 footprintSize{ footprint, footprint };
        // 남의 땅이면 못 짓는다. 막히지 않은 땅(도로)에도 건물을 짓지 못한다.
        if ( GridTopology::isEveryCellInRect( cell, footprintSize, [this]( int32 x, int32 y )
        { return _land.isUsable( x, y ); } ) == false )
            return false;
        if ( pDef->_bExtractor )
        {
            // 같은 셀 위치에 같은 크기의 빈 가스 간헐천이 있을 때만 놓을 수 있다.
            for ( const RTSUnit& unit : _listUnit )
            {
                const bool bNotMatchingGas = unit._bAlive == SW_FALSE || unit.isResource() == false || unit._pDef->_bNeedsExtractor == false || unit._cell != cell ||
                                             unit._pDef->_footprint != footprint;
                if ( bNotMatchingGas )
                    continue;
                for ( const RTSUnit& other : _listUnit )
                {
                    const bool bExtractorLinked = other._bAlive && other._pDef->_bExtractor && other._linkedResource == unit._id;
                    if ( bExtractorLinked )
                        return false;
                }
                return true;
            }
            return false;
        }
        if ( isGroundFree( buildingID, cell, footprint ) == false )
            return false;
        for ( const RTSUnit& unit : _listUnit )
        {
            const bool bBlockingUnit = unit._bAlive && unit.isMobile() && unit._id != ignoreUnit && unit.isGroundUnit() && unit.isContained() == false &&
                                       computeRectDistance( unit._position, cell, footprint ) < unit._pDef->_radius * RTSSimulationInternal::kPlacementRadiusScale;
            if ( bBlockingUnit )
                return false;
        }
        return overlapsOpenGate( cell, footprint ) == false;
    }

    bool RTSSimulation::isGroundFree( const hashed_string& buildingID, const int2& cell, int32 footprint ) const
    {
        const bool bFree = GridTopology::isEveryCellInRect( cell, int2{ footprint, footprint }, [this]( int32 x, int32 y )
        { return _grid.isInside( x, y ) && _grid.isWalkable( x, y ) && _land.isUsable( x, y ); } );
        return bFree && hasRequiredCoast( buildingID, cell, footprint );
    }

    void RTSSimulation::collectOccupiedCells( vector<uint8>& outListOccupied ) const
    {
        outListOccupied.assign( static_cast<size_t>( _grid.getWidth() ) * static_cast<size_t>( _grid.getHeight() ), SW_FALSE );
        for ( const RTSUnit& unit : _listUnit )
        {
            if ( unit._bAlive == SW_FALSE || unit.isContained() )
                continue;
            const bool bGroundMobile = unit.isMobile() && unit.isGroundUnit();
            if ( bGroundMobile == false && unit._bOpen == SW_FALSE )
                continue;
            // 발자국까지 거리는 그 칸들까지 거리의 최솟값이라, 유닛마다 닿는 칸만 칠하면 자리마다 재는 것과 같다.
            const float32 reach    = unit._pDef->_radius * RTSSimulationInternal::kPlacementRadiusScale;
            const int32   cellSpan = bGroundMobile ? static_cast<int32>( reach / _grid.getCellSize() ) + 1 : 0;
            const int2    origin   = bGroundMobile ? _grid.computeCell( unit._position ) - int2{ cellSpan, cellSpan } : unit._cell;
            const int32   size     = bGroundMobile ? cellSpan * 2 + 1 : unit._pDef->_footprint;
            GridTopology::forEachCellInRect( origin, int2{ size, size }, [&]( int32 x, int32 y )
            {
                const bool bTouched = bGroundMobile == false || computeRectDistance( unit._position, int2{ x, y }, 1 ) < reach;
                if ( bTouched && _grid.isInside( x, y ) )
                    outListOccupied[static_cast<size_t>( _grid.computeIndex( int2{ x, y } ) )] = SW_TRUE;
            } );
        }
    }

    bool RTSSimulation::tryGetBuildSite( const hashed_string& buildingID, const float3& nearPosition, int32 minRadius, int32 maxRadius, int2& outCell ) const
    {
        const RTSUnitDef* pDef = _pCatalog->find( buildingID );
        if ( pDef == nullptr || pDef->_type != RTSUnitType::Building )
            return false;
        if ( pDef->_bExtractor )
        {
            float32 bestDistance = static_cast<float32>( maxRadius ) + 1.0f;
            bool    bFound       = false;
            for ( const RTSUnit& unit : _listUnit )
            {
                const bool bNotGasResource = unit._bAlive == SW_FALSE || unit.isResource() == false || unit._pDef->_bNeedsExtractor == false;
                if ( bNotGasResource )
                    continue;
                const float32 distance = float3::getHorizontalDistance( nearPosition, unit._position );
                if ( distance < bestDistance && canPlaceBuilding( buildingID, unit._cell ) )
                {
                    bestDistance = distance;
                    outCell      = unit._cell;
                    bFound       = true;
                }
            }
            return bFound;
        }
        const int32 footprint = pDef->_footprint;
        const int2  center    = _grid.computeCell( nearPosition );

        vector<uint8> listOccupied;
        collectOccupiedCells( listOccupied );
        const auto isFree = [this, &listOccupied]( int32 x, int32 y )
        { return listOccupied[static_cast<size_t>( _grid.computeIndex( int2{ x, y } ) )] == SW_FALSE; };
        for ( int32 ring = MathUtil::max( 0, minRadius ); ring <= maxRadius; ++ring )
        {
            for ( int32 offsetY = -ring; offsetY <= ring; ++offsetY )
            {
                for ( int32 offsetX = -ring; offsetX <= ring; ++offsetX )
                {
                    if ( MathUtil::max( MathUtil::abs( offsetX ), MathUtil::abs( offsetY ) ) != ring )
                        continue;
                    const int2 cell{ center._x + offsetX - footprint / 2, center._y + offsetY - footprint / 2 };
                    const bool bPlaceable = isGroundFree( buildingID, cell, footprint ) && GridTopology::isEveryCellInRect( cell, int2{ footprint, footprint }, isFree );
                    if ( bPlaceable == false )
                        continue;
                    // 둘레 한 셀은 비워 둔다. 경로를 막지 않기 위해서다.
                    const int2 ringOrigin{ cell._x - 1, cell._y - 1 };
                    const int2 ringSize{ footprint + 2, footprint + 2 };
                    if ( GridTopology::isEveryCellInRect( ringOrigin, ringSize, [this]( int32 x, int32 y )
                    { return _grid.isWalkable( x, y ) || isWater( x, y ); } ) )
                    {
                        outCell = cell;
                        return true;
                    }
                }
            }
        }
        return false;
    }

    RTSUnitID RTSSimulation::findNearestResource( const float3& position, const hashed_string& resource, float32 maxDistance ) const
    {
        NearestList<RTSUnitID, 1, NearestTie::Last> nearest( maxDistance ); // 같은 거리면 슬롯이 뒤인 쪽
        for ( const RTSUnit& unit : _listUnit )
        {
            const bool bNotUsableResource = unit._bAlive == SW_FALSE || unit.isResource() == false || unit._pDef->_bNeedsExtractor || unit._pDef->_resource != resource || unit._resourceLeft <= 0;
            if ( bNotUsableResource )
                continue;
            nearest.offer( float3::getHorizontalDistance( position, unit._position ), unit._id );
        }
        return nearest.getBest().has_value() ? *nearest.getBest() : RTSUnitID{};
    }

    void RTSSimulation::rebuildBuckets()
    {
        _buckets.beginRebuild( _listUnit.size() );
        for ( size_t index = 0; index < _listUnit.size(); ++index )
        {
            const RTSUnit& unit = _listUnit[index];
            if ( unit._bAlive && unit.isContained() == false )
                _buckets.insert( static_cast<int32>( index ), _grid.computeCell( unit._position ) );
        }
        _mobileExtent = _pCatalog->computeMaxMobileRadius();
    }

    // ------------------------------------------------------------------------------
    // 명령 분배
    // ------------------------------------------------------------------------------
    RTSCommandResult RTSSimulation::issueSmart( RTSUnitID unitID, const float3& position, RTSUnitID targetID, bool bQueue )
    {
        RTSUnit* pUnit = findUnitMutable( unitID );
        if ( pUnit == nullptr )
            return RTSCommandResult::InvalidUnit;
        if ( pUnit->isMobile() == false )
        {
            setRallyPoint( unitID, position );
            return RTSCommandResult::Ok;
        }
        const RTSUnit* pTarget = findUnit( targetID );
        if ( pTarget != nullptr && pTarget->_id != unitID )
        {
            if ( _garrison.canEnter( *pUnit, *pTarget ) )
                return issueEnter( unitID, targetID, bQueue );
            if ( isEnemy( pUnit->_owner, pTarget->_owner ) && _combat.canAttack( *pUnit, *pTarget ) )
                return issueAttack( unitID, targetID, bQueue );
            if ( pUnit->_pDef->_bWorker )
            {
                if ( issueGather( unitID, targetID, bQueue ) == RTSCommandResult::Ok )
                    return RTSCommandResult::Ok;
                const bool bShouldAssistBuild = pTarget->isBuilding() && pTarget->_owner == pUnit->_owner && pTarget->isConstructed() == false;
                if ( bShouldAssistBuild )
                {
                    RTSOrder order;
                    order._type       = RTSOrderType::Build;
                    order._buildID    = pTarget->_pDef->_id;
                    order._buildCell  = pTarget->_cell;
                    order._targetUnit = targetID;
                    order._target     = pTarget->_position;
                    return _orderController.pushOrder( *pUnit, order, bQueue );
                }
            }
        }
        return issueMove( unitID, position, bQueue );
    }

    int32 RTSSimulation::applyCommand( int32 player, const RTSCommand& command )
    {
        vector<RTSUnitID> listOwned;
        listOwned.reserve( command._listUnit.size() );
        for ( const RTSUnitID unitID : command._listUnit )
        {
            const RTSUnit* pUnit = findUnit( unitID );
            if ( pUnit != nullptr && pUnit->_owner == player )
                listOwned.push_back( unitID );
        }
        if ( listOwned.empty() )
            return 0;
        const bool bQueue = command._bQueue != SW_FALSE;
        int32      count  = 0;
        switch ( command._type )
        {
            case RTSCommandType::Smart:
                for ( const RTSUnitID unitID : listOwned )
                {
                    count += issueSmart( unitID, command._target, command._targetID, bQueue ) == RTSCommandResult::Ok ? 1 : 0;
                }
                break;
            case RTSCommandType::GroupMove:
                count = issueGroupMove( listOwned, command._target, command._bAttackMove != SW_FALSE, bQueue, command._bFormation != SW_FALSE );
                break;
            case RTSCommandType::Unload:
                for ( const RTSUnitID unitID : listOwned )
                {
                    count += unloadAll( unitID );
                }
                break;
            case RTSCommandType::Trade:
                for ( const RTSUnitID unitID : listOwned )
                {
                    count += trade( unitID, command._defID, command._boughtResource ) == RTSCommandResult::Ok ? 1 : 0;
                }
                break;
            case RTSCommandType::Gate:
                for ( const RTSUnitID unitID : listOwned )
                {
                    count += toggleGate( unitID ) == RTSCommandResult::Ok ? 1 : 0;
                }
                break;
            case RTSCommandType::Patrol:
                for ( const RTSUnitID unitID : listOwned )
                {
                    count += issuePatrol( unitID, command._target, bQueue ) == RTSCommandResult::Ok ? 1 : 0;
                }
                break;
            case RTSCommandType::Stance:
                for ( const RTSUnitID unitID : listOwned )
                {
                    count += issueStance( unitID, command._stance ) == RTSCommandResult::Ok ? 1 : 0;
                }
                break;
            case RTSCommandType::Hold:
            case RTSCommandType::Stop:
                for ( const RTSUnitID unitID : listOwned )
                {
                    const RTSCommandResult result = command._type == RTSCommandType::Hold ? _orderController.issueHold( unitID ) : _orderController.issueStop( unitID );
                    count += result == RTSCommandResult::Ok ? 1 : 0;
                }
                break;
            case RTSCommandType::Build:
                count = issueBuild( listOwned.front(), command._defID, command._cell, bQueue ) == RTSCommandResult::Ok ? 1 : 0;
                break;
            case RTSCommandType::Train:
                count = train( listOwned.front(), command._defID ) == RTSCommandResult::Ok ? 1 : 0;
                break;
            case RTSCommandType::Rally:
                for ( const RTSUnitID unitID : listOwned )
                {
                    const RTSUnit* pUnit = findUnit( unitID );
                    if ( pUnit->isBuilding() == false )
                        continue;
                    setRallyPoint( unitID, command._target );
                    ++count;
                }
                break;
            case RTSCommandType::CancelTrain:
                count = cancelTrain( listOwned.front() ) ? 1 : 0;
                break;
            case RTSCommandType::Launch:
                for ( const RTSUnitID unitID : listOwned )
                {
                    count += launchSuperweapon( unitID, command._target ) == RTSCommandResult::Ok ? 1 : 0;
                }
                break;
            case RTSCommandType::Count:
                break;
        }
        return count;
    }

    // ------------------------------------------------------------------------------
    // 상태 쓰기와 읽기(핫 리로드, 세이브)
    // ------------------------------------------------------------------------------
    void RTSSimulation::serializeState( StateIO& io )
    {
        using Internal = RTSSimulationInternal;
        // 이 형식은 복사하지 않는다 — 읽기는 새 목록에 받아 끝까지 맞으면 옮기고, 쓰기는 지금 목록을 그대로 놓는다.
        io.expect( _grid.getWidth() );
        io.expect( _grid.getHeight() );
        vector<uint8>  restoredTerrain;
        vector<uint8>& listTerrainBlocked = io.isWriting() ? _listTerrainBlocked : restoredTerrain;
        io.value( listTerrainBlocked );
        if ( io.validate( listTerrainBlocked.size() == _listTerrainBlocked.size() ) == false )
            return;
        for ( const uint8 bBlocked : listTerrainBlocked )
        {
            io.validate( bBlocked <= SW_TRUE );
        }
        vector<uint8>  restoredWater;
        vector<uint8>& listWater = io.isWriting() ? _listWater : restoredWater;
        io.value( listWater );
        if ( io.validate( listWater.size() == _listWater.size() ) == false )
            return;
        for ( const uint8 bWater : listWater )
        {
            io.validate( bWater <= SW_TRUE );
        }

        uint32 unitCount = static_cast<uint32>( _listUnit.size() );
        io.serializeCount( Internal::kMinUnitStateBytes, unitCount );
        if ( io.isOk() == false )
            return;
        PagedArray<RTSUnit, PagedArraySequence> restoredUnit;
        vector<uint32>                          listRestoredGeneration;
        vector<uint8>                           listFlowFieldOrder; // 무리 이동 명령마다 흐름장이 있었는지(유닛, 명령 순서)
        if ( io.isReading() )
            listRestoredGeneration.resize( unitCount );
        PagedArray<RTSUnit, PagedArraySequence>& listUnit       = io.isWriting() ? _listUnit : restoredUnit;
        vector<uint32>&                          listGeneration = io.isWriting() ? _listGeneration : listRestoredGeneration;
        for ( uint32 index = 0; index < unitCount; ++index )
        {
            io.value( listGeneration[index] );
            RTSUnit& unit = io.isWriting() ? listUnit[index] : listUnit.emplace_back();
            Internal::serializeUnit( io, _pCatalog, _settings, unit, listFlowFieldOrder );
            if ( io.isOk() == false )
                return;
            if ( io.isReading() && io.validate( Internal::isUnitValid( unit, index, listGeneration[index], static_cast<int32>( _listPlayer.size() ), _grid ) ) == false )
                return;
        }

        for ( uint32 index = 0; index < unitCount && io.isReading(); ++index )
        {
            if ( io.validate( Internal::isContainerValid( listUnit[index], listUnit ) ) == false )
                return;
        }

        // 쓸 때는 빈 칸 스택의 사본을 싣는다(저장 경로라 복사 한 번), 읽을 때는 검사를 마친 뒤에야 `restore` 로 바꾼다.
        vector<uint32> listFreeSlot = io.isWriting() ? _freeSlot.getIndices() : vector<uint32>{};
        io.list( listFreeSlot, sizeof( uint32 ), [&]( uint32& slot )
        {
            io.value( slot );
            io.validate( slot < unitCount );
        } );
        uint32 playerCount = static_cast<uint32>( _listPlayer.size() );
        io.serializeCount( Internal::kMinPlayerStateBytes, playerCount );
        // 지갑은 플레이어를 추가한 쪽이 빌려 준 것이라 싣지 않는다. 같은 수의 플레이어를 먼저 추가한 월드에만 읽어야 한다.
        if ( io.validate( playerCount == _listPlayer.size() ) == false )
            return;
        if ( io.isReading() && io.validate( Internal::isFreeSlotListValid( listFreeSlot, listUnit ) ) == false )
            return;
        vector<Player> listRestoredPlayer;
        if ( io.isReading() )
        {
            listRestoredPlayer.resize( playerCount );
            for ( uint32 playerIndex = 0; playerIndex < playerCount; ++playerIndex )
            {
                listRestoredPlayer[playerIndex]._pWallet = _listPlayer[playerIndex]._pWallet;
            }
        }
        vector<Player>& listPlayer = io.isWriting() ? _listPlayer : listRestoredPlayer;
        for ( Player& player : listPlayer )
        {
            Internal::serializePlayer( io, _pCatalog, player );
        }
        // 시야는 사본에 읽는다 — 뒤가 깨졌으면 상태를 그대로 둬야 한다. 쓸 때도 사본을 싣는다(저장 경로라 복사 한 번).
        FogOfWar fog = _vision.getFog();
        io.value( fog );
        FixedStepTimer stepTimer   = _stepTimer;
        RTSStepCount   stepCount   = _stepCount;
        int32          winningTeam = _winningTeam;
        uint8          bMatchOver  = _bMatchOver;
        io.value( stepTimer );
        io.value( stepCount );
        io.value( winningTeam );
        io.flag( bMatchOver );
        if ( io.isWriting() || io.isOk() == false )
            return;
        const int32 teamCount = fog.getTeamCount();
        io.validate( winningTeam == kNoTeam || ( 0 <= winningTeam && winningTeam < teamCount && bMatchOver != SW_FALSE ) );
        for ( const Player& player : listPlayer )
        {
            io.validate( Internal::isPlayerValid( player, teamCount, stepCount ) );
        }
        if ( io.isOk() == false )
            return;

        _listTerrainBlocked = std::move( restoredTerrain );
        _listWater          = std::move( restoredWater );
        _listUnit           = std::move( restoredUnit );
        _listGeneration     = std::move( listRestoredGeneration );
        _freeSlot.restore( std::move( listFreeSlot ) );
        _listPlayer = std::move( listRestoredPlayer );
        _vision.setFog( std::move( fog ) );
        _eventBuffer.clear();
        _orderController.clearFlowField();
        _stepTimer   = stepTimer;
        _stepCount   = stepCount;
        _winningTeam = winningTeam;
        _bMatchOver  = bMatchOver;

        // 격자는 땅과 서 있는 건물, 자원의 발자국으로 다시 칠한다(`rebuildGrid`). 같은 데이터에서 나오므로 저장하지 않는다.
        const int32   width    = _grid.getWidth();
        const int32   height   = _grid.getHeight();
        const float32 cellSize = _grid.getCellSize();
        const float3  origin   = _grid.getOrigin();
        if ( io.validate( _grid.initialize( width, height, cellSize, origin ) ) == false )
            return;
        rebuildGrid();
        for ( int32 y = 0; y < height; ++y )
        {
            for ( int32 x = 0; x < width; ++x )
            {
                _waterGrid.setBlocked( x, y, isWater( x, y ) == false );
            }
        }
        restoreUnits( listFlowFieldOrder );
        rebuildBuckets();
    }

    void RTSSimulation::restoreUnits( const vector<uint8>& listFlowFieldOrder )
    {
        size_t flowFieldOrderIndex = 0;
        for ( RTSUnit& unit : _listUnit )
        {
            if ( unit._bAlive != SW_FALSE )
            {
                _economy.applyResearch( unit );
                if ( unit.isMobile() )
                    unit._agent.setPosition( unit._position );
                if ( RTSUnit* pContainer = findUnitMutable( unit._container ) )
                    pContainer->_listPassenger.push_back( unit._id ); // 슬롯 순서로 돈다
            }
            for ( RTSOrder& order : unit._listOrder )
            {
                const bool bFlowField = listFlowFieldOrder[flowFieldOrderIndex++] != SW_FALSE;
                if ( bFlowField && unit._bAlive != SW_FALSE )
                    _orderController.restoreFlowField( order );
            }
        }
    }

    // ------------------------------------------------------------------------------
    // 명령 · 이동
    // ------------------------------------------------------------------------------
    RTSSimulation::OrderController::OrderController( RTSSimulation& simulation )
        : _simulation{ simulation }
        , _flowParams{}
        , _waterPathfinder{}
        , _pathSolver{ simulation._grid }
        , _pathQueue{ _pathSolver }
        , _listQueryScratch{}
    {
    }

    RTSCommandResult RTSSimulation::OrderController::pushOrder( RTSUnit& unit, const RTSOrder& order, bool bQueue )
    {
        if ( unit.isContained() )
            return RTSCommandResult::CannotDo; // 탄 유닛은 내린 뒤에만 명령을 받는다
        if ( bQueue == false )
            clearOrders( unit );
        unit._listOrder.push_back( order );
        if ( unit._listOrder.size() == 1 )
            beginOrder( unit );
        return RTSCommandResult::Ok;
    }

    void RTSSimulation::OrderController::beginOrder( RTSUnit& unit )
    {
        unit._bOrderStarted = SW_FALSE;
        unit._attackTarget  = RTSUnitID{};
        unit._repathTimer.clear();
        if ( unit._listOrder.empty() )
        {
            unit._agent.stop();
            return;
        }
        if ( unit._listOrder.front()._type == RTSOrderType::Gather )
            unit._gatherPhase = unit._cargoAmount > 0 ? RTSGatherPhase::Returning : RTSGatherPhase::ToResource;
    }

    void RTSSimulation::OrderController::releaseOrder( RTSUnit& unit, RTSOrder& order )
    {
        if ( order._pFlowField != nullptr )
        {
            _flowParams.release( order._pFlowField );
            order._pFlowField = nullptr;
        }
        if ( order._type == RTSOrderType::Gather || order._type == RTSOrderType::Build )
        {
            RTSUnit* pTarget = _simulation.findUnitMutable( order._targetUnit );
            if ( pTarget != nullptr && pTarget->_harvester == unit._id )
                pTarget->_harvester = RTSUnitID{};
            if ( pTarget != nullptr && pTarget->_builder == unit._id )
                pTarget->_builder = RTSUnitID{};
        }
    }

    void RTSSimulation::OrderController::finishOrder( RTSUnit& unit )
    {
        if ( unit._listOrder.empty() )
            return;
        releaseOrder( unit, unit._listOrder.front() );
        unit._listOrder.pop_front();
        beginOrder( unit );
    }

    void RTSSimulation::OrderController::releaseAllOrders( RTSUnit& unit )
    {
        for ( RTSOrder& order : unit._listOrder )
        {
            releaseOrder( unit, order );
        }
        unit._listOrder.clear();
    }

    void RTSSimulation::OrderController::clearOrders( RTSUnit& unit )
    {
        releaseAllOrders( unit );
        beginOrder( unit );
    }

    RTSCommandResult RTSSimulation::OrderController::issuePointOrder( RTSUnitID unitID, RTSOrderType type, const float3& target, bool bQueue )
    {
        RTSUnit* pUnit = _simulation.findUnitMutable( unitID );
        if ( pUnit == nullptr )
            return RTSCommandResult::InvalidUnit;
        if ( pUnit->isMobile() == false )
            return RTSCommandResult::CannotDo;
        RTSOrder order;
        order._type   = type == RTSOrderType::AttackMove && pUnit->_pDef->canAttack() == false ? RTSOrderType::Move : type; // 못 쏘는 유닛은 그냥 간다
        order._target = target;
        return pushOrder( *pUnit, order, bQueue );
    }

    RTSCommandResult RTSSimulation::OrderController::pushTargetOrder( RTSUnit& unit, RTSOrderType type, const RTSUnit& target, bool bQueue )
    {
        RTSOrder order;
        order._type       = type;
        order._targetUnit = target._id;
        order._target     = target._position;
        return pushOrder( unit, order, bQueue );
    }

    RTSCommandResult RTSSimulation::OrderController::issueMove( RTSUnitID unitID, const float3& target, bool bQueue )
    {
        return issuePointOrder( unitID, RTSOrderType::Move, target, bQueue );
    }

    RTSCommandResult RTSSimulation::OrderController::issueAttackMove( RTSUnitID unitID, const float3& target, bool bQueue )
    {
        return issuePointOrder( unitID, RTSOrderType::AttackMove, target, bQueue );
    }

    RTSCommandResult RTSSimulation::OrderController::issueAttack( RTSUnitID unitID, RTSUnitID targetID, bool bQueue )
    {
        RTSUnit*       pUnit   = _simulation.findUnitMutable( unitID );
        const RTSUnit* pTarget = _simulation.findUnit( targetID );
        if ( pUnit == nullptr || pTarget == nullptr )
            return RTSCommandResult::InvalidUnit;
        if ( pUnit->isMobile() == false || _simulation._combat.canAttack( *pUnit, *pTarget ) == false )
            return RTSCommandResult::CannotDo;
        return pushTargetOrder( *pUnit, RTSOrderType::Attack, *pTarget, bQueue );
    }

    RTSCommandResult RTSSimulation::OrderController::issueGather( RTSUnitID unitID, RTSUnitID assetID, bool bQueue )
    {
        RTSUnit*       pUnit   = _simulation.findUnitMutable( unitID );
        const RTSUnit* pTarget = _simulation.findUnit( assetID );
        if ( pUnit == nullptr || pTarget == nullptr )
            return RTSCommandResult::InvalidUnit;
        if ( pUnit->_pDef->_bWorker == SW_FALSE )
            return RTSCommandResult::CannotDo;
        const bool bOpenNode  = pTarget->isResource() && pTarget->_pDef->_bNeedsExtractor == false;
        const bool bExtractor = pTarget->_pDef->_bExtractor && pTarget->_owner == pUnit->_owner && pTarget->isConstructed();
        if ( bOpenNode == false && bExtractor == false )
            return RTSCommandResult::CannotDo;
        return pushTargetOrder( *pUnit, RTSOrderType::Gather, *pTarget, bQueue );
    }

    RTSCommandResult RTSSimulation::OrderController::issueBuild( RTSUnitID workerID, const hashed_string& buildingID, const int2& cell, bool bQueue )
    {
        RTSUnit* pWorker = _simulation.findUnitMutable( workerID );
        if ( pWorker == nullptr )
            return RTSCommandResult::InvalidUnit;
        const RTSUnitDef* pDef         = _simulation._pCatalog->find( buildingID );
        const bool        bCannotBuild = pDef == nullptr || pDef->_type != RTSUnitType::Building || pWorker->_pDef->_bWorker == SW_FALSE || pDef->_producedBy != pWorker->_pDef->_id;
        if ( bCannotBuild )
            return RTSCommandResult::CannotDo;
        const RTSCommandResult costResult = _simulation._economy.evaluateCost( pWorker->_owner, *pDef );
        if ( costResult != RTSCommandResult::Ok )
            return costResult;
        if ( _simulation.canPlaceBuilding( buildingID, cell, workerID ) == false )
            return RTSCommandResult::InvalidPlacement;
        RTSOrder order;
        order._type      = RTSOrderType::Build;
        order._buildID   = buildingID;
        order._buildCell = cell;
        order._target    = _simulation.computeFootprintCenter( cell, pDef->_footprint );
        return pushOrder( *pWorker, order, bQueue );
    }

    RTSCommandResult RTSSimulation::OrderController::issuePatrol( RTSUnitID unitID, const float3& target, bool bQueue )
    {
        RTSUnit* pUnit = _simulation.findUnitMutable( unitID );
        if ( pUnit == nullptr )
            return RTSCommandResult::InvalidUnit;
        const bool bCannotPatrol = pUnit->isMobile() == false || float3::getHorizontalDistance( pUnit->_position, target ) < _simulation._grid.getCellSize();
        if ( bCannotPatrol )
            return RTSCommandResult::CannotDo;
        RTSOrder order;
        order._type   = RTSOrderType::Patrol;
        order._target = target;
        order._origin = pUnit->_position;
        return pushOrder( *pUnit, order, bQueue );
    }

    RTSCommandResult RTSSimulation::OrderController::issueStance( RTSUnitID unitID, RTSStance stance )
    {
        RTSUnit* pUnit = _simulation.findUnitMutable( unitID );
        if ( pUnit == nullptr )
            return RTSCommandResult::InvalidUnit;
        if ( pUnit->isMobile() == false )
            return RTSCommandResult::CannotDo;
        pUnit->_stance               = stance;
        const RTSOrder* const pOrder = pUnit->findOrder();
        if ( pOrder == nullptr || pOrder->_type != RTSOrderType::Attack )
            pUnit->_attackTarget = RTSUnitID{}; // 앞 태세가 고른 목표는 버린다
        return RTSCommandResult::Ok;
    }

    RTSCommandResult RTSSimulation::OrderController::issueEnter( RTSUnitID unitID, RTSUnitID targetID, bool bQueue )
    {
        RTSUnit*       pUnit   = _simulation.findUnitMutable( unitID );
        const RTSUnit* pTarget = _simulation.findUnit( targetID );
        if ( pUnit == nullptr || pTarget == nullptr )
            return RTSCommandResult::InvalidUnit;
        if ( _simulation._garrison.canEnter( *pUnit, *pTarget ) == false )
            return RTSCommandResult::CannotDo;
        return pushTargetOrder( *pUnit, RTSOrderType::Enter, *pTarget, bQueue );
    }

    RTSCommandResult RTSSimulation::OrderController::issueHold( RTSUnitID unitID )
    {
        RTSUnit* pUnit = _simulation.findUnitMutable( unitID );
        if ( pUnit == nullptr )
            return RTSCommandResult::InvalidUnit;
        if ( pUnit->isMobile() == false )
            return RTSCommandResult::CannotDo;
        RTSOrder order;
        order._type   = RTSOrderType::Hold;
        order._target = pUnit->_position;
        return pushOrder( *pUnit, order, false );
    }

    RTSCommandResult RTSSimulation::OrderController::issueStop( RTSUnitID unitID )
    {
        RTSUnit* pUnit = _simulation.findUnitMutable( unitID );
        if ( pUnit == nullptr )
            return RTSCommandResult::InvalidUnit;
        clearOrders( *pUnit );
        return RTSCommandResult::Ok;
    }

    int32 RTSSimulation::OrderController::issueGroupMove( const vector<RTSUnitID>& listUnit, const float3& target, bool bAttackMove, bool bQueue, bool bFormation )
    {
        // 대형: 사거리가 짧은 유닛이 앞줄에 서게 정렬하고, 진행 방향을 앞으로 하는 정사각에 가까운 자리를 나눠 준다.
        if ( bFormation && listUnit.size() > 1 )
        {
            vector<RTSUnitID> listMember;
            float3            centroid{};
            for ( const RTSUnitID unitID : listUnit )
            {
                const RTSUnit* pUnit = _simulation.findUnit( unitID );
                if ( pUnit == nullptr || pUnit->isMobile() == false )
                    continue;
                listMember.push_back( unitID );
                centroid += pUnit->_position;
            }
            if ( listMember.empty() )
                return 0;
            VectorUtil::sort<SortStability::Stable>( listMember, [this]( RTSUnitID left, RTSUnitID right )
            { return _simulation.findUnit( left )->computeRange() < _simulation.findUnit( right )->computeRange(); } );
            centroid *= 1.0f / static_cast<float32>( listMember.size() );
            const float3  forward = float3{ target._x - centroid._x, 0.0f, target._z - centroid._z }.normalizedOr( float3{ 0.0f, 0.0f, 1.0f }, MathUtil::kCoarseEpsilon );
            const float3  side{ forward._z, 0.0f, -forward._x };
            const int32   columns = MathUtil::max( 1, static_cast<int32>( MathUtil::ceil( MathUtil::sqrt( static_cast<float32>( listMember.size() ) ) ) ) );
            const float32 spacing = _simulation._settings._formationSpacing;
            const float32 maxX    = static_cast<float32>( _simulation._grid.getWidth() ) - 0.5f;
            const float32 maxZ    = static_cast<float32>( _simulation._grid.getHeight() ) - 0.5f;
            for ( size_t index = 0; index < listMember.size(); ++index )
            {
                const int32   slot   = static_cast<int32>( index );
                const float32 across = ( static_cast<float32>( slot % columns ) - static_cast<float32>( columns - 1 ) * 0.5f ) * spacing;
                const int32   row    = slot / columns;
                const float32 back   = static_cast<float32>( row ) * spacing;
                RTSUnit*      pUnit  = _simulation.findUnitMutable( listMember[index] );
                RTSOrder      order;
                order._type      = bAttackMove && pUnit->_pDef->canAttack() ? RTSOrderType::AttackMove : RTSOrderType::Move;
                order._target    = target + side * across - forward * back;
                order._target._x = MathUtil::clamp( order._target._x, 0.5f, maxX );
                order._target._z = MathUtil::clamp( order._target._z, 0.5f, maxZ );
                (void)pushOrder( *pUnit, order, bQueue );
            }
            return static_cast<int32>( listMember.size() );
        }
        int32 groundCount = 0;
        for ( const RTSUnitID unitID : listUnit )
        {
            const RTSUnit* pUnit         = _simulation.findUnit( unitID );
            const bool     bGroundMobile = pUnit != nullptr && pUnit->isMobile() && pUnit->isGroundUnit();
            if ( bGroundMobile )
                ++groundCount;
        }
        const float32 arriveRadius = 0.5f + 0.5f * MathUtil::sqrt( static_cast<float32>( listUnit.size() ) );
        const bool    bUseField    = groundCount >= _simulation._settings._flowFieldGroupSize;
        const int2    goalCell     = _simulation._grid.computeCell( target );
        int32         issuedCount  = 0;
        for ( const RTSUnitID unitID : listUnit )
        {
            RTSUnit* pUnit = _simulation.findUnitMutable( unitID );
            if ( pUnit == nullptr || pUnit->isMobile() == false )
                continue;
            RTSOrder order;
            order._type         = bAttackMove && pUnit->_pDef->canAttack() ? RTSOrderType::AttackMove : RTSOrderType::Move;
            order._target       = target;
            order._arriveRadius = listUnit.size() > 1 ? arriveRadius : 0.0f;
            if ( bUseField && pUnit->isGroundUnit() )
                order._pFlowField = _flowParams.acquire( _simulation._grid, goalCell );
            (void)pushOrder( *pUnit, order, bQueue );
            ++issuedCount;
        }
        return issuedCount;
    }

    void RTSSimulation::OrderController::refreshFlowField()
    {
        _flowParams.refreshStale( _simulation._grid, GameInstanceSubsystem::findSubsystem<TaskSubsystem>() );
    }

    void RTSSimulation::OrderController::restoreFlowField( RTSOrder& order )
    {
        order._pFlowField = _flowParams.acquire( _simulation._grid, _simulation._grid.computeCell( order._target ) );
    }

    void RTSSimulation::OrderController::updateOrder( RTSUnit& unit, float32 deltaTime )
    {
        const bool    bAutoAcquire  = unit._pDef->canAttack() && unit._pDef->_bWorker == SW_FALSE && unit._stance != RTSStance::Passive;
        const float32 acquireRadius = unit._stance == RTSStance::Defensive ? unit.computeRange() : unit.computeSight();
        if ( unit._listOrder.empty() )
        {
            if ( bAutoAcquire && _simulation.findUnit( unit._attackTarget ) == nullptr )
                unit._attackTarget = _simulation._combat.selectAutoTarget( unit, acquireRadius );
            return;
        }
        RTSOrder& order = unit._listOrder.front();
        switch ( order._type )
        {
            case RTSOrderType::Move:
            case RTSOrderType::AttackMove:
            case RTSOrderType::Patrol:
            {
                const bool bFights = order._type != RTSOrderType::Move && unit._pDef->canAttack() && unit._stance != RTSStance::Passive;
                if ( bFights )
                {
                    if ( _simulation.findUnit( unit._attackTarget ) == nullptr )
                        unit._attackTarget = _simulation._combat.selectAutoTarget( unit, acquireRadius );
                    if ( unit._attackTarget.isValid() )
                    {
                        unit._bOrderStarted = SW_FALSE; // 싸운 뒤에는 경로를 다시 구한다
                        return;
                    }
                }
                if ( unit._bOrderStarted == SW_FALSE )
                {
                    unit._bOrderStarted = SW_TRUE;
                    if ( order._pFlowField != nullptr )
                    {
                        unit._moveGoal = order._target;
                        unit._agent.followFlowField( order._pFlowField, order._target );
                    }
                    else
                    {
                        approach( unit, order._target, true );
                    }
                    return;
                }
                const float32 distance = float3::getHorizontalDistance( unit._position, order._target );
                const bool    bClose   = order._arriveRadius > 0.0f && distance <= order._arriveRadius;
                const bool    bArrived = bClose || unit._agent.isMoving() == false;
                if ( bArrived && order._type == RTSOrderType::Patrol )
                {
                    std::swap( order._target, order._origin );
                    unit._bOrderStarted = SW_FALSE;
                    return;
                }
                if ( bArrived )
                    finishOrder( unit );
                return;
            }
            case RTSOrderType::Attack:
            {
                if ( _simulation.findUnit( order._targetUnit ) == nullptr )
                {
                    finishOrder( unit );
                    return;
                }
                unit._attackTarget = order._targetUnit;
                return;
            }
            case RTSOrderType::Hold:
            {
                if ( unit._agent.isMoving() )
                    unit._agent.stop();
                const RTSUnit* pTarget = _simulation.findUnit( unit._attackTarget );
                if ( unit._pDef->canAttack() == false || unit._stance == RTSStance::Passive )
                    return;
                if ( pTarget == nullptr || _simulation.computeEdgeDistance( unit, *pTarget ) > unit.computeRange() )
                    unit._attackTarget = _simulation._combat.selectAutoTarget( unit, unit.computeRange() );
                return;
            }
            case RTSOrderType::Enter:
            {
                _simulation._garrison.updateEnter( unit, order );
                return;
            }
            case RTSOrderType::Gather:
            {
                _simulation._economy.updateGather( unit, order, deltaTime );
                return;
            }
            case RTSOrderType::Build:
            {
                _simulation._economy.updateBuild( unit, order, deltaTime );
                return;
            }
            case RTSOrderType::Count:
            {
                return;
            }
        }
    }

    void RTSSimulation::OrderController::approach( RTSUnit& unit, const float3& target, bool bForce )
    {
        if ( unit._pDef->_bAir )
        {
            const bool bShouldRepathAir = bForce || unit._agent.isMoving() == false || float3::getHorizontalDistance( unit._moveGoal, target ) > RTSSimulationInternal::kAirRepathDistance;
            if ( bShouldRepathAir )
            {
                unit._moveGoal = target;
                unit._agent.followPath( vector<float3>{
                    float3{ target._x, 0.0f, target._z }
                } );
            }
            return;
        }
        const bool bGoalMoved = float3::getHorizontalDistance( unit._moveGoal, target ) > 1.0f;
        if ( bForce == false && unit._repathTimer.isActive() )
            return;
        const bool bPathStillValid = bForce == false && unit._agent.isMoving() && bGoalMoved == false;
        if ( bPathStillValid )
            return;
        unit._moveGoal = target;
        unit._repathTimer.start( _simulation._settings._repathInterval );
        if ( unit._pDef->_bNaval )
        {
            if ( unit._agent.moveTo( _simulation._waterGrid, _waterPathfinder, target ) == false )
                unit._agent.stop();
            return;
        }
        // 걸음 끝에 모아 푼다(`applyPathResults`) — 유닛 수만큼의 A* 가 워커로 나뉜다. 같은 걸음에 다시 다가가면 앞 요청은 버린다(마지막 목표가 이긴다).
        GridPathSolver::Job job;
        job._from         = unit._position;
        job._target       = target;
        unit._pathRequest = _pathQueue.request( std::move( job ) ); // 앞 표를 덮으면 그 요청이 버려진다
    }

    void RTSSimulation::OrderController::applyPathResults()
    {
        // 걸음의 요청을 모두 이 걸음에 푼다 — 상한으로 미루면 같은 입력의 걸음이 다른 결과를 낸다(락스텝 결정성).
        _pathQueue.launch( "RTSPath", GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), PathRequestQueue<GridPathSolver>::kNoLaunchLimit );
        (void)_pathQueue.complete(); // 격자는 걸음 안에서만 바뀌고 그 뒤에 풀므로 격자 쪽에 증표를 넘길 데가 없다
        // 유닛 순서(슬롯 순서)로 적용한다 — 결과는 요청 순서 · 레인과 상관없이 같고, 적용 순서도 늘 같다(결정적).
        for ( RTSUnit& unit : _simulation._listUnit )
        {
            if ( unit._pathRequest.isValid() == false )
                continue;
            GridPathSolver::Job  job;
            const AsyncLoadState state = _pathQueue.takeResult( unit._pathRequest, job );
            unit._pathRequest.cancel(); // 걸음을 넘겨 남지 않는다(받았으면 이미 비었다)
            if ( state != AsyncLoadState::Ready || unit._bAlive == SW_FALSE )
                continue;
            if ( job._result == GridPathResult::Found || job._result == GridPathResult::Partial )
            {
                if ( job._result == GridPathResult::Partial )
                    retargetBlockingWall( unit, job._listPoint.back() );
                unit._agent.followPath( std::move( job._listPoint ) ); // 작업은 이 반복 안의 지역이다
            }
            else
            {
                snapToWalkable( unit );
            }
        }
    }

    void RTSSimulation::OrderController::retargetBlockingWall( RTSUnit& unit, const float3& pathEnd )
    {
        const RTSOrder* pOrder        = unit.findOrder();
        const RTSUnit*  pTarget       = _simulation.findUnit( unit._attackTarget );
        const bool      bAutoTargeted = pTarget != nullptr && pTarget->_pDef->_bWall == false && ( pOrder == nullptr || pOrder->_type != RTSOrderType::Attack );
        if ( bAutoTargeted == false )
            return;
        if ( _simulation.computeGap( pathEnd, *pTarget ) - unit._pDef->_radius <= unit._pDef->_range )
            return; // 길 끝에서 닿는다
        _simulation.queryUnits( pathEnd, unit._pDef->_sight, _listQueryScratch );
        NearestList<RTSUnitID, 1> nearest;
        for ( const RTSUnitID candidateID : _listQueryScratch )
        {
            const RTSUnit* pCandidate = _simulation.findUnit( candidateID );
            const bool     bEnemyWall = pCandidate != nullptr && pCandidate->_pDef->_bWall && _simulation._combat.canAttack( unit, *pCandidate );
            if ( bEnemyWall )
                nearest.offer( _simulation.computeGap( pathEnd, *pCandidate ), candidateID );
        }
        if ( nearest.getBest().has_value() )
            unit._attackTarget = *nearest.getBest();
    }

    void RTSSimulation::OrderController::snapToWalkable( RTSUnit& unit )
    {
        const int2 cell = _simulation._grid.computeCell( unit._position );
        int2       freeCell{};
        if ( _simulation._grid.isWalkable( cell ) || _simulation._grid.tryGetNearestWalkable( cell, 6, freeCell ) == false )
            return;
        unit._position = _simulation._grid.computeCellCenter( freeCell );
        unit._agent.setPosition( unit._position );
    }

    void RTSSimulation::OrderController::updateMovement( size_t unitCount, float32 deltaTime )
    {
        // 읽는 것: 모든 유닛의 이동 전 `_position` · 명령 · 정의, 버킷, 격자, 흐름장. 쓰는 것: 제 유닛의 `_agent` 하나(남의 `_agent` 는 아무도 읽지 않는다).
        const auto moveAgents = [this, deltaTime]( uint32 start, uint32 end )
        {
            vector<RTSUnitID> listNear; // 구간마다 하나다 — 유닛마다 할당하지 않는다
            vector<float3>    listNeighbor;
            for ( uint32 index = start; index < end; ++index )
            {
                RTSUnit& unit = _simulation._listUnit[index];
                if ( unit.canMove() )
                    updateAgent( unit, deltaTime, listNear, listNeighbor );
            }
        };
        TaskSubsystem::parallelFor( GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), static_cast<uint32>( unitCount ), ParallelSchedule::byCost(), moveAgents );
        // 모두 계산한 뒤에 옮긴다 — 먼저 돈 유닛의 새 자리를 뒤 유닛이 읽지 않는다.
        for ( size_t index = 0; index < unitCount; ++index )
        {
            RTSUnit& unit = _simulation._listUnit[index];
            if ( unit.canMove() )
                unit._position = unit._agent.getPosition();
        }
    }

    void RTSSimulation::OrderController::updateAgent( RTSUnit& unit, float32 deltaTime, vector<RTSUnitID>& outListNear, vector<float3>& outListNeighbor ) const
    {
        const NavGrid&   domain = _simulation.getDomainGrid( *unit._pDef );
        NavAgentSettings settings;
        settings._radius      = unit._pDef->_radius;
        settings._maxSpeed    = MathUtil::max( RTSSimulationInternal::kMinAgentSpeed, unit.computeSpeed() );
        const float32 reach   = settings._radius * 2.0f; // `NavAgent` 가 미는 거리
        float32       overlap = 0.0f;                    // 이웃마다 겹친 비율을 닿는 거리로 나눈 것의 합
        outListNeighbor.clear();
        // 채취하는 일꾼은 서로 밀지 않는다. 스타크래프트처럼 광물 앞에 모여도 된다.
        const RTSOrder* pOrder = unit.findOrder();
        if ( pOrder == nullptr || pOrder->_type != RTSOrderType::Gather )
        {
            _simulation.collectUnitsNear( unit._position, reach, _simulation._mobileExtent, outListNear ); // 건물은 쓰지 않으므로 건물 크기만큼 멀리 볼 일이 없다
            for ( const RTSUnitID otherID : outListNear )
            {
                const RTSUnit* pOther         = _simulation.findUnit( otherID );
                const bool     bSkipOtherUnit = pOther == nullptr || pOther == &unit || pOther->canMove() == false || &_simulation.getDomainGrid( *pOther->_pDef ) != &domain;
                if ( bSkipOtherUnit )
                    continue;
                const RTSOrder* pOtherOrder = pOther->findOrder();
                if ( pOtherOrder != nullptr && pOtherOrder->_type == RTSOrderType::Gather )
                    continue;
                float3  neighbor = pOther->_position;
                float32 distance = float3::getHorizontalDistance( unit._position, neighbor );
                if ( distance < MathUtil::kLooseEpsilon )
                {
                    // 똑같이 겹친 둘(같은 건물에서 나왔거나 함께 내렸다)은 미는 방향이 없고 같은 계산을 해 영영 붙어 다닌다. 슬롯 순서로 서로 반대쪽을 고른다(Detour `dtCrowd` 의 겹친 행위자와 같다).
                    neighbor._x += unit._id.index() < otherID.index() ? settings._radius : -settings._radius;
                    distance = settings._radius;
                }
                outListNeighbor.push_back( neighbor );
                if ( distance < reach )
                    overlap += ( reach - distance ) / ( reach * reach );
            }
        }
        // 빽빽하면 최고 속도를 낮춘다. 가려는 힘과 미는 힘이 함께 줄어 멈추는 자리(겹치는 깊이)는 그대로이고 떨림만 없어진다.
        const float32 push = settings._separationWeight * settings._maxSpeed * deltaTime * overlap;
        if ( push > RTSSimulationInternal::kMaxCrowdPush )
            settings._maxSpeed *= RTSSimulationInternal::kMaxCrowdPush / push;
        unit._agent.setSettings( settings );
        unit._agent.update( domain, outListNeighbor, deltaTime );
    }

    // ------------------------------------------------------------------------------
    // 생산 · 경제(연구 · 전력 · 보급 · 교역 · 채취 · 건설 · 생산)
    // ------------------------------------------------------------------------------
    RTSSimulation::Economy::Economy( RTSSimulation& simulation )
        : _simulation{ simulation }
        , _listQueryScratch{}
    {
    }

    bool RTSSimulation::Economy::grantResearch( int32 player, const hashed_string& researchID )
    {
        const RTSUnitDef* pDef        = _simulation._pCatalog->find( researchID );
        const bool        bIsResearch = pDef != nullptr && pDef->_type == RTSUnitType::Research;
        if ( bIsResearch == false || _simulation.findPlayer( player ) == nullptr )
            return false;
        if ( _simulation._listPlayer[static_cast<size_t>( player )].hasResearched( researchID ) )
            return true;
        _simulation._listPlayer[static_cast<size_t>( player )]._listResearch.push_back( researchID );
        for ( RTSUnit& unit : _simulation._listUnit )
        {
            if ( unit._bAlive != SW_FALSE && unit._owner == player )
                applyResearch( unit );
        }
        return true;
    }

    bool RTSSimulation::Economy::hasRequirement( int32 player, const hashed_string& requiredID ) const
    {
        const Player* pPlayer = _simulation.findPlayer( player );
        return ( pPlayer != nullptr && pPlayer->hasResearched( requiredID ) ) || _simulation.countUnits( player, requiredID, false ) > 0;
    }

    int32 RTSSimulation::Economy::computeAge( int32 player ) const
    {
        const Player* pPlayer = _simulation.findPlayer( player );
        if ( pPlayer == nullptr )
            return 0;
        int32 age = 0;
        for ( const hashed_string& researchID : pPlayer->_listResearch )
        {
            const RTSUnitDef* pDef = _simulation._pCatalog->find( researchID );
            age += pDef != nullptr && pDef->_bAge ? 1 : 0;
        }
        return age;
    }

    void RTSSimulation::Economy::applyResearch( RTSUnit& unit )
    {
        unit._bonus = RTSUnit::ResearchBonus{};
        if ( const Player* pPlayer = _simulation.findPlayer( unit._owner ) )
        {
            for ( const hashed_string& researchID : pPlayer->_listResearch )
            {
                const RTSUnitDef* pResearch = _simulation._pCatalog->find( researchID );
                if ( pResearch == nullptr )
                    continue;
                if ( pResearch->_listAffects.empty() == false && VectorUtil::contains( pResearch->_listAffects, unit._pDef->_id ) == false )
                    continue;
                unit._bonus._damage += pResearch->_damageBonus;
                unit._bonus._armor += pResearch->_armorBonus;
                unit._bonus._range += pResearch->_rangeBonus;
                unit._bonus._sight += pResearch->_sightBonus;
                unit._bonus._speed += pResearch->_speedBonus;
            }
        }
    }

    bool RTSSimulation::Economy::isPowered( const RTSUnit& unit ) const
    {
        const Player* pPlayer = _simulation.findPlayer( unit._owner );
        return unit._pDef->_power >= 0 || pPlayer == nullptr || pPlayer->isLowPower() == false;
    }

    void RTSSimulation::Economy::computeSupply()
    {
        for ( Player& player : _simulation._listPlayer )
        {
            player._supplyUsed    = 0;
            player._supplyCap     = 0;
            player._powerProduced = 0;
            player._powerUsed     = 0;
            player._listDepot.clear();
            player._listHero.clear();
        }
        for ( const RTSUnit& unit : _simulation._listUnit )
        {
            if ( unit._bAlive == SW_FALSE || unit._owner == kNoOwner )
                continue;
            Player& player = _simulation._listPlayer[static_cast<size_t>( unit._owner )];
            if ( unit._pDef->_bDepot )
                player._listDepot.push_back( unit._id );
            if ( unit._pDef->_bHero )
                player._listHero.push_back( unit._id );
            if ( unit.isConstructed() )
            {
                player._supplyCap += unit._pDef->_supplyProvided;
                player._powerProduced += MathUtil::max( 0, unit._pDef->_power );
                player._powerUsed += MathUtil::max( 0, -unit._pDef->_power );
            }
            player._supplyUsed += unit._pDef->_supplyCost + unit._supplyReserved;
        }
        for ( Player& player : _simulation._listPlayer )
        {
            player._supplyCap = MathUtil::min( player._supplyCap, _simulation._pCatalog->getSupplyMax() );
        }
    }

    RTSCommandResult RTSSimulation::Economy::evaluateCost( int32 player, const RTSUnitDef& def ) const
    {
        const Player* pPlayer = _simulation.findPlayer( player );
        if ( pPlayer == nullptr )
            return RTSCommandResult::NotOwner;
        const bool bWrongFaction = def._faction.empty() == false && def._faction != pPlayer->_faction;
        const bool bMissingTech  = def._requires.empty() == false && hasRequirement( player, def._requires ) == false;
        if ( bWrongFaction || bMissingTech )
            return RTSCommandResult::TechRequired;
        const bool bAffordable = pPlayer->_pWallet->canAffordAll<&RTSResourceAmount::_resource, &RTSResourceAmount::_amount>( def._listCost );
        return bAffordable ? RTSCommandResult::Ok : RTSCommandResult::NotEnoughResources;
    }

    void RTSSimulation::Economy::payCost( Player& player, const RTSUnitDef& def ) const
    {
        // evaluateCost 가 모두 된다고 판단한 뒤에만 호출한다. 지갑이 목록 전체를 다시 보고 모두 빼거나 하나도 빼지 않는다(한쪽 자원만 빠지지 않는다).
        if ( player._pWallet->trySpendAll<&RTSResourceAmount::_resource, &RTSResourceAmount::_amount>( def._listCost ) == false )
            SW_LOG_WARNING_ID( "RTSSimulation.RTSSimulationCostCheckedBut", "RTSSimulation: '%#' cost was checked but could not be paid", def._id.c_str() );
    }

    void RTSSimulation::Economy::refundCost( Player& player, const RTSUnitDef& def ) const
    {
        for ( const RTSResourceAmount& cost : def._listCost )
        {
            player._pWallet->add( cost._resource, cost._amount );
        }
    }

    bool RTSSimulation::Economy::tryGetTradeOffer( int32 player, hashed_string& outSell, hashed_string& outBuy ) const
    {
        outSell = hashed_string{};
        outBuy  = hashed_string{};
        for ( const hashed_string& resource : _simulation._settings._listResource )
        {
            const int64 balance = _simulation.getBalance( player, resource );
            const bool  bMore   = outSell.empty() || balance > _simulation.getBalance( player, outSell );
            if ( balance >= _simulation._settings._tradeSellAmount && bMore )
                outSell = resource;
        }
        for ( const hashed_string& resource : _simulation._settings._listResource )
        {
            const bool bLower = outBuy.empty() || _simulation.getBalance( player, resource ) < _simulation.getBalance( player, outBuy );
            if ( resource != outSell && bLower )
                outBuy = resource;
        }
        const bool bPairFound = outSell.empty() == false && outBuy.empty() == false;
        return _simulation._settings._tradeSellAmount > 0 && bPairFound;
    }

    RTSCommandResult RTSSimulation::Economy::trade( RTSUnitID marketID, const hashed_string& sell, const hashed_string& buy )
    {
        const RTSUnit* pMarket = _simulation.findUnit( marketID );
        if ( pMarket == nullptr )
            return RTSCommandResult::InvalidUnit;
        const bool bMarket  = pMarket->_pDef->_bMarket && pMarket->isConstructed();
        const bool bPair    = sell != buy && _simulation._settings.hasResource( sell ) && _simulation._settings.hasResource( buy );
        const bool bNoTrade = bPair == false || _simulation._settings._tradeSellAmount <= 0;
        if ( bMarket == false || bNoTrade )
            return RTSCommandResult::CannotDo;
        Player& player = _simulation._listPlayer[static_cast<size_t>( pMarket->_owner )];
        if ( player._pWallet->trySpend( sell, _simulation._settings._tradeSellAmount ) == false )
            return RTSCommandResult::NotEnoughResources;
        player._pWallet->add( buy, _simulation._settings._tradeBuyAmount );
        return RTSCommandResult::Ok;
    }

    RTSUnitID RTSSimulation::Economy::findNearestDepot( int32 player, const float3& position ) const
    {
        NearestList<RTSUnitID, 1> nearest; // 같은 거리면 후보 목록에서 앞선 쪽
        // 걸음마다 `computeSupply` 가 모은 그 플레이어의 본진 후보만 본다(걸음 중에 죽거나 건설이 덜 끝난 것은 여기서 거른다). 일꾼마다 전체 유닛을 훑지 않는다.
        for ( const RTSUnitID depotID : _simulation._listPlayer[static_cast<size_t>( player )]._listDepot )
        {
            const RTSUnit* pDepot = _simulation.findUnit( depotID );
            if ( pDepot == nullptr || pDepot->isConstructed() == false )
                continue;
            nearest.offer( float3::getHorizontalDistance( position, pDepot->_position ), pDepot->_id );
        }
        return nearest.getBest().has_value() ? *nearest.getBest() : RTSUnitID{};
    }

    void RTSSimulation::Economy::returnCargo( RTSUnit& unit )
    {
        const RTSUnit* pDepot = _simulation.findUnit( findNearestDepot( unit._owner, unit._position ) );
        if ( pDepot == nullptr )
        {
            unit._agent.stop();
            return;
        }
        if ( _simulation.isWithinReach( unit, *pDepot, _simulation._settings._interactSlack ) == false )
        {
            _simulation._orderController.approach( unit, pDepot->_position, false );
            return;
        }
        unit._agent.stop();
        Player& player = _simulation._listPlayer[static_cast<size_t>( unit._owner )];
        player._pWallet->add( unit._cargoResource, unit._cargoAmount );
        _simulation.pushEvent( RTSEvent::Type::ResourcesDeposited, unit._owner, unit._id, unit._pDef->_id, unit._cargoAmount );
        unit._cargoAmount   = 0;
        unit._cargoResource = hashed_string{};
        unit._gatherPhase   = RTSGatherPhase::ToResource;
        unit._repathTimer.clear();
    }

    void RTSSimulation::Economy::updateHarvest( RTSUnit& unit, RTSUnit& target, RTSUnit& source, float32 deltaTime )
    {
        unit._gatherTimer += deltaTime;
        if ( unit._gatherTimer < unit._pDef->_gatherTime.toSecondsFloat32() )
            return;
        const int32 amount = MathUtil::min( unit._pDef->_cargo, source._resourceLeft );
        source._resourceLeft -= amount;
        unit._cargoAmount   = amount;
        unit._cargoResource = source._pDef->_resource;
        unit._gatherPhase   = RTSGatherPhase::Returning;
        unit._repathTimer.clear();
        target._harvester = RTSUnitID{};
        if ( source._resourceLeft > 0 )
            return;
        _simulation.pushEvent( RTSEvent::Type::ResourceDepleted, unit._owner, source._id, source._pDef->_id );
        const bool bExtractor = target._pDef->_bExtractor != SW_FALSE;
        if ( bExtractor == false )
            _simulation.killUnit( source, RTSUnitID{} );
    }

    void RTSSimulation::Economy::updateGather( RTSUnit& unit, RTSOrder& order, float32 deltaTime )
    {
        if ( unit._gatherPhase == RTSGatherPhase::Returning )
        {
            returnCargo( unit );
            return;
        }

        RTSUnit* pTarget = _simulation.findUnitMutable( order._targetUnit );
        if ( pTarget == nullptr )
        {
            // 다 캔 광물이면 둘레의 다른 광물로 옮긴다. 정제소가 부서졌으면 끝낸다.
            // 마지막에 나른 자원과 같은 것을 찾는다(아직 못 날랐으면 기본 자원).
            const hashed_string& wanted = unit._cargoResource.empty() ? _simulation._settings._listResource.front() : unit._cargoResource;
            const RTSUnitID      nextID = _simulation.findNearestResource( order._target, wanted, _simulation._settings._resourceSearchRadius );
            if ( nextID.isValid() == false )
            {
                _simulation._orderController.finishOrder( unit );
                return;
            }
            order._targetUnit = nextID;
            order._target     = _simulation.findUnit( nextID )->_position;
            unit._gatherPhase = RTSGatherPhase::ToResource;
            return;
        }
        const bool bExtractor = pTarget->_pDef->_bExtractor != SW_FALSE;
        const bool bForeign   = bExtractor && pTarget->_owner != unit._owner; // 명령 뒤에 빼앗긴 정제소다(대기열에 둔 명령도 여기서 걸린다)
        RTSUnit*   pSource    = bExtractor ? _simulation.findUnitMutable( pTarget->_linkedResource ) : pTarget;
        const bool bExhausted = pSource == nullptr || pSource->_resourceLeft <= 0;
        if ( bForeign || bExhausted )
        {
            _simulation._orderController.finishOrder( unit );
            return;
        }

        if ( unit._gatherPhase == RTSGatherPhase::Harvesting )
        {
            updateHarvest( unit, *pTarget, *pSource, deltaTime );
            return;
        }

        if ( _simulation.isWithinReach( unit, *pTarget, _simulation._settings._interactSlack ) == false )
        {
            unit._gatherPhase = RTSGatherPhase::ToResource;
            _simulation._orderController.approach( unit, pTarget->_position, false );
            return;
        }
        unit._agent.stop();
        const RTSUnit* pHarvester = _simulation.findUnit( pTarget->_harvester );
        if ( pHarvester != nullptr && pHarvester != &unit )
        {
            // 다른 일꾼이 캐는 중이면, 광물일 때 바로 옆의 빈 광물로 옮긴다.
            if ( bExtractor == false && unit._gatherPhase == RTSGatherPhase::ToResource )
            {
                _simulation.queryUnits( unit._position, 2.0f, _listQueryScratch );
                for ( const RTSUnitID otherID : _listQueryScratch )
                {
                    const RTSUnit* pOther       = _simulation.findUnit( otherID );
                    const bool     bFreeMineral = pOther != nullptr && pOther != pTarget && pOther->isResource() &&
                                                  pOther->_pDef->_resource == pTarget->_pDef->_resource && pOther->_pDef->_bNeedsExtractor == false && _simulation.findUnit( pOther->_harvester ) == nullptr;
                    if ( bFreeMineral )
                    {
                        order._targetUnit = otherID;
                        order._target     = pOther->_position;
                        return;
                    }
                }
            }
            unit._gatherPhase = RTSGatherPhase::Waiting;
            return;
        }
        pTarget->_harvester = unit._id;
        unit._gatherPhase   = RTSGatherPhase::Harvesting;
        unit._gatherTimer   = 0.0f;
    }

    void RTSSimulation::Economy::startConstruction( RTSUnit& worker, RTSOrder& order )
    {
        const RTSUnitDef* pDef          = _simulation._pCatalog->find( order._buildID );
        const bool        bBuildAborted = pDef == nullptr || evaluateCost( worker._owner, *pDef ) != RTSCommandResult::Ok || _simulation.canPlaceBuilding( order._buildID, order._buildCell, worker._id ) == false;
        if ( bBuildAborted )
        {
            _simulation._orderController.finishOrder( worker );
            return;
        }
        const RTSUnitID buildingID = _simulation.spawnUnit( order._buildID, worker._owner, _simulation._grid.computeCellCenter( order._buildCell ) );
        RTSUnit*        pBuilding  = _simulation.findUnitMutable( buildingID );
        if ( pBuilding == nullptr )
        {
            _simulation._orderController.finishOrder( worker );
            return;
        }
        payCost( _simulation._listPlayer[static_cast<size_t>( worker._owner )], *pDef );
        pBuilding->_buildProgress = 0.0f;
        pBuilding->_hp            = pDef->_hp * _simulation._settings._constructionStartRatio;
        pBuilding->_builder       = worker._id;
        order._targetUnit         = buildingID;
        _simulation._orderController.snapToWalkable( worker );
    }

    void RTSSimulation::Economy::updateBuild( RTSUnit& unit, RTSOrder& order, float32 deltaTime )
    {
        if ( order._targetUnit.isValid() == false )
        {
            const RTSUnitDef* pDef = _simulation._pCatalog->find( order._buildID );
            if ( pDef == nullptr )
            {
                _simulation._orderController.finishOrder( unit );
                return;
            }
            // 건물 영역 사각형의 가장자리까지 다가간다.
            if ( _simulation.computeRectDistance( unit._position, order._buildCell, pDef->_footprint ) - unit._pDef->_radius > _simulation._settings._interactSlack )
            {
                _simulation._orderController.approach( unit, order._target, false );
                return;
            }
            unit._agent.stop();
            startConstruction( unit, order );
            return;
        }
        RTSUnit* pBuilding = _simulation.findUnitMutable( order._targetUnit );
        if ( pBuilding == nullptr || pBuilding->isConstructed() )
        {
            _simulation._orderController.finishOrder( unit );
            return;
        }
        if ( _simulation.findUnit( pBuilding->_builder ) != nullptr && pBuilding->_builder != unit._id )
        {
            _simulation._orderController.finishOrder( unit ); // 다른 일꾼이 짓는 중이다
            return;
        }
        pBuilding->_builder = unit._id;
        if ( _simulation.isWithinReach( unit, *pBuilding, _simulation._settings._interactSlack ) == false )
        {
            _simulation._orderController.approach( unit, pBuilding->_position, false );
            return;
        }
        unit._agent.stop();
        const RTSUnitDef& def     = *pBuilding->_pDef;
        const float32     step    = deltaTime / def._buildTime.toSecondsFloat32();
        pBuilding->_buildProgress = MathUtil::min( 1.0f, pBuilding->_buildProgress + step );
        DepletionUtil::restore( pBuilding->_hp, def._hp * ( 1.0f - _simulation._settings._constructionStartRatio ) * step, def._hp );
        if ( pBuilding->isConstructed() )
        {
            pBuilding->_builder = RTSUnitID{};
            pBuilding->_charge  = 0.0f;
            _simulation.pushEvent( RTSEvent::Type::ConstructionComplete, pBuilding->_owner, pBuilding->_id, def._id );
            _simulation._orderController.finishOrder( unit );
        }
    }

    RTSCommandResult RTSSimulation::Economy::train( RTSUnitID buildingID, const hashed_string& unitID )
    {
        RTSUnit* pBuilding = _simulation.findUnitMutable( buildingID );
        if ( pBuilding == nullptr )
            return RTSCommandResult::InvalidUnit;
        const RTSUnitDef* pDef         = _simulation._pCatalog->find( unitID );
        const bool        bTrainable   = pDef != nullptr && ( pDef->isMobile() || pDef->_type == RTSUnitType::Research );
        const bool        bCannotTrain = bTrainable == false || pBuilding->isBuilding() == false || pBuilding->isConstructed() == false || pDef->_producedBy != pBuilding->_pDef->_id;
        if ( bCannotTrain )
            return RTSCommandResult::CannotDo;
        // 연구는 한 번뿐이다 — 끝냈거나 어느 건물의 대기열에 있으면 거절한다.
        const Player* pOwner             = _simulation.findPlayer( pBuilding->_owner );
        const bool    bDuplicateResearch = pDef->_type == RTSUnitType::Research && ( ( pOwner != nullptr && pOwner->hasResearched( unitID ) ) || _simulation.countPlanned( pBuilding->_owner, unitID ) > 0 );
        const bool    bDuplicateHero     = pDef->_bHero && _simulation.countPlanned( pBuilding->_owner, unitID ) > 0; // 영웅은 하나다(죽으면 다시 만든다)
        if ( bDuplicateResearch || bDuplicateHero )
            return RTSCommandResult::CannotDo;
        if ( static_cast<int32>( pBuilding->_listProduction.size() ) >= _simulation._settings._productionQueueMax )
            return RTSCommandResult::QueueFull;
        const RTSCommandResult costResult = evaluateCost( pBuilding->_owner, *pDef );
        if ( costResult != RTSCommandResult::Ok )
            return costResult;
        payCost( _simulation._listPlayer[static_cast<size_t>( pBuilding->_owner )], *pDef );
        pBuilding->_listProduction.push_back( unitID );
        return RTSCommandResult::Ok;
    }

    bool RTSSimulation::Economy::cancelTrain( RTSUnitID buildingID )
    {
        RTSUnit* pBuilding = _simulation.findUnitMutable( buildingID );
        if ( pBuilding == nullptr || pBuilding->_listProduction.empty() )
            return false;
        const RTSUnitDef* pDef = _simulation._pCatalog->find( pBuilding->_listProduction.back() );
        if ( pBuilding->_listProduction.size() == 1 )
        {
            pBuilding->_productionTimer = 0.0f;
            pBuilding->_supplyReserved  = 0;
            pBuilding->_bSupplyBlocked  = SW_FALSE;
        }
        pBuilding->_listProduction.pop_back();
        if ( pDef != nullptr )
            refundCost( _simulation._listPlayer[static_cast<size_t>( pBuilding->_owner )], *pDef );
        return true;
    }

    void RTSSimulation::Economy::setRallyPoint( RTSUnitID buildingID, const float3& position )
    {
        RTSUnit* pBuilding = _simulation.findUnitMutable( buildingID );
        if ( pBuilding == nullptr || pBuilding->isBuilding() == false )
            return;
        pBuilding->_rallyPoint = position;
        pBuilding->_bHasRally  = SW_TRUE;
    }

    void RTSSimulation::Economy::updateProduction( RTSUnit& building, float32 deltaTime )
    {
        if ( building._listProduction.empty() )
            return;
        const RTSUnitDef* pDef = _simulation._pCatalog->find( building._listProduction.front() );
        if ( pDef == nullptr )
        {
            building._listProduction.pop_front();
            return;
        }
        Player&    player                  = _simulation._listPlayer[static_cast<size_t>( building._owner )];
        const bool bNeedsSupplyReservation = building._productionTimer <= 0.0f && building._supplyReserved == 0 && pDef->_supplyCost > 0;
        if ( bNeedsSupplyReservation )
        {
            if ( player._supplyUsed + pDef->_supplyCost > player._supplyCap )
            {
                if ( building._bSupplyBlocked == SW_FALSE )
                    _simulation.pushEvent( RTSEvent::Type::SupplyBlocked, building._owner, building._id, pDef->_id );
                building._bSupplyBlocked = SW_TRUE;
                return;
            }
            building._supplyReserved = pDef->_supplyCost;
            building._bSupplyBlocked = SW_FALSE;
            player._supplyUsed += pDef->_supplyCost;
        }
        building._productionTimer += deltaTime * ( player.isLowPower() ? _simulation._settings._lowPowerProductionScale : 1.0f );
        if ( building._productionTimer >= pDef->_buildTime.toSecondsFloat32() )
            completeProduction( building );
    }

    void RTSSimulation::Economy::completeProduction( RTSUnit& building )
    {
        const hashed_string defID     = building._listProduction.front();
        const RTSUnitDef*   pFinished = _simulation._pCatalog->find( defID );
        if ( pFinished != nullptr && pFinished->_type == RTSUnitType::Research )
        {
            building._listProduction.pop_front();
            building._productionTimer = 0.0f;
            (void)grantResearch( building._owner, defID );
            _simulation.pushEvent( RTSEvent::Type::ResearchComplete, building._owner, building._id, defID, computeAge( building._owner ) );
            return;
        }
        const RTSUnitDef* pDef = _simulation._pCatalog->find( defID );
        float3            position{};
        if ( pDef == nullptr || _simulation.tryGetSpawnPosition( building, _simulation.getDomainGrid( *pDef ), position ) == false )
            position = building._position;
        if ( pDef != nullptr && pDef->_bAir )
            position = float3{ building._position._x, 0.0f, building._position._z };
        const RTSUnitID unitID = _simulation.spawnUnit( defID, building._owner, position );
        // 둘레에 놓을 칸이 없으면 다 지은 유닛을 대기열 머리에 남겨 다음 걸음에 다시 놓는다(스타크래프트). 비용 · 보급 예약도 그대로 쥔다.
        if ( unitID.isValid() == false )
            return;
        building._listProduction.pop_front();
        building._productionTimer = 0.0f;
        building._supplyReserved  = 0;
        _simulation.pushEvent( RTSEvent::Type::ProductionComplete, building._owner, unitID, defID );
        if ( building._bHasRally == SW_FALSE )
            return;
        const RTSUnitID rallyTarget = _simulation.pickUnit( building._rallyPoint );
        (void)_simulation.issueSmart( unitID, building._rallyPoint, rallyTarget, false );
    }

    // ------------------------------------------------------------------------------
    // 전투 · 초무기
    // ------------------------------------------------------------------------------
    RTSSimulation::Combat::Combat( RTSSimulation& simulation )
        : _simulation{ simulation }
        , _listQueryScratch{}
    {
    }

    bool RTSSimulation::Combat::canAttack( const RTSUnit& attacker, const RTSUnit& target ) const
    {
        const bool bCannotAttack = attacker._pDef->canAttack() == false || target._bAlive == SW_FALSE || target.isResource() || target.isContained() || _simulation.isEnemy( attacker._owner, target._owner ) == false;
        if ( bCannotAttack )
            return false;
        return target._pDef->_bAir ? attacker._pDef->_bTargetsAir != SW_FALSE : attacker._pDef->_bTargetsGround != SW_FALSE;
    }

    RTSUnitID RTSSimulation::Combat::selectAutoTarget( const RTSUnit& unit, float32 radius )
    {
        // 저장되는 걸음 수와 슬롯 번호로 차례를 정해, 이어 읽은 판과 락스텝 상대도 같은 걸음에 찾는다.
        const uint64 intervalSteps = static_cast<uint64>( MathUtil::max( 1.0f, _simulation._settings._autoTargetInterval.toSecondsFloat32() / _simulation._settings._fixedStep + 0.5f ) );
        if ( ( _simulation._stepCount.getTicks() + unit._id.index() ) % intervalSteps != 0 )
            return RTSUnitID{};
        _simulation.queryUnits( unit._position, radius + ( unit.isMobile() ? unit._pDef->_radius : 0.0f ), _listQueryScratch );
        RTSUnitID bestID{};
        float32   bestScore = MathUtil::kMaxFloat;
        for ( const RTSUnitID candidateID : _listQueryScratch )
        {
            const RTSUnit* pCandidate = _simulation.findUnit( candidateID );
            if ( pCandidate == nullptr || canAttack( unit, *pCandidate ) == false )
                continue;
            const float32 distance = _simulation.computeEdgeDistance( unit, *pCandidate );
            if ( distance > radius )
                continue;
            // 싸울 수 있는 유닛, 그 밖의 유닛, 건물 순으로 고른다(스타크래프트의 자동 목표 우선순위).
            float32 priority = pCandidate->_pDef->canAttack() && pCandidate->isMobile() ? 0.0f : ( pCandidate->isMobile() ? RTSSimulationInternal::kIdleMobilePriority : RTSSimulationInternal::kStructurePriority );
            if ( pCandidate->_pDef->_bWall )
                priority += RTSSimulationInternal::kWallPriorityPenalty; // 성벽 · 성문은 다른 것이 없을 때만 친다
            if ( priority + distance < bestScore )
            {
                bestScore = priority + distance;
                bestID    = candidateID;
            }
        }
        return bestID;
    }

    void RTSSimulation::Combat::updateCombat( RTSUnit& unit )
    {
        if ( unit._attackTarget.isValid() == false )
            return;
        RTSUnit* pTarget = _simulation.findUnitMutable( unit._attackTarget );
        if ( pTarget == nullptr || canAttack( unit, *pTarget ) == false )
        {
            unit._attackTarget = RTSUnitID{};
            if ( unit.isMobile() && unit._listOrder.empty() )
                unit._agent.stop();
            return;
        }
        const float32   distance = _simulation.computeEdgeDistance( unit, *pTarget );
        const RTSOrder* pOrder   = unit.findOrder();
        const bool      bHold    = pOrder != nullptr && pOrder->_type == RTSOrderType::Hold;
        if ( distance <= unit.computeRange() )
        {
            if ( unit.isMobile() && unit._agent.isMoving() )
                unit._agent.stop();
            if ( unit._cooldown.isActive() == false )
            {
                // 늦은 만큼을 이어받아 공격 빈도가 고정 걸음 격자에 맞춰 내려가지 않게 한다. 1.2초 쿨다운이 25걸음(1.25초)이 되면 안 된다.
                unit._cooldown.restart( unit._pDef->_cooldown );
                dealDamage( unit, *pTarget );
            }
            return;
        }
        const bool bOrdered    = pOrder != nullptr && pOrder->_type == RTSOrderType::Attack;
        const bool bAnchored   = unit.isMobile() == false || bHold || ( bOrdered == false && unit._stance == RTSStance::Defensive );
        const bool bLostTarget = bAnchored || ( bOrdered == false && distance > unit.computeSight() * _simulation._settings._autoTargetLeashScale );
        if ( bLostTarget )
        {
            unit._attackTarget = RTSUnitID{}; // 목표를 놓쳤다. 자동으로 고른 목표에만 해당하며, 명령한 목표는 끝까지 쫓는다
            return;
        }
        _simulation._orderController.approach( unit, pTarget->_position, false );
    }

    void RTSSimulation::Combat::dealDamage( RTSUnit& attacker, RTSUnit& target )
    {
        const float32 rankScale = 1.0f + _simulation._settings._veteranDamageBonus * static_cast<float32>( _simulation._settings.computeVeteranRank( attacker._kills ) ) + computeAuraBonus( attacker );
        applyDamage( attacker, target, MathUtil::max( _simulation._settings._minimumDamage, attacker.computeDamage() * rankScale - target.computeArmor() ) );
    }

    void RTSSimulation::Combat::applyDamage( RTSUnit& attacker, RTSUnit& target, float32 damage )
    {
        const bool bDepleted = DepletionUtil::take( target._hp, damage )._bDepleted == SW_TRUE;
        if ( target._owner != kNoOwner )
        {
            Player&    owner        = _simulation._listPlayer[static_cast<size_t>( target._owner )];
            const bool bAlertCooled = owner._lastUnderAttackAlert.has_value() == false ||
                                      _simulation._stepCount.getElapsedSince( *owner._lastUnderAttackAlert, _simulation._stepTimer.getStep() ).count() >= _simulation._settings._underAttackCooldown.toSecondsFloat32();
            if ( bAlertCooled )
            {
                owner._lastUnderAttackAlert = _simulation._stepCount;
                _simulation.pushEvent( RTSEvent::Type::UnderAttack, target._owner, target._id, target._pDef->_id, 0, attacker._id );
            }
        }
        // 할 일이 없을 때 맞으면 되받아친다.
        // 되받아치기라 맞은 쪽(target)이 때린 쪽(attacker)을 칠 수 있는지 묻는다 — 일부러 바꿔 넘긴다
        const bool bShouldRetaliate = target.isMobile() && target._stance != RTSStance::Passive && target._listOrder.empty() && target._attackTarget.isValid() == false && canAttack( target, attacker );
        if ( bShouldRetaliate )
            target._attackTarget = attacker._id;
        if ( bDepleted == false )
            return;
        const bool bEnemyKill = target._owner != kNoOwner && target._owner != attacker._owner;
        _simulation.killUnit( target, attacker._id );
        if ( bEnemyKill == false )
            return;
        const int32 previousRank = _simulation._settings.computeVeteranRank( attacker._kills );
        ++attacker._kills;
        const int32 rank = _simulation._settings.computeVeteranRank( attacker._kills );
        if ( rank > previousRank )
            _simulation.pushEvent( RTSEvent::Type::Promoted, attacker._owner, attacker._id, attacker._pDef->_id, rank );
    }

    float32 RTSSimulation::Combat::computeAuraBonus( const RTSUnit& unit ) const
    {
        const Player* pPlayer = _simulation.findPlayer( unit._owner );
        float32       best    = 0.0f;
        if ( pPlayer == nullptr )
            return best;
        for ( const RTSUnitID heroID : pPlayer->_listHero )
        {
            const RTSUnit* pHero = _simulation.findUnit( heroID );
            if ( pHero == nullptr || pHero == &unit )
                continue;
            if ( float3::getHorizontalDistance( pHero->_position, unit._position ) <= pHero->_pDef->_auraRadius )
                best = MathUtil::max( best, pHero->_pDef->_auraDamageBonus );
        }
        return best;
    }

    void RTSSimulation::Combat::updateCharge( RTSUnit& building, float32 deltaTime )
    {
        const float32 full = building._pDef->_chargeTime.toSecondsFloat32();
        if ( building._charge >= full || _simulation._economy.isPowered( building ) == false )
            return;
        building._charge = MathUtil::min( full, building._charge + deltaTime );
        if ( building._charge >= full )
            _simulation.pushEvent( RTSEvent::Type::SuperweaponReady, building._owner, building._id, building._pDef->_id );
    }

    RTSCommandResult RTSSimulation::Combat::launchSuperweapon( RTSUnitID buildingID, const float3& target )
    {
        RTSUnit* pSilo = _simulation.findUnitMutable( buildingID );
        if ( pSilo == nullptr )
            return RTSCommandResult::InvalidUnit;
        const RTSUnitDef& def    = *pSilo->_pDef;
        const bool        bReady = def.isSuperweapon() && pSilo->isConstructed() && pSilo->_charge >= def._chargeTime.toSecondsFloat32();
        if ( bReady == false || _simulation._grid.isInside( _simulation._grid.computeCell( target ) ) == false )
            return RTSCommandResult::CannotDo;
        pSilo->_charge             = 0.0f;
        const int32         owner  = pSilo->_owner;
        const float32       damage = def._blastDamage;
        const float32       radius = def._blastRadius;
        const hashed_string weapon = def._id;
        // 착탄 시점의 범위 안 유닛을 먼저 모은다 — 피해를 주는 동안 버킷 · 목록이 바뀌지 않게.
        vector<RTSUnitID> listHit;
        for ( const RTSUnit& unit : _simulation._listUnit )
        {
            const bool bOffField = unit.isResource() || unit.isContained();
            if ( unit._bAlive == SW_FALSE || bOffField )
                continue;
            if ( _simulation.computeGap( target, unit ) <= radius )
                listHit.push_back( unit._id );
        }
        RTSEvent event;
        event._type     = RTSEvent::Type::SuperweaponLaunched;
        event._player   = owner;
        event._unit     = buildingID;
        event._defID    = weapon;
        event._position = target;
        _simulation._eventBuffer.push( event );
        for ( const RTSUnitID unitID : listHit )
        {
            RTSUnit* pVictim = _simulation.findUnitMutable( unitID );
            if ( pVictim != nullptr )
                applyDamage( *pSilo, *pVictim, damage ); // 사일로가 범위 안이어도 주소는 걸음 끝까지 유효하다(`PagedArray`)
        }
        return RTSCommandResult::Ok;
    }

    // ------------------------------------------------------------------------------
    // 탑승 · 성문 · 점령 · 첩보
    // ------------------------------------------------------------------------------
    RTSSimulation::Garrison::Garrison( RTSSimulation& simulation )
        : _simulation{ simulation }
    {
    }

    bool RTSSimulation::Garrison::canEnter( const RTSUnit& unit, const RTSUnit& target ) const
    {
        const bool bUsable = unit.isMobile() && unit._pDef->_bInfantry && unit.isContained() == false && target.isContained() == false && target.isConstructed();
        if ( bUsable == false )
            return false;
        if ( _simulation.isEnemy( unit._owner, target._owner ) )
            return target.isBuilding() && target._pDef->_bWall == false && ( unit._pDef->_bCapturer || unit._pDef->_bSpy ); // 성벽은 부순다
        return target._owner == unit._owner && static_cast<int32>( target._listPassenger.size() ) < target._pDef->_garrisonCapacity;
    }

    void RTSSimulation::Garrison::updateEnter( RTSUnit& unit, RTSOrder& order )
    {
        RTSUnit* pTarget = _simulation.findUnitMutable( order._targetUnit );
        if ( pTarget == nullptr || canEnter( unit, *pTarget ) == false )
        {
            _simulation._orderController.finishOrder( unit );
            return;
        }
        if ( _simulation.isWithinReach( unit, *pTarget, _simulation._settings._interactSlack ) == false )
        {
            _simulation._orderController.approach( unit, pTarget->_position, false );
            return;
        }
        unit._agent.stop();
        if ( _simulation.isEnemy( unit._owner, pTarget->_owner ) )
        {
            const int32 owner = unit._owner;
            if ( unit._pDef->_bCapturer )
                captureBuilding( *pTarget, owner );
            else
                infiltrate( *pTarget, owner );
            _simulation.killUnit( unit, RTSUnitID{} ); // 공병 · 첩보원은 일을 마치면 사라진다
            return;
        }
        const RTSUnitID containerID = pTarget->_id;
        _simulation._orderController.clearOrders( unit );
        unit._attackTarget = RTSUnitID{};
        unit._position     = pTarget->_position;
        setContainer( unit, containerID );
    }

    void RTSSimulation::Garrison::captureBuilding( RTSUnit& building, int32 newOwner )
    {
        const int32 previousOwner = building._owner;
        // 앞 주인의 주문 · 생산 · 보급 예약은 버린다(레드얼렛의 점령). 안에 있던 유닛은 먼저 내보낸다.
        (void)unloadAll( building._id );
        _simulation._orderController.clearOrders( building );
        building._listProduction.clear();
        building._productionTimer = 0.0f;
        building._supplyReserved  = 0;
        building._bSupplyBlocked  = SW_FALSE;
        building._bHasRally       = SW_FALSE;
        building._attackTarget    = RTSUnitID{};
        building._charge          = 0.0f;
        building._owner           = newOwner;
        _simulation._economy.applyResearch( building ); // 새 주인의 연구를 받는다

        _simulation._listPlayer[static_cast<size_t>( newOwner )]._bHadBuilding = SW_TRUE;
        _simulation.pushEvent( RTSEvent::Type::Captured, previousOwner, building._id, building._pDef->_id );
    }

    void RTSSimulation::Garrison::infiltrate( RTSUnit& building, int32 spyOwner )
    {
        Player& victim = _simulation._listPlayer[static_cast<size_t>( building._owner )];
        int32   stolen = 0;
        if ( building._pDef->_bDepot )
        {
            Player& spy = _simulation._listPlayer[static_cast<size_t>( spyOwner )];
            for ( const hashed_string& resource : _simulation._settings._listResource )
            {
                const int32 amount = static_cast<int32>( static_cast<float32>( victim._pWallet->getBalance( resource ) ) * _simulation._settings._spyStealRatio );
                if ( amount <= 0 || victim._pWallet->trySpend( resource, amount ) == false )
                    continue;
                spy._pWallet->add( resource, amount );
                stolen += resource == _simulation._settings._listResource.front() ? amount : 0;
            }
        }
        else
        {
            victim._blackout.start( _simulation._settings._spyBlackoutDuration );
        }
        _simulation.pushEvent( RTSEvent::Type::Infiltrated, building._owner, building._id, building._pDef->_id, stolen );
    }

    bool RTSSimulation::Garrison::unload( RTSUnit& passenger, const RTSUnit& container )
    {
        float3 position = container._position;
        if ( container.isBuilding() )
        {
            (void)_simulation.tryGetSpawnPosition( container, _simulation._grid, position ); // 둘레가 막혔으면 건물 자리에서 나와 밀려난다
        }
        else
        {
            int2 cell = _simulation._grid.computeCell( container._position );
            if ( _simulation._grid.tryGetNearestWalkable( cell, 4, cell ) == false )
                return false; // 뭍이 멀면 탄 채로 둔다(수송선 · 수송기)
            position = _simulation._grid.computeCellCenter( cell );
        }
        setContainer( passenger, RTSUnitID{} );
        passenger._attackTarget = RTSUnitID{};
        passenger._position     = position;
        passenger._agent.setPosition( position );
        return true;
    }

    void RTSSimulation::Garrison::setContainer( RTSUnit& passenger, RTSUnitID containerID )
    {
        if ( RTSUnit* pPrevious = _simulation.findUnitMutable( passenger._container ) )
            VectorUtil::removeSingle( pPrevious->_listPassenger, passenger._id );
        passenger._container = containerID;
        if ( RTSUnit* pNext = _simulation.findUnitMutable( containerID ) )
        {
            vector<RTSUnitID>& listPassenger = pNext->_listPassenger;
            listPassenger.insert( VectorUtil::lowerBoundBy<&RTSUnitID::index>( listPassenger, passenger._id.index() ), passenger._id ); // 내리는 차례가 탄 차례가 아니라 슬롯 순서다(복원한 판과 같다)
        }
    }

    int32 RTSSimulation::Garrison::unloadAll( RTSUnitID containerID )
    {
        const RTSUnit* pContainer = _simulation.findUnit( containerID );
        if ( pContainer == nullptr )
            return 0;
        int32                   count         = 0;
        const vector<RTSUnitID> listPassenger = pContainer->_listPassenger; // 내리면서 목록이 줄어 사본으로 돈다
        for ( const RTSUnitID passengerID : listPassenger )
        {
            RTSUnit* pPassenger = _simulation.findUnitMutable( passengerID );
            if ( pPassenger != nullptr && unload( *pPassenger, *pContainer ) )
                ++count;
        }
        return count;
    }

    RTSCommandResult RTSSimulation::Garrison::toggleGate( RTSUnitID gateID )
    {
        RTSUnit* pGate = _simulation.findUnitMutable( gateID );
        if ( pGate == nullptr )
            return RTSCommandResult::InvalidUnit;
        if ( pGate->_pDef->_bGate == false || pGate->isConstructed() == false )
            return RTSCommandResult::CannotDo;
        if ( pGate->_bOpen != SW_FALSE )
        {
            const int32 footprint = pGate->_pDef->_footprint;
            for ( const RTSUnit& unit : _simulation._listUnit )
            {
                const bool bInTheWay = unit._bAlive != SW_FALSE && unit.isMobile() && unit.isGroundUnit() && unit.isContained() == false &&
                                       _simulation.computeRectDistance( unit._position, pGate->_cell, footprint ) < unit._pDef->_radius;
                if ( bInTheWay )
                    return RTSCommandResult::CannotDo;
            }
        }
        pGate->_bOpen = pGate->_bOpen != SW_FALSE ? SW_FALSE : SW_TRUE;
        _simulation.placeFootprint( *pGate, pGate->_bOpen == SW_FALSE );
        return RTSCommandResult::Ok;
    }

    void RTSSimulation::Garrison::updateContained( RTSUnit& unit )
    {
        const RTSUnit* pContainer = _simulation.findUnit( unit._container );
        if ( pContainer == nullptr )
        {
            setContainer( unit, RTSUnitID{} );
            return;
        }
        unit._position = pContainer->_position;
        unit._agent.setPosition( unit._position );
        // 건물에 탄 보병은 안에서 쏜다(스타크래프트 벙커). 수송에 탄 유닛은 쏘지 않는다.
        if ( pContainer->isBuilding() == false || unit._pDef->canAttack() == false )
            return;
        const RTSUnit* pTarget = _simulation.findUnit( unit._attackTarget );
        if ( pTarget == nullptr || _simulation.computeEdgeDistance( unit, *pTarget ) > unit.computeRange() )
            unit._attackTarget = _simulation._combat.selectAutoTarget( unit, unit.computeRange() );
        RTSUnit*   pVictim = _simulation.findUnitMutable( unit._attackTarget );
        const bool bNoShot = pVictim == nullptr || _simulation._combat.canAttack( unit, *pVictim ) == false;
        if ( bNoShot || unit._cooldown.isActive() )
            return;
        unit._cooldown.restart( unit._pDef->_cooldown );
        _simulation._combat.dealDamage( unit, *pVictim );
    }

    // ------------------------------------------------------------------------------
    // 시야
    // ------------------------------------------------------------------------------
    RTSSimulation::TeamVision::TeamVision( RTSSimulation& simulation )
        : _simulation{ simulation }
        , _fog{}
    {
    }

    FogVisibility RTSSimulation::TeamVision::getVisibility( int32 player, const int2& cell ) const
    {
        const Player* pPlayer = _simulation.findPlayer( player );
        return pPlayer == nullptr ? FogVisibility::Unexplored : _fog.get( pPlayer->_team, cell );
    }

    bool RTSSimulation::TeamVision::isVisibleTo( int32 player, const RTSUnit& unit ) const
    {
        const Player* pPlayer = _simulation.findPlayer( player );
        if ( pPlayer == nullptr )
            return false;
        if ( unit._owner != kNoOwner && TeamAttitudeInfo::isFriendlyTeam( _simulation._listPlayer[static_cast<size_t>( unit._owner )]._team, pPlayer->_team ) )
            return true;
        const int32 team = pPlayer->_team; // 칸마다 플레이어를 다시 찾지 않는다
        if ( unit.isMobile() )
            return _fog.get( team, _simulation._grid.computeCell( unit._position ) ) == FogVisibility::Visible;
        const int32 footprint = unit._pDef->_footprint;
        const auto  isHidden  = [&]( int32 x, int32 y )
        { return _fog.get( team, int2{ x, y } ) != FogVisibility::Visible; };
        return GridTopology::isEveryCellInRect( unit._cell, int2{ footprint, footprint }, isHidden ) == false;
    }

    void RTSSimulation::TeamVision::update( StepSeconds step )
    {
        if ( _fog.updateRepaintTimer( step, _simulation._settings._visionInterval ) == false )
            return;
        vector<FogOfWar::Sight> listSight;
        for ( const RTSUnit& unit : _simulation._listUnit )
        {
            const bool bNoSight = unit._bAlive == SW_FALSE || unit._owner == kNoOwner;
            if ( bNoSight || unit.isContained() )
                continue;
            const float32 sight = unit.computeSight() + ( unit.isMobile() ? 0.0f : static_cast<float32>( unit._pDef->_footprint ) * 0.5f );
            listSight.push_back( FogOfWar::Sight{ _simulation._grid.computeCell( unit._position ), sight, _simulation._listPlayer[static_cast<size_t>( unit._owner )]._team } );
        }
        _fog.repaint( listSight );
    }
} // namespace sw
