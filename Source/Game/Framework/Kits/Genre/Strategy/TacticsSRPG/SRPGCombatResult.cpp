#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCombatResult.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"

#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

namespace sw
{
    namespace
    {
        struct SRPGCombatInternal
        {
            static constexpr int32 kLastPercentRoll = constant::ratio::kPercent<int32> - 1; ///< 백분율 굴림(0 ~ 99)의 끝 값

            /** @brief 기대 피해(명중률 x 피해)를 반환합니다. 무기와 지원자를 고르는 점수로 씁니다. */
            static int32 computeExpected( const SRPGStrikePreview& preview ) { return preview._hit * preview._damage; }

            static SRPGPilotStat findWeaponStat( SRPGWeaponKind kind )
            {
                switch ( kind )
                {
                    case SRPGWeaponKind::Shooting:
                        return SRPGPilotStat::Shooting;
                    case SRPGWeaponKind::Melee:
                        return SRPGPilotStat::Melee;
                    case SRPGWeaponKind::Awaken:
                        return SRPGPilotStat::Awaken;
                }
                return SRPGPilotStat::Shooting;
            }

            /** @brief @p unitIndex 가 @p targetCell 을 지금 위치에서 칠 때 가장 좋은 무기의 타격을 반환합니다(MAP 병기 제외). */
            static SRPGStrikePreview findBestStrike( const SRPGBattlefield& field, int32 unitIndex, int32 targetIndex, int32 damagePercent )
            {
                SRPGStrikePreview best{};
                const SRPGUnit*   pUnit   = field.findUnit( unitIndex );
                const SRPGUnit*   pTarget = field.findUnit( targetIndex );
                if ( pUnit == nullptr || pTarget == nullptr )
                    return best;
                for ( int32 weaponIndex = 0; weaponIndex < static_cast<int32>( pUnit->_listWeapon.size() ); ++weaponIndex )
                {
                    const SRPGWeaponDef& weapon = *pUnit->_listWeapon[static_cast<size_t>( weaponIndex )];
                    if ( weapon.isMap() || field.computeWeaponStatus( *pUnit, weaponIndex, pUnit->_bMoved == SW_TRUE ) != SRPGWeaponStatus::Ok )
                        continue;
                    if ( SRPGBattlefield::isInWeaponRange( weapon, pUnit->_cell, pTarget->_cell ) == false )
                        continue;
                    const SRPGStrikePreview preview =
                        field.computeStrike( unitIndex, pUnit->_cell, weaponIndex, targetIndex, pTarget->_cell, damagePercent );
                    if ( best.isValid() == false || computeExpected( preview ) > computeExpected( best ) )
                        best = preview;
                }
                return best;
            }

            /** @brief @p anchorCell 과 이웃한 살아 있는 같은 편이고 이번 판에 지원을 아직 쓰지 않았으면 true 입니다(@p selfIndex 자신은 빠진다). */
            static bool isSupportCandidate( const SRPGUnit& ally, int32 allyIndex, int32 selfIndex, const SRPGUnit& self, const int2& anchorCell )
            {
                return allyIndex != selfIndex && ally._bAlive == SW_TRUE && ally._team == self._team && ally._bSupportUsed == SW_FALSE &&
                       GridTopology::getManhattanDistance( ally._cell, anchorCell ) == 1;
            }

            /** @brief 공격자가 이번 차례에 아직 공격하지 않았고 움직일 수 있으면 true 입니다. */
            static bool canStartAttack( const SRPGBattlefield& field, int32 attackerIndex )
            {
                const SRPGUnit* pAttacker = field.findUnit( attackerIndex );
                return pAttacker != nullptr && field.canAct( attackerIndex ) && pAttacker->_bAttacked == SW_FALSE;
            }

            /** @brief 무기를 쓰고 공격자를 공격 · 이동 끝으로 표시합니다. 공격한 뒤에는 움직이지 않는다. */
            static void commitAttack( SRPGBattlefield& field, int32 attackerIndex, int32 weaponIndex )
            {
                field.consumeWeapon( attackerIndex, weaponIndex );
                SRPGUnit* pAttacker   = field.modifyUnit( attackerIndex );
                pAttacker->_bAttacked = SW_TRUE;
                pAttacker->_bMoved    = SW_TRUE;
            }

