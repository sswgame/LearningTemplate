#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorEncounter.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        constexpr uint32 kTurnOrderSeedSalt = 0x5bd1e995u; ///< 차례 정하기 난수 갈래를 가르는 값
    } // namespace

    SurvivalHorrorEncounter::SurvivalHorrorEncounter()
        : _monster{}
        , _successFace{ 5 }
    {
    }

    bool SurvivalHorrorEncounter::initialize( const SurvivalHorrorMonsterDef& monster, const vector<SurvivalHorrorInvestigator>& listInvestigator, uint32 seed, int32 successFace )
    {
        // 주사위는 여섯 면이다. 범위 밖 성공 눈은 맞추지 않고 거절한다.
        if ( successFace < 1 || successFace > 6 )
        {
            SW_LOG_ERROR_ID( "SurvivalHorrorEncounter.SurvivalHorrorEncounterRefusedSuccessFace", "SurvivalHorrorEncounter: refused success face %# - it must be within [1, 6]", successFace );
            return false;
        }
        if ( seed == 0 )
        {
            SW_LOG_ERROR_ID( "SurvivalHorrorEncounter.RefusedSeedZero", "SurvivalHorrorEncounter: refused seed 0 - give a non-zero seed" );
            return false;
        }
        if ( hasValidCombatantIDs( listInvestigator ) == false )
        {
            SW_LOG_ERROR_ID( "SurvivalHorrorEncounter.RefusedActorID", "SurvivalHorrorEncounter: refused investigators - an actor id is negative, repeated or the monster's" );
            return false;
        }
        for ( const SurvivalHorrorInvestigator& investigator : listInvestigator )
        {
            if ( hasValidProperties( investigator ) )
                continue;
            SW_LOG_ERROR_ID( "SurvivalHorrorEncounter.RefusedInvestigator", "SurvivalHorrorEncounter: refused investigator %# - speed must be above 0 and health, sanity, will and strength must not be negative", investigator._combatantID );
            return false;
        }
        _monster          = monster;
        _listInvestigator = listInvestigator;
        _monsterToughness = monster._toughness;
        _successFace      = successFace;
        _turnCount        = 0;
        _state            = MatchResult::Ongoing;
        _random.setSeed( seed );
        _turnOrder.initialize( TurnOrderMode::Rounds, DeterministicRandom32::deriveSeed( seed, kTurnOrderSeedSalt ) );
        for ( SurvivalHorrorInvestigator& investigator : _listInvestigator )
        {
            investigator._bDefeated = SW_FALSE;
            _turnOrder.addCombatant( investigator._combatantID, investigator._speed );
            defeatIfBroken( investigator );
        }
        _turnOrder.addCombatant( kMonsterCombatantID, monster._speed );
        refreshState();
        return true;
    }

    SurvivalHorrorTurnResult SurvivalHorrorEncounter::playNextTurn()
    {
        SurvivalHorrorTurnResult result;
        if ( _state != MatchResult::Ongoing )
            return result;
        const optional<int32> combatant = _turnOrder.next();
        if ( combatant.has_value() == false )
            return result; // 차례를 가질 행위자가 없다
        result._combatantID = *combatant;
        ++_turnCount;
        if ( result._combatantID == kMonsterCombatantID )
        {
            SurvivalHorrorInvestigator* pTarget = nullptr;
            for ( SurvivalHorrorInvestigator& investigator : _listInvestigator )
            {
                if ( investigator._bDefeated == SW_TRUE )
                    continue;
                const bool bBetterTarget = pTarget == nullptr || investigator._health < pTarget->_health || ( investigator._health == pTarget->_health && investigator._combatantID < pTarget->_combatantID );
                if ( bBetterTarget )
                    pTarget = &investigator;
            }
            if ( pTarget != nullptr )
            {
                result._targetID   = pTarget->_combatantID;
                result._healthLoss = DepletionUtil::take( pTarget->_health, _monster._damage )._taken;
                defeatIfBroken( *pTarget );
            }
            refreshState();
            return result;
        }

        SurvivalHorrorInvestigator* pInvestigator = VectorUtil::findBy<&SurvivalHorrorInvestigator::_combatantID>( _listInvestigator, result._combatantID );
        if ( pInvestigator == nullptr || pInvestigator->_bDefeated == SW_TRUE )
            return result;
        result._horrorSuccesses = rollSuccesses( pInvestigator->_will );
        if ( result._horrorSuccesses == 0 )
        {
            result._sanityLoss = DepletionUtil::take( pInvestigator->_sanity, _monster._horror )._taken;
            defeatIfBroken( *pInvestigator );
        }
        if ( pInvestigator->_bDefeated == SW_FALSE )
        {
            result._combatSuccesses = rollSuccesses( pInvestigator->_strength );
            DepletionUtil::take( _monsterToughness, result._combatSuccesses );
        }
        refreshState();
        return result;
    }

    int32 SurvivalHorrorEncounter::rollSuccesses( int32 diceCount )
    {
        int32 successCount = 0;
        for ( int32 diceIndex = 0; diceIndex < diceCount; ++diceIndex )
        {
            if ( _random.nextInt( 1, 6 ) >= _successFace )
                ++successCount;
        }
        return successCount;
    }

    void SurvivalHorrorEncounter::defeatIfBroken( SurvivalHorrorInvestigator& investigator )
    {
        const bool bNotBroken = investigator._health > 0 && investigator._sanity > 0;
        if ( investigator._bDefeated == SW_TRUE || bNotBroken )
            return;
        investigator._bDefeated = SW_TRUE;
        _turnOrder.removeCombatant( investigator._combatantID );
    }

    void SurvivalHorrorEncounter::refreshState()
    {
        if ( _monsterToughness <= 0 )
        {
            _state = MatchResult::Win;
            return;
        }
        for ( const SurvivalHorrorInvestigator& investigator : _listInvestigator )
        {
            if ( investigator._bDefeated == SW_FALSE )
                return;
        }
        _state = MatchResult::Lose;
    }

    bool SurvivalHorrorEncounter::hasValidCombatantIDs( const vector<SurvivalHorrorInvestigator>& listInvestigator )
    {
        for ( const SurvivalHorrorInvestigator& investigator : listInvestigator )
        {
            if ( investigator._combatantID < 0 || investigator._combatantID == kMonsterCombatantID )
                return false;
        }
        return VectorUtil::findDuplicateBy<&SurvivalHorrorInvestigator::_combatantID>( listInvestigator ) == nullptr;
    }

    bool SurvivalHorrorEncounter::hasValidProperties( const SurvivalHorrorInvestigator& investigator )
    {
        return investigator._speed > 0.0f && 0 <= investigator._health && 0 <= investigator._sanity && 0 <= investigator._will && 0 <= investigator._strength;
    }

    bool SurvivalHorrorEncounter::isStateConsistent() const
    {
        int32 standingCount = 0;
        for ( const SurvivalHorrorInvestigator& investigator : _listInvestigator )
        {
            const bool bBroken             = investigator._health <= 0 || investigator._sanity <= 0;
            const bool bStanding           = investigator._bDefeated == SW_FALSE;
            const bool bStandingConsistent = bBroken != bStanding && _turnOrder.hasCombatant( investigator._combatantID ) == bStanding;
            if ( hasValidProperties( investigator ) == false || bStandingConsistent == false )
                return false;
            standingCount += bStanding ? 1 : 0;
        }
        if ( _turnOrder.hasCombatant( kMonsterCombatantID ) == false || _turnOrder.getCombatantCount() != standingCount + 1 )
            return false;
        const bool bToughnessInRange = 0 <= _monsterToughness && _monsterToughness <= _monster._toughness;
        if ( bToughnessInRange == false || _turnCount < 0 )
            return false;
        MatchResult expected = MatchResult::Ongoing;
        if ( _monsterToughness == 0 )
            expected = MatchResult::Win;
        else if ( standingCount == 0 )
            expected = MatchResult::Lose;
        return _state == expected;
    }

    void SurvivalHorrorEncounter::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 조사자 · 괴물 맷집 · 차례 수 · 전투 상태 · 난수 · 차례
        io.expect( _monster._id );
        if ( io.isReading() && io.isOk() )
            io.validate( hasValidCombatantIDs( _listInvestigator ) && isStateConsistent() );
    }

} // namespace sw
