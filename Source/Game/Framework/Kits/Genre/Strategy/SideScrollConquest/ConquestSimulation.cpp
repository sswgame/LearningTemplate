#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/ConquestSimulation.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    /** @brief 노릴 대상입니다. 병사, 지휘관, 거점 구조물(성문과 성벽) 중 하나입니다. */
    struct ConquestSimulation::Target
    {
        float32 _x{ 0.0f };
        int32   _unitIndex{ constant::invalid_index::kInt32 };
        int32   _siteIndex{ constant::invalid_index::kInt32 };
        uint8   _bCommander{ SW_FALSE };

        bool isValid() const { return _unitIndex >= 0 || _siteIndex >= 0 || _bCommander == SW_TRUE; }
    };

    namespace
    {
        struct ConquestSimulationInternal
        {
            static constexpr uint32  kMinBuildingStateBytes = 24; ///< 건물마다 이름(4) + 대기열 수(4) + 진행 둘(8) + 슬롯 · 일꾼(8)
            static constexpr uint32  kMinUnitStateBytes     = 36; ///< 병사마다 이름(4) + 위치 · 체력 · 쿨다운 · 대기 위치 · 준 피해(20) + 번호 · 부대 슬롯(8) + 편 · 명령 · 생존 · 사다리(4)
            static constexpr uint32  kSiteStateMinBytes     = 18; ///< 거점 하나의 최소 바이트 — 이름(4) + 성문, 성벽, 점령(12) + 주인, 점령 편(2)
            static constexpr float32 kFarAway               = 1.0e9f;
            static constexpr float32 kGateStandOff          = 0.5f;  ///< 성문 앞에서 멈추는 거리
            static constexpr float32 kLadderReach           = 1.0f;  ///< 사다리가 이 거리 안에 있으면 그 성문을 넘는다
            static constexpr float32 kPlantTolerance        = 0.05f; ///< 사다리가 걸칠 위치에 이만큼 가까우면 걸친 것으로 본다
            static constexpr float32 kApproachRatio         = 0.9f;  ///< 사거리의 이 비율까지만 다가간다(경계에서 떨지 않게 하려는 값이다)

            static float32 computeDirection( int32 team ) { return team == kEnemyTeam ? -1.0f : 1.0f; }

            /** @brief 저장 바이트에서 읽은 팀이 이 판의 팀(중립 포함)인지입니다. */
            static bool isTeamInRange( int32 team ) { return team == kNoTeam || ( 0 <= team && team < kConquestTeamCount ); }

            static float32 computeApproachX( float32 x, float32 targetX, float32 range )
            {
                if ( targetX == x )
                    return x;
                const float32 side = targetX > x ? 1.0f : -1.0f;
                return targetX - side * range * kApproachRatio;
            }
        };
    } // namespace

    ConquestSimulation::ConquestSimulation( const ConquestCatalog& catalog )
        : _listSite{}
        , _listBuilding{}
        , _listUnit{}
        , _eventBuffer{}
        , _listOrderX{}
        , _listOrderSlot{}
        , _listLadder{}
        , _listHomePoint{}
        , _pCatalog{ &catalog }
    {
    }

    optional<ConquestSimulation> ConquestSimulation::make( const ConquestCatalog& catalog )
    {
        optional<ConquestSimulation> world;
        world.emplace( ConquestSimulation( catalog ) );
        if ( world->populate() == false )
            return nullopt;
        return world;
    }

    bool ConquestSimulation::populate()
    {
        const ConquestCatalog& catalog = *_pCatalog;
        const ConquestRules&   rules   = catalog.getRules();
        _incomeTimer.start( rules._incomeInterval ); // 첫 수입 · 첫 웨이브도 한 간격 뒤다
        _waveTimer.start( rules._waveInterval );
        _timer = FixedStepTimer( rules._fixedStep, 1.0f );
        _resource.merge( rules._startResources );
        for ( const ConquestSiteDef& def : catalog.getSites() )
        {
            ConquestSite site;
            site._pDef       = &def;
            site._gateHealth = def._gateHealth;
            site._wallHealth = def._wallHealth;
            site._owner      = def._owner;
            _listSite.push_back( site );
        }
        bool bComplete = true;
        for ( const ConquestSiteDef& def : catalog.getSites() )
        {
            for ( const ConquestGarrisonDef& garrison : def._listGarrison )
            {
                for ( int32 count = 0; count < garrison._count; ++count )
                {
                    if ( spawnUnit( garrison._unitID, def._owner, def._x, ConquestOrder::Hold ).has_value() )
                        continue;
                    SW_LOG_ERROR_ID( "ConquestSimulation.GarrisonUnitMissing", "ConquestSimulation: site '%#' keeps a garrison of '%#' that is not in the catalog - the garrison is not placed", def._id.c_str(), garrison._unitID.c_str() );
                    bComplete = false;
                    break;
                }
            }
        }
        _commander                 = ConquestCommander{};
        _commander._health         = rules._commanderHealth;
        const optional<int32> home = findHomeSiteIndex();
        _commander._x              = home.has_value() ? _listSite[static_cast<size_t>( *home )]._pDef->_x : 0.0f;
        // 지휘관은 본진(플레이어의 가장 왼쪽 거점)에서만 일어난다 — 본진이 없으면 생길 때까지 기다린다(팀 거점 정책이 자리를 못 내면 다음 걸음에 다시 본다).
        RespawnRules respawnRules;
        respawnRules._delay = rules._commanderRespawn;
        RespawnPolicyEntry teamBase;
        teamBase._type = RespawnPolicyType::TeamBase;
        respawnRules._listPolicy.push_back( teamBase );
        return _commander._respawn.initialize( respawnRules ) && bComplete; // 거절한 까닭은 부활 흐름이 남긴다
    }

    void ConquestSimulation::update( GameSeconds frameTime )
    {
        for ( const StepSeconds stepTime : _timer.consume( frameTime ) )
        {
            step( stepTime );
        }
    }

    void ConquestSimulation::setCommanderMove( float32 axis )
    {
        _commander._moveAxis = MathUtil::clamp( axis, -1.0f, 1.0f );
    }

    void ConquestSimulation::issueOrder( ConquestOrder order )
    {
        const float32 spacing = _pCatalog->getRules()._formationSpacing;
        for ( ConquestUnit& unit : _listUnit )
        {
            if ( unit._bAlive == SW_FALSE || unit._squadSlot < 0 )
                continue;
            unit._order = order;
            if ( order == ConquestOrder::Hold )
                unit._holdX = _commander._x - _commander._facing * static_cast<float32>( unit._squadSlot + 1 ) * spacing;
        }
    }

    ConquestActionResult ConquestSimulation::placeBuilding( const hashed_string& buildingID, const hashed_string& siteID )
    {
        const ConquestBuildingDef* pDef = _pCatalog->findBuilding( buildingID );
        if ( pDef == nullptr )
            return ConquestActionResult::UnknownDef;
        int32 siteIndex = constant::invalid_index::kInt32;
        for ( size_t index = 0; index < _listSite.size(); ++index )
        {
            if ( _listSite[index]._pDef->_id == siteID )
                siteIndex = static_cast<int32>( index );
        }
        if ( siteIndex < 0 )
            return ConquestActionResult::UnknownDef;
        const ConquestSite& site = _listSite[static_cast<size_t>( siteIndex )];
        if ( site._owner != kPlayerTeam )
            return ConquestActionResult::SiteNotOwned;
        if ( VectorUtil::countBy<&ConquestBuilding::_siteIndex>( _listBuilding, siteIndex ) >= site._pDef->_buildSlots )
            return ConquestActionResult::NoBuildSlot;
        if ( _resource.canAfford( pDef->_cost ) == false )
            return ConquestActionResult::NotEnoughResources;
        (void)_resource.trySpend( pDef->_cost ); // 바로 위의 canAfford 를 통과했으므로 항상 성공한다
        ConquestBuilding building;
        building._pDef      = pDef;
        building._siteIndex = siteIndex;
        _listBuilding.push_back( building );
        return ConquestActionResult::Ok;
    }

    ConquestActionResult ConquestSimulation::assignWorkers( int32 buildingIndex, int32 workerCount )
    {
        ConquestBuilding* const pBuilding = VectorUtil::findAt( _listBuilding, buildingIndex );
        if ( pBuilding == nullptr )
            return ConquestActionResult::InvalidBuilding;
        ConquestBuilding& building = *pBuilding;
        if ( _listSite[static_cast<size_t>( building._siteIndex )]._owner != kPlayerTeam )
            return ConquestActionResult::SiteNotOwned;
        const int32 wanted = MathUtil::clamp( workerCount, 0, building._pDef->_workerSlots );
        if ( wanted - building._workers > computeFreeWorkers() )
            return ConquestActionResult::NoFreeWorkers;
        building._workers = wanted;
        return ConquestActionResult::Ok;
    }

    ConquestActionResult ConquestSimulation::trainUnit( int32 buildingIndex, const hashed_string& unitID )
    {
        ConquestBuilding* const pBuilding = VectorUtil::findAt( _listBuilding, buildingIndex );
        if ( pBuilding == nullptr )
            return ConquestActionResult::InvalidBuilding;
        ConquestBuilding&      building = *pBuilding;
        const ConquestUnitDef* pUnit    = _pCatalog->findUnit( unitID );
        if ( pUnit == nullptr )
            return ConquestActionResult::UnknownDef;
        if ( _listSite[static_cast<size_t>( building._siteIndex )]._owner != kPlayerTeam )
            return ConquestActionResult::SiteNotOwned;
        if ( VectorUtil::contains( building._pDef->_listTrainable, unitID ) == false )
            return ConquestActionResult::CannotTrainHere;
        if ( computePopulation() + pUnit->_population > computePopulationCap() )
            return ConquestActionResult::PopulationCap;
        if ( _resource.canAfford( pUnit->_cost ) == false )
            return ConquestActionResult::NotEnoughResources;
        (void)_resource.trySpend( pUnit->_cost ); // 바로 위의 canAfford 를 통과했으므로 항상 성공한다
        building._listQueue.push_back( unitID );
        return ConquestActionResult::Ok;
    }

    optional<uint32> ConquestSimulation::spawnUnit( const hashed_string& unitID, int32 team, float32 x, ConquestOrder order )
    {
        const ConquestUnitDef* pDef       = _pCatalog->findUnit( unitID );
        const bool             bKnownTeam = 0 <= team && team < kConquestTeamCount;
        if ( pDef == nullptr || bKnownTeam == false )
            return nullopt;
        SW_ASSERT( _nextUnitID != ConquestUnit::kNoUnit ); // 감기면 옛 번호와 겹친다
        ConquestUnit unit;
        unit._pDef      = pDef;
        unit._x         = x;
        unit._holdX     = x;
        unit._health    = pDef->_health;
        unit._unitID    = _nextUnitID++;
        unit._team      = team;
        unit._order     = order;
        unit._squadSlot = team == kPlayerTeam ? getSquadSize() : constant::invalid_index::kInt32;
        _listUnit.push_back( unit );
        return unit._unitID;
    }

    int32 ConquestSimulation::removeUnits( int32 team, int32 count )
    {
        int32 removedCount = 0;
        for ( size_t index = _listUnit.size(); index > 0 && removedCount < count; --index )
        {
            if ( _listUnit[index - 1]._team != team )
                continue;
            _listUnit.erase( _listUnit.begin() + static_cast<ptrdiff_t>( index - 1 ) );
            ++removedCount;
        }
        refreshSquadSlots(); // 병사 색인은 다음 걸음 머리가 다시 짓는다
        return removedCount;
    }

    void ConquestSimulation::addResource( const hashed_string& resource, float32 amount )
    {
        if ( amount < 0.0f )
        {
            SW_LOG_ERROR_ID( "ConquestSimulation.NegativeResource", "ConquestSimulation: refused to add %# of '%#' - it must not be negative", amount, resource.c_str() );
            return;
        }
        _resource.addValue( resource, amount );
    }

    void ConquestSimulation::serializeState( StateIO& io )
    {
        // 거점은 카탈로그의 거점마다 하나이다 — 저장한 거점은 id 로 짝짓는다(감사 A-6: 거점을 더하거나 순서를 바꾼 패치 뒤에도 성문 · 점령이 남는다).
        // 카탈로그에서 빠진 거점의 상태는 버리고, 새 거점은 지금 값 그대로다. 건물은 저장 번호를 지금 번호로 옮긴다. 이름(4) + 성문, 성벽, 점령(12) + 주인, 점령 편(2)
        uint32 savedSiteCount = static_cast<uint32>( _listSite.size() );
        io.serializeCount( ConquestSimulationInternal::kSiteStateMinBytes, savedSiteCount );
        if ( io.isOk() == false )
            return;
        vector<int32> listSiteMap; // 저장 번호 → 지금 번호(카탈로그에서 빠졌으면 -1)
        for ( uint32 savedIndex = 0; savedIndex < savedSiteCount; ++savedIndex )
        {
            ConquestSite  site   = io.isWriting() ? _listSite[savedIndex] : ConquestSite{};
            hashed_string siteID = io.isWriting() ? site._pDef->_id : hashed_string{};
            io.value( siteID );
            io.value( site._gateHealth );
            io.value( site._wallHealth );
            io.value( site._captureProgress );
            io.valueAs<int8>( site._owner );
            io.valueAs<int8>( site._captureTeam );
            if ( io.isWriting() )
                continue;
            if ( io.validate( ConquestSimulationInternal::isTeamInRange( site._owner ) && ConquestSimulationInternal::isTeamInRange( site._captureTeam ) ) == false )
                return;
            ConquestSite* const pCurrent = VectorUtil::findIf( _listSite, [&]( const ConquestSite& current )
            { return current._pDef->_id == siteID; } );
            if ( pCurrent == nullptr )
            {
                listSiteMap.push_back( constant::invalid_index::kInt32 );
                continue;
            }
            const int32            currentIndex  = static_cast<int32>( pCurrent - _listSite.data() );
            const ConquestSiteDef& def           = *pCurrent->_pDef;
            const bool             bFirstUse     = VectorUtil::contains( listSiteMap, currentIndex ) == false;
            const bool             bGateValid    = 0.0f <= site._gateHealth && site._gateHealth <= def._gateHealth;
            const bool             bWallValid    = 0.0f <= site._wallHealth && site._wallHealth <= def._wallHealth;
            const bool             bCaptureValid = 0.0f <= site._captureProgress && site._captureProgress <= _pCatalog->getRules()._captureTime.toSecondsFloat32();
            const bool             bSiteValid    = bFirstUse && bGateValid && bWallValid && bCaptureValid;
            if ( io.validate( bSiteValid ) == false )
                return;
            site._pDef = &def;
            *pCurrent  = site;
            listSiteMap.push_back( currentIndex );
        }
        const int32 siteCount = static_cast<int32>( savedSiteCount );
        // 건물마다 이름(4) + 대기열 수(4) + 진행 둘(8) + 슬롯, 일꾼(8)
        io.list( _listBuilding, ConquestSimulationInternal::kMinBuildingStateBytes, [&]( ConquestBuilding& building )
        {
            hashed_string buildingID = io.isWriting() ? building._pDef->_id : hashed_string{};
            io.value( buildingID );
            if ( io.isReading() )
            {
                building._pDef = _pCatalog->findBuilding( buildingID );
                if ( io.validate( building._pDef != nullptr ) == false )
                    return;
            }
            io.list( building._listQueue, 4, [&]( hashed_string& unitID )
            {
                io.value( unitID );
                if ( io.isReading() )
                    io.validate( VectorUtil::contains( building._pDef->_listTrainable, unitID ) && _pCatalog->findUnit( unitID ) != nullptr );
            } );
            io.value( building._cycle );
            io.value( building._trainProgress );
            io.value( building._siteIndex );
            io.value( building._workers );
            const bool bSiteInRange   = 0 <= building._siteIndex && building._siteIndex < siteCount;
            const bool bWorkersValid  = 0 <= building._workers && building._workers <= building._pDef->_workerSlots;
            const bool bBuildingValid = bSiteInRange && bWorkersValid && 0.0f <= building._trainProgress;
            if ( io.validate( bBuildingValid ) == false )
                return;
            if ( io.isReading() )
            {
                // 저장 번호 → 지금 번호. 빠진 거점 위의 건물은 놓을 자리가 없어 거절한다(건물을 조용히 버리지 않는다).
                building._siteIndex = listSiteMap[static_cast<size_t>( building._siteIndex )];
                io.validate( building._siteIndex != constant::invalid_index::kInt32 );
            }
        } );
        // 병사마다 이름(4) + 위치, 체력, 쿨다운, 대기 위치, 준 피해(20) + 번호, 부대 슬롯(8) + 편, 명령, 생존, 사다리(4)
        io.list( _listUnit, ConquestSimulationInternal::kMinUnitStateBytes, [&]( ConquestUnit& unit )
        {
            hashed_string unitID = io.isWriting() ? unit._pDef->_id : hashed_string{};
            io.value( unitID );
            if ( io.isReading() )
                unit._pDef = _pCatalog->findUnit( unitID );
            io.value( unit._x );
            io.value( unit._health );
            io.value( unit._attackCooldown );
            io.value( unit._holdX );
            io.value( unit._damageDealt );
            io.value( unit._unitID );
            io.value( unit._squadSlot );
            io.valueAs<int8>( unit._team );
            io.enumValue( unit._order );
            io.flag( unit._bAlive );
            io.flag( unit._bPlanted );
            const bool bKnownAndAlive = unit._pDef != nullptr && unit._bAlive == SW_TRUE;
            if ( io.isWriting() || io.validate( bKnownAndAlive ) == false )
                return;
            // 걸음 끝에 죽은 병사를 지우므로 상태에 든 병사는 살아 있다.
            const bool bSquadValid   = unit._squadSlot >= constant::invalid_index::kInt32 && ( unit._team == kPlayerTeam || unit._squadSlot == constant::invalid_index::kInt32 );
            const bool bPlantedValid = unit._bPlanted == SW_FALSE || unit._pDef->_siegeRole == ConquestSiegeRole::Ladder;
            io.validate( 0 <= unit._team && unit._team < kConquestTeamCount && 0.0f < unit._health && unit._health <= unit._pDef->_health && unit._unitID != ConquestUnit::kNoUnit && bSquadValid && bPlantedValid );
        } );
        io.reflected( *this ); // 판 수 칸(걸음 타이머, 경과, 수입 · 웨이브 타이머, 다음 병사 번호, 승패 깃발, 자원, 지휘관). 거점 · 건물 · 병사는 정의 포인터를 id 로 싣는 손 본문이다
        if ( io.isReading() && io.isOk() )
        {
            io.validate( isStateConsistent() );
            _eventBuffer.clear();
        }
    }

    bool ConquestSimulation::isStateConsistent() const
    {
        const ConquestRules& rules = _pCatalog->getRules();
        for ( const StatValue& value : _resource.getValues() )
        {
            if ( value._value < 0.0f )
                return false;
        }
        // 지휘관: 쓰러지면 체력이 0 이고, 입력과 바라보는 쪽은 setCommanderMove 가 정한 범위다.
        const bool bCommanderHealthValid = _commander._bAlive == SW_TRUE ? ( 0.0f < _commander._health && _commander._health <= rules._commanderHealth ) : _commander._health == 0.0f;
        const bool bCommanderInputValid  = -1.0f <= _commander._moveAxis && _commander._moveAxis <= 1.0f && ( _commander._facing == 1.0f || _commander._facing == -1.0f ) &&
                                           ( _commander._bAlive == SW_TRUE ) != _commander._respawn.isDead();
        const bool bTimersValid          = _elapsed >= 0.0f && _incomeTimer._remaining >= 0.0f && _waveTimer._remaining >= 0.0f;           // 간격마다 바로 다시 걸어 걸음 사이에는 늦음이 남지 않는다
        const bool bResultKnown          = _result == MatchResult::Ongoing || _result == MatchResult::Win || _result == MatchResult::Lose; // 정복은 비기거나 도망치지 않는다
        const bool bHeaderValid          = bCommanderHealthValid && bCommanderInputValid && bTimersValid && bResultKnown;
        if ( bHeaderValid == false )
            return false;

        // 건물: 잃은 거점의 건물은 일꾼과 대기열을 비운다(`stepCapture`). 거점의 슬롯과 일꾼 수를 넘지 않는다.
        if ( computeFreeWorkers() < 0 )
            return false;
        for ( const ConquestBuilding& building : _listBuilding )
        {
            const ConquestSite& site         = _listSite[static_cast<size_t>( building._siteIndex )];
            const bool          bOwned       = site._owner == kPlayerTeam;
            const int32         siteUsed     = VectorUtil::countBy<&ConquestBuilding::_siteIndex>( _listBuilding, building._siteIndex );
            const bool          bBusy        = building._workers != 0 || building._listQueue.empty() == false;
            const bool          bLostButBusy = bOwned == false && bBusy;
            if ( siteUsed > site._pDef->_buildSlots || bLostButBusy )
                return false;
        }

        // 병사 번호는 겹치지 않고 다음 번호보다 작다 — 겹치면 `findUnit` 이 다른 병사를 돌려주고, 새 병사가 옛 번호를 받는다.
        if ( VectorUtil::findDuplicateBy<&ConquestUnit::_unitID>( _listUnit ) != nullptr || _nextUnitID == ConquestUnit::kNoUnit )
            return false;
        for ( const ConquestUnit& unit : _listUnit )
        {
            if ( unit._unitID >= _nextUnitID )
                return false;
        }
        return true;
    }

    int32 ConquestSimulation::getResource( const hashed_string& resource ) const
    {
        return MathUtil::roundToInt<int32>( _resource.getValue( resource ) );
    }

    int32 ConquestSimulation::computePopulation() const
    {
        int32 population = 0;
        for ( const ConquestUnit& unit : _listUnit )
        {
            if ( unit._bAlive == SW_TRUE && unit._team == kPlayerTeam )
                population += unit._pDef->_population;
        }
        for ( const ConquestBuilding& building : _listBuilding )
        {
            for ( const hashed_string& queued : building._listQueue )
            {
                const ConquestUnitDef* pUnit = _pCatalog->findUnit( queued );
                population += pUnit != nullptr ? pUnit->_population : 0;
            }
        }
        return population;
    }

    int32 ConquestSimulation::computePopulationCap() const
    {
        int32 cap = _pCatalog->getRules()._basePopulation;
        for ( const ConquestSite& site : _listSite )
        {
            if ( site._owner == kPlayerTeam )
                cap += site._pDef->_housing;
        }
        for ( const ConquestBuilding& building : _listBuilding )
        {
            if ( _listSite[static_cast<size_t>( building._siteIndex )]._owner == kPlayerTeam )
                cap += building._pDef->_housing;
        }
        return cap;
    }

    int32 ConquestSimulation::computeFreeWorkers() const
    {
        int32 total = 0;
        for ( const ConquestSite& site : _listSite )
        {
            if ( site._owner == kPlayerTeam )
                total += site._pDef->_workers;
        }
        for ( const ConquestBuilding& building : _listBuilding )
        {
            total -= building._workers;
        }
        return total;
    }

    int32 ConquestSimulation::computeUnitCount( int32 team ) const
    {
        return VectorUtil::countBy<&ConquestUnit::_team>( _listUnit, team ); // 걸음 사이의 목록에는 산 병사만 있다
    }

    int32 ConquestSimulation::computeMoraleBuffCount() const
    {
        int32 buffCount = 0;
        for ( const ConquestUnit& unit : _listUnit )
        {
            buffCount += hasMoraleBuff( unit._team, unit._x ) ? 1 : 0;
        }
        return buffCount;
    }

    int32 ConquestSimulation::computeTerritory() const
    {
        return VectorUtil::countBy<&ConquestSite::_owner>( _listSite, kPlayerTeam );
    }

    int32 ConquestSimulation::computeWaveSize() const
    {
        const ConquestRules& rules       = _pCatalog->getRules();
        const int32          byTime      = static_cast<int32>( _elapsed / static_cast<float32>( constant::time::kSecondsPerMinute ) * rules._waveCountPerMinute );
        const int32          byTerritory = MathUtil::max( 0, computeTerritory() - 1 ) * rules._waveCountPerSite;
        return rules._waveBaseCount + byTime + byTerritory;
    }

    const ConquestSite* ConquestSimulation::findSite( const hashed_string& siteID ) const
    {
        return VectorUtil::findIf( _listSite, [&]( const ConquestSite& site )
        { return site._pDef->_id == siteID; } );
    }

    const ConquestSite* ConquestSimulation::findNearestOwnedSite( float32 x ) const
    {
        const ConquestSite* pNearest = nullptr;
        for ( const ConquestSite& site : _listSite )
        {
            const bool bCloser = pNearest == nullptr || MathUtil::abs( site._pDef->_x - x ) < MathUtil::abs( pNearest->_pDef->_x - x );
            if ( site._owner == kPlayerTeam && bCloser )
                pNearest = &site;
        }
        return pNearest;
    }

    optional<int32> ConquestSimulation::findTrainerIndex( const hashed_string& unitID ) const
    {
        optional<int32> best;
        for ( int32 index = 0; index < static_cast<int32>( _listBuilding.size() ); ++index )
        {
            const ConquestBuilding& building = _listBuilding[static_cast<size_t>( index )];
            const bool              bUsable  = _listSite[static_cast<size_t>( building._siteIndex )]._owner == kPlayerTeam && VectorUtil::contains( building._pDef->_listTrainable, unitID );
            const bool              bShorter = best.has_value() == false || building._listQueue.size() < _listBuilding[static_cast<size_t>( *best )]._listQueue.size();
            if ( bUsable && bShorter )
                best = index;
        }
        return best;
    }

    const ConquestUnit* ConquestSimulation::findUnit( uint32 unitID ) const
    {
        return VectorUtil::findBy<&ConquestUnit::_unitID>( _listUnit, unitID );
    }

    int32 ConquestSimulation::getSquadSize() const
    {
        int32 squadSize = 0;
        for ( const ConquestUnit& unit : _listUnit )
        {
            if ( unit._bAlive == SW_TRUE && unit._squadSlot >= 0 )
                ++squadSize;
        }
        return squadSize;
    }

    void ConquestSimulation::step( StepSeconds step )
    {
        const float32 deltaTime = step.count();
        if ( _result != MatchResult::Ongoing )
            return;
        _elapsed += deltaTime;
        rebuildUnitIndex(); // 지난 걸음 뒤 · 읽기 · 생성으로 병사 목록이 바뀌었다
        stepCommander( step );
        for ( int32 unitIndex = 0; unitIndex < static_cast<int32>( _listUnit.size() ); ++unitIndex )
        {
            stepUnit( unitIndex, step );
        }
        const size_t removedCount = VectorUtil::removeIf( _listUnit, []( const ConquestUnit& unit )
        { return unit._bAlive == SW_FALSE; } );
        // 지운 만큼 병사 번호가 밀렸다 - 점령이 `isLaddered` 를 부른다. 죽은 병사가 없는 걸음은 번호와 순서(움직일 때마다 고쳐 둔다)가 그대로라 다시 줄 세우지 않는다.
        if ( removedCount > 0 )
            rebuildUnitIndex();
        refreshSquadSlots();
        stepCapture( deltaTime );
        stepEconomy( deltaTime );
        stepWaves( deltaTime );
        refreshResult();
    }

    void ConquestSimulation::stepCommander( StepSeconds step )
    {
        const float32        deltaTime = step.count();
        const ConquestRules& rules     = _pCatalog->getRules();
        if ( _commander._bAlive == SW_FALSE )
        {
            // 본진은 걸음마다 다시 본다(빼앗기거나 새로 얻는다) — 흐름의 팀 거점 정책이 이 한 지점을 고른다.
            const optional<int32> home = findHomeSiteIndex();
            _listHomePoint.clear();
            if ( home.has_value() )
            {
                const ConquestSiteDef& homeDef = *_listSite[static_cast<size_t>( *home )]._pDef;
                RespawnSpawnPoint      homePoint;
                homePoint._id       = homeDef._id;
                homePoint._position = float3{ homeDef._x, 0.0f, 0.0f };
                homePoint._team     = kPlayerTeam;
                _listHomePoint.push_back( homePoint );
            }
            RespawnContext context;
            context._pListSpawnPoint              = &_listHomePoint;
            context._team                         = kPlayerTeam;
            const optional<RespawnResult> respawn = _commander._respawn.update( step, context );
            if ( respawn.has_value() == false )
                return;
            _commander._bAlive = SW_TRUE;
            _commander._health = rules._commanderHealth;
            _commander._x      = respawn->_position._x;
            _commander._attackCooldown.clear();
            pushEvent( ConquestEvent::Type::CommanderRespawned, hashed_string(), 0, kPlayerTeam );
            return;
        }
        if ( _commander._moveAxis != 0.0f )
        {
            _commander._facing = _commander._moveAxis > 0.0f ? 1.0f : -1.0f;
            _commander._x      = clampMove( kPlayerTeam, _commander._x, _commander._x + _commander._moveAxis * rules._commanderSpeed * deltaTime );
        }
        _commander._attackCooldown.update( step );
        if ( _commander._attackCooldown.isActive() )
            return;
        const Target target = findNearestTarget( kPlayerTeam, _commander._x, rules._commanderRange, true, true );
        if ( target.isValid() == false )
            return;
        float32 dealt = 0.0f;
        applyAttack( kPlayerTeam, rules._commanderDamage, rules._commanderStructureRate, target, dealt );
        _commander._attackCooldown.restart( rules._commanderAttackInterval ); // 늦은 만큼을 이어받아, 공격 빈도가 걸음 크기에 매이지 않게 한다
    }

    void ConquestSimulation::stepUnit( int32 unitIndex, StepSeconds step )
    {
        const float32 deltaTime = step.count();
        ConquestUnit& unit      = _listUnit[static_cast<size_t>( unitIndex )];
        if ( unit._bAlive == SW_FALSE )
            return;
        const ConquestRules&   rules     = _pCatalog->getRules();
        const ConquestUnitDef& def       = *unit._pDef;
        const float32          direction = ConquestSimulationInternal::computeDirection( unit._team );
        const float32          stepSize  = def._speed * deltaTime;
        unit._attackCooldown.update( step );
        const auto moveToward = [&]( float32 goalX )
        {
            const float32 delta = MathUtil::clamp( goalX - unit._x, -stepSize, stepSize );
            moveUnitX( unitIndex, clampMove( unit._team, unit._x, unit._x + delta ) );
        };

        if ( def._siegeRole == ConquestSiegeRole::Ladder )
        {
            // 사다리: 돌격 명령이면(적은 항상) 앞쪽의 가장 가까운 성문에 가서 걸친다. 싸우지 않는다.
            if ( unit._order == ConquestOrder::Charge || unit._team == kEnemyTeam )
            {
                float32 bestDistance = ConquestSimulationInternal::kFarAway;
                float32 plantX       = 0.0f;
                for ( const ConquestSite& site : _listSite )
                {
                    if ( TeamAttitudeInfo::isHostileTeam( unit._team, site._owner ) == false || site._gateHealth <= 0.0f )
                        continue;
                    const float32 candidateX = computeGateX( site, unit._team ) - direction * ConquestSimulationInternal::kGateStandOff;
                    const float32 ahead      = ( candidateX - unit._x ) * direction;
                    if ( ahead >= -ConquestSimulationInternal::kLadderReach && MathUtil::abs( ahead ) < bestDistance )
                    {
                        bestDistance = MathUtil::abs( ahead );
                        plantX       = candidateX;
                    }
                }
                if ( bestDistance < ConquestSimulationInternal::kFarAway )
                {
                    unit._bPlanted = MathUtil::abs( unit._x - plantX ) <= ConquestSimulationInternal::kPlantTolerance ? SW_TRUE : SW_FALSE;
                    if ( unit._bPlanted == SW_FALSE )
                        moveToward( plantX );
                    return;
                }
            }
            unit._bPlanted = SW_FALSE;
            moveToward( computeFormationX( unit ) );
            return;
        }

        const bool    bRam        = def._siegeRole == ConquestSiegeRole::Ram;
        const float32 searchRange = unit._order == ConquestOrder::Charge ? ConquestSimulationInternal::kFarAway : rules._aggroRange;
        Target        target      = findNearestTarget( unit._team, unit._x, searchRange, bRam == false, true );
        if ( target.isValid() )
        {
            const float32 distance             = MathUtil::abs( target._x - unit._x );
            const bool    bFollowLeashExceeded = unit._order == ConquestOrder::Follow && unit._squadSlot >= 0 && _commander._bAlive == SW_TRUE && MathUtil::abs( target._x - _commander._x ) > rules._followLeash;
            const bool    bHoldOutOfRange      = unit._order == ConquestOrder::Hold && distance > def._range;
            if ( bFollowLeashExceeded || bHoldOutOfRange )
                target = Target{};
        }
        if ( target.isValid() == false )
        {
            if ( unit._order == ConquestOrder::Charge )
            {
                // 싸울 상대가 없으면 앞쪽의 가장 가까운 남의 거점으로 점령하러 간다. 그것도 없으면 그 자리에 있는다.
                float32 goalX = unit._x;
                float32 best  = ConquestSimulationInternal::kFarAway;
                for ( const ConquestSite& site : _listSite )
                {
                    const float32 ahead                = ( site._pDef->_x - unit._x ) * direction;
                    const bool    bUncapturedSiteAhead = site._owner != unit._team && ahead >= -site._pDef->_captureRadius && MathUtil::abs( ahead ) < best;
                    if ( bUncapturedSiteAhead )
                    {
                        best  = MathUtil::abs( ahead );
                        goalX = site._pDef->_x;
                    }
                }
                moveToward( goalX );
            }
            else
            {
                moveToward( computeFormationX( unit ) );
            }
            return;
        }
        if ( MathUtil::abs( target._x - unit._x ) > def._range )
        {
            moveToward( ConquestSimulationInternal::computeApproachX( unit._x, target._x, def._range ) );
            return;
        }
        if ( unit._attackCooldown.isActive() )
            return;
        const float32 damage = def._damage * computeMoraleScale( unit._team, unit._x );
        applyAttack( unit._team, damage, def._structureScale, target, unit._damageDealt );
        unit._attackCooldown.restart( def._attackInterval ); // 늦은 만큼을 이어받아, 공격 빈도가 걸음 크기에 매이지 않게 한다
    }

    void ConquestSimulation::stepCapture( float32 deltaTime )
    {
        const ConquestRules& rules = _pCatalog->getRules();
        for ( int32 siteIndex = 0; siteIndex < static_cast<int32>( _listSite.size() ); ++siteIndex )
        {
            ConquestSite& site             = _listSite[static_cast<size_t>( siteIndex )];
            const float32 radius           = site._pDef->_captureRadius;
            const bool    bCommanderInside = _commander._bAlive == SW_TRUE && MathUtil::abs( _commander._x - site._pDef->_x ) <= radius;
            const bool    bPlayerInside    = bCommanderInside || hasUnitWithin( kPlayerTeam, site._pDef->_x, radius ); // 병사 색인은 `step` 이 방금 다시 지었다
            const bool    bEnemyInside     = hasUnitWithin( kEnemyTeam, site._pDef->_x, radius );
            int32         contender        = kNoTeam;
            if ( bPlayerInside && bEnemyInside == false )
                contender = kPlayerTeam;
            else if ( bEnemyInside && bPlayerInside == false )
                contender = kEnemyTeam;
            const bool bBarred    = site._gateHealth > 0.0f && site._owner != kNoTeam && isLaddered( siteIndex, contender ) == false;
            const bool bNoCapture = contender == kNoTeam || contender == site._owner || bBarred;
            if ( bNoCapture )
            {
                site._captureProgress = MathUtil::max( 0.0f, site._captureProgress - deltaTime );
                continue;
            }
            if ( site._captureTeam != contender )
            {
                site._captureTeam     = contender;
                site._captureProgress = 0.0f;
            }
            site._captureProgress += deltaTime;
            if ( site._captureProgress < rules._captureTime.toSecondsFloat32() )
                continue;
            const int32 previousOwner = site._owner;
            site._owner               = contender;
            site._captureProgress     = 0.0f;
            site._captureTeam         = kNoTeam;
            if ( previousOwner == kPlayerTeam )
            {
                // 잃은 거점의 건물은 멈춘다. 일꾼은 풀려나고 대기열은 사라진다.
                for ( ConquestBuilding& building : _listBuilding )
                {
                    if ( building._siteIndex != siteIndex )
                        continue;
                    building._workers = 0;
                    building._listQueue.clear();
                    building._trainProgress = 0.0f;
                }
                releaseExcessWorkers();
            }
            pushEvent( ConquestEvent::Type::SiteCaptured, site._pDef->_id, 0, contender );
        }
    }

    void ConquestSimulation::stepEconomy( float32 deltaTime )
    {
        const ConquestRules& rules = _pCatalog->getRules();
        for ( ConquestBuilding& building : _listBuilding )
        {
            const ConquestSite& site = _listSite[static_cast<size_t>( building._siteIndex )];
            if ( site._owner != kPlayerTeam )
                continue;
            const ConquestBuildingDef& def = *building._pDef;
            if ( def._produces.empty() == false && building._workers > 0 )
            {
                building._cycle.add( deltaTime / def._cycleTime.toSecondsFloat32() ); // 주기 길이는 데이터 하한(0.1 초)이 있다
                const int32 cycleCount = building._cycle.takeWhole();
                for ( int32 cycleIndex = 0; cycleIndex < cycleCount; ++cycleIndex )
                {
                    const int32 amount = def._amountPerWorker * building._workers;
                    _resource.addValue( def._produces, static_cast<float32>( amount ) );
                    pushEvent( ConquestEvent::Type::ResourceProduced, def._produces, amount, kPlayerTeam );
                }
            }
            if ( building._listQueue.empty() == false )
            {
                const ConquestUnitDef* pUnit = _pCatalog->findUnit( building._listQueue.front() );
                building._trainProgress += deltaTime;
                if ( pUnit != nullptr && building._trainProgress >= pUnit->_train.toSecondsFloat32() )
                {
                    building._trainProgress    = 0.0f;
                    const hashed_string unitID = building._listQueue.front();
                    building._listQueue.erase( building._listQueue.begin() );
                    const optional<uint32> spawnedID = spawnUnit( unitID, kPlayerTeam, site._pDef->_x, ConquestOrder::Follow );
                    if ( spawnedID.has_value() )
                        pushEvent( ConquestEvent::Type::UnitTrained, unitID, 0, kPlayerTeam, spawnedID );
                }
            }
        }

        if ( _incomeTimer.updateRepeat( GameSeconds{ deltaTime }, rules._incomeInterval, true ) == false )
            return;
        int32 payingSites = 0;
        for ( const ConquestSite& site : _listSite )
        {
            if ( site._owner != kPlayerTeam || site._pDef->_income.isEmpty() )
                continue;
            _resource.merge( site._pDef->_income );
            ++payingSites;
        }
        if ( payingSites > 0 )
            pushEvent( ConquestEvent::Type::IncomePaid, hashed_string(), payingSites, kPlayerTeam );
    }

    void ConquestSimulation::stepWaves( float32 deltaTime )
    {
        const ConquestRules& rules = _pCatalog->getRules();
        if ( rules._waveInterval <= Duration{} || _pCatalog->findUnit( rules._waveUnit ) == nullptr )
            return;
        if ( _waveTimer.updateRepeat( GameSeconds{ deltaTime }, rules._waveInterval, true ) )
            (void)spawnWave(); // 적 거점이 없으면 반격할 곳이 없다
    }

    bool ConquestSimulation::spawnWave()
    {
        const ConquestRules& rules = _pCatalog->getRules();
        if ( _pCatalog->findUnit( rules._waveUnit ) == nullptr )
            return false;
        // 웨이브는 가장 오른쪽 적 거점에서 나온다(없으면 반격할 곳이 없다).
        const ConquestSite* pSpawnSite = nullptr;
        for ( const ConquestSite& site : _listSite )
        {
            const bool bHigherX = pSpawnSite == nullptr || site._pDef->_x > pSpawnSite->_pDef->_x;
            if ( site._owner == kEnemyTeam && bHigherX )
                pSpawnSite = &site;
        }
        if ( pSpawnSite == nullptr )
            return false;
        const int32 waveSize = computeWaveSize();
        for ( int32 index = 0; index < waveSize; ++index )
        {
            // 모르는 waveUnit 이면 빈 값이다. 카탈로그 로드가 이미 경고했다
            (void)spawnUnit( rules._waveUnit, kEnemyTeam, pSpawnSite->_pDef->_x + static_cast<float32>( index ) * rules._formationSpacing, ConquestOrder::Charge );
        }
        pushEvent( ConquestEvent::Type::WaveSpawned, pSpawnSite->_pDef->_id, waveSize, kEnemyTeam );
        return true;
    }

    void ConquestSimulation::refreshSquadSlots()
    {
        int32 slot = 0;
        for ( ConquestUnit& unit : _listUnit )
        {
            if ( unit._squadSlot >= 0 )
                unit._squadSlot = slot++;
        }
    }

    void ConquestSimulation::releaseExcessWorkers()
    {
        // 다른 거점의 건물이 잃은 거점의 일꾼을 쓰고 있었을 수 있다. 빼지 않으면 없는 일꾼이 계속 생산한다.
        int32 excess = -computeFreeWorkers();
        for ( size_t index = _listBuilding.size(); index > 0 && excess > 0; --index )
        {
            ConquestBuilding& building = _listBuilding[index - 1];
            const int32       released = MathUtil::min( building._workers, excess );
            building._workers -= released;
            excess -= released;
        }
    }

    void ConquestSimulation::refreshResult()
    {
        if ( _result != MatchResult::Ongoing )
            return;
        const bool bEnemyHolds  = VectorUtil::containsBy<&ConquestSite::_owner>( _listSite, kEnemyTeam );
        const bool bPlayerHolds = VectorUtil::containsBy<&ConquestSite::_owner>( _listSite, kPlayerTeam );
        if ( bEnemyHolds == false )
        {
            _result = MatchResult::Win;
            pushEvent( ConquestEvent::Type::Victory, hashed_string(), 0, kPlayerTeam );
        }
        else if ( bPlayerHolds == false )
        {
            _result = MatchResult::Lose;
            pushEvent( ConquestEvent::Type::Defeat, hashed_string(), 0, kEnemyTeam );
        }
    }

    ConquestSimulation::Target ConquestSimulation::findNearestTarget( int32 team, float32 x, float32 maxDistance, bool bUnits, bool bStructures ) const
    {
        Target     best;
        float32    bestDistance = maxDistance;
        const auto offerTarget  = [&]( const Target& candidate )
        {
            const float32 distance       = MathUtil::abs( candidate._x - x );
            const bool    bFirstOrCloser = best.isValid() == false || distance < bestDistance;
            if ( distance <= bestDistance && bFirstOrCloser )
            {
                best         = candidate;
                bestDistance = distance;
            }
        };
        if ( bUnits )
        {
            const optional<int32> nearestUnit = findNearestUnitIndex( team, x, maxDistance );
            if ( nearestUnit.has_value() )
            {
                Target candidate;
                candidate._unitIndex = *nearestUnit;
                candidate._x         = _listUnit[static_cast<size_t>( *nearestUnit )]._x;
                offerTarget( candidate );
            }
            if ( team == kEnemyTeam && _commander._bAlive == SW_TRUE )
            {
                Target candidate;
                candidate._bCommander = SW_TRUE;
                candidate._x          = _commander._x;
                offerTarget( candidate );
            }
        }
        if ( bStructures )
        {
            for ( int32 siteIndex = 0; siteIndex < static_cast<int32>( _listSite.size() ); ++siteIndex )
            {
                const ConquestSite& site = _listSite[static_cast<size_t>( siteIndex )];
                if ( TeamAttitudeInfo::isHostileTeam( team, site._owner ) == false )
                    continue;
                // 성문은 누구나 노린다(사다리가 걸쳐 있으면 넘으므로 노리지 않는다). 성벽은 충차만 노리며, `bUnits` 가 거짓인 구조물 전용 탐색이다.
                const bool bGate = site._gateHealth > 0.0f && isLaddered( siteIndex, team ) == false;
                const bool bWall = site._gateHealth <= 0.0f && site._wallHealth > 0.0f && bUnits == false;
                if ( bGate == false && bWall == false )
                    continue;
                Target candidate;
                candidate._siteIndex = siteIndex;
                candidate._x         = computeGateX( site, team );
                offerTarget( candidate );
            }
        }
        return best;
    }

    float32 ConquestSimulation::computeGateX( const ConquestSite& site, int32 attacker ) const
    {
        return site._pDef->_x - ConquestSimulationInternal::computeDirection( attacker ) * site._pDef->_captureRadius;
    }

    bool ConquestSimulation::isLaddered( int32 siteIndex, int32 attacker ) const
    {
        if ( siteIndex < 0 || attacker == kNoTeam )
            return false;
        const float32 direction = ConquestSimulationInternal::computeDirection( attacker );
        const float32 plantX    = computeGateX( _listSite[static_cast<size_t>( siteIndex )], attacker ) - direction * ConquestSimulationInternal::kGateStandOff;
        for ( const int32 unitIndex : _listLadder )
        {
            const ConquestUnit& unit           = _listUnit[static_cast<size_t>( unitIndex )];
            const bool          bLadderReaches = unit._bAlive == SW_TRUE && unit._team == attacker && unit._bPlanted == SW_TRUE && MathUtil::abs( unit._x - plantX ) <= ConquestSimulationInternal::kLadderReach;
            if ( bLadderReaches )
                return true;
        }
        return false;
    }

    void ConquestSimulation::rebuildUnitIndex()
    {
        _listOrderX.clear();
        _listLadder.clear();
        _listOrderSlot.assign( _listUnit.size(), constant::invalid_index::kInt32 );
        for ( int32 unitIndex = 0; unitIndex < static_cast<int32>( _listUnit.size() ); ++unitIndex )
        {
            const ConquestUnit& unit = _listUnit[static_cast<size_t>( unitIndex )];
            if ( unit._bAlive == SW_FALSE )
                continue;
            _listOrderX.push_back( unitIndex );
            if ( unit._pDef->_siegeRole == ConquestSiegeRole::Ladder )
                _listLadder.push_back( unitIndex );
        }
        VectorUtil::sort( _listOrderX, [this]( int32 first, int32 second )
        { return isOrderedBefore( first, second ); } );
        for ( int32 position = 0; position < static_cast<int32>( _listOrderX.size() ); ++position )
        {
            _listOrderSlot[static_cast<size_t>( _listOrderX[static_cast<size_t>( position )] )] = position;
        }
    }

    bool ConquestSimulation::isOrderedBefore( int32 first, int32 second ) const
    {
        const ConquestUnit& a = _listUnit[static_cast<size_t>( first )];
        const ConquestUnit& b = _listUnit[static_cast<size_t>( second )];
        if ( a._team != b._team )
            return a._team < b._team;
        if ( a._x != b._x )
            return a._x < b._x;
        return first < second;
    }

    void ConquestSimulation::moveUnitX( int32 unitIndex, float32 x )
    {
        _listUnit[static_cast<size_t>( unitIndex )]._x = x;
        int32 position                                 = _listOrderSlot[static_cast<size_t>( unitIndex )];
        while ( position > 0 && isOrderedBefore( unitIndex, _listOrderX[static_cast<size_t>( position - 1 )] ) )
        {
            const int32 neighbor                            = _listOrderX[static_cast<size_t>( position - 1 )];
            _listOrderX[static_cast<size_t>( position )]    = neighbor;
            _listOrderSlot[static_cast<size_t>( neighbor )] = position;
            --position;
        }
        while ( position + 1 < static_cast<int32>( _listOrderX.size() ) && isOrderedBefore( _listOrderX[static_cast<size_t>( position ) + 1], unitIndex ) )
        {
            const int32 neighbor                            = _listOrderX[static_cast<size_t>( position ) + 1];
            _listOrderX[static_cast<size_t>( position )]    = neighbor;
            _listOrderSlot[static_cast<size_t>( neighbor )] = position;
            ++position;
        }
        _listOrderX[static_cast<size_t>( position )]     = unitIndex;
        _listOrderSlot[static_cast<size_t>( unitIndex )] = position;
    }

    int32 ConquestSimulation::findOrderPosition( int32 team, float32 key ) const
    {
        int32 low  = 0;
        int32 high = static_cast<int32>( _listOrderX.size() );
        while ( low < high )
        {
            const int32         mid     = low + ( high - low ) / 2;
            const ConquestUnit& unit    = _listUnit[static_cast<size_t>( _listOrderX[static_cast<size_t>( mid )] )];
            const bool          bBefore = unit._team < team || ( unit._team == team && unit._x < key );
            if ( bBefore )
                low = mid + 1;
            else
                high = mid;
        }
        return low;
    }

    bool ConquestSimulation::hasUnitWithin( int32 team, float32 x, float32 radius ) const
    {
        // 경계는 `abs( unit._x - x ) <= radius` 로 다시 판정한다(`x - radius` 의 반올림이 한 칸 어긋나도 점령 판정이 줄 훑기와 같다). 탐색 하한만 한 눈금 넉넉히 잡는다.
        const int32 count = static_cast<int32>( _listOrderX.size() );
        for ( int32 position = findOrderPosition( team, x - radius - MathUtil::kLooseEpsilon ); position < count; ++position )
        {
            const ConquestUnit& unit = _listUnit[static_cast<size_t>( _listOrderX[static_cast<size_t>( position )] )];
            if ( unit._team != team || unit._x > x + radius + MathUtil::kLooseEpsilon )
                break;
            if ( MathUtil::abs( unit._x - x ) <= radius )
                return true;
        }
        return false;
    }

    optional<int32> ConquestSimulation::findNearestUnitIndex( int32 team, float32 x, float32 maxDistance ) const
    {
        optional<int32> best;
        float32         bestDistance = maxDistance;
        // 거리가 같으면 번호가 작은 쪽이 이긴다 - 병사 목록을 번호 순으로 훑으며 더 가까울 때만 바꾸던 것과 같다.
        const auto offerUnit = [&]( int32 unitIndex ) -> bool
        {
            const ConquestUnit& unit     = _listUnit[static_cast<size_t>( unitIndex )];
            const float32       distance = MathUtil::abs( unit._x - x );
            if ( distance > bestDistance )
                return false; // x 에서 멀어지는 쪽으로 훑으므로 뒤는 더 멀다
            const bool bBetter = best.has_value() == false || distance < bestDistance || unitIndex < *best;
            if ( bBetter )
            {
                best         = unitIndex;
                bestDistance = distance;
            }
            return true;
        };
        for ( int32 enemyTeam = 0; enemyTeam < kConquestTeamCount; ++enemyTeam )
        {
            if ( TeamAttitudeInfo::isHostileTeam( team, enemyTeam ) == false )
                continue;
            const int32 right = findOrderPosition( enemyTeam, x ); // 이 팀에서 x 이상인 첫 병사
            const int32 end   = findOrderPosition( enemyTeam + 1, -ConquestSimulationInternal::kFarAway );
            for ( int32 position = right; position < end; ++position )
            {
                const int32 unitIndex = _listOrderX[static_cast<size_t>( position )];
                if ( _listUnit[static_cast<size_t>( unitIndex )]._bAlive == SW_FALSE )
                    continue;
                if ( offerUnit( unitIndex ) == false )
                    break;
            }
            for ( int32 position = right - 1; position >= 0; --position )
            {
                const int32         unitIndex = _listOrderX[static_cast<size_t>( position )];
                const ConquestUnit& unit      = _listUnit[static_cast<size_t>( unitIndex )];
                if ( unit._team != enemyTeam )
                    break;
                if ( unit._bAlive == SW_FALSE )
                    continue;
                if ( offerUnit( unitIndex ) == false )
                    break;
            }
        }
        return best;
    }

    float32 ConquestSimulation::clampMove( int32 team, float32 fromX, float32 toX ) const
    {
        float32       result    = toX;
        const float32 direction = ConquestSimulationInternal::computeDirection( team );
        for ( int32 siteIndex = 0; siteIndex < static_cast<int32>( _listSite.size() ); ++siteIndex )
        {
            const ConquestSite& site             = _listSite[static_cast<size_t>( siteIndex )];
            const bool          bGateNotBlocking = TeamAttitudeInfo::isHostileTeam( team, site._owner ) == false || site._gateHealth <= 0.0f || isLaddered( siteIndex, team );
            if ( bGateNotBlocking )
                continue;
            const float32 stopX = computeGateX( site, team ) - direction * ConquestSimulationInternal::kGateStandOff;
            // 성문 앞(공격하는 쪽)에 있던 것만 막는다. 이미 안쪽에 있는 것은 그대로 둔다.
            if ( ( stopX - fromX ) * direction >= -MathUtil::kLooseEpsilon && ( result - stopX ) * direction > 0.0f )
                result = stopX;
        }
        return result;
    }

    float32 ConquestSimulation::computeFormationX( const ConquestUnit& unit ) const
    {
        if ( unit._squadSlot < 0 || unit._order == ConquestOrder::Hold )
            return unit._holdX;
        if ( _commander._bAlive == SW_FALSE )
            return unit._x;
        const float32 spacing = _pCatalog->getRules()._formationSpacing;
        return _commander._x - _commander._facing * static_cast<float32>( unit._squadSlot + 1 ) * spacing;
    }

    bool ConquestSimulation::hasMoraleBuff( int32 team, float32 x ) const
    {
        const bool bLivingCommander = team == kPlayerTeam && _commander._bAlive == SW_TRUE;
        return bLivingCommander && MathUtil::abs( x - _commander._x ) <= _pCatalog->getRules()._moraleRadius;
    }

    float32 ConquestSimulation::computeMoraleScale( int32 team, float32 x ) const
    {
        return hasMoraleBuff( team, x ) ? 1.0f + _pCatalog->getRules()._moraleDamageBonus : 1.0f;
    }

    void ConquestSimulation::applyAttack( int32 attacker, float32 baseDamage, float32 structureScale, const Target& target, float32& inoutDealt )
    {
        const ConquestRules& rules = _pCatalog->getRules();
        if ( target._unitIndex >= 0 )
        {
            ConquestUnit& victim = _listUnit[static_cast<size_t>( target._unitIndex )];
            float32       damage = baseDamage;
            for ( const ConquestSite& site : _listSite )
            {
                const bool bWallProtects = site._owner == victim._team && site._wallHealth > 0.0f && MathUtil::abs( victim._x - site._pDef->_x ) <= site._pDef->_captureRadius;
                if ( bWallProtects )
                {
                    damage *= 1.0f - rules._wallProtection;
                    break;
                }
            }
            const bool bDepleted = DepletionUtil::take( victim._health, damage )._bDepleted == SW_TRUE;
            inoutDealt += damage;
            if ( bDepleted && victim._bAlive == SW_TRUE )
            {
                victim._bAlive = SW_FALSE;
                pushEvent( ConquestEvent::Type::UnitDied, victim._pDef->_id, 0, victim._team, victim._unitID );
            }
            return;
        }
        if ( target._bCommander == SW_TRUE )
        {
            const bool bDepleted = DepletionUtil::take( _commander._health, baseDamage )._bDepleted == SW_TRUE;
            inoutDealt += baseDamage;
            if ( bDepleted && _commander._bAlive == SW_TRUE )
            {
                _commander._bAlive = SW_FALSE;
                (void)_commander._respawn.notifyDied( float3{ _commander._x, 0.0f, 0.0f }, 0.0f );
                pushEvent( ConquestEvent::Type::CommanderDied, hashed_string(), 0, kPlayerTeam );
            }
            return;
        }
        if ( target._siteIndex < 0 )
            return;
        ConquestSite& site   = _listSite[static_cast<size_t>( target._siteIndex )];
        const float32 damage = baseDamage * structureScale;
        inoutDealt += damage;
        if ( site._gateHealth > 0.0f )
        {
            if ( DepletionUtil::take( site._gateHealth, damage )._bDepleted == SW_TRUE )
                pushEvent( ConquestEvent::Type::GateBroken, site._pDef->_id, 0, attacker );
            return;
        }
        if ( site._wallHealth > 0.0f )
        {
            if ( DepletionUtil::take( site._wallHealth, damage )._bDepleted == SW_TRUE )
                pushEvent( ConquestEvent::Type::WallBroken, site._pDef->_id, 0, attacker );
        }
    }

    optional<int32> ConquestSimulation::findHomeSiteIndex() const
    {
        optional<int32> home;
        for ( int32 siteIndex = 0; siteIndex < static_cast<int32>( _listSite.size() ); ++siteIndex )
        {
            const ConquestSite& site    = _listSite[static_cast<size_t>( siteIndex )];
            const bool          bLowerX = home.has_value() == false || site._pDef->_x < _listSite[static_cast<size_t>( *home )]._pDef->_x;
            if ( site._owner == kPlayerTeam && bLowerX )
                home = siteIndex;
        }
        return home;
    }

    void ConquestSimulation::pushEvent( ConquestEvent::Type type, const hashed_string& id, int32 value, int32 team, const optional<uint32>& unitID )
    {
        ConquestEvent event;
        event._type   = type;
        event._id     = id;
        event._value  = value;
        event._team   = team;
        event._unitID = unitID;
        _eventBuffer.push( event );
    }
} // namespace sw