            /** @brief 방어자와 이웃한 아군 중, 대신 맞아도 쓰러지지 않고 HP 가 가장 많은 유닛을 반환합니다. 없으면 비어 있습니다. */
            static optional<int32> findSupportDefender( const SRPGBattlefield& field, int32 attackerIndex, const int2& attackerCell, int32 weaponIndex, int32 defenderIndex )
            {
                const SRPGRules& settings  = field.getSettings();
                const SRPGUnit*  pDefender = field.findUnit( defenderIndex );
                if ( settings._bSupportDefense == false || pDefender == nullptr )
                    return nullopt;
                optional<int32> bestIndex;
                int32           bestHP = 0;
                for ( int32 index = 0; index < static_cast<int32>( field.getUnits().size() ); ++index )
                {
                    const SRPGUnit& ally = field.getUnits()[static_cast<size_t>( index )];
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
                SRPGStrikePreview best{};
                const SRPGUnit*   pAttacker = field.findUnit( attackerIndex );
                if ( field.getSettings()._bSupportAttack == false || pAttacker == nullptr )
                    return best;
                for ( int32 index = 0; index < static_cast<int32>( field.getUnits().size() ); ++index )
                {
                    const SRPGUnit& ally = field.getUnits()[static_cast<size_t>( index )];
                    if ( isSupportCandidate( ally, index, attackerIndex, *pAttacker, attackerCell ) == false )
                        continue;
                    const SRPGStrikePreview preview = findBestStrike( field, index, defenderIndex, constant::ratio::kPercent<int32> );
                    if ( preview.isValid() == false )
                        continue;
                    if ( best.isValid() == false || computeExpected( preview ) > computeExpected( best ) )
                        best = preview;
                }
                return best;
            }

            /** @brief 같은 적을 사거리에 둔 아군마다 동기 공격 하나를 만듭니다(공격자와 지원 공격자는 제외). */
            static void collectSyncStrikes( const SRPGBattlefield& field, int32 attackerIndex, int32 supportIndex, int32 defenderIndex, vector<SRPGStrikePreview>& outListStrike )
            {
                outListStrike.clear();
                const SRPGUnit* pAttacker = field.findUnit( attackerIndex );
                if ( field.getSettings()._bSyncAttack == false || pAttacker == nullptr )
                    return;
                for ( int32 index = 0; index < static_cast<int32>( field.getUnits().size() ); ++index )
                {
                    const SRPGUnit& ally      = field.getUnits()[static_cast<size_t>( index )];
                    const bool      bSkipAlly = index == attackerIndex || index == supportIndex || ally._bAlive == SW_FALSE || ally._team != pAttacker->_team;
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
                const SRPGUnit* pAttacker      = field.findUnit( preview._attacker );
                const SRPGUnit* pDefender      = field.findUnit( preview._defender );
                const bool      bDeadCombatant = pAttacker == nullptr || pDefender == nullptr || pAttacker->_bAlive == SW_FALSE || pDefender->_bAlive == SW_FALSE;
                if ( bDeadCombatant )
                    return;
                const SRPGRules& settings      = field.getSettings();
                const int32      attackerLevel = pAttacker->_pilotLevel.getLevel();
                const int32      defenderLevel = pDefender->_pilotLevel.getLevel();
                SRPGStrikeResult result;
                result._preview = preview;
                result._role    = role;
                result._bHit    = field.getRandom().nextInt( 0, SRPGCombatInternal::kLastPercentRoll ) < preview._hit ? SW_TRUE : SW_FALSE;
                if ( result._bHit == SW_TRUE )
                {
                    result._bCrit         = field.getRandom().nextInt( 0, SRPGCombatInternal::kLastPercentRoll ) < preview._crit ? SW_TRUE : SW_FALSE;
                    result._damage        = result._bCrit == SW_TRUE ? preview._critDamage : preview._damage;
                    const bool bDestroyed = field.applyDamage( preview._defender, result._damage, preview._attacker );
                    result._bDestroyed    = bDestroyed ? SW_TRUE : SW_FALSE;
                    field.pushEvent( SRPGEvent{ preview._attacker, preview._defender, result._damage, SRPGEvent::Kind::Hit, pAttacker->_team } );
                    field.addMorale( preview._attacker, settings._moraleOnHit + ( bDestroyed ? settings._moraleOnKill : 0 ) );
                    field.addMorale( preview._defender, settings._moraleOnDamaged );
                    int64 xp = computeXP( settings._xpHit, settings._xpLevelStep, attackerLevel, defenderLevel );
                    if ( bDestroyed )
                        xp += computeXP( settings._xpKill, settings._xpLevelStep, attackerLevel, defenderLevel );
                    field.addXP( preview._attacker, xp );
                }
                else
                {
                    field.pushEvent( SRPGEvent{ preview._attacker, preview._defender, 0, SRPGEvent::Kind::Missed, pAttacker->_team } );
                    field.addMorale( preview._defender, settings._moraleOnEvade );
                }
                outResult._listStrike.push_back( result );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    SRPGStrikePreview SRPGBattlefield::computeStrike( int32 attackerIndex, const int2& attackerCell, int32 weaponIndex, int32 defenderIndex,
                                                      const int2& defenderCell, int32 damagePercent ) const
    {
        SRPGStrikePreview    preview{};
        const SRPGUnit*      pAttacker          = findUnit( attackerIndex );
        const SRPGUnit*      pDefender          = findUnit( defenderIndex );
        const SRPGWeaponDef* pWeapon            = pAttacker != nullptr ? findWeapon( *pAttacker, weaponIndex ) : nullptr;
        const bool           bMissingStrikeData = pAttacker == nullptr || pDefender == nullptr || pWeapon == nullptr;
        if ( bMissingStrikeData )
            return preview;
        const SRPGRules&      settings = getSettings();
        const SRPGUnit&       attacker = *pAttacker;
        const SRPGUnit&       defender = *pDefender;
        const SRPGTerrainDef* pTerrain = findTerrainAt( defenderCell );
        const int32           aptitude = computeAptitude( attacker, attackerCell );

        using constant::ratio::kPercent; // 공식이 모두 정수 백분율이다
        const int32 stat        = attacker.computeStat( SRPGCombatInternal::findWeaponStat( pWeapon->_kind ) );
        int32       attackPower = pWeapon->_power * ( kPercent<int32> + stat ) / kPercent<int32>;
        attackPower             = attackPower * aptitude / kPercent<int32>;
        attackPower             = attackPower * attacker._morale / kPercent<int32>;
        const int32 defensePower =
            ( defender._pDef->_armor + defender.computeStat( SRPGPilotStat::Defense ) ) * ( kPercent<int32> + ( pTerrain != nullptr ? pTerrain->_defenseBonus : 0 ) ) / kPercent<int32>;
        const int32 damage = MathUtil::max( settings._minimumDamage, attackPower - defensePower ) * MathUtil::max( 0, damagePercent ) / kPercent<int32>;

        int32 hit = settings._baseHit + pWeapon->_hitBonus + attacker.computeStat( SRPGPilotStat::Reaction ) - defender.computeStat( SRPGPilotStat::Reaction ) +
                    ( static_cast<int32>( defender._pDef->_size ) - static_cast<int32>( attacker._pDef->_size ) ) * settings._sizeHitStep - ( pTerrain != nullptr ? pTerrain->_evasionBonus : 0 ) -
                    defender._pDef->_mobility - defender._dodge;
        hit = hit * aptitude / kPercent<int32>;
        const int32 crit =
            settings._baseCrit + pWeapon->_critBonus + MathUtil::max( 0, attacker.computeStat( SRPGPilotStat::Awaken ) - defender.computeStat( SRPGPilotStat::Awaken ) ) / 2;

        preview._attacker   = attackerIndex;
        preview._weapon     = weaponIndex;
        preview._defender   = defenderIndex;
        preview._hit        = MathUtil::clamp( hit, 0, kPercent<int32> );
        preview._crit       = MathUtil::clamp( crit, 0, kPercent<int32> );
        preview._damage     = damage;
        preview._critDamage = damage * settings._critPercent / kPercent<int32>;
        return preview;
    }

    SRPGWeaponStatus SRPGBattlefield::computeForecast( int32 attackerIndex, int32 weaponIndex, int32 defenderIndex, SRPGForecast& outForecast ) const
    {
        const SRPGUnit* pAttacker = findUnit( attackerIndex );
        if ( pAttacker == nullptr )
        {
            outForecast = SRPGForecast{};
            return outForecast._status;
        }
        return computeForecastFrom( attackerIndex, pAttacker->_cell, weaponIndex, defenderIndex, pAttacker->_bMoved == SW_TRUE, outForecast );
    }

    SRPGWeaponStatus SRPGBattlefield::computeForecastFrom( int32 attackerIndex, const int2& attackerCell, int32 weaponIndex, int32 defenderIndex,
                                                           bool bAfterMove, SRPGForecast& outForecast ) const
    {
        outForecast               = SRPGForecast{};
        outForecast._defender     = defenderIndex;
        const SRPGUnit* pAttacker = findUnit( attackerIndex );
        const SRPGUnit* pDefender = findUnit( defenderIndex );
        const bool      bTargetOk = pAttacker != nullptr && pDefender != nullptr && pAttacker->_bAlive == SW_TRUE && pDefender->_bAlive == SW_TRUE &&
                               isHostileTeam( pAttacker->_team, pDefender->_team );
        if ( bTargetOk == false )
            return outForecast._status = SRPGWeaponStatus::InvalidTarget;
        outForecast._status = computeWeaponStatus( *pAttacker, weaponIndex, bAfterMove );
        if ( outForecast._status != SRPGWeaponStatus::Ok )
            return outForecast._status;
        const SRPGWeaponDef& weapon = *findWeapon( *pAttacker, weaponIndex );
        if ( weapon.isMap() )
            return outForecast._status = SRPGWeaponStatus::InvalidWeapon;
        if ( SRPGBattlefield::isInWeaponRange( weapon, attackerCell, pDefender->_cell ) == false )
            return outForecast._status = SRPGWeaponStatus::OutOfRange;

        const optional<int32> supportDefender = SRPGCombatInternal::findSupportDefender( *this, attackerIndex, attackerCell, weaponIndex, defenderIndex );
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
        outForecast._supportAttack = SRPGCombatInternal::findSupportAttack( *this, attackerIndex, attackerCell, defenderIndex );
        SRPGCombatInternal::collectSyncStrikes( *this, attackerIndex, outForecast._supportAttack._attacker, defenderIndex, outForecast._listSync );
        const optional<int32> counterWeapon = findCounterWeapon( defenderIndex, attackerIndex, attackerCell );
        if ( counterWeapon.has_value() )
            outForecast._counter = computeStrike( defenderIndex, pDefender->_cell, *counterWeapon, attackerIndex, attackerCell );
        return outForecast._status;
    }

    optional<int32> SRPGBattlefield::findCounterWeapon( int32 defenderIndex, int32 attackerIndex, const int2& attackerCell ) const
    {
        const SRPGUnit* pDefender = findUnit( defenderIndex );
        if ( pDefender == nullptr || pDefender->_bAlive == SW_FALSE )
            return nullopt;
        optional<int32> bestWeapon;
        int32           bestExpected = constant::invalid_index::kInt32;
        for ( int32 weaponIndex = 0; weaponIndex < static_cast<int32>( pDefender->_listWeapon.size() ); ++weaponIndex )
        {
            const SRPGWeaponDef& weapon  = *pDefender->_listWeapon[static_cast<size_t>( weaponIndex )];
            const bool           bUsable = weapon._bCounter == SW_TRUE && weapon.isMap() == false &&
                                 computeWeaponStatus( *pDefender, weaponIndex, false ) == SRPGWeaponStatus::Ok;
            if ( bUsable == false || SRPGBattlefield::isInWeaponRange( weapon, pDefender->_cell, attackerCell ) == false )
                continue;
            const int32 expected =
                SRPGCombatInternal::computeExpected( computeStrike( defenderIndex, pDefender->_cell, weaponIndex, attackerIndex, attackerCell ) );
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
        if ( SRPGCombatInternal::canStartAttack( *this, attackerIndex ) == false )
            return outResult._status = SRPGWeaponStatus::CannotAct;
        SRPGForecast forecast;
        outResult._status = computeForecast( attackerIndex, weaponIndex, defenderIndex, forecast );
        if ( outResult._status != SRPGWeaponStatus::Ok )
            return outResult._status;

        SRPGCombatInternal::commitAttack( *this, attackerIndex, weaponIndex );
        if ( forecast._supportDefender.has_value() )
            modifyUnit( *forecast._supportDefender )->_bSupportUsed = SW_TRUE;

        SRPGCombatInternal::resolveStrike( *this, forecast._attack, SRPGStrikeRole::Main, outResult );
        for ( const SRPGStrikePreview& sync : forecast._listSync )
        {
            SRPGCombatInternal::resolveStrike( *this, sync, SRPGStrikeRole::Sync, outResult ); // 동기 공격은 EN 과 탄을 쓰지 않는다
        }
        if ( forecast._supportAttack.isValid() && findUnit( defenderIndex )->_bAlive == SW_TRUE )
        {
            consumeWeapon( forecast._supportAttack._attacker, forecast._supportAttack._weapon );
            modifyUnit( forecast._supportAttack._attacker )->_bSupportUsed = SW_TRUE;
            SRPGCombatInternal::resolveStrike( *this, forecast._supportAttack, SRPGStrikeRole::Support, outResult );
        }
        const bool bCounterPossible = forecast._counter.isValid() && findUnit( defenderIndex )->_bAlive == SW_TRUE && findUnit( attackerIndex )->_bAlive == SW_TRUE;
        if ( bCounterPossible )
        {
            consumeWeapon( defenderIndex, forecast._counter._weapon );
            SRPGCombatInternal::resolveStrike( *this, forecast._counter, SRPGStrikeRole::Counter, outResult );
        }
        return outResult._status;
    }

    SRPGWeaponStatus SRPGBattlefield::executeMapAttack( int32 attackerIndex, int32 weaponIndex, const int2& aimCell, SRPGCombatResult& outResult )
    {
        outResult = SRPGCombatResult{};
        if ( SRPGCombatInternal::canStartAttack( *this, attackerIndex ) == false )
            return outResult._status = SRPGWeaponStatus::CannotAct;
        const SRPGUnit* pAttacker = findUnit( attackerIndex );
        outResult._status         = computeWeaponStatus( *pAttacker, weaponIndex, pAttacker->_bMoved == SW_TRUE );
        if ( outResult._status != SRPGWeaponStatus::Ok )
            return outResult._status;
        vector<int2> listCell;
        if ( collectMapCells( attackerIndex, weaponIndex, aimCell, listCell ) == false )
            return outResult._status = SRPGWeaponStatus::InvalidWeapon;

        const bool                bFriendlyFire = getSettings()._bMapFriendlyFire;
        vector<SRPGStrikePreview> listStrike;
        for ( const int2& cell : listCell )
        {
            const optional<int32> targetIndex = findUnitAt( cell );
            if ( targetIndex.has_value() == false || targetIndex == attackerIndex )
                continue;
            if ( bFriendlyFire == false && isHostileTeam( pAttacker->_team, findUnit( *targetIndex )->_team ) == false )
                continue;
            listStrike.push_back( computeStrike( attackerIndex, pAttacker->_cell, weaponIndex, *targetIndex, cell ) );
        }
        if ( listStrike.empty() )
            return outResult._status = SRPGWeaponStatus::InvalidTarget;

        SRPGCombatInternal::commitAttack( *this, attackerIndex, weaponIndex );
        for ( const SRPGStrikePreview& strike : listStrike )
        {
            SRPGCombatInternal::resolveStrike( *this, strike, SRPGStrikeRole::Map, outResult );
        }
        return outResult._status;
    }
} // namespace sw
