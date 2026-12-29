#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGBattlefield.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/GridReachability.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCombatResult.h"
#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        struct SRPGBattlefieldInternal
        {
            static constexpr int32 kUnitStateBytes = 90; ///< 유닛 하나의 저장 크기이다(아래 칸 설명의 합)

            /** @brief 동쪽(+x)을 보는 패턴 셀을 @p direction 쪽으로 돌립니다. */
            static int2 rotateOffset( const int2& offset, const int2& direction )
            {
                if ( direction._x > 0 )
                    return offset;
                if ( direction._x < 0 )
                    return int2{ -offset._x, -offset._y };
                if ( direction._y > 0 )
                    return int2{ -offset._y, offset._x };
                return int2{ offset._y, -offset._x };
            }

            /** @brief 쏘는 셀에서 겨눈 셀로 가는 주된 방향(네 방향 중 하나)을 반환합니다. 같은 셀이면 (0, 0) 입니다. */
            static int2 computeDirection( const int2& fromCell, const int2& aimCell )
            {
                const int32 deltaX = aimCell._x - fromCell._x;
                const int32 deltaY = aimCell._y - fromCell._y;
                if ( deltaX == 0 && deltaY == 0 )
                    return int2{ 0, 0 };
                if ( MathUtil::abs( deltaX ) >= MathUtil::abs( deltaY ) )
                    return int2{ deltaX > 0 ? 1 : -1, 0 };
                return int2{ 0, deltaY > 0 ? 1 : -1 };
            }

            static constexpr int32 kLastPercentRoll = constant::ratio::kPercent<int32> - 1; ///< 백분율 굴림(0 ~ 99)의 끝 값

            /** @brief 기대 피해(명중률 x 피해)를 반환합니다. 무기와 지원자를 고르는 점수로 씁니다. */
            static int32 computeExpectedDamage( const SRPGStrikePreview& preview ) { return preview._hit * preview._damage; }

            /** @brief 무기 종류의 위력에 더하는 파일럿 능력치의 칸입니다. */
            static int32 SRPGPilotStats::* findWeaponStat( SRPGWeaponType type )
            {
                switch ( type )
                {
                    case SRPGWeaponType::Shooting:
                        return &SRPGPilotStats::_shooting;
                    case SRPGWeaponType::Melee:
                        return &SRPGPilotStats::_melee;
                    case SRPGWeaponType::Awaken:
                        return &SRPGPilotStats::_awaken;
                }
                return &SRPGPilotStats::_shooting;
            }

            /** @brief @p unitIndex 가 @p targetCell 을 지금 위치에서 칠 때 가장 좋은 무기의 타격을 반환합니다(MAP 병기 제외). */
            static SRPGStrikePreview findBestStrike( const SRPGBattlefield& field, int32 unitIndex, int32 targetIndex, int32 damagePercent )
            {
                SRPGStrikePreview            best{};
                const SRPGBattlefield::Unit* pUnit   = field.findUnit( unitIndex );
                const SRPGBattlefield::Unit* pTarget = field.findUnit( targetIndex );
                if ( pUnit == nullptr || pTarget == nullptr )
                    return best;
                for ( int32 weaponIndex = 0; weaponIndex < static_cast<int32>( pUnit->_listWeapon.size() ); ++weaponIndex )
                {
                    const SRPGWeaponDef& weapon = *pUnit->_listWeapon[static_cast<size_t>( weaponIndex )];
                    if ( weapon.isMap() || field.computeWeaponStatus( *pUnit, weaponIndex, pUnit->_bMoved == SW_TRUE ) != SRPGWeaponStatus::Ok )
                        continue;
                    if ( SRPGBattlefieldInternal::isInWeaponRange( weapon, pUnit->_cell, pTarget->_cell ) == false )
                        continue;
                    const SRPGStrikePreview preview =
                        field.computeStrike( unitIndex, pUnit->_cell, weaponIndex, targetIndex, pTarget->_cell, damagePercent );
                    if ( best.isValid() == false || computeExpectedDamage( preview ) > computeExpectedDamage( best ) )
                        best = preview;
                }
                return best;
            }

            /** @brief @p anchorCell 과 이웃한 살아 있는 같은 편이고 이번 판에 지원을 아직 쓰지 않았으면 true 입니다(@p selfIndex 자신은 빠진다). */
            static bool isSupportCandidate( const SRPGBattlefield::Unit& ally, int32 allyIndex, int32 selfIndex, const SRPGBattlefield::Unit& self, const int2& anchorCell )
            {
                return allyIndex != selfIndex && ally._bAlive == SW_TRUE && ally._team == self._team && ally._bSupportUsed == SW_FALSE &&
                       GridTopology::getManhattanDistance( ally._cell, anchorCell ) == 1;
            }

            /** @brief 공격자가 이번 차례에 아직 공격하지 않았고 움직일 수 있으면 true 입니다. */
            static bool canStartAttack( const SRPGBattlefield& field, int32 attackerIndex )
            {
                const SRPGBattlefield::Unit* pAttacker = field.findUnit( attackerIndex );
                return pAttacker != nullptr && field.canAct( attackerIndex ) && pAttacker->_bAttacked == SW_FALSE;
            }

            /** @brief 무기를 쓰고 공격자를 공격 · 이동 끝으로 표시합니다. 공격한 뒤에는 움직이지 않는다. */
            static void commitAttack( SRPGBattlefield& field, int32 attackerIndex, int32 weaponIndex )
            {
                field.consumeWeapon( attackerIndex, weaponIndex );
                SRPGBattlefield::Unit* pAttacker = field.getMutableUnit( attackerIndex );
                pAttacker->_bAttacked            = SW_TRUE;
                pAttacker->_bMoved               = SW_TRUE;
            }

            /** @brief 방어자와 이웃한 아군 중, 대신 맞아도 쓰러지지 않고 HP 가 가장 많은 유닛을 반환합니다. 없으면 비어 있습니다. */
            static optional<int32> findSupportDefender( const SRPGBattlefield& field, int32 attackerIndex, const int2& attackerCell, int32 weaponIndex, int32 defenderIndex )
            {
                const SRPGRules&             settings  = field.getSettings();
                const SRPGBattlefield::Unit* pDefender = field.findUnit( defenderIndex );
                if ( settings._bSupportDefense == false || pDefender == nullptr )
                    return nullopt;
                optional<int32> bestIndex;
                int32           bestHP = 0;
                for ( int32 index = 0; index < static_cast<int32>( field.getUnits().size() ); ++index )
                {
                    const SRPGBattlefield::Unit& ally = field.getUnits()[static_cast<size_t>( index )];
                    if ( isSupportCandidate( ally, index, defenderIndex, *pDefender, pDefender->_cell ) == false )
                        continue;
                    const SRPGStrikePreview preview = field.computeStrike( attackerIndex, attackerCell, weaponIndex, index, ally._cell,
                                                                           constant::ratio::kPercent<int32> - settings._supportDefenseReduction );
                    if ( preview._critDamage >= ally._hp )
                        continue; // 대신 맞다가 쓰러질 수 있으면 나서지 않는다
                    if ( bestIndex.has_value() == false || ally._hp > bestHP )
                    {
                        bestIndex = index;
                        bestHP    = ally._hp;
                    }
                }
                return bestIndex;
            }

            /** @brief 공격자와 이웃한 아군 중, 방어자에게 기대 피해가 가장 큰 지원 공격을 반환합니다. */
            static SRPGStrikePreview findSupportAttack( const SRPGBattlefield& field, int32 attackerIndex, const int2& attackerCell, int32 defenderIndex )
            {
                SRPGStrikePreview            best{};
                const SRPGBattlefield::Unit* pAttacker = field.findUnit( attackerIndex );
                if ( field.getSettings()._bSupportAttack == false || pAttacker == nullptr )
                    return best;
                for ( int32 index = 0; index < static_cast<int32>( field.getUnits().size() ); ++index )
                {
                    const SRPGBattlefield::Unit& ally = field.getUnits()[static_cast<size_t>( index )];
                    if ( isSupportCandidate( ally, index, attackerIndex, *pAttacker, attackerCell ) == false )
                        continue;
                    const SRPGStrikePreview preview = findBestStrike( field, index, defenderIndex, constant::ratio::kPercent<int32> );
                    if ( preview.isValid() == false )
                        continue;
                    if ( best.isValid() == false || computeExpectedDamage( preview ) > computeExpectedDamage( best ) )
                        best = preview;
                }
                return best;
            }

            /** @brief 같은 적을 사거리에 둔 아군마다 동기 공격 하나를 만듭니다(공격자와 지원 공격자는 제외). */
            static void collectSyncStrikes( const SRPGBattlefield& field, int32 attackerIndex, int32 supportIndex, int32 defenderIndex, vector<SRPGStrikePreview>& outListStrike )
            {
                outListStrike.clear();
                const SRPGBattlefield::Unit* pAttacker = field.findUnit( attackerIndex );
                if ( field.getSettings()._bSyncAttack == false || pAttacker == nullptr )
                    return;
                for ( int32 index = 0; index < static_cast<int32>( field.getUnits().size() ); ++index )
                {
                    const SRPGBattlefield::Unit& ally      = field.getUnits()[static_cast<size_t>( index )];
                    const bool                   bSkipAlly = index == attackerIndex || index == supportIndex || ally._bAlive == SW_FALSE || ally._team != pAttacker->_team;
                    if ( bSkipAlly )
                        continue;
                    const SRPGStrikePreview preview = findBestStrike( field, index, defenderIndex, field.getSettings()._syncDamagePercent );
                    if ( preview.isValid() )
                        outListStrike.push_back( preview );
                }
            }

            static int64 computeXP( int32 base, int32 levelStep, int32 attackerLevel, int32 defenderLevel )
            {
                return MathUtil::max<int64>( 1, static_cast<int64>( base ) + static_cast<int64>( defenderLevel - attackerLevel ) * levelStep );
            }

            /** @brief 타격 하나를 굴립니다. 명중과 크리티컬을 판정하고 피해, 기력, 경험치, 이벤트를 처리합니다. */
            static void resolveStrike( SRPGBattlefield& field, const SRPGStrikePreview& preview, SRPGStrikeRole role, SRPGCombatResult& outResult )
            {
                const SRPGBattlefield::Unit* pAttacker      = field.findUnit( preview._attacker );
                const SRPGBattlefield::Unit* pDefender      = field.findUnit( preview._defender );
                const bool                   bDeadCombatant = pAttacker == nullptr || pDefender == nullptr || pAttacker->_bAlive == SW_FALSE || pDefender->_bAlive == SW_FALSE;
                if ( bDeadCombatant )
                    return;
                const SRPGRules&               settings      = field.getSettings();
                const int32                    attackerLevel = pAttacker->_pilotLevel.getLevel();
                const int32                    defenderLevel = pDefender->_pilotLevel.getLevel();
                SRPGCombatResult::StrikeResult result;
                result._preview = preview;
                result._role    = role;
                result._bHit    = field.getRandom().nextInt( 0, SRPGBattlefieldInternal::kLastPercentRoll ) < preview._hit ? SW_TRUE : SW_FALSE;
                if ( result._bHit == SW_TRUE )
                {
                    result._bCrit         = field.getRandom().nextInt( 0, SRPGBattlefieldInternal::kLastPercentRoll ) < preview._crit ? SW_TRUE : SW_FALSE;
                    result._damage        = result._bCrit == SW_TRUE ? preview._critDamage : preview._damage;
                    const bool bDestroyed = field.applyDamage( preview._defender, result._damage, preview._attacker );
                    result._bDestroyed    = bDestroyed ? SW_TRUE : SW_FALSE;
                    field.pushEvent( SRPGEvent{ preview._attacker, preview._defender, result._damage, SRPGEvent::Type::Hit, pAttacker->_team } );
                    field.addMorale( preview._attacker, settings._moraleOnHit + ( bDestroyed ? settings._moraleOnKill : 0 ) );
                    field.addMorale( preview._defender, settings._moraleOnDamaged );
                    int64 xp = computeXP( settings._xpHit, settings._xpLevelStep, attackerLevel, defenderLevel );
                    if ( bDestroyed )
                        xp += computeXP( settings._xpKill, settings._xpLevelStep, attackerLevel, defenderLevel );
                    field.addXP( preview._attacker, xp );
                }
                else
                {
                    field.pushEvent( SRPGEvent{ preview._attacker, preview._defender, 0, SRPGEvent::Type::Missed, pAttacker->_team } );
                    field.addMorale( preview._defender, settings._moraleOnEvade );
                }
                outResult._listStrike.push_back( result );
            }

            static bool isInWeaponRange( const SRPGWeaponDef& weapon, const int2& fromCell, const int2& toCell )
            {
                const int32 distance = GridTopology::getManhattanDistance( fromCell, toCell );
                return weapon._minRange <= distance && distance <= weapon._maxRange;
            }
        };
    } // namespace

    SRPGBattlefield::SRPGBattlefield( const SRPGCatalog& catalog, int32 width, int32 height, const hashed_string& defaultTerrain, uint32 seed )
        : _listTerrain{}
        , _listUnit{}
        , _eventBuffer{}
        , _cellMarks{}
        , _settings{ catalog.getRules() }
        , _pCatalog{ &catalog }
        , _surfaces{}
        , _topology{ width, height } // 음수는 0 셀로 처리한다
        , _land{}
    {
        _random.setSeed( seed );
        const ElementRuleCatalog* pElementRules = catalog.findElementRules();
        if ( pElementRules != nullptr && _topology.getCellCount() > 0 )
            _surfaces = ElementGrid::make( _topology._width, _topology._height, *pElementRules );
        const SRPGTerrainDef* pTerrain = catalog.findTerrain( defaultTerrain );
        if ( pTerrain == nullptr )
            SW_LOG_ERROR_ID( "SRPGBattlefield.UnknownDefaultTerrainCells", "unknown default terrain '%#' - cells are impassable until painted", defaultTerrain.c_str() );
        _listTerrain.assign( static_cast<size_t>( _topology.getCellCount() ), pTerrain );
    }

    bool SRPGBattlefield::setTerrain( const int2& cell, const hashed_string& terrainID )
    {
        const SRPGTerrainDef*  pTerrain  = _pCatalog->findTerrain( terrainID );
        const optional<size_t> cellIndex = _topology.findOffset( cell );
        if ( pTerrain == nullptr || cellIndex.has_value() == false )
            return false;
        _listTerrain[*cellIndex] = pTerrain;
        if ( _surfaces.has_value() )
        {
            const optional<int32> material = _surfaces->getTable().findMaterial( pTerrain->_surface );
            _surfaces->setMaterial( cell, material.has_value() ? *material : 0 ); // 0 번 재질이 맨땅(Empty)이다
        }
        ++_revision;
        return true;
    }

    int32 SRPGBattlefield::fillTerrain( const int2& fromCell, const int2& toCell, const hashed_string& terrainID )
    {
        int32 count = 0;
        for ( int32 cellY = MathUtil::min( fromCell._y, toCell._y ); cellY <= MathUtil::max( fromCell._y, toCell._y ); ++cellY )
        {
            for ( int32 cellX = MathUtil::min( fromCell._x, toCell._x ); cellX <= MathUtil::max( fromCell._x, toCell._x ); ++cellX )
            {
                count += setTerrain( int2{ cellX, cellY }, terrainID ) ? 1 : 0;
            }
        }
        return count;
    }

    expected<int32> SRPGBattlefield::addUnit( const hashed_string& unitID, const hashed_string& pilotID, int32 team, const int2& cell, int32 pilotLevel )
    {
        if ( team < 0 || team >= kSRPGTeamCount )
            return unexpected( Error{ Error::Type::InvalidArgument, "the team is outside 0..2" } );
        Unit unit;
        unit._pDef   = _pCatalog->findUnit( unitID );
        unit._pPilot = _pCatalog->findPilot( pilotID );
        if ( unit._pDef == nullptr || unit._pPilot == nullptr )
        {
            SW_LOG_WARNING_ID( "SRPGBattlefield.CannotPlaceUnitPilot", "cannot place unit '%#' with pilot '%#' - unknown id", unitID.c_str(), pilotID.c_str() );
            return unexpected( Error{ Error::Type::NotFound, "unknown unit or pilot id", unitID.c_str() } );
        }
        const bool bCannotPlaceUnit = isInside( cell ) == false || findUnitAt( cell ).has_value() || computeTerrainCost( unit, cell ) < 0;
        if ( bCannotPlaceUnit )
            return unexpected( Error{ Error::Type::InvalidArgument, "the cell is outside the grid, taken or impassable" } );
        unit._cell = cell;
        unit._team = team;
        unit._pilotLevel.setLevel( _pCatalog->getPilotCurve(), pilotLevel );
        unit._unitLevel.setLevel( _pCatalog->getUnitCurve(), 1 );
        unit._morale = _settings._moraleStart;
        refillUnit( unit );
        _listUnit.push_back( unit );
        ++_revision;
        return static_cast<int32>( _listUnit.size() ) - 1;
    }

    void SRPGBattlefield::setCommander( int32 unitIndex, bool bCommander )
    {
        Unit* pUnit = getMutableUnit( unitIndex );
        if ( pUnit != nullptr )
            pUnit->_bCommander = bCommander ? SW_TRUE : SW_FALSE;
    }

    bool SRPGBattlefield::claimLand( LandRegistry& land, const int2& origin )
    {
        return _land.tryClaimAll( land, origin, hashed_string( "TacticsSRPG" ), _topology._width, _topology._height, LandTraversal::Walkable );
    }

    void SRPGBattlefield::releaseLand()
    {
        if ( _topology.getCellCount() > 0 )
            _land.releaseRect( 0, 0, _topology._width - 1, _topology._height - 1 );
        _land = LandBinding{};
    }

    void SRPGBattlefield::startBattle()
    {
        _turn       = 0;
        _activeUnit = constant::invalid_index::kInt32;
        if ( _settings._turnMode == SRPGTurnMode::Individual )
        {
            _turnOrder.initialize( TurnOrderMode::Rounds, _random.nextUint() );
            for ( size_t index = 0; index < _listUnit.size(); ++index )
            {
                const Unit& unit = _listUnit[index];
                if ( unit._bAlive == SW_FALSE )
                    continue;
                const int32 speed = unit.computeStat( &SRPGPilotStats::_reaction ) + unit._pDef->_mobility;
                _turnOrder.addCombatant( static_cast<int32>( index ), static_cast<float32>( MathUtil::max( 1, speed ) ) );
            }
            activateNextUnit();
            return;
        }
        _turn = 1;
        for ( int32 team = 0; team < kSRPGTeamCount; ++team )
        {
            if ( countAlive( team ) > 0 )
            {
                startPhase( team );
                return;
            }
        }
    }

    bool SRPGBattlefield::canAct( int32 unitIndex ) const
    {
        const Unit* pUnit      = findUnit( unitIndex );
        const bool  bCannotAct = pUnit == nullptr || _turn <= 0 || pUnit->_bAlive == SW_FALSE || pUnit->_bActed == SW_TRUE;
        if ( bCannotAct )
            return false;
        if ( _settings._turnMode == SRPGTurnMode::Individual )
            return unitIndex == _activeUnit;
        return pUnit->_team == _phaseTeam;
    }

    void SRPGBattlefield::endUnitAction( int32 unitIndex )
    {
        const Unit* pUnit = findUnit( unitIndex );
        if ( pUnit == nullptr || _turn <= 0 )
            return;
        if ( canAct( unitIndex ) )
        {
            Unit& unit = _listUnit[static_cast<size_t>( unitIndex )];
            ++_revision;
            if ( unit._bExtraActionReady == SW_TRUE )
            {
                unit._bExtraActionReady = SW_FALSE; // 격파로 얻은 추가 행동이다. 그 공격을 맺는 이 호출은 차례를 넘기지 않는다
                return;
            }
            unit._bActed = SW_TRUE;
        }
        // 반격에 격파된 유닛도 차례는 넘긴다. 죽은 유닛은 canAct 가 false 라 위에서 걸러진다.
        if ( _settings._turnMode == SRPGTurnMode::Individual )
        {
            if ( unitIndex == _activeUnit )
                activateNextUnit();
        }
        else if ( pUnit->_team == _phaseTeam && isPhaseFinished() )
        {
            advancePhase();
        }
    }

    void SRPGBattlefield::endPhase()
    {
        if ( _settings._turnMode == SRPGTurnMode::Individual )
        {
            endUnitAction( _activeUnit );
            return;
        }
        for ( Unit& unit : _listUnit )
        {
            if ( unit._team == _phaseTeam )
                unit._bActed = SW_TRUE;
        }
        ++_revision;
        advancePhase();
    }

    void SRPGBattlefield::startPhase( int32 team )
    {
        _phaseTeam = team;
        ++_revision;
        for ( Unit& unit : _listUnit )
        {
            if ( unit._team == team && unit._bAlive == SW_TRUE )
                resetUnitTurn( unit );
        }
        pushEvent( SRPGEvent{ nullopt, nullopt, _turn, SRPGEvent::Type::PhaseStarted, team } );
        // 지원 유닛은 제 팀의 페이즈가 시작될 때 이웃을 고친다(유닛 번호 순서라 결과가 같다).
        for ( int32 index = 0; index < static_cast<int32>( _listUnit.size() ); ++index )
        {
            const Unit& unit = _listUnit[static_cast<size_t>( index )];
            if ( unit._team == team && unit._bAlive == SW_TRUE )
                applyUnitSupport( index );
        }
    }

    void SRPGBattlefield::applyUnitSupport( int32 unitIndex )
    {
        const Unit&        source = _listUnit[static_cast<size_t>( unitIndex )];
        const SRPGUnitDef& def    = *source._pDef;
        if ( def._supportRepair <= 0 && def._supportSupply <= 0 )
            return;
        for ( int32 index = 0; index < static_cast<int32>( _listUnit.size() ); ++index )
        {
            Unit&      ally     = _listUnit[static_cast<size_t>( index )];
            const bool bInReach = index != unitIndex && ally._bAlive == SW_TRUE && ally._team == source._team && GridTopology::getManhattanDistance( ally._cell, source._cell ) == 1;
            if ( bInReach == false )
                continue;
            // 정의의 상한까지만 채운다. 이미 가득 찬 아군은 건드리지 않고 알리지도 않는다.
            const int32 repairAmount = DepletionUtil::restore( ally._hp, def._supportRepair, ally._pDef->_hp );
            const int32 supplyAmount = DepletionUtil::restore( ally._en, def._supportSupply, ally._pDef->_en );
            if ( repairAmount == 0 && supplyAmount == 0 )
                continue;
            ++_revision;
            pushEvent( SRPGEvent{ unitIndex, index, repairAmount, SRPGEvent::Type::Supported, source._team } );
        }
    }

    void SRPGBattlefield::advancePhase()
    {
        // 승부가 났으면 넘기지 않는다 — 빈 팀 페이즈를 건너뛰다 한 바퀴 돌아 턴이 오른 뒤에 승리를 판정했다(kitdemo_tactics).
        if ( isBattleDecided() )
            return;
        int32 team = _phaseTeam;
        for ( int32 step = 0; step < kSRPGTeamCount; ++step )
        {
            team = ( team + 1 ) % kSRPGTeamCount;
            if ( team == 0 )
            {
                ++_turn;
                stepSurfaces();
                if ( isBattleDecided() )
                    return;
            }
            if ( countAlive( team ) > 0 )
            {
                startPhase( team );
                return;
            }
        }
    }

    bool SRPGBattlefield::isBattleDecided() const
    {
        int32 aliveTeamCount = 0;
        for ( int32 teamIndex = 0; teamIndex < kSRPGTeamCount; ++teamIndex )
        {
            if ( countAlive( teamIndex ) > 0 )
                ++aliveTeamCount;
        }
        return aliveTeamCount <= 1;
    }

    void SRPGBattlefield::activateNextUnit()
    {
        if ( isBattleDecided() )
            return; // 페이즈 진행과 같은 규칙 — 승부가 난 뒤로는 차례 · 턴이 넘어가지 않는다
        _activeUnit = constant::invalid_index::kInt32;
        while ( _turnOrder.getCombatantCount() > 0 )
        {
            const int32 unitIndex = _turnOrder.next().value(); // 행위자가 있는 동안만 돈다
            Unit*       pUnit     = getMutableUnit( unitIndex );
            if ( _turnOrder.getRound() > _turn )
            {
                const bool bNewRound = _turn > 0; // 첫 라운드는 전투 시작이라 표면이 돌지 않는다
                _turn                = _turnOrder.getRound();
                if ( bNewRound )
                    stepSurfaces();
                if ( isBattleDecided() )
                    return;
                pUnit = getMutableUnit( unitIndex );
            }
            if ( pUnit == nullptr || pUnit->_bAlive == SW_FALSE )
            {
                _turnOrder.removeCombatant( unitIndex );
                continue;
            }
            resetUnitTurn( *pUnit );
            _activeUnit = unitIndex;
            _phaseTeam  = pUnit->_team;
            pushEvent( SRPGEvent{ unitIndex, nullopt, _turn, SRPGEvent::Type::UnitTurnStarted, pUnit->_team } );
            applyUnitSupport( unitIndex );
            return;
        }
    }

    void SRPGBattlefield::resetUnitTurn( Unit& unit )
    {
        unit._bMoved            = SW_FALSE;
        unit._bAttacked         = SW_FALSE;
        unit._bActed            = SW_FALSE;
        unit._bSupportUsed      = SW_FALSE;
        unit._bShoveUsed        = SW_FALSE;
        unit._dodge             = 0;
        unit._extraActions      = 0;
        unit._bExtraActionReady = SW_FALSE;
    }

    void SRPGBattlefield::refillUnit( Unit& unit )
    {
        unit._hp = unit._pDef->_hp;
        unit._en = unit._pDef->_en;
        unit._listWeapon.clear();
        unit._listAmmo.clear();
        for ( const hashed_string& weaponID : unit._pDef->_listWeaponID )
        {
            const SRPGWeaponDef* pWeapon = _pCatalog->findWeapon( weaponID );
            if ( pWeapon == nullptr )
                continue;
            unit._listWeapon.push_back( pWeapon );
            unit._listAmmo.push_back( pWeapon->_ammo );
        }
    }

    bool SRPGBattlefield::isPhaseFinished() const
    {
        const bool bAnyPending = ContainerUtil::containsIf( _listUnit, [this]( const Unit& unit )
        { return unit._team == _phaseTeam && unit._bAlive == SW_TRUE && unit._bActed == SW_FALSE; } );
        return bAnyPending == false;
    }

    int32 SRPGBattlefield::computeTerrainCost( const Unit& unit, const int2& cell ) const
    {
        const SRPGTerrainDef* pTerrain = findTerrainAt( cell );
        if ( pTerrain == nullptr || unit._pDef == nullptr )
            return kSRPGBlockedCost;
        const int32 cost = pTerrain->_arrMoveCost[static_cast<size_t>( unit._pDef->_moveType )];
        if ( cost < 0 || computeAptitude( unit, cell ) <= 0 )
            return kSRPGBlockedCost;
        return cost;
    }

    void SRPGBattlefield::computeMoveRange( int32 unitIndex, GridReachability& outReach ) const
    {
        const Unit* pUnit = findUnit( unitIndex );
        if ( pUnit == nullptr || pUnit->_bAlive == SW_FALSE )
        {
            outReach.compute( _topology._width, _topology._height, int2{ constant::invalid_index::kInt32, constant::invalid_index::kInt32 }, 0, []( const int2&, const int2& )
            { return kSRPGBlockedCost; }, []( const int2& )
            { return false; } );
            return;
        }
        const Unit& unit  = *pUnit;
        const int2  start = unit._cell;
        const bool  bZoc  = _settings._bZoneOfControl;
        // 범위 계산은 칸과 이웃마다 "누가 섰나 · 적 옆인가" 를 묻는다. 그때마다 유닛 목록을 훑으면 칸 × 유닛이라, 칸 표를 한 번 만들어 읽는다.
        const size_t  cellCount = static_cast<size_t>( _topology.getCellCount() );
        vector<int32> listOccupant( cellCount, constant::invalid_index::kInt32 );
        vector<uint8> enemyZones( bZoc ? cellCount : 0, SW_FALSE );
        for ( size_t index = 0; index < _listUnit.size(); ++index )
        {
            const Unit&            other  = _listUnit[index];
            const optional<size_t> offset = other._bAlive == SW_TRUE ? _topology.findOffset( other._cell ) : nullopt;
            if ( offset.has_value() == false )
                continue;
            if ( listOccupant[*offset] == constant::invalid_index::kInt32 ) // 한 칸에 둘이면 앞 번호다(`findUnitAt`)
                listOccupant[*offset] = static_cast<int32>( index );
            if ( bZoc == false || TeamAttitudeInfo::isHostileTeam( other._team, unit._team ) == false )
                continue;
            for ( int32 direction = 0; direction < GridTopology::kOrthogonalCount; ++direction ) // 맨해튼 거리 1 인 네 이웃
            {
                const optional<size_t> neighbor = _topology.findOffset( GridTopology::getNeighbor( other._cell, direction ) );
                if ( neighbor.has_value() )
                    enemyZones[*neighbor] = SW_TRUE;
            }
        }
        const auto findOccupant = [this, &listOccupant]( const int2& cell ) -> optional<int32>
        {
            const optional<size_t> offset    = _topology.findOffset( cell );
            const bool             bOccupied = offset.has_value() && listOccupant[*offset] != constant::invalid_index::kInt32;
            return bOccupied ? optional<int32>{ listOccupant[*offset] } : nullopt;
        };
        outReach.compute(
            _topology._width, _topology._height, start, unit._pDef->_move,
            [&]( const int2& fromCell, const int2& toCell )
        {
            const optional<int32> occupant = findOccupant( toCell );
            if ( occupant.has_value() && TeamAttitudeInfo::isHostileTeam( _listUnit[static_cast<size_t>( *occupant )]._team, unit._team ) )
                return kSRPGBlockedCost; // 적이 선 셀은 막는다
            const optional<size_t> fromOffset = _topology.findOffset( fromCell );
            const bool             bInZone    = bZoc && fromOffset.has_value() && enemyZones[*fromOffset] == SW_TRUE;
            const bool             bZocStop   = bInZone && fromCell != start;
            if ( bZocStop )
                return kSRPGBlockedCost; // 적과 이웃한 셀에 들어오면 거기서 멈춘다
            const bool bOverClimbLimit = unit._pDef->_moveType != SRPGMoveType::Air && MathUtil::abs( computeHeight( toCell ) - computeHeight( fromCell ) ) > _settings._climbLimit;
            if ( bOverClimbLimit )
                return kSRPGBlockedCost;
            return computeTerrainCost( unit, toCell );
        },
            [&]( const int2& cell )
        {
            const optional<int32> occupant = findOccupant( cell );
            return occupant.has_value() == false || occupant == unitIndex; // 아군이 선 셀은 지나가기만 한다
        } );
    }

    bool SRPGBattlefield::moveUnit( int32 unitIndex, const int2& cell )
    {
        if ( canAct( unitIndex ) == false )
            return false;
        Unit& unit = _listUnit[static_cast<size_t>( unitIndex )];
        if ( unit._bMoved == SW_TRUE || unit._bAttacked == SW_TRUE )
            return false;
        if ( cell == unit._cell )
            return true;
        GridReachability reach;
        computeMoveRange( unitIndex, reach );
        vector<int2> listPath;
        if ( reach.isReachable( cell ) == false || reach.tryMakePath( cell, listPath ) == false )
            return false;
        const int32 steps = static_cast<int32>( listPath.size() ) - 1;
        unit._cell        = cell;
        unit._bMoved      = SW_TRUE;
        ++_revision;
        if ( _settings._bMoveDodge )
            unit._dodge = MathUtil::min( _settings._dodgeMax, steps * _settings._dodgePerCell );
        pushEvent( SRPGEvent{ unitIndex, nullopt, steps, SRPGEvent::Type::Moved, unit._team } );
        return true;
    }

    bool SRPGBattlefield::shoveUnit( int32 unitIndex, int32 targetIndex )
    {
        const Unit* pPusher = findUnit( unitIndex );
        const Unit* pTarget = findUnit( targetIndex );
        const bool  bNoAct  = canAct( unitIndex ) == false || pPusher->_bShoveUsed == SW_TRUE || pTarget == nullptr || pTarget->_bAlive == SW_FALSE;
        if ( bNoAct )
            return false;
        const bool bCannotReach = GridTopology::getManhattanDistance( pPusher->_cell, pTarget->_cell ) != 1 || pTarget->_pDef->_size > pPusher->_pDef->_size;
        if ( bCannotReach )
            return false;
        const int2 from     = pTarget->_cell;
        const int2 to       = from + int2{ from._x - pPusher->_cell._x, from._y - pPusher->_cell._y };
        const bool bBlocked = isInside( to ) == false || findUnitAt( to ).has_value() || computeTerrainCost( *pTarget, to ) < 0 || computeHeight( to ) > computeHeight( from );
        if ( bBlocked )
            return false;
        const bool  bFlying                      = pTarget->_pDef->_moveType == SRPGMoveType::Air;
        const int32 drop                         = bFlying ? 0 : computeHeight( from ) - computeHeight( to );
        const int32 team                         = pTarget->_team;
        getMutableUnit( unitIndex )->_bShoveUsed = SW_TRUE;
        getMutableUnit( targetIndex )->_cell     = to;
        pushEvent( SRPGEvent{ unitIndex, targetIndex, 1, SRPGEvent::Type::Shoved, pPusher->_team } );
        if ( drop > 0 )
        {
            const int32 damage = drop * _settings._fallDamage;
            pushEvent( SRPGEvent{ targetIndex, unitIndex, damage, SRPGEvent::Type::Fell, team } );
            (void)applyDamage( targetIndex, damage, unitIndex ); // 격파는 Destroyed 이벤트가 알린다
        }
        return true;
    }

    int32 SRPGBattlefield::computeHeight( const int2& cell ) const
    {
        const SRPGTerrainDef* pTerrain = findTerrainAt( cell );
        return pTerrain != nullptr ? pTerrain->_height : 0;
    }

    optional<int32> SRPGBattlefield::findBurningStatus() const
    {
        // 이름의 글자 해시는 한 번만 한다 — 타일을 그리는 쪽이 프레임마다 칸마다 묻는다.
        static const hashed_string kBurning( ElementRuleCatalog::kBurningStatus );
        return _surfaces.has_value() ? _surfaces->getTable().findStatus( kBurning ) : nullopt;
    }

    bool SRPGBattlefield::isBurning( const int2& cell ) const
    {
        const optional<int32> burning = findBurningStatus();
        return burning.has_value() && _surfaces->hasStatus( cell, *burning );
    }

    int32 SRPGBattlefield::countBurningCells() const
    {
        const optional<int32> burning = findBurningStatus();
        if ( burning.has_value() == false )
            return 0;
        int32 count = 0;
        for ( int32 index = 0; index < _topology.getCellCount(); ++index )
        {
            count += _surfaces->hasStatus( _topology.toCell( index ), *burning ) ? 1 : 0;
        }
        return count;
    }

    void SRPGBattlefield::stepSurfaces()
    {
        if ( _surfaces.has_value() == false )
            return;
        for ( int32 index = 0; index < static_cast<int32>( _listUnit.size() ); ++index )
        {
            const Unit& unit    = _listUnit[static_cast<size_t>( index )];
            const bool  bBurned = unit._bAlive == SW_TRUE && unit._pDef->_moveType != SRPGMoveType::Air && isBurning( unit._cell );
            if ( bBurned == false )
                continue;
            pushEvent( SRPGEvent{ index, nullopt, _settings._surfaceDamage, SRPGEvent::Type::Burned, unit._team } );
            (void)applyDamage( index, _settings._surfaceDamage, nullopt ); // 격파는 Destroyed 이벤트가 알린다
        }
        _surfaces->step();
        ++_revision;
    }

    void SRPGBattlefield::applyElement( const SRPGWeaponDef& weapon, const vector<int2>& listCell )
    {
        if ( _surfaces.has_value() == false || weapon._element.empty() )
            return;
        const int32 stimulus = _surfaces->getTable().findStimulus( weapon._element ).value(); // 카탈로그 읽기가 있음을 보았다
        for ( const int2& cell : listCell )
        {
            (void)_surfaces->applyStimulus( cell, stimulus ); // 맞는 규칙이 없는 셀(맨땅)은 그대로다
        }
        ++_revision;
    }

    void SRPGBattlefield::collectThreatCells( int32 unitIndex, vector<int2>& outListCell ) const
    {
        outListCell.clear();
        const Unit* pUnit = findUnit( unitIndex );
        if ( pUnit == nullptr || pUnit->_bAlive == SW_FALSE )
            return;
        vector<int2> listStand;
        if ( pUnit->_bMoved == SW_FALSE )
        {
            GridReachability reach;
            computeMoveRange( unitIndex, reach );
            reach.collectReachable( listStand );
        }
        // 한 셀을 한 번만 처리한다. 표시는 재사용 스크래치에 두어 호출마다 W x H 를 할당하지 않는다.
        _cellMarks.begin( _topology.getCellCount() );
        vector<int2> listRange;
        for ( int32 weaponIndex = 0; weaponIndex < static_cast<int32>( pUnit->_listWeapon.size() ); ++weaponIndex )
        {
            const SRPGWeaponDef& weapon     = *pUnit->_listWeapon[static_cast<size_t>( weaponIndex )];
            const bool           bPostMove  = weapon._bPostMove == SW_TRUE && pUnit->_bMoved == SW_FALSE;
            const bool           bAfterMove = pUnit->_bMoved == SW_TRUE;
            if ( weapon.isMap() || computeWeaponStatus( *pUnit, weaponIndex, bAfterMove ) != SRPGWeaponStatus::Ok )
                continue;
            const size_t standCount = bPostMove ? listStand.size() : 1;
            for ( size_t standIndex = 0; standIndex < standCount; ++standIndex )
            {
                const int2& stand = bPostMove ? listStand[standIndex] : pUnit->_cell;
                GridReachability::collectRangeCells( stand, weapon._minRange, weapon._maxRange, _topology, listRange );
                for ( const int2& cell : listRange )
                {
                    if ( _cellMarks.visit( _topology.toIndex( cell ), constant::invalid_index::kInt32 ) )
                        outListCell.push_back( cell );
                }
            }
        }
    }

    const SRPGWeaponDef* SRPGBattlefield::findWeapon( const Unit& unit, int32 weaponIndex ) const
    {
        if ( VectorUtil::isValidIndex( unit._listWeapon, weaponIndex ) == false )
            return nullptr;
        return unit._listWeapon[static_cast<size_t>( weaponIndex )];
    }

    SRPGWeaponStatus SRPGBattlefield::computeWeaponStatus( const Unit& unit, int32 weaponIndex, bool bAfterMove ) const
    {
        const SRPGWeaponDef* pWeapon = findWeapon( unit, weaponIndex );
        if ( pWeapon == nullptr )
            return SRPGWeaponStatus::InvalidWeapon;
        if ( unit._en < pWeapon->_enCost )
            return SRPGWeaponStatus::NotEnoughEnergy;
        if ( pWeapon->usesAmmo() && unit._listAmmo[static_cast<size_t>( weaponIndex )] <= 0 )
            return SRPGWeaponStatus::NoAmmo;
        if ( unit._morale < pWeapon->_moraleRequired )
            return SRPGWeaponStatus::LowMorale;
        if ( bAfterMove && pWeapon->_bPostMove == SW_FALSE )
            return SRPGWeaponStatus::NotAfterMove;
        return SRPGWeaponStatus::Ok;
    }

    void SRPGBattlefield::consumeWeapon( int32 unitIndex, int32 weaponIndex )
    {
        Unit* pUnit = getMutableUnit( unitIndex );
        if ( pUnit == nullptr )
            return;
        const SRPGWeaponDef* pWeapon = findWeapon( *pUnit, weaponIndex );
        if ( pWeapon == nullptr )
            return;
        DepletionUtil::take( pUnit->_en, pWeapon->_enCost );
        if ( pWeapon->usesAmmo() )
        {
            int32& ammo = pUnit->_listAmmo[static_cast<size_t>( weaponIndex )];
            ammo        = MathUtil::max( 0, ammo - 1 );
        }
    }

    bool SRPGBattlefield::collectMapCells( int32 unitIndex, int32 weaponIndex, const int2& aimCell, vector<int2>& outListCell ) const
    {
        outListCell.clear();
        const Unit* pUnit = findUnit( unitIndex );
        if ( pUnit == nullptr )
            return false;
        const SRPGWeaponDef* pWeapon = findWeapon( *pUnit, weaponIndex );
        if ( pWeapon == nullptr || pWeapon->isMap() == false )
            return false;
        int2 anchor    = aimCell;
        int2 direction = int2{ 1, 0 };
        if ( pWeapon->_mapAnchor == SRPGMapAnchor::Self )
        {
            direction = SRPGBattlefieldInternal::computeDirection( pUnit->_cell, aimCell );
            if ( direction == int2{ 0, 0 } )
                return false;
            anchor = pUnit->_cell;
        }
        else if ( SRPGBattlefieldInternal::isInWeaponRange( *pWeapon, pUnit->_cell, aimCell ) == false )
        {
            return false;
        }
        for ( const int2& offset : pWeapon->_listMapOffset )
        {
            const int2 cell = anchor + SRPGBattlefieldInternal::rotateOffset( offset, direction );
            if ( isInside( cell ) )
                outListCell.push_back( cell );
        }
        return true;
    }

    bool SRPGBattlefield::applyDamage( int32 unitIndex, int32 amount, const optional<int32>& attackerIndex )
    {
        Unit* pUnit = getMutableUnit( unitIndex );
        if ( pUnit == nullptr || pUnit->_bAlive == SW_FALSE )
            return false;
        if ( DepletionUtil::take( pUnit->_hp, amount )._bDepleted == SW_FALSE )
            return false;
        pUnit->_bAlive = SW_FALSE;
        if ( _settings._turnMode == SRPGTurnMode::Individual )
            _turnOrder.removeCombatant( unitIndex );
        pushEvent( SRPGEvent{ unitIndex, attackerIndex, 0, SRPGEvent::Type::Destroyed, pUnit->_team } );
        if ( attackerIndex.has_value() )
            grantExtraAction( *attackerIndex );
        return true;
    }

    void SRPGBattlefield::grantExtraAction( int32 unitIndex )
    {
        // 제 차례에 공격을 건 유닛만 받는다. 반격 · 지원 · 동기 타격과 밀어 떨어뜨린 격파는 공격 표시(`_bAttacked`)가 없거나 제 차례가 아니다.
        // 받으면 공격 표시가 풀려, MAP 병기 한 번에 여럿을 격파해도 한 번만 받는다.
        const Unit* pUnit   = findUnit( unitIndex );
        const bool  bEarned = pUnit != nullptr && canAct( unitIndex ) && pUnit->_bAttacked == SW_TRUE && pUnit->_extraActions < _settings._extraActionLimit;
        if ( bEarned == false )
            return;
        Unit& unit = _listUnit[static_cast<size_t>( unitIndex )];
        ++unit._extraActions;
        unit._bMoved            = SW_FALSE;
        unit._bAttacked         = SW_FALSE;
        unit._bExtraActionReady = SW_TRUE;
        ++_revision;
        pushEvent( SRPGEvent{ unitIndex, nullopt, unit._extraActions, SRPGEvent::Type::ExtraAction, unit._team } );
    }

    void SRPGBattlefield::addMorale( int32 unitIndex, int32 delta )
    {
        Unit* pUnit = getMutableUnit( unitIndex );
        if ( pUnit == nullptr )
            return;
        const int32 tierBefore = _settings.countMoraleTier( pUnit->_morale );
        pUnit->_morale         = MathUtil::clamp( pUnit->_morale + delta, _settings._moraleMin, _settings._moraleMax );
        const int32 tier       = _settings.countMoraleTier( pUnit->_morale );
        if ( tier != tierBefore )
            pushEvent( SRPGEvent{ unitIndex, nullopt, tier, SRPGEvent::Type::MoraleTier, pUnit->_team } );
    }

    void SRPGBattlefield::addXP( int32 unitIndex, int64 amount )
    {
        Unit*      pUnit          = getMutableUnit( unitIndex );
        const bool bCannotGrantXP = pUnit == nullptr || amount <= 0;
        if ( bCannotGrantXP )
            return;
        if ( pUnit->_pilotLevel.addXP( _pCatalog->getPilotCurve(), amount ) > 0 )
            pushEvent( SRPGEvent{ unitIndex, nullopt, pUnit->_pilotLevel.getLevel(), SRPGEvent::Type::PilotLevelUp, pUnit->_team } );
        if ( pUnit->_unitLevel.addXP( _pCatalog->getUnitCurve(), amount ) > 0 )
            pushEvent( SRPGEvent{ unitIndex, nullopt, pUnit->_unitLevel.getLevel(), SRPGEvent::Type::UnitLevelUp, pUnit->_team } );
    }

    void SRPGBattlefield::serializeState( StateIO& io )
    {
        ++_revision;           // 읽으면 유닛 · 지형이 통째로 바뀐다
        io.reflected( *this ); // 난수 · 턴 · 차례 유닛 · 국면 팀 · 턴 순서 — 나머지는 리플렉션 밖 값(지형 · 기체 · 파일럿 포인터, 셀)이다
        io.expect( _topology._width );
        io.expect( _topology._height );
        if ( _surfaces.has_value() )
            io.value( *_surfaces ); // 표면 상태(불)는 지형에서 다시 칠하지 않고 바이트로 되돌린다
        for ( const SRPGTerrainDef*& pTerrain : _listTerrain )
        {
            io.reference( pTerrain, [this]( const hashed_string& terrainID )
            { return _pCatalog->findTerrain( terrainID ); } );
        }
        // 유닛마다 이름 둘(8) + 탄 수(4) + 레벨 둘(40) + 셀(8) + HP, EN, 기력, 회피, 명단(20) + 팀, 깃발 일곱(8) + 추가 행동 수와 깃발(2)
        io.list( _listUnit, SRPGBattlefieldInternal::kUnitStateBytes, [&]( Unit& unit )
        {
            hashed_string unitID    = unit._pDef != nullptr ? unit._pDef->_id : hashed_string{};
            hashed_string pilotID   = unit._pPilot != nullptr ? unit._pPilot->_id : hashed_string{};
            uint32        ammoCount = static_cast<uint32>( unit._listAmmo.size() );
            io.value( unitID );
            io.value( pilotID );
            io.serializeCount( 4, ammoCount );
            if ( io.isReading() )
            {
                unit._pDef   = _pCatalog->findUnit( unitID );
                unit._pPilot = _pCatalog->findPilot( pilotID );
                if ( io.validate( unit._pDef != nullptr && unit._pPilot != nullptr ) == false )
                    return;
                // 무기는 기체 정의의 순서로 다시 만든다. 탄 수가 그 무기 수와 같아야 한다.
                refillUnit( unit );
                if ( io.validate( ammoCount == unit._listAmmo.size() ) == false )
                    return;
            }
            for ( int32& ammo : unit._listAmmo )
            {
                io.value( ammo );
            }
            io.value( unit._pilotLevel );
            io.value( unit._unitLevel );
            io.value( unit._cell );
            io.value( unit._hp );
            io.value( unit._en );
            io.value( unit._morale );
            io.value( unit._dodge );
            io.value( unit._rosterIndex );
            io.valueAs<uint8>( unit._team );
            io.flag( unit._bAlive );
            io.flag( unit._bMoved );
            io.flag( unit._bAttacked );
            io.flag( unit._bActed );
            io.flag( unit._bCommander );
            io.flag( unit._bSupportUsed );
            io.flag( unit._bShoveUsed );
            io.valueAs<uint8>( unit._extraActions );
            io.flag( unit._bExtraActionReady );
            io.validate( 0 <= unit._hp && 0 <= unit._en && 0 <= unit._morale && 0 <= unit._dodge && constant::invalid_index::kInt32 <= unit._rosterIndex && isInside( unit._cell ) && 0 <= unit._team && unit._team < kSRPGTeamCount );
        } );
        io.validate( _activeUnit < static_cast<int32>( _listUnit.size() ) ); // 칸 사이 검사만 손으로
        if ( io.isReading() )
            _eventBuffer.clear();
    }

    void SRPGBattlefield::collectDevelopChoices( int32 unitIndex, vector<hashed_string>& outListUnitID ) const
    {
        outListUnitID.clear();
        const Unit* pUnit = findUnit( unitIndex );
        // 격파된 유닛을 개발하면 HP 가 가득 찬 채 죽어 있는 유닛이 된다.
        if ( pUnit == nullptr || pUnit->_bAlive == SW_FALSE )
            return;
        for ( const SRPGUpgradePath& target : pUnit->_pDef->_listDevelop )
        {
            if ( pUnit->_unitLevel.getLevel() >= target._requiredLevel && _pCatalog->findUnit( target._unitID ) != nullptr )
                outListUnitID.push_back( target._unitID );
        }
    }

    bool SRPGBattlefield::upgradeUnit( int32 unitIndex, const hashed_string& targetUnitID )
    {
        vector<hashed_string> listChoice;
        collectDevelopChoices( unitIndex, listChoice );
        if ( VectorUtil::contains( listChoice, targetUnitID ) == false )
            return false;
        Unit& unit = _listUnit[static_cast<size_t>( unitIndex )];
        ++_revision;
        unit._pDef = _pCatalog->findUnit( targetUnitID );
        unit._unitLevel.setLevel( _pCatalog->getUnitCurve(), 1 );
        refillUnit( unit );
        pushEvent( SRPGEvent{ unitIndex, nullopt, 0, SRPGEvent::Type::Developed, unit._team } );
        return true;
    }

    const SRPGTerrainDef* SRPGBattlefield::findTerrainAt( const int2& cell ) const
    {
        const optional<size_t> cellIndex = _topology.findOffset( cell );
        return cellIndex.has_value() ? _listTerrain[*cellIndex] : nullptr;
    }

    optional<int32> SRPGBattlefield::findUnitAt( const int2& cell ) const
    {
        for ( size_t index = 0; index < _listUnit.size(); ++index )
        {
            if ( _listUnit[index]._bAlive == SW_TRUE && _listUnit[index]._cell == cell )
                return static_cast<int32>( index );
        }
        return nullopt;
    }

    int32 SRPGBattlefield::computeAptitude( const Unit& unit, const int2& cell ) const
    {
        const SRPGTerrainDef* pTerrain = findTerrainAt( cell );
        if ( pTerrain == nullptr || unit._pDef == nullptr )
            return 0;
        SRPGMoveType domain       = pTerrain->_domain;
        const bool   bFlyingAbove = unit._pDef->_moveType == SRPGMoveType::Air && ( domain == SRPGMoveType::Ground || domain == SRPGMoveType::Water );
        if ( bFlyingAbove )
            domain = SRPGMoveType::Air; // 땅이나 물 위를 나는 유닛은 공중 적성으로 싸운다
        return static_cast<int32>( unit._pDef->_arrAptitude[static_cast<size_t>( domain )] );
    }

    int32 SRPGBattlefield::countAlive( int32 team ) const
    {
        return ContainerUtil::countIf( _listUnit, [team]( const Unit& unit )
        { return unit._team == team && unit._bAlive == SW_TRUE; } );
    }

    SRPGBattlefield::Unit* SRPGBattlefield::getMutableUnit( int32 unitIndex )
    {
        ++_revision; // 고치려고 받는 포인터다 — 고치는 쪽마다 올리지 않고 여기서 한 번에 올린다
        return VectorUtil::findAt( _listUnit, unitIndex );
    }

    const SRPGBattlefield::Unit* SRPGBattlefield::findUnit( int32 unitIndex ) const
    {
        return VectorUtil::findAt( _listUnit, unitIndex );
    }

    int32 SRPGBattlefield::computeNearestHostileDistance( const Unit& unit, const int2& cell ) const
    {
        int32 nearest = constant::invalid_index::kInt32;
        for ( const Unit& other : getUnits() )
        {
            if ( other._bAlive == SW_FALSE || TeamAttitudeInfo::isHostileTeam( unit._team, other._team ) == false )
                continue;
            const int32 distance = GridTopology::getManhattanDistance( other._cell, cell );
            if ( nearest < 0 || distance < nearest )
                nearest = distance;
        }
        return nearest;
    }

    SRPGStrikePreview SRPGBattlefield::computeStrike( int32 attackerIndex, const int2& attackerCell, int32 weaponIndex, int32 defenderIndex,
                                                      const int2& defenderCell, int32 damagePercent ) const
    {
        SRPGStrikePreview    preview{};
        const Unit*          pAttacker          = findUnit( attackerIndex );
        const Unit*          pDefender          = findUnit( defenderIndex );
        const SRPGWeaponDef* pWeapon            = pAttacker != nullptr ? findWeapon( *pAttacker, weaponIndex ) : nullptr;
        const bool           bMissingStrikeData = pAttacker == nullptr || pDefender == nullptr || pWeapon == nullptr;
        if ( bMissingStrikeData )
            return preview;
        const SRPGRules&      settings = getSettings();
        const Unit&           attacker = *pAttacker;
        const Unit&           defender = *pDefender;
        const SRPGTerrainDef* pTerrain = findTerrainAt( defenderCell );
        const int32           aptitude = computeAptitude( attacker, attackerCell );

        using constant::ratio::kPercent; // 공식이 모두 정수 백분율이다
        const int32 stat        = attacker.computeStat( SRPGBattlefieldInternal::findWeaponStat( pWeapon->_type ) );
        int32       attackPower = pWeapon->_power * ( kPercent<int32> + stat ) / kPercent<int32>;
        attackPower             = attackPower * aptitude / kPercent<int32>;
        attackPower             = attackPower * attacker._morale / kPercent<int32>;
        const int32 defensePower =
            ( defender._pDef->_armor + defender.computeStat( &SRPGPilotStats::_defense ) ) * ( kPercent<int32> + ( pTerrain != nullptr ? pTerrain->_defenseBonus : 0 ) ) / kPercent<int32>;
        const int32 damage = MathUtil::max( settings._minimumDamage, attackPower - defensePower ) * MathUtil::max( 0, damagePercent ) / kPercent<int32>;

        int32 hit = settings._baseHit + pWeapon->_hitBonus + attacker.computeStat( &SRPGPilotStats::_reaction ) - defender.computeStat( &SRPGPilotStats::_reaction ) +
                    ( static_cast<int32>( defender._pDef->_size ) - static_cast<int32>( attacker._pDef->_size ) ) * settings._sizeHitStep - ( pTerrain != nullptr ? pTerrain->_evasionBonus : 0 ) -
                    defender._pDef->_mobility - defender._dodge;
        // 사기 단계: 공격자의 기력이 닿은 가장 높은 단계의 보정을 받는다(단계가 없으면 0).
        const int32                 tier  = settings.countMoraleTier( attacker._morale );
        const SRPGMoraleTier* const pTier = tier > 0 ? &settings._listMoraleTier[static_cast<size_t>( tier - 1 )] : nullptr;
        hit += pTier != nullptr ? pTier->_hitBonus : 0;
        const int32 rise = computeHeight( attackerCell ) - computeHeight( defenderCell );
        if ( rise > 0 )
            hit += settings._heightHitBonus;
        else if ( rise < 0 )
            hit -= settings._heightHitBonus;
        hit = hit * aptitude / kPercent<int32>;
        const int32 crit =
            settings._baseCrit + pWeapon->_critBonus + MathUtil::max( 0, attacker.computeStat( &SRPGPilotStats::_awaken ) - defender.computeStat( &SRPGPilotStats::_awaken ) ) / 2 +
            ( pTier != nullptr ? pTier->_critBonus : 0 );

        preview._attacker   = attackerIndex;
        preview._weapon     = weaponIndex;
        preview._defender   = defenderIndex;
        preview._hit        = MathUtil::clamp( hit, 0, kPercent<int32> );
        preview._crit       = MathUtil::clamp( crit, 0, kPercent<int32> );
        preview._damage     = damage;
        preview._critDamage = damage * settings._critPercent / kPercent<int32>;
        return preview;
    }

    SRPGWeaponStatus SRPGBattlefield::computeForecast( int32 attackerIndex, int32 weaponIndex, int32 defenderIndex, Forecast& outForecast ) const
    {
        const Unit* pAttacker = findUnit( attackerIndex );
        if ( pAttacker == nullptr )
        {
            outForecast = Forecast{};
            return outForecast._status;
        }
        return computeForecastFrom( attackerIndex, pAttacker->_cell, weaponIndex, defenderIndex, pAttacker->_bMoved == SW_TRUE, outForecast );
    }

    SRPGWeaponStatus SRPGBattlefield::computeForecastFrom( int32 attackerIndex, const int2& attackerCell, int32 weaponIndex, int32 defenderIndex,
                                                           bool bAfterMove, Forecast& outForecast ) const
    {
        outForecast           = Forecast{};
        outForecast._defender = defenderIndex;
        const Unit* pAttacker = findUnit( attackerIndex );
        const Unit* pDefender = findUnit( defenderIndex );
        const bool  bTargetOk = pAttacker != nullptr && pDefender != nullptr && pAttacker->_bAlive == SW_TRUE && pDefender->_bAlive == SW_TRUE &&
                                TeamAttitudeInfo::isHostileTeam( pAttacker->_team, pDefender->_team );
        if ( bTargetOk == false )
            return outForecast._status = SRPGWeaponStatus::InvalidTarget;
        outForecast._status = computeWeaponStatus( *pAttacker, weaponIndex, bAfterMove );
        if ( outForecast._status != SRPGWeaponStatus::Ok )
            return outForecast._status;
        const SRPGWeaponDef& weapon = *findWeapon( *pAttacker, weaponIndex );
        if ( weapon.isMap() )
            return outForecast._status = SRPGWeaponStatus::InvalidWeapon;
        if ( SRPGBattlefieldInternal::isInWeaponRange( weapon, attackerCell, pDefender->_cell ) == false )
            return outForecast._status = SRPGWeaponStatus::OutOfRange;

        const optional<int32> supportDefender = SRPGBattlefieldInternal::findSupportDefender( *this, attackerIndex, attackerCell, weaponIndex, defenderIndex );
        outForecast._supportDefender          = supportDefender;
        if ( supportDefender.has_value() )
        {
            outForecast._attack = computeStrike( attackerIndex, attackerCell, weaponIndex, *supportDefender, findUnit( *supportDefender )->_cell,
                                                 constant::ratio::kPercent<int32> - getSettings()._supportDefenseReduction );
        }
        else
        {
            outForecast._attack = computeStrike( attackerIndex, attackerCell, weaponIndex, defenderIndex, pDefender->_cell );
        }
        outForecast._supportAttack = SRPGBattlefieldInternal::findSupportAttack( *this, attackerIndex, attackerCell, defenderIndex );
        SRPGBattlefieldInternal::collectSyncStrikes( *this, attackerIndex, outForecast._supportAttack._attacker, defenderIndex, outForecast._listSync );
        const optional<int32> counterWeapon = findCounterWeapon( defenderIndex, attackerIndex, attackerCell );
        if ( counterWeapon.has_value() )
            // 반격은 방어자가 친다 — 두 역할을 일부러 바꿔 넘긴다
            outForecast._counter = computeStrike( defenderIndex, pDefender->_cell, *counterWeapon, attackerIndex, attackerCell );
        return outForecast._status;
    }

    optional<int32> SRPGBattlefield::findCounterWeapon( int32 defenderIndex, int32 attackerIndex, const int2& attackerCell ) const
    {
        const Unit* pDefender = findUnit( defenderIndex );
        if ( pDefender == nullptr || pDefender->_bAlive == SW_FALSE )
            return nullopt;
        optional<int32> bestWeapon;
        int32           bestExpected = constant::invalid_index::kInt32;
        for ( int32 weaponIndex = 0; weaponIndex < static_cast<int32>( pDefender->_listWeapon.size() ); ++weaponIndex )
        {
            const SRPGWeaponDef& weapon  = *pDefender->_listWeapon[static_cast<size_t>( weaponIndex )];
            const bool           bUsable = weapon._bCounter == SW_TRUE && weapon.isMap() == false &&
                                           computeWeaponStatus( *pDefender, weaponIndex, false ) == SRPGWeaponStatus::Ok;
            if ( bUsable == false || SRPGBattlefieldInternal::isInWeaponRange( weapon, pDefender->_cell, attackerCell ) == false )
                continue;
            const int32 expected =
                SRPGBattlefieldInternal::computeExpectedDamage( computeStrike( defenderIndex, pDefender->_cell, weaponIndex, attackerIndex, attackerCell ) ); // 반격은 방어자가 친다 — 두 역할을 일부러 바꿔 넘긴다
            if ( expected > bestExpected )
            {
                bestExpected = expected;
                bestWeapon   = weaponIndex;
            }
        }
        return bestWeapon;
    }

    SRPGWeaponStatus SRPGBattlefield::executeAttack( int32 attackerIndex, int32 weaponIndex, int32 defenderIndex, SRPGCombatResult& outResult )
    {
        outResult = SRPGCombatResult{};
        if ( SRPGBattlefieldInternal::canStartAttack( *this, attackerIndex ) == false )
            return outResult._status = SRPGWeaponStatus::CannotAct;
        Forecast forecast;
        outResult._status = computeForecast( attackerIndex, weaponIndex, defenderIndex, forecast );
        if ( outResult._status != SRPGWeaponStatus::Ok )
            return outResult._status;

        const vector<int2> listTargetCell{ findUnit( defenderIndex )->_cell };
        SRPGBattlefieldInternal::commitAttack( *this, attackerIndex, weaponIndex );
        applyElement( *findWeapon( *findUnit( attackerIndex ), weaponIndex ), listTargetCell );
        if ( forecast._supportDefender.has_value() )
            getMutableUnit( *forecast._supportDefender )->_bSupportUsed = SW_TRUE;

        SRPGBattlefieldInternal::resolveStrike( *this, forecast._attack, SRPGStrikeRole::Main, outResult );
        for ( const SRPGStrikePreview& sync : forecast._listSync )
        {
            SRPGBattlefieldInternal::resolveStrike( *this, sync, SRPGStrikeRole::Sync, outResult ); // 동기 공격은 EN 과 탄을 쓰지 않는다
        }
        if ( forecast._supportAttack.isValid() && findUnit( defenderIndex )->_bAlive == SW_TRUE )
        {
            consumeWeapon( forecast._supportAttack._attacker, forecast._supportAttack._weapon );
            getMutableUnit( forecast._supportAttack._attacker )->_bSupportUsed = SW_TRUE;
            SRPGBattlefieldInternal::resolveStrike( *this, forecast._supportAttack, SRPGStrikeRole::Support, outResult );
        }
        const bool bCounterPossible = forecast._counter.isValid() && findUnit( defenderIndex )->_bAlive == SW_TRUE && findUnit( attackerIndex )->_bAlive == SW_TRUE;
        if ( bCounterPossible )
        {
            consumeWeapon( defenderIndex, forecast._counter._weapon );
            SRPGBattlefieldInternal::resolveStrike( *this, forecast._counter, SRPGStrikeRole::Counter, outResult );
        }
        return outResult._status;
    }

    SRPGWeaponStatus SRPGBattlefield::executeMapAttack( int32 attackerIndex, int32 weaponIndex, const int2& aimCell, bool bFriendlyFire, SRPGCombatResult& outResult )
    {
        outResult = SRPGCombatResult{};
        if ( SRPGBattlefieldInternal::canStartAttack( *this, attackerIndex ) == false )
            return outResult._status = SRPGWeaponStatus::CannotAct;
        const Unit* pAttacker = findUnit( attackerIndex );
        outResult._status     = computeWeaponStatus( *pAttacker, weaponIndex, pAttacker->_bMoved == SW_TRUE );
        if ( outResult._status != SRPGWeaponStatus::Ok )
            return outResult._status;
        vector<int2> listCell;
        if ( collectMapCells( attackerIndex, weaponIndex, aimCell, listCell ) == false )
            return outResult._status = SRPGWeaponStatus::InvalidWeapon;

        vector<SRPGStrikePreview> listStrike;
        for ( const int2& cell : listCell )
        {
            const optional<int32> targetIndex = findUnitAt( cell );
            if ( targetIndex.has_value() == false || targetIndex == attackerIndex )
                continue;
            if ( bFriendlyFire == false && TeamAttitudeInfo::isHostileTeam( pAttacker->_team, findUnit( *targetIndex )->_team ) == false )
                continue;
            listStrike.push_back( computeStrike( attackerIndex, pAttacker->_cell, weaponIndex, *targetIndex, cell ) );
        }
        if ( listStrike.empty() )
            return outResult._status = SRPGWeaponStatus::InvalidTarget;

        SRPGBattlefieldInternal::commitAttack( *this, attackerIndex, weaponIndex );
        applyElement( *findWeapon( *findUnit( attackerIndex ), weaponIndex ), listCell );
        for ( const SRPGStrikePreview& strike : listStrike )
        {
            SRPGBattlefieldInternal::resolveStrike( *this, strike, SRPGStrikeRole::Map, outResult );
        }
        return outResult._status;
    }
} // namespace sw
