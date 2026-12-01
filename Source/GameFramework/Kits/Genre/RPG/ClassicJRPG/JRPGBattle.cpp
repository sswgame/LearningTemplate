#include "pch.h"

#include "GameFramework/Kits/Genre/RPG/ClassicJRPG/JRPGBattle.h"

#include "Core/Foundation/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Reflection/TypeFqn.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/Kits/Genre/RPG/ClassicJRPG/JRPGParty.h"
#include "GameFramework/Runtime/Character/Input/TimingJudge.h"
#include "GameFramework/Runtime/Foundation/GameData/DepletingValue.h"

#include <utility>

namespace sw
{
    namespace
    {
        struct JRPGBattleInternal
        {
            static int32 applyVariance( int32 value, int32 minPermille, int32 maxPermille, GameRandom& random )
            {
                return static_cast<int32>( static_cast<int64>( value ) * random.nextInt( minPermille, maxPermille ) / constant::ratio::kPermille<int64> );
            }

            static int32 applyReduction( int32 damage, float32 reduction )
            {
                return static_cast<int32>( MathUtil::floor( static_cast<float32>( damage ) * MathUtil::clamp( 1.0f - reduction, 0.0f, 1.0f ) ) );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    JRPGBattle::JRPGBattle()
        : _listEnemy{}
        , _listCommand{}
        , _listDefending{}
        , _eventBuffer{}
        , _turnOrder{}
        , _random{}
        , _settings{}
        , _pCatalog{ nullptr }
        , _pJudge{ nullptr }
        , _pTimingInput{ nullptr }
        , _pParty{ nullptr }
        , _rewardExp{ 0 }
        , _rewardGold{ 0 }
        , _comboPoints{ 0 }
        , _round{ 0 }
        , _fleeAttempts{ 0 }
        , _result{ MatchResult::Ongoing }
    {
    }

    void JRPGBattle::initialize( const JRPGCatalog& catalog, const TimingJudge& judge, const JRPGBattleSettings& settings, uint32 seed )
    {
        _pCatalog = &catalog;
        _pJudge   = &judge;
        _settings = settings;
        _random.setSeed( seed );
        _turnOrder.initialize( TurnOrderMode::Rounds, GameRandom::deriveSeed( seed, 0x27d4eb2fu ) );
    }

    bool JRPGBattle::start( JRPGParty& party, const vector<hashed_string>& listEnemyID )
    {
        _pParty = &party;
        _listEnemy.clear();
        _eventBuffer.clear();
        _turnOrder.initialize( TurnOrderMode::Rounds, _random.nextUint() );
        _comboPoints                  = 0;
        _round                        = 0;
        _fleeAttempts                 = 0;
        _rewardExp                    = 0;
        _rewardGold                   = 0;
        _result                       = MatchResult::Ongoing;
        const bool bCannotStartBattle = _pCatalog == nullptr || party.countAlive() == 0;
        if ( bCannotStartBattle )
            return false;
        for ( const hashed_string& enemyID : listEnemyID )
        {
            const JRPGEnemyDef* pEnemy = _pCatalog->findEnemy( enemyID );
            if ( pEnemy == nullptr )
            {
                // 빼고 시작하면 오타 하나가 쉬운 전투가 된다.
                SW_LOG_ERROR_ID( "JRPGBattle.UnknownEnemy", "JRPGBattle: refused to start - unknown enemy '%#'", enemyID.c_str() );
                _listEnemy.clear();
                return false;
            }
            JRPGEnemyState state;
            state._enemyID = enemyID;
            state._hp      = pEnemy->_arrStat[static_cast<size_t>( JRPGStat::MaxHP )];
            _listEnemy.push_back( state );
        }
        _listCommand.assign( static_cast<size_t>( party.getMemberCount() ), JRPGCommand{} );
        _listDefending.assign( static_cast<size_t>( party.getMemberCount() ), 0 );
        return _listEnemy.empty() == false;
    }

    bool JRPGBattle::setCommand( int32 memberIndex, const JRPGCommand& command )
    {
        const bool bCannotSetCommand = isInProgress() == false || memberIndex < 0 || memberIndex >= _pParty->getMemberCount();
        if ( bCannotSetCommand )
            return false;
        const JRPGMember& member = _pParty->getMember( memberIndex );
        if ( member.isAlive() == false )
            return false;
        if ( command._kind == JRPGCommandKind::Spell )
        {
            const JRPGSpellDef* pSpell         = _pCatalog->findSpell( command._id );
            const bool          bSpellUnusable = pSpell == nullptr || _pParty->canUseSpell( memberIndex, command._id ) == false || member._mp < pSpell->_mpCost;
            if ( bSpellUnusable )
                return false;
            if ( _settings._bWuxia && member._inner < pSpell->_innerCost )
                return false;
            // 없는 멤버를 고르면 MP 만 쓰고 아무 일도 없다.
            const bool bNoAllyTarget = pSpell->_kind != JRPGSpellKind::Damage && pSpell->_target == JRPGTargetKind::One && ( command._target < 0 || command._target >= _pParty->getMemberCount() );
            if ( bNoAllyTarget )
                return false;
        }
        else if ( command._kind == JRPGCommandKind::Combo )
        {
            const JRPGComboDef* pCombo = _pCatalog->findCombo( command._id );
            if ( pCombo == nullptr || _comboPoints < pCombo->_points )
                return false;
            bool bParticipant = false;
            for ( const hashed_string& participantID : pCombo->_listMemberID )
            {
                const optional<int32> participant = _pParty->findMemberIndex( participantID );
                if ( participant.has_value() == false || _pParty->getMember( *participant ).isAlive() == false )
                    return false;
                bParticipant = bParticipant || *participant == memberIndex;
            }
            if ( bParticipant == false )
                return false;
        }
        _listCommand[static_cast<size_t>( memberIndex )] = command;
        return true;
    }

    bool JRPGBattle::isInProgress() const
    {
        return _result == MatchResult::Ongoing && _pParty != nullptr && _pCatalog != nullptr && _listEnemy.empty() == false &&
               static_cast<int32>( _listCommand.size() ) == _pParty->getMemberCount();
    }

    void JRPGBattle::resolveRound()
    {
        if ( isInProgress() == false )
            return;
        ++_round;

        // 합동기는 참여 멤버의 이번 라운드 행동을 함께 쓴다.
        for ( size_t memberIndex = 0; memberIndex < _listCommand.size(); ++memberIndex )
        {
            if ( _listCommand[memberIndex]._kind != JRPGCommandKind::Combo )
                continue;
            const JRPGComboDef* pCombo = _pCatalog->findCombo( _listCommand[memberIndex]._id );
            if ( pCombo == nullptr )
                continue;
            for ( const hashed_string& participantID : pCombo->_listMemberID )
            {
                const optional<int32> participant = _pParty->findMemberIndex( participantID );
                if ( participant.has_value() && static_cast<size_t>( *participant ) != memberIndex )
                    _listCommand[static_cast<size_t>( *participant )] = JRPGCommand{};
            }
        }
        for ( size_t memberIndex = 0; memberIndex < _listCommand.size(); ++memberIndex )
        {
            _listDefending[memberIndex] = _listCommand[memberIndex]._kind == JRPGCommandKind::Defend ? SW_TRUE : SW_FALSE;
        }

        syncCombatant();
        _turnOrder.restartRound();
        const int32 roundBefore = _turnOrder.getRound();
        while ( _result == MatchResult::Ongoing )
        {
            const optional<int32> combatant = _turnOrder.next();
            if ( combatant.has_value() == false || _turnOrder.getRound() != roundBefore + 1 )
                break; // 이번 라운드의 차례가 다 돌았다(남은 큐는 다음 라운드의 restartRound 가 버린다)
            if ( *combatant >= kEnemyCombatantBase )
                executeEnemy( *combatant - kEnemyCombatantBase );
            else
                executeMember( *combatant );
            finishIfDecided();
        }
        for ( size_t memberIndex = 0; memberIndex < _listCommand.size(); ++memberIndex )
        {
            _listCommand[memberIndex]   = JRPGCommand{};
            _listDefending[memberIndex] = SW_FALSE;
        }
    }

    bool JRPGBattle::tryFlee()
    {
        if ( isInProgress() == false )
            return false;
        const float32 chance = computeFleeChance();
        ++_fleeAttempts;
        if ( _random.nextFloat() < chance )
        {
            pushEvent( JRPGBattleEvent::Kind::Fled, kJRPGPartyTeam, nullopt, nullopt, _fleeAttempts );
            _result = MatchResult::Fled;
            return true;
        }
        pushEvent( JRPGBattleEvent::Kind::FleeFailed, kJRPGPartyTeam, nullopt, nullopt, _fleeAttempts );
        for ( JRPGCommand& command : _listCommand )
        {
            command = JRPGCommand{};
        }
        resolveRound();
        return false;
    }

    float32 JRPGBattle::computeFleeChance() const
    {
        if ( _pParty == nullptr || _pCatalog == nullptr )
            return 0.0f;
        float32 enemyAgility = 0.0f;
        int32   enemyCount   = 0;
        for ( const JRPGEnemyState& enemy : _listEnemy )
        {
            const JRPGEnemyDef* pEnemy = _pCatalog->findEnemy( enemy._enemyID );
            if ( enemy.isAlive() == false || pEnemy == nullptr )
                continue;
            if ( pEnemy->_bBoss )
                return 0.0f;
            enemyAgility += static_cast<float32>( pEnemy->_arrStat[static_cast<size_t>( JRPGStat::Agility )] );
            ++enemyCount;
        }
        float32 partyAgility = 0.0f;
        int32   partyCount   = 0;
        for ( int32 memberIndex = 0; memberIndex < _pParty->getMemberCount(); ++memberIndex )
        {
            const JRPGMember& member = _pParty->getMember( memberIndex );
            if ( member.isAlive() == false )
                continue;
            partyAgility += static_cast<float32>( member.getStat( JRPGStat::Agility ) );
            ++partyCount;
        }
        const float32 averageGap = ( partyCount > 0 ? partyAgility / static_cast<float32>( partyCount ) : 0.0f ) -
                                   ( enemyCount > 0 ? enemyAgility / static_cast<float32>( enemyCount ) : 0.0f );
        const float32 chance = _settings._fleeBase + averageGap * _settings._fleePerAgility + static_cast<float32>( _fleeAttempts ) * _settings._fleePerAttempt;
        return MathUtil::clamp( chance, _settings._fleeChanceMin, _settings._fleeChanceMax );
    }

    int32 JRPGBattle::computePhysicalDamage( const JRPGBattleSettings& settings, int32 attack, int32 defense, GameRandom& random )
    {
        const int32 base = attack / 2 - defense / 4;
        if ( base < 1 )
            return random.nextInt( 0, 1 );
        return MathUtil::max( 1, JRPGBattleInternal::applyVariance( base, settings._physicalVarianceMin, settings._physicalVarianceMax, random ) );
    }

    void JRPGBattle::syncCombatant()
    {
        for ( int32 memberIndex = 0; memberIndex < _pParty->getMemberCount(); ++memberIndex )
        {
            const JRPGMember& member = _pParty->getMember( memberIndex );
            if ( member.isAlive() == false )
            {
                _turnOrder.removeCombatant( memberIndex );
                continue;
            }
            const float32 agility = static_cast<float32>( member.getStat( JRPGStat::Agility ) );
            _turnOrder.addCombatant( memberIndex, agility );
            _turnOrder.setSpeed( memberIndex, agility );
            _turnOrder.setPriority( memberIndex, _listDefending[static_cast<size_t>( memberIndex )] != SW_FALSE ? kDefendPriority : 0 );
        }
        for ( int32 enemyIndex = 0; enemyIndex < static_cast<int32>( _listEnemy.size() ); ++enemyIndex )
        {
            const int32 combatant = kEnemyCombatantBase + enemyIndex;
            if ( _listEnemy[static_cast<size_t>( enemyIndex )].isAlive() == false )
            {
                _turnOrder.removeCombatant( combatant );
                continue;
            }
            const JRPGEnemyDef* pEnemy  = _pCatalog->findEnemy( _listEnemy[static_cast<size_t>( enemyIndex )]._enemyID );
            const float32       agility = pEnemy != nullptr ? static_cast<float32>( pEnemy->_arrStat[static_cast<size_t>( JRPGStat::Agility )] ) : 1.0f;
            _turnOrder.addCombatant( combatant, agility );
            _turnOrder.setSpeed( combatant, agility );
            _turnOrder.setPriority( combatant, 0 );
        }
    }

    void JRPGBattle::executeMember( int32 memberIndex )
    {
        const bool bCannotExecuteMember = memberIndex < 0 || memberIndex >= static_cast<int32>( _listCommand.size() ) || _pParty->getMember( memberIndex ).isAlive() == false;
        if ( bCannotExecuteMember )
            return;
        const JRPGCommand command = _listCommand[static_cast<size_t>( memberIndex )];
        switch ( command._kind )
        {
            case JRPGCommandKind::None:
            {
                return;
            }
            case JRPGCommandKind::Attack:
            {
                executeAttack( memberIndex, command._target );
                return;
            }
            case JRPGCommandKind::Spell:
            {
                executeSpell( memberIndex, command );
                return;
            }
            case JRPGCommandKind::Combo:
            {
                executeCombo( memberIndex, command );
                return;
            }
            case JRPGCommandKind::Defend:
            {
                pushEvent( JRPGBattleEvent::Kind::Defending, kJRPGPartyTeam, memberIndex, memberIndex );
                return;
            }
        }
    }

    void JRPGBattle::executeAttack( int32 memberIndex, int32 enemyIndex )
    {
        const optional<int32> foundTarget = findLivingEnemy( enemyIndex );
        if ( foundTarget.has_value() == false )
            return;
        const int32           target  = *foundTarget;
        const JRPGMember&     member  = _pParty->getMember( memberIndex );
        const JRPGClassDef*   pClass  = _pCatalog->findClass( member._classID );
        const JRPGEnemyDef*   pEnemy  = _pCatalog->findEnemy( _listEnemy[static_cast<size_t>( target )]._enemyID );
        const int32           defense = pEnemy != nullptr ? pEnemy->_arrStat[static_cast<size_t>( JRPGStat::Vitality )] / 2 : 0;
        vector<hashed_string> listType;
        if ( pClass != nullptr && pClass->_attackType.empty() == false )
            listType.push_back( pClass->_attackType );

        pushEvent( JRPGBattleEvent::Kind::Attack, kJRPGPartyTeam, memberIndex, target );
        const int32 damage = computePhysicalDamage( _settings, _pParty->computeAttack( memberIndex ), defense, _random );
        hitEnemy( memberIndex, target, damage, listType );
        addComboPoints( _settings._comboPerHit );
        addInner( memberIndex, _settings._innerPerAttack );

        // 타이밍 공격(씨 오브 스타즈)이다. 맞으면 추가 타격이 하나 들어가고, 추가 타격도 잠금을 깨며 콤보 포인트를 준다.
        if ( isTimed( JRPGTimingKind::Attack, memberIndex ) && _listEnemy[static_cast<size_t>( target )].isAlive() )
        {
            pushEvent( JRPGBattleEvent::Kind::TimedHit, kJRPGPartyTeam, memberIndex, target );
            hitEnemy( memberIndex, target, MathUtil::max( 1, JRPGBattleInternal::applyReduction( damage, 1.0f - _settings._timedHitBonus ) ), listType );
            addComboPoints( _settings._comboPerHit );
            addInner( memberIndex, _settings._innerPerAttack );
        }
    }

    void JRPGBattle::executeSpell( int32 memberIndex, const JRPGCommand& command )
    {
        const JRPGSpellDef* pSpell = _pCatalog->findSpell( command._id );
        JRPGMember&         member = _pParty->getMember( memberIndex );
        if ( pSpell == nullptr || _pParty->canUseSpell( memberIndex, command._id ) == false )
        {
            pushEvent( JRPGBattleEvent::Kind::CannotUse, kJRPGPartyTeam, memberIndex, command._target, 0, command._id );
            return;
        }
        if ( member._mp < pSpell->_mpCost )
        {
            pushEvent( JRPGBattleEvent::Kind::NotEnoughMP, kJRPGPartyTeam, memberIndex, command._target, 0, command._id );
            return;
        }
        const bool bUsesInner = _settings._bWuxia && pSpell->_innerCost > 0;
        if ( bUsesInner && member._inner < pSpell->_innerCost )
        {
            pushEvent( JRPGBattleEvent::Kind::NotEnoughInner, kJRPGPartyTeam, memberIndex, command._target, 0, command._id );
            return;
        }
        member._mp -= pSpell->_mpCost;
        if ( bUsesInner )
            member._inner -= pSpell->_innerCost;
        pushEvent( JRPGBattleEvent::Kind::SpellCast, kJRPGPartyTeam, memberIndex, command._target, 0, command._id );

        if ( pSpell->_kind == JRPGSpellKind::Damage )
        {
            // 주문은 지능으로, 초식(비급)은 힘으로 위력이 커진다.
            const bool            bTechnique = pSpell->_manualID.empty() == false;
            const int32           scale      = bTechnique ? _pParty->computeAttack( memberIndex ) : member.getStat( JRPGStat::Intellect );
            const int32           base       = pSpell->_power * ( constant::ratio::kPercent<int32> + scale ) / constant::ratio::kPercent<int32>;
            vector<hashed_string> listType;
            if ( pSpell->_damageType.empty() == false )
                listType.push_back( pSpell->_damageType );
            if ( pSpell->_target == JRPGTargetKind::All )
            {
                for ( int32 enemyIndex = 0; enemyIndex < static_cast<int32>( _listEnemy.size() ); ++enemyIndex )
                {
                    if ( _listEnemy[static_cast<size_t>( enemyIndex )].isAlive() )
                        hitEnemy( memberIndex, enemyIndex, JRPGBattleInternal::applyVariance( base, _settings._skillVarianceMin, _settings._skillVarianceMax, _random ), listType );
                }
            }
            else
            {
                const optional<int32> target = findLivingEnemy( command._target );
                if ( target.has_value() )
                    hitEnemy( memberIndex, *target, JRPGBattleInternal::applyVariance( base, _settings._skillVarianceMin, _settings._skillVarianceMax, _random ), listType );
            }
        }
        else
        {
            const int32 firstTarget = pSpell->_target == JRPGTargetKind::All ? 0 : command._target;
            const int32 lastTarget  = pSpell->_target == JRPGTargetKind::All ? _pParty->getMemberCount() - 1 : command._target;
            for ( int32 target = firstTarget; target <= lastTarget; ++target )
            {
                if ( target < 0 || target >= _pParty->getMemberCount() )
                    continue;
                JRPGMember& ally = _pParty->getMember( target );
                if ( pSpell->_kind == JRPGSpellKind::Heal && ally.isAlive() )
                {
                    const int32 before = ally._hp;
                    ally._hp           = MathUtil::min( ally.getStat( JRPGStat::MaxHP ), ally._hp + pSpell->_power + member.getStat( JRPGStat::Intellect ) / 2 );
                    pushEvent( JRPGBattleEvent::Kind::Healed, kJRPGPartyTeam, memberIndex, target, ally._hp - before, pSpell->_id );
                }
                else if ( pSpell->_kind == JRPGSpellKind::Revive && ally.isAlive() == false )
                {
                    ally._hp = MathUtil::max( 1, ally.getStat( JRPGStat::MaxHP ) / 2 );
                    pushEvent( JRPGBattleEvent::Kind::Revived, kJRPGPartyTeam, memberIndex, target, ally._hp, pSpell->_id );
                }
            }
        }

        // 초식은 하는 일과 상관없이 쓸 때마다 숙련이 오른다.
        if ( pSpell->_manualID.empty() == false && pSpell->_proficiencyGain > 0 )
        {
            _pParty->addProficiency( memberIndex, pSpell->_manualID, pSpell->_proficiencyGain );
            pushEvent( JRPGBattleEvent::Kind::ProficiencyGained, kJRPGPartyTeam, memberIndex, nullopt, pSpell->_proficiencyGain, pSpell->_manualID );
        }
    }

    void JRPGBattle::executeCombo( int32 memberIndex, const JRPGCommand& command )
    {
        const JRPGComboDef* pCombo = _pCatalog->findCombo( command._id );
        if ( pCombo == nullptr || _comboPoints < pCombo->_points )
        {
            pushEvent( JRPGBattleEvent::Kind::CannotUse, kJRPGPartyTeam, memberIndex, command._target, 0, command._id );
            return;
        }
        int32 attackSum = 0;
        for ( const hashed_string& participantID : pCombo->_listMemberID )
        {
            const optional<int32> foundParticipant = _pParty->findMemberIndex( participantID );
            if ( foundParticipant.has_value() == false || _pParty->getMember( *foundParticipant ).isAlive() == false )
            {
                pushEvent( JRPGBattleEvent::Kind::CannotUse, kJRPGPartyTeam, memberIndex, command._target, 0, command._id );
                return;
            }
            const int32 participant = *foundParticipant;
            attackSum += _pParty->computeAttack( participant );
        }
        _comboPoints -= pCombo->_points;
        pushEvent( JRPGBattleEvent::Kind::ComboUsed, kJRPGPartyTeam, memberIndex, command._target, _comboPoints, command._id );
        const int32 base = pCombo->_power + attackSum / 2;
        if ( pCombo->_target == JRPGTargetKind::All )
        {
            for ( int32 enemyIndex = 0; enemyIndex < static_cast<int32>( _listEnemy.size() ); ++enemyIndex )
            {
                if ( _listEnemy[static_cast<size_t>( enemyIndex )].isAlive() )
                    hitEnemy( memberIndex, enemyIndex, JRPGBattleInternal::applyVariance( base, _settings._skillVarianceMin, _settings._skillVarianceMax, _random ), pCombo->_listDamageType );
            }
            return;
        }
        const optional<int32> target = findLivingEnemy( command._target );
        if ( target.has_value() )
            hitEnemy( memberIndex, *target, JRPGBattleInternal::applyVariance( base, _settings._skillVarianceMin, _settings._skillVarianceMax, _random ), pCombo->_listDamageType );
    }

    void JRPGBattle::executeEnemy( int32 enemyIndex )
    {
        if ( enemyIndex < 0 || enemyIndex >= static_cast<int32>( _listEnemy.size() ) )
            return;
        JRPGEnemyState&     enemy  = _listEnemy[static_cast<size_t>( enemyIndex )];
        const JRPGEnemyDef* pEnemy = _pCatalog->findEnemy( enemy._enemyID );
        if ( enemy.isAlive() == false || pEnemy == nullptr )
            return;
        ++enemy._turnsTaken;

        if ( enemy.isCasting() )
        {
            if ( --enemy._castTurnsLeft > 0 )
                return; // 아직 시전 중이다
            const JRPGSpellDef* pSpell    = _pCatalog->findSpell( pEnemy->_castSpellID );
            const int32         remaining = static_cast<int32>( enemy._listLock.size() );
            const int32         basePower = pSpell != nullptr ? pSpell->_power : 0;
            const int32         power     = basePower * ( remaining + 1 ) / ( enemy._lockTotal + 1 );
            enemy._listLock.clear();
            pushEvent( JRPGBattleEvent::Kind::CastReleased, kJRPGEnemyTeam, enemyIndex, nullopt, power, pEnemy->_castSpellID );
            const int32 scaled = power * ( constant::ratio::kPercent<int32> + pEnemy->_arrStat[static_cast<size_t>( JRPGStat::Intellect )] ) / constant::ratio::kPercent<int32>;
            for ( int32 memberIndex = 0; memberIndex < _pParty->getMemberCount(); ++memberIndex )
            {
                if ( _pParty->getMember( memberIndex ).isAlive() )
                    hitMember( enemyIndex, memberIndex, JRPGBattleInternal::applyVariance( scaled, _settings._skillVarianceMin, _settings._skillVarianceMax, _random ) );
            }
            return;
        }

        if ( pEnemy->_castSpellID.empty() == false && enemy._turnsTaken % pEnemy->_castEvery == 0 )
        {
            enemy._castTurnsLeft = pEnemy->_castTurns;
            enemy._listLock      = pEnemy->_listLock;
            enemy._lockTotal     = static_cast<int32>( enemy._listLock.size() );
            pushEvent( JRPGBattleEvent::Kind::CastStarted, kJRPGEnemyTeam, enemyIndex, nullopt, enemy._lockTotal, pEnemy->_castSpellID );
            return;
        }

        // 살아 있는 멤버 중 하나를 시드 난수로 고른다.
        vector<int32> listAlive;
        for ( int32 memberIndex = 0; memberIndex < _pParty->getMemberCount(); ++memberIndex )
        {
            if ( _pParty->getMember( memberIndex ).isAlive() )
                listAlive.push_back( memberIndex );
        }
        if ( listAlive.empty() )
            return;
        const int32 target = listAlive[static_cast<size_t>( _random.nextInt( 0, static_cast<int32>( listAlive.size() ) - 1 ) )];
        pushEvent( JRPGBattleEvent::Kind::Attack, kJRPGEnemyTeam, enemyIndex, target );
        hitMember( enemyIndex, target, computePhysicalDamage( _settings, pEnemy->_arrStat[static_cast<size_t>( JRPGStat::Strength )], _pParty->computeDefense( target ), _random ) );
    }

    void JRPGBattle::hitEnemy( int32 memberIndex, int32 enemyIndex, int32 damage, const vector<hashed_string>& listDamageType )
    {
        JRPGEnemyState&     enemy  = _listEnemy[static_cast<size_t>( enemyIndex )];
        const JRPGEnemyDef* pEnemy = _pCatalog->findEnemy( enemy._enemyID );
        if ( enemy.isAlive() == false )
            return;
        bool bWeak = false;
        if ( pEnemy != nullptr )
        {
            for ( const hashed_string& type : listDamageType )
            {
                for ( const hashed_string& weakness : pEnemy->_listWeakness )
                {
                    bWeak = bWeak || type == weakness;
                }
            }
        }
        const int32 dealt = DepletingValue::take( enemy._hp, bWeak ? static_cast<int32>( static_cast<float32>( damage ) * _settings._weaknessMultiplier ) : damage )._taken;
        pushEvent( JRPGBattleEvent::Kind::Damage, kJRPGPartyTeam, memberIndex, enemyIndex, dealt );

        // 잠금은 한 타의 유형 하나마다 같은 유형의 잠금을 하나 깬다. 다 깨면 시전이 취소된다.
        if ( enemy.isCasting() && enemy._listLock.empty() == false )
        {
            for ( const hashed_string& type : listDamageType )
            {
                for ( size_t lockIndex = 0; lockIndex < enemy._listLock.size(); ++lockIndex )
                {
                    if ( enemy._listLock[lockIndex] != type )
                        continue;
                    enemy._listLock.erase( enemy._listLock.begin() + static_cast<ptrdiff_t>( lockIndex ) );
                    pushEvent( JRPGBattleEvent::Kind::LockBroken, kJRPGPartyTeam, memberIndex, enemyIndex, static_cast<int32>( enemy._listLock.size() ), type );
                    break;
                }
            }
            if ( enemy._listLock.empty() )
            {
                enemy._castTurnsLeft = 0;
                pushEvent( JRPGBattleEvent::Kind::CastCancelled, kJRPGPartyTeam, memberIndex, enemyIndex, 0, pEnemy != nullptr ? pEnemy->_castSpellID : hashed_string{} );
            }
        }
        if ( enemy.isAlive() == false )
        {
            enemy._castTurnsLeft = 0;
            enemy._listLock.clear();
            _turnOrder.removeCombatant( kEnemyCombatantBase + enemyIndex );
            pushEvent( JRPGBattleEvent::Kind::Defeated, kJRPGPartyTeam, memberIndex, enemyIndex, 0, enemy._enemyID );
        }
    }

    void JRPGBattle::hitMember( int32 enemyIndex, int32 memberIndex, int32 damage )
    {
        JRPGMember& member = _pParty->getMember( memberIndex );
        if ( member.isAlive() == false )
            return;
        int32 reduced = damage;
        if ( _listDefending[static_cast<size_t>( memberIndex )] != SW_FALSE )
            reduced = JRPGBattleInternal::applyReduction( reduced, _settings._defendReduction );
        if ( isTimed( JRPGTimingKind::Block, memberIndex ) )
        {
            pushEvent( JRPGBattleEvent::Kind::TimedBlock, kJRPGEnemyTeam, enemyIndex, memberIndex );
            reduced = JRPGBattleInternal::applyReduction( reduced, _settings._timedBlockReduction );
        }
        const int32 dealt = DepletingValue::take( member._hp, reduced )._taken;
        pushEvent( JRPGBattleEvent::Kind::Damage, kJRPGEnemyTeam, enemyIndex, memberIndex, dealt );
        if ( member.isAlive() == false )
        {
            _turnOrder.removeCombatant( memberIndex );
            pushEvent( JRPGBattleEvent::Kind::Defeated, kJRPGEnemyTeam, enemyIndex, memberIndex, 0, member._id );
            return; // 쓰러지는 타격에는 내공이 차지 않는다
        }
        addInner( memberIndex, _settings._innerPerHitTaken );
    }

    void JRPGBattle::addComboPoints( int32 amount )
    {
        if ( amount <= 0 )
            return;
        _comboPoints = MathUtil::min( _settings._comboMax, _comboPoints + amount );
        pushEvent( JRPGBattleEvent::Kind::ComboPoints, kJRPGPartyTeam, nullopt, nullopt, _comboPoints );
    }

    void JRPGBattle::addInner( int32 memberIndex, int32 amount )
    {
        if ( _settings._bWuxia == false || amount <= 0 )
            return;
        JRPGMember& member = _pParty->getMember( memberIndex );
        member._inner      = MathUtil::min( JRPGParty::kInnerMax, member._inner + amount );
    }

    bool JRPGBattle::isTimed( JRPGTimingKind kind, int32 memberIndex ) const
    {
        float32    offset       = 0.0f;
        const bool bNoTimingHit = _pTimingInput == nullptr || _pTimingInput->findPressOffset( kind, memberIndex, offset ) == false;
        if ( bNoTimingHit )
            return false;
        return _pJudge->judge( 0.0f, offset ).isHit();
    }

    optional<int32> JRPGBattle::findLivingEnemy( int32 preferred ) const
    {
        const bool bPreferredEnemyAlive = preferred >= 0 && preferred < static_cast<int32>( _listEnemy.size() ) && _listEnemy[static_cast<size_t>( preferred )].isAlive();
        if ( bPreferredEnemyAlive )
            return preferred;
        for ( int32 enemyIndex = 0; enemyIndex < static_cast<int32>( _listEnemy.size() ); ++enemyIndex )
        {
            if ( _listEnemy[static_cast<size_t>( enemyIndex )].isAlive() )
                return enemyIndex;
        }
        return nullopt;
    }

    void JRPGBattle::finishIfDecided()
    {
        if ( _result != MatchResult::Ongoing )
            return;
        if ( _pParty->countAlive() == 0 )
        {
            _result = MatchResult::Lose;
            return;
        }
        if ( findLivingEnemy( 0 ).has_value() )
            return;
        for ( const JRPGEnemyState& enemy : _listEnemy )
        {
            const JRPGEnemyDef* pEnemy = _pCatalog->findEnemy( enemy._enemyID );
            if ( pEnemy == nullptr )
                continue;
            _rewardExp += pEnemy->_exp;
            _rewardGold += pEnemy->_gold;
        }
        _result = MatchResult::Win;
        (void)_pParty->distributeRewards( _rewardExp, _rewardGold ); // 멤버의 몫은 파티가 알린다(`ExpGained`)
    }

    void JRPGBattle::pushEvent( JRPGBattleEvent::Kind kind, int32 combatantTeam, optional<int32> combatant, optional<int32> target, int32 value, const hashed_string& id )
    {
        JRPGBattleEvent event;
        event._kind          = kind;
        event._combatantTeam = combatantTeam;
        event._combatant     = std::move( combatant );
        event._target        = std::move( target );
        event._value         = value;
        event._id            = id;
        _eventBuffer.push( event );
    }

    void JRPGBattle::pollEvents( vector<JRPGBattleEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    void JRPGBattle::serializeState( StateIO& io )
    {
        if ( io.check( _pCatalog != nullptr ) == false )
            return;
        io.reflected( *this );
        io.value( _turnOrder ); // 리플렉션 밖 값 — 턴 순서 · 난수는 손 코덱이 있다
        io.value( _random );
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 카탈로그 · 파티 · 칸 사이 검사만 손으로 — 칸마다의 범위는 `PROPERTY( Min · Max )` 가 지킨다
        const size_t memberCount = _pParty != nullptr ? static_cast<size_t>( _pParty->getMemberCount() ) : 0;
        if ( io.check( _listCommand.size() == memberCount && _listDefending.size() == memberCount && _comboPoints <= _settings._comboMax ) == false )
            return;
        for ( const JRPGEnemyState& enemy : _listEnemy )
        {
            io.check( isEnemyStateValid( enemy ) ); // 모르는 적도 거절한다
        }
        for ( const JRPGCommand& command : _listCommand )
        {
            io.check( isCommandStateValid( command ) );
        }
        _eventBuffer.clear();
    }

    bool JRPGBattle::isEnemyStateValid( const JRPGEnemyState& enemy ) const
    {
        const JRPGEnemyDef* pEnemy = _pCatalog->findEnemy( enemy._enemyID );
        if ( pEnemy == nullptr )
            return false;
        // 잠금 전체가 음수이면 시전을 터뜨릴 때 0 으로 나눈다(`_lockTotal + 1`). 시전 중이 아니면 남은 잠금이 없다(터뜨리기 · 취소 · 쓰러짐이 모두 비운다).
        const int32 lockCount = static_cast<int32>( enemy._listLock.size() );
        const int32 lockLimit = static_cast<int32>( pEnemy->_listLock.size() );
        return 0 <= enemy._hp && enemy._hp <= pEnemy->_arrStat[static_cast<size_t>( JRPGStat::MaxHP )] && 0 <= enemy._castTurnsLeft && enemy._castTurnsLeft <= pEnemy->_castTurns &&
               lockCount <= enemy._lockTotal && enemy._lockTotal <= lockLimit && ( lockCount == 0 || enemy.isCasting() ) && 0 <= enemy._turnsTaken;
    }

    bool JRPGBattle::isCommandStateValid( const JRPGCommand& command ) const
    {
        if ( command._kind == JRPGCommandKind::Spell )
            return _pCatalog->findSpell( command._id ) != nullptr;
        if ( command._kind == JRPGCommandKind::Combo )
            return _pCatalog->findCombo( command._id ) != nullptr;
        return true;
    }

} // namespace sw

namespace sw
{
    JRPGEncounterWalker::JRPGEncounterWalker()
        : _random{}
        , _pCatalog{ nullptr }
        , _counter{}
    {
    }

    void JRPGEncounterWalker::initialize( const JRPGCatalog& catalog, uint32 seed )
    {
        _pCatalog = &catalog;
        _random.setSeed( seed );
        _counter.reset();
    }

    const JRPGEncounterGroup* JRPGEncounterWalker::step( const hashed_string& areaID )
    {
        _counter.advance();
        const JRPGAreaDef* pArea = _pCatalog != nullptr ? _pCatalog->findArea( areaID ) : nullptr;
        if ( pArea == nullptr || pArea->_listGroup.empty() )
            return nullptr;
        // 판정은 기반 걸음 조우 규칙(확률 + 유예)이다. 걸음마다 난수를 하나 쓰고, 유예 중에는 쓰지 않는다.
        StepEncounterRule rule;
        rule._mode       = StepEncounterMode::Chance;
        rule._rate       = pArea->_rate;
        rule._graceSteps = pArea->_graceSteps;
        if ( _counter.roll( rule, &_random ) == false )
            return nullptr;

        const optional<int32> groupIndex = _random.pickWeightedIndex( pArea->_listGroup, []( const JRPGEncounterGroup& group )
        { return group._weight; } );
        if ( groupIndex.has_value() == false )
            return nullptr;
        _counter.markEncounter();
        return pArea->_listGroup.data() + *groupIndex;
    }

    void JRPGEncounterWalker::serializeState( StateIO& io )
    {
        int32 stepsSinceEncounter = _counter.getStepsSinceEncounter();
        int32 totalSteps          = _counter.getTotalSteps();
        io.value( _random );
        io.value( stepsSinceEncounter );
        io.value( totalSteps );
        if ( io.isReading() && io.isOk() )
        {
            io.check( _counter.restore( stepsSinceEncounter, totalSteps ) );
        }
    }

} // namespace sw
