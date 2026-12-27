#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGBattle.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGParty.h"
#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"
#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"
#include "Game/Framework/Runtime/Gameplay/Defense/DefenseState.h"

#include "Foundation/Reflection/ReflectTypeName.h"

#include <utility>

namespace sw
{
    namespace
    {
        struct JRPGBattleInternal
        {
            static constexpr uint32 kTurnOrderSeedSalt = 0x27d4eb2fu; ///< 차례 정하기 난수 갈래를 가르는 값

            static int32 applyVariance( int32 value, int32 minPermille, int32 maxPermille, DeterministicRandom32& random )
            {
                return static_cast<int32>( static_cast<int64>( value ) * random.nextInt( minPermille, maxPermille ) / constant::ratio::kPermille<int64> );
            }

            static int32 applyReduction( int32 damage, float32 reduction )
            {
                return MathUtil::roundToIntClamped<int32>( MathUtil::floor( static_cast<float32>( damage ) * MathUtil::clamp( 1.0f - reduction, 0.0f, 1.0f ) ) );
            }
        };
    } // namespace

    JRPGBattle::JRPGBattle( const JRPGCatalog& catalog, const ElementChart& chart, const TimingJudge& judge, const JRPGBattleRules& settings, uint32 seed )
        : _eventBuffer{}
        , _settings{ settings }
        , _pCatalog{ &catalog }
        , _pChart{ &chart }
        , _pJudge{ &judge }
        , _pTimingInput{ nullptr }
        , _pParty{ nullptr }
    {
        _random.setSeed( seed );
        _turnOrder.initialize( TurnOrderMode::Rounds, DeterministicRandom32::deriveSeed( seed, JRPGBattleInternal::kTurnOrderSeedSalt ) );
    }

    bool JRPGBattle::start( JRPGParty& party, const vector<hashed_string>& listEnemyID )
    {
        _pParty = &party;
        _listEnemy.clear();
        _eventBuffer.clear();
        _turnOrder.initialize( TurnOrderMode::Rounds, _random.nextUint() );
        _comboPoints  = 0;
        _round        = 0;
        _fleeAttempts = 0;
        _rewardExp    = 0;
        _rewardGold   = 0;
        _result       = MatchResult::Ongoing;
        if ( party.countAlive() == 0 )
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
            for ( const hashed_string& element : pEnemy->_listElement )
            {
                if ( _pChart->hasElement( element ) )
                    continue;
                SW_LOG_ERROR_ID( "JRPGBattle.UnknownElement", "JRPGBattle: refused to start - enemy '%#' has element '%#' the chart does not declare", enemyID.c_str(), element.c_str() );
                _listEnemy.clear();
                return false;
            }
            JRPGEnemyState state;
            state._enemyID = enemyID;
            state._hp      = pEnemy->_stats._maxHP;
            state._shield  = pEnemy->_shield;
            _listEnemy.push_back( state );
        }
        _listCommand.assign( static_cast<size_t>( party.getMemberCount() ), JRPGCommand{} );
        _listDefending.assign( static_cast<size_t>( party.getMemberCount() ), 0 );
        _listBoostPoint.assign( static_cast<size_t>( party.getMemberCount() ), _settings._boostMax > 0 ? 1 : 0 );
        _listGauge.assign( static_cast<size_t>( party.getMemberCount() ), 0 );
        _listResource.assign( static_cast<size_t>( party.getMemberCount() ), 0 );
        for ( int32 memberIndex = 0; _settings._boostMax > 0 && memberIndex < party.getMemberCount(); ++memberIndex )
        {
            addBoostPoint( memberIndex, static_cast<int32>( party.sumPassive( memberIndex, JRPGPassiveEffect::BoostStart ) ) );
        }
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
        const int32 point         = _listBoostPoint[static_cast<size_t>( memberIndex )];
        const bool  bBoostInRange = 0 <= command._boost && command._boost <= MathUtil::min( _settings._boostMax, point );
        const bool  bBoostable    = command._kind == JRPGCommandKind::Attack || command._kind == JRPGCommandKind::Spell;
        const bool  bBoostRefused = command._boost != 0 && bBoostable == false;
        if ( bBoostInRange == false || bBoostRefused )
            return false;
        const bool bNoShotPoint = _settings._boostMax == 0 || point < 1;
        if ( command._kind == JRPGCommandKind::Shot && bNoShotPoint )
            return false;
        if ( command._kind == JRPGCommandKind::Spell )
        {
            const JRPGSpellDef* pSpell         = _pCatalog->findSpell( command._id );
            const bool          bSpellUnusable = pSpell == nullptr || _pParty->canUseSpell( memberIndex, command._id ) == false || member._mp < pSpell->_mpCost;
            if ( bSpellUnusable )
                return false;
            if ( _settings._bWuxia && member._inner < pSpell->_innerCost )
                return false;
            if ( getResource( memberIndex ) < pSpell->_resourceCost )
                return false;
            // 부스트는 위력이 있는 피해 주문에만 건다 — 회복 · 부활에 걸면 점수만 묶인다.
            const bool bBoostUnusable = command._boost > 0 && pSpell->_kind != JRPGSpellKind::Damage;
            if ( bBoostUnusable )
                return false;
            // 없는 멤버를 고르면 MP 만 쓰고 아무 일도 없다.
            const bool bNoAllyTarget = pSpell->_kind != JRPGSpellKind::Damage && pSpell->_target == JRPGTargetKind::One && ( command._target < 0 || command._target >= _pParty->getMemberCount() );
            if ( bNoAllyTarget )
                return false;
        }
        else if ( command._kind == JRPGCommandKind::Combo )
        {
            const JRPGComboDef* pCombo = _pCatalog->findCombo( command._id );
            vector<int32>       listParticipant;
            const bool          bAffordable = pCombo != nullptr && _comboPoints >= pCombo->_points;
            if ( bAffordable == false || collectLivingParticipants( *pCombo, listParticipant ) == false )
                return false;
            if ( VectorUtil::contains( listParticipant, memberIndex ) == false )
                return false;
        }
        _listCommand[static_cast<size_t>( memberIndex )] = command;
        return true;
    }

    bool JRPGBattle::isInProgress() const
    {
        return _result == MatchResult::Ongoing && _pParty != nullptr && _listEnemy.empty() == false &&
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
            {
                executeEnemy( *combatant - kEnemyCombatantBase );
            }
            else
            {
                const vector<int32> listBroken = collectBrokenEnemies();
                executeMember( *combatant );
                executeFollowUp( *combatant, listBroken );
            }
            finishIfDecided();
        }
        for ( size_t memberIndex = 0; memberIndex < _listCommand.size(); ++memberIndex )
        {
            // 점수를 쓴 라운드에는 새 점수가 쌓이지 않는다(옥토패스).
            const bool bSpent = _listCommand[memberIndex]._boost > 0 || _listCommand[memberIndex]._kind == JRPGCommandKind::Shot;
            if ( bSpent == false && _settings._boostMax > 0 )
                addBoostPoint( static_cast<int32>( memberIndex ), 1 );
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
        if ( _pParty == nullptr )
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
            enemyAgility += static_cast<float32>( pEnemy->_stats._agility );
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
        const float32 chance     = _settings._fleeBase + averageGap * _settings._fleePerAgility + static_cast<float32>( _fleeAttempts ) * _settings._fleePerAttempt;
        return MathUtil::clamp( chance, _settings._fleeChanceMin, _settings._fleeChanceMax );
    }

    int32 JRPGBattle::computePhysicalDamage( const JRPGBattleRules& settings, int32 attack, int32 defense, DeterministicRandom32& random )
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
            const float32       agility = pEnemy != nullptr ? static_cast<float32>( pEnemy->_stats._agility ) : 1.0f;
            _turnOrder.addCombatant( combatant, agility );
            _turnOrder.setSpeed( combatant, agility );
            _turnOrder.setPriority( combatant, 0 );
        }
    }

    void JRPGBattle::executeMember( int32 memberIndex )
    {
        const JRPGCommand* const pCommand             = VectorUtil::findAt( _listCommand, memberIndex );
        const bool               bCannotExecuteMember = pCommand == nullptr || _pParty->getMember( memberIndex ).isAlive() == false;
        if ( bCannotExecuteMember )
            return;
        const JRPGCommand command = *pCommand;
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
            case JRPGCommandKind::Shot:
            {
                executeShot( memberIndex, command._target );
                return;
            }
        }
    }

    void JRPGBattle::executeAttack( int32 memberIndex, int32 enemyIndex )
    {
        const optional<int32> foundTarget = findLivingEnemy( enemyIndex );
        if ( foundTarget.has_value() == false )
            return;
        const int32           target = *foundTarget;
        vector<hashed_string> listType;
        const int32           boost = _listCommand[static_cast<size_t>( memberIndex )]._boost;
        addBoostPoint( memberIndex, -boost );

        pushEvent( JRPGBattleEvent::Kind::Attack, kJRPGPartyTeam, memberIndex, target );
        const int32 damage = rollAttackDamage( memberIndex, target, listType );
        hitEnemy( memberIndex, target, damage, listType );
        addComboPoints( _settings._comboPerHit );
        addInnerEnergy( memberIndex, _settings._innerPerAttack );
        const JRPGClassDef* pClass = _pCatalog->findClass( _pParty->getMember( memberIndex )._classID );
        if ( pClass != nullptr )
            addResource( memberIndex, pClass->_resourceOnAttack );

        // 타이밍 공격(씨 오브 스타즈)이다. 맞으면 추가 타격이 하나 들어가고, 추가 타격도 잠금을 깨며 콤보 포인트를 준다.
        if ( isTimed( JRPGTimingKind::Attack, memberIndex ) && _listEnemy[static_cast<size_t>( target )].isAlive() )
        {
            pushEvent( JRPGBattleEvent::Kind::TimedHit, kJRPGPartyTeam, memberIndex, target );
            hitEnemy( memberIndex, target, MathUtil::max( 1, JRPGBattleInternal::applyReduction( damage, 1.0f - _settings._timedHitBonus ) ), listType );
            addComboPoints( _settings._comboPerHit );
            addInnerEnergy( memberIndex, _settings._innerPerAttack );
        }

        // 부스트 점수 하나마다 한 타가 더 들어간다.
        for ( int32 extra = 0; extra < boost && _listEnemy[static_cast<size_t>( target )].isAlive(); ++extra )
        {
            vector<hashed_string> listExtraType;
            const int32           extraDamage = rollAttackDamage( memberIndex, target, listExtraType );
            hitEnemy( memberIndex, target, extraDamage, listExtraType );
        }
    }

    void JRPGBattle::executeShot( int32 memberIndex, int32 enemyIndex )
    {
        const optional<int32> target = findLivingEnemy( enemyIndex );
        if ( target.has_value() == false )
            return;
        addBoostPoint( memberIndex, -kShotCost );
        pushEvent( JRPGBattleEvent::Kind::Shot, kJRPGPartyTeam, memberIndex, *target );
        const JRPGEnemyDef* pEnemy  = _pCatalog->findEnemy( _listEnemy[static_cast<size_t>( *target )]._enemyID );
        const int32         defense = pEnemy != nullptr ? pEnemy->_stats._vitality / 2 : 0;
        const int32         attack  = static_cast<int32>( static_cast<float32>( _pParty->computeAttack( memberIndex ) ) * _settings._shotRatio );
        int32               damage  = computePhysicalDamage( _settings, attack, defense, _random );
        const bool          bAimed  = isTimed( JRPGTimingKind::Aim, memberIndex );
        if ( bAimed && pEnemy != nullptr )
            damage = static_cast<int32>( static_cast<float32>( damage ) * pEnemy->_weakSpotMultiplier );
        hitEnemy( memberIndex, *target, damage, vector<hashed_string>{ _settings._shotDamageType } );
    }

    bool JRPGBattle::useUltimate( int32 memberIndex, int32 enemyIndex )
    {
        const bool bMember = isInProgress() && 0 <= memberIndex && memberIndex < _pParty->getMemberCount();
        if ( bMember == false || _pParty->getMember( memberIndex ).isAlive() == false )
            return false;
        const bool            bReady = _settings._gaugeMax > 0 && getGauge( memberIndex ) >= _settings._gaugeMax;
        const optional<int32> target = findLivingEnemy( enemyIndex );
        if ( bReady == false || target.has_value() == false )
            return false;
        pushEvent( JRPGBattleEvent::Kind::Ultimate, kJRPGPartyTeam, memberIndex, *target );
        vector<hashed_string> listType;
        const int32           damage = rollAttackDamage( memberIndex, *target, listType );
        hitEnemy( memberIndex, *target, static_cast<int32>( static_cast<float32>( damage ) * _settings._ultimateMultiplier ), listType );
        _listGauge[static_cast<size_t>( memberIndex )] = 0; // 궁극기 타격으로는 다시 차지 않는다
        finishIfDecided();
        return true;
    }

    int32 JRPGBattle::getResource( int32 memberIndex ) const
    {
        const int32* const pResource = VectorUtil::findAt( _listResource, memberIndex );
        return pResource != nullptr ? *pResource : 0;
    }

    void JRPGBattle::addResource( int32 memberIndex, int32 amount )
    {
        const JRPGClassDef* pClass = _pCatalog->findClass( _pParty->getMember( memberIndex )._classID );
        int32&              value  = _listResource[static_cast<size_t>( memberIndex )];
        value                      = MathUtil::clamp( value + amount, 0, pClass != nullptr ? pClass->_resourceMax : 0 );
    }

    vector<int32> JRPGBattle::collectBrokenEnemies() const
    {
        vector<int32> listBroken;
        for ( int32 enemyIndex = 0; enemyIndex < static_cast<int32>( _listEnemy.size() ); ++enemyIndex )
        {
            if ( _listEnemy[static_cast<size_t>( enemyIndex )]._brokenTurns > 0 )
                listBroken.push_back( enemyIndex );
        }
        return listBroken;
    }

    void JRPGBattle::executeFollowUp( int32 memberIndex, const vector<int32>& listBrokenBefore )
    {
        const float32 ratio = _pParty->sumPassive( memberIndex, JRPGPassiveEffect::FollowUp );
        if ( ratio <= 0.0f || _pParty->getMember( memberIndex ).isAlive() == false )
            return;
        for ( const int32 enemyIndex : collectBrokenEnemies() )
        {
            if ( VectorUtil::contains( listBrokenBefore, enemyIndex ) || _listEnemy[static_cast<size_t>( enemyIndex )].isAlive() == false )
                continue;
            pushEvent( JRPGBattleEvent::Kind::Attack, kJRPGPartyTeam, memberIndex, enemyIndex );
            vector<hashed_string> listType;
            const int32           damage = rollAttackDamage( memberIndex, enemyIndex, listType );
            hitEnemy( memberIndex, enemyIndex, static_cast<int32>( static_cast<float32>( damage ) * ratio ), listType );
        }
    }

    int32 JRPGBattle::getBoostPoint( int32 memberIndex ) const
    {
        const int32* const pPoint = VectorUtil::findAt( _listBoostPoint, memberIndex );
        return pPoint != nullptr ? *pPoint : 0;
    }

    int32 JRPGBattle::getGauge( int32 memberIndex ) const
    {
        const int32* const pGauge = VectorUtil::findAt( _listGauge, memberIndex );
        return pGauge != nullptr ? *pGauge : 0;
    }

    void JRPGBattle::addBoostPoint( int32 memberIndex, int32 amount )
    {
        int32& point = _listBoostPoint[static_cast<size_t>( memberIndex )];
        point        = MathUtil::clamp( point + amount, 0, _settings._boostPointMax );
    }

    void JRPGBattle::addGauge( int32 memberIndex )
    {
        int32& gauge = _listGauge[static_cast<size_t>( memberIndex )];
        gauge        = MathUtil::min( _settings._gaugeMax, gauge + _settings._gaugePerHit );
    }

    void JRPGBattle::breakShield( int32 memberIndex, int32 enemyIndex )
    {
        JRPGEnemyState& enemy     = _listEnemy[static_cast<size_t>( enemyIndex )];
        const bool      bNoShield = enemy._shield <= 0 || enemy._brokenTurns > 0;
        if ( bNoShield || enemy.isAlive() == false )
            return;
        if ( --enemy._shield > 0 )
            return;
        enemy._brokenTurns = _settings._breakTurns;
        pushEvent( JRPGBattleEvent::Kind::Broken, kJRPGPartyTeam, memberIndex, enemyIndex );
        if ( enemy.isCasting() == false )
            return;
        enemy._castTurnsLeft = 0;
        enemy._listLock.clear();
        pushEvent( JRPGBattleEvent::Kind::CastCancelled, kJRPGPartyTeam, memberIndex, enemyIndex );
    }

    int32 JRPGBattle::rollAttackDamage( int32 memberIndex, int32 enemyIndex, vector<hashed_string>& outListType )
    {
        const JRPGClassDef* pClass = _pCatalog->findClass( _pParty->getMember( memberIndex )._classID );
        const JRPGEnemyDef* pEnemy = _pCatalog->findEnemy( _listEnemy[static_cast<size_t>( enemyIndex )]._enemyID );
        if ( pClass != nullptr && pClass->_attackType.empty() == false )
            outListType.push_back( pClass->_attackType );
        const hashed_string& subClassID = _pParty->getMember( memberIndex )._subClassID;
        const JRPGClassDef*  pSubClass  = subClassID.empty() ? nullptr : _pCatalog->findClass( subClassID );
        const bool           bSubType   = pSubClass != nullptr && pSubClass->_attackType.empty() == false && VectorUtil::contains( outListType, pSubClass->_attackType ) == false;
        if ( bSubType )
            outListType.push_back( pSubClass->_attackType ); // 부직업의 무기 유형도 약점 · 잠금을 친다(옥토패스)
        const int32 defense = pEnemy != nullptr ? pEnemy->_stats._vitality / 2 : 0;
        return computePhysicalDamage( _settings, _pParty->computeAttack( memberIndex ), defense, _random );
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
        const int32 resource = getResource( memberIndex );
        if ( resource < pSpell->_resourceCost )
        {
            pushEvent( JRPGBattleEvent::Kind::CannotUse, kJRPGPartyTeam, memberIndex, command._target, 0, command._id );
            return;
        }
        member._mp -= pSpell->_mpCost;
        if ( bUsesInner )
            member._inner -= pSpell->_innerCost;
        // 자원 기술은 모은 것을 모두 쓰고, 다른 주문은 자원을 채운다.
        const int32         spent  = pSpell->_resourceCost > 0 ? resource : 0;
        const JRPGClassDef* pClass = _pCatalog->findClass( member._classID );
        addResource( memberIndex, spent > 0 ? -spent : ( pClass != nullptr ? pClass->_resourceOnSpell : 0 ) );
        pushEvent( JRPGBattleEvent::Kind::SpellCast, kJRPGPartyTeam, memberIndex, command._target, 0, command._id );

        if ( pSpell->_kind == JRPGSpellKind::Damage )
        {
            // 주문은 지능으로, 초식(비급)은 힘으로 위력이 커진다.
            const bool    bTechnique = pSpell->_manualID.empty() == false;
            const int32   scale      = bTechnique ? _pParty->computeAttack( memberIndex ) : member.getStat( JRPGStat::Intellect );
            const int32   power      = pSpell->_power * ( constant::ratio::kPercent<int32> + scale ) / constant::ratio::kPercent<int32>;
            const int32   boost      = _listCommand[static_cast<size_t>( memberIndex )]._boost;
            const float32 bonus      = static_cast<float32>( boost ) * _settings._boostSpellBonus + static_cast<float32>( spent ) * pSpell->_resourceBonus;
            const int32   base       = static_cast<int32>( static_cast<float32>( power ) * ( 1.0f + bonus ) );
            addBoostPoint( memberIndex, -boost );
            vector<hashed_string> listType;
            if ( pSpell->_damageType.empty() == false )
                listType.push_back( pSpell->_damageType );
            hitTargets( memberIndex, pSpell->_target, command._target, base, listType );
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
        vector<int32>       listParticipant;
        const bool          bAffordable = pCombo != nullptr && _comboPoints >= pCombo->_points;
        if ( bAffordable == false || collectLivingParticipants( *pCombo, listParticipant ) == false )
        {
            pushEvent( JRPGBattleEvent::Kind::CannotUse, kJRPGPartyTeam, memberIndex, command._target, 0, command._id );
            return;
        }
        int32 attackSum = 0;
        for ( const int32 participant : listParticipant )
        {
            attackSum += _pParty->computeAttack( participant );
        }
        _comboPoints -= pCombo->_points;
        pushEvent( JRPGBattleEvent::Kind::ComboUsed, kJRPGPartyTeam, memberIndex, command._target, _comboPoints, command._id );
        hitTargets( memberIndex, pCombo->_target, command._target, pCombo->_power + attackSum / 2, pCombo->_listDamageType );
    }

    bool JRPGBattle::collectLivingParticipants( const JRPGComboDef& combo, vector<int32>& outListParticipant ) const
    {
        for ( const hashed_string& participantID : combo._listMemberID )
        {
            const optional<int32> participant = _pParty->findMemberIndex( participantID );
            if ( participant.has_value() == false || _pParty->getMember( *participant ).isAlive() == false )
                return false;
            outListParticipant.push_back( *participant );
        }
        return true;
    }

    void JRPGBattle::hitTargets( int32 memberIndex, JRPGTargetKind targetKind, int32 preferred, int32 base, const vector<hashed_string>& listDamageType )
    {
        // 맞는 적마다 편차를 따로 굴린다(난수 차례가 맞는 적 순서다).
        if ( targetKind == JRPGTargetKind::All )
        {
            for ( int32 enemyIndex = 0; enemyIndex < static_cast<int32>( _listEnemy.size() ); ++enemyIndex )
            {
                if ( _listEnemy[static_cast<size_t>( enemyIndex )].isAlive() )
                    hitEnemy( memberIndex, enemyIndex, JRPGBattleInternal::applyVariance( base, _settings._skillVarianceMin, _settings._skillVarianceMax, _random ), listDamageType );
            }
            return;
        }
        const optional<int32> target = findLivingEnemy( preferred );
        if ( target.has_value() )
            hitEnemy( memberIndex, *target, JRPGBattleInternal::applyVariance( base, _settings._skillVarianceMin, _settings._skillVarianceMax, _random ), listDamageType );
    }

    void JRPGBattle::executeEnemy( int32 enemyIndex )
    {
        JRPGEnemyState* const pState = VectorUtil::findAt( _listEnemy, enemyIndex );
        if ( pState == nullptr )
            return;
        JRPGEnemyState&     enemy  = *pState;
        const JRPGEnemyDef* pEnemy = _pCatalog->findEnemy( enemy._enemyID );
        if ( enemy.isAlive() == false || pEnemy == nullptr )
            return;
        // 브레이크된 적은 제 차례를 잃는다.
        if ( enemy._brokenTurns > 0 )
        {
            if ( --enemy._brokenTurns == 0 )
            {
                enemy._shield = pEnemy->_shield;
                pushEvent( JRPGBattleEvent::Kind::Recovered, kJRPGEnemyTeam, enemyIndex, nullopt );
            }
            return;
        }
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
            const int32 scaled = power * ( constant::ratio::kPercent<int32> + pEnemy->_stats._intellect ) / constant::ratio::kPercent<int32>;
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
        if ( pEnemy->_listHit.empty() == false )
        {
            executeEnemyCombo( enemyIndex, target, *pEnemy );
            return;
        }
        hitMember( enemyIndex, target, computePhysicalDamage( _settings, pEnemy->_stats._strength, _pParty->computeDefense( target ), _random ) );
    }

    void JRPGBattle::executeEnemyCombo( int32 enemyIndex, int32 memberIndex, const JRPGEnemyDef& enemy )
    {
        bool bAllCountered = true;
        for ( int32 hitIndex = 0; hitIndex < static_cast<int32>( enemy._listHit.size() ); ++hitIndex )
        {
            if ( _pParty->getMember( memberIndex ).isAlive() == false )
                return;
            const JRPGEnemyHit& hit = enemy._listHit[static_cast<size_t>( hitIndex )];
            // 받아내도 피해는 굴린다 — 누름에 따라 난수 차례가 달라지지 않는다.
            const int32                         rolled  = computePhysicalDamage( _settings, enemy._stats._strength, _pParty->computeDefense( memberIndex ), _random );
            const optional<JRPGBattleEventKind> defense = findHitDefense( memberIndex, hit, hitIndex );
            if ( defense.has_value() )
            {
                bAllCountered = bAllCountered && *defense != JRPGBattleEvent::Kind::Dodged;
                pushEvent( *defense, kJRPGPartyTeam, memberIndex, enemyIndex );
                if ( *defense == JRPGBattleEvent::Kind::Parried && _settings._boostMax > 0 )
                    addBoostPoint( memberIndex, 1 );
                continue;
            }
            bAllCountered = false;
            hitMember( enemyIndex, memberIndex, JRPGBattleInternal::applyReduction( rolled, 1.0f - hit._scale ), false );
        }
        const bool bBothAlive = _pParty->getMember( memberIndex ).isAlive() && _listEnemy[static_cast<size_t>( enemyIndex )].isAlive();
        const bool bCounter   = bAllCountered && bBothAlive;
        if ( bCounter == false )
            return;
        pushEvent( JRPGBattleEvent::Kind::CounterAttack, kJRPGPartyTeam, memberIndex, enemyIndex );
        vector<hashed_string> listType;
        const int32           damage = rollAttackDamage( memberIndex, enemyIndex, listType );
        hitEnemy( memberIndex, enemyIndex, static_cast<int32>( static_cast<float32>( damage ) * _settings._counterMultiplier ), listType );
    }

    optional<JRPGBattleEventKind> JRPGBattle::findHitDefense( int32 memberIndex, const JRPGEnemyHit& hit, int32 hitIndex ) const
    {
        JRPGDefenseResponse response = JRPGDefenseResponse::Parry;
        float32             offset   = 0.0f;
        if ( _pTimingInput == nullptr || _pTimingInput->tryGetHitResponse( hitIndex, response, offset ) == false )
            return nullopt;
        if ( ( hit._kind == JRPGHitKind::Sweep ) != ( response == JRPGDefenseResponse::Jump ) )
            return nullopt;
        DefenseRules rules;
        rules._parry = *_pJudge;
        DefenseState  state;
        const float32 responseScale = response == JRPGDefenseResponse::Dodge ? _settings._dodgeWindowScale : 1.0f;
        state.setModifiers( _pParty->computeGuardWindowScale( memberIndex ) * responseScale, 1.0f );
        state.pressGuard( rules, -offset );
        if ( state.resolve( rules, DefenseAttack{}, nullptr )._kind != DefenseKind::Parried )
            return nullopt;
        if ( response == JRPGDefenseResponse::Parry )
            return JRPGBattleEvent::Kind::Parried;
        return response == JRPGDefenseResponse::Dodge ? JRPGBattleEvent::Kind::Dodged : JRPGBattleEvent::Kind::Jumped;
    }

    void JRPGBattle::hitEnemy( int32 memberIndex, int32 enemyIndex, int32 damage, const vector<hashed_string>& listDamageType )
    {
        JRPGEnemyState&     enemy  = _listEnemy[static_cast<size_t>( enemyIndex )];
        const JRPGEnemyDef* pEnemy = _pCatalog->findEnemy( enemy._enemyID );
        if ( enemy.isAlive() == false )
            return;
        // 한 타에 유형이 여럿이면 가장 잘 듣는 배율을 쓴다(저항은 모든 유형이 저항일 때만 남는다). 배율 1 초과가 약점이다.
        float32 scale = 1.0f;
        for ( size_t typeIndex = 0; pEnemy != nullptr && typeIndex < listDamageType.size(); ++typeIndex )
        {
            const float32 multiplier = _pChart->computeMultiplier( listDamageType[typeIndex], pEnemy->_listElement );
            scale                    = typeIndex == 0 ? multiplier : MathUtil::max( scale, multiplier );
        }
        const bool bWeak = scale > 1.0f;
        if ( enemy._brokenTurns > 0 )
            scale *= _settings._brokenMultiplier;
        const int32 dealt = DepletionUtil::take( enemy._hp, static_cast<int32>( static_cast<float32>( damage ) * scale ) )._taken;
        pushEvent( JRPGBattleEvent::Kind::Damage, kJRPGPartyTeam, memberIndex, enemyIndex, dealt );
        addGauge( memberIndex );
        if ( bWeak )
        {
            for ( const hashed_string& type : listDamageType )
            {
                const bool bNewWeakness = _pChart->computeMultiplier( type, pEnemy->_listElement ) > 1.0f && VectorUtil::contains( enemy._listRevealed, type ) == false;
                if ( bNewWeakness == false )
                    continue;
                enemy._listRevealed.push_back( type );
                pushEvent( JRPGBattleEvent::Kind::WeaknessRevealed, kJRPGPartyTeam, memberIndex, enemyIndex, 0, type );
            }
            breakShield( memberIndex, enemyIndex );
        }

        // 잠금은 한 타의 유형 하나마다 같은 유형의 잠금을 하나 깬다. 다 깨면 시전이 취소된다.
        if ( enemy.isCasting() && enemy._listLock.empty() == false )
        {
            for ( const hashed_string& type : listDamageType )
            {
                for ( size_t lockIndex = 0; lockIndex < enemy._listLock.size(); ++lockIndex )
                {
                    if ( enemy._listLock[lockIndex] != type )
                        continue;
                    VectorUtil::removeAt( enemy._listLock, lockIndex );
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

    void JRPGBattle::hitMember( int32 enemyIndex, int32 memberIndex, int32 damage, bool bAllowTimedBlock )
    {
        JRPGMember& member = _pParty->getMember( memberIndex );
        if ( member.isAlive() == false )
            return;
        // 방어 명령은 서서 가드, 타이밍 방어는 저스트 가드다(공용 방어 판정). 타이밍 입력은 방어 명령이 없어도 받고, 둘이 겹치면 비율이 곱해진다.
        DefenseRules rules;
        rules._guardChip            = 1.0f - _settings._defendReduction;
        rules._justGuardChip        = 1.0f - _settings._timedBlockReduction;
        rules._bJustGuardNeedsGuard = false;
        rules._justGuard            = *_pJudge;
        DefenseState guard;
        guard.setStance( _listDefending[static_cast<size_t>( memberIndex )] != SW_FALSE ? DefenseStance::Standing : DefenseStance::None );
        guard.setModifiers( _pParty->computeGuardWindowScale( memberIndex ), 1.0f ); // 장비가 누르는 창을 넓힌다
        float32    offset     = 0.0f;
        const bool bHasTiming = bAllowTimedBlock && _pTimingInput != nullptr;
        if ( bHasTiming && _pTimingInput->tryGetPressOffset( JRPGTimingKind::Block, memberIndex, offset ) )
            guard.pressGuard( rules, -offset );
        DefenseAttack attack;
        attack._damage              = static_cast<float32>( damage );
        const DefenseResult defense = guard.resolve( rules, attack, nullptr );
        if ( defense._kind == DefenseKind::JustBlocked )
            pushEvent( JRPGBattleEvent::Kind::TimedBlock, kJRPGEnemyTeam, enemyIndex, memberIndex );
        const int32 reduced = JRPGBattleInternal::applyReduction( damage, 1.0f - defense._damageScale );
        const int32 dealt   = DepletionUtil::take( member._hp, reduced )._taken;
        pushEvent( JRPGBattleEvent::Kind::Damage, kJRPGEnemyTeam, enemyIndex, memberIndex, dealt );
        if ( member.isAlive() == false )
        {
            _turnOrder.removeCombatant( memberIndex );
            pushEvent( JRPGBattleEvent::Kind::Defeated, kJRPGEnemyTeam, enemyIndex, memberIndex, 0, member._id );
            return; // 쓰러지는 타격에는 내공 · 게이지가 차지 않는다
        }
        addGauge( memberIndex );
        addInnerEnergy( memberIndex, _settings._innerPerHitTaken );
    }

    void JRPGBattle::addComboPoints( int32 amount )
    {
        if ( amount <= 0 )
            return;
        _comboPoints = MathUtil::min( _settings._comboMax, _comboPoints + amount );
        pushEvent( JRPGBattleEvent::Kind::ComboPoints, kJRPGPartyTeam, nullopt, nullopt, _comboPoints );
    }

    void JRPGBattle::addInnerEnergy( int32 memberIndex, int32 amount )
    {
        if ( _settings._bWuxia == false || amount <= 0 )
            return;
        JRPGMember& member = _pParty->getMember( memberIndex );
        member._inner      = MathUtil::min( JRPGParty::kInnerMax, member._inner + amount );
    }

    bool JRPGBattle::isTimed( JRPGTimingKind kind, int32 memberIndex ) const
    {
        float32    offset       = 0.0f;
        const bool bNoTimingHit = _pTimingInput == nullptr || _pTimingInput->tryGetPressOffset( kind, memberIndex, offset ) == false;
        if ( bNoTimingHit )
            return false;
        return _pJudge->judge( 0.0f, offset ).isHit();
    }

    optional<int32> JRPGBattle::findLivingEnemy( int32 preferred ) const
    {
        const JRPGEnemyState* const pPreferred           = VectorUtil::findAt( _listEnemy, preferred );
        const bool                  bPreferredEnemyAlive = pPreferred != nullptr && pPreferred->isAlive();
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
        _eventBuffer.takeAll( outListEvent );
    }

    void JRPGBattle::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 난수 · 턴 순서도 반사 칸이다
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 카탈로그 · 파티 · 칸 사이 검사만 손으로 — 칸마다의 범위는 `PROPERTY( Min · Max )` 가 지킨다
        const size_t memberCount      = _pParty != nullptr ? static_cast<size_t>( _pParty->getMemberCount() ) : 0;
        const bool   bRoundListsMatch = _listCommand.size() == memberCount && _listDefending.size() == memberCount;
        const bool   bGaugeListsMatch = _listBoostPoint.size() == memberCount && _listGauge.size() == memberCount && _listResource.size() == memberCount;
        const bool   bListsMatchParty = bRoundListsMatch && bGaugeListsMatch;
        if ( io.validate( bListsMatchParty && _comboPoints <= _settings._comboMax ) == false )
            return;
        for ( const int32 point : _listBoostPoint )
        {
            io.validate( 0 <= point && point <= _settings._boostPointMax );
        }
        for ( const int32 gauge : _listGauge )
        {
            io.validate( 0 <= gauge && gauge <= _settings._gaugeMax );
        }
        for ( int32 memberIndex = 0; memberIndex < static_cast<int32>( memberCount ); ++memberIndex )
        {
            const JRPGClassDef* pClass = _pCatalog->findClass( _pParty->getMember( memberIndex )._classID );
            io.validate( pClass != nullptr && getResource( memberIndex ) <= pClass->_resourceMax );
        }
        for ( const JRPGEnemyState& enemy : _listEnemy )
        {
            io.validate( isEnemyStateValid( enemy ) ); // 모르는 적도 거절한다
        }
        for ( const JRPGCommand& command : _listCommand )
        {
            io.validate( isCommandStateValid( command ) );
        }
        _eventBuffer.clear();
    }

    bool JRPGBattle::isEnemyStateValid( const JRPGEnemyState& enemy ) const
    {
        const JRPGEnemyDef* pEnemy = _pCatalog->findEnemy( enemy._enemyID );
        if ( pEnemy == nullptr )
            return false;
        // 잠금 전체가 음수이면 시전을 터뜨릴 때 0 으로 나눈다(`_lockTotal + 1`). 시전 중이 아니면 남은 잠금이 없다(터뜨리기 · 취소 · 쓰러짐이 모두 비운다).
        const int32 lockCount    = static_cast<int32>( enemy._listLock.size() );
        const int32 lockLimit    = static_cast<int32>( pEnemy->_listLock.size() );
        const bool  bShieldValid = enemy._shield <= pEnemy->_shield && enemy._brokenTurns <= _settings._breakTurns;
        return bShieldValid && enemy._hp <= pEnemy->_stats._maxHP && enemy._castTurnsLeft <= pEnemy->_castTurns && lockCount <= enemy._lockTotal && enemy._lockTotal <= lockLimit &&
               ( lockCount == 0 || enemy.isCasting() );
    }

    bool JRPGBattle::isCommandStateValid( const JRPGCommand& command ) const
    {
        if ( command._kind == JRPGCommandKind::Spell )
            return _pCatalog->findSpell( command._id ) != nullptr;
        if ( command._kind == JRPGCommandKind::Combo )
            return _pCatalog->findCombo( command._id ) != nullptr;
        return true;
    }

    JRPGRandomEncounter::JRPGRandomEncounter( const JRPGCatalog& catalog, uint32 seed )
        : _random{}
        , _pCatalog{ &catalog }
        , _seed{ seed }
        , _counter{}
    {
        _random.setSeed( seed );
    }

    const JRPGEncounterGroup* JRPGRandomEncounter::step( const hashed_string& areaID )
    {
        _counter.advance();
        const JRPGAreaDef* pArea = _pCatalog->findArea( areaID );
        if ( pArea == nullptr || pArea->_listGroup.empty() )
            return nullptr;
        // 판정은 기반 걸음 조우 규칙이다. 확률 방식은 걸음마다 난수를 하나 쓰고(유예 중에는 쓰지 않는다), 걸은 거리 방식은 난수를 쓰지 않는다.
        StepEncounterRule rule;
        rule._mode       = pArea->_maxSteps > 0 ? StepEncounterMode::Range : StepEncounterMode::Chance;
        rule._rate       = pArea->_rate;
        rule._graceSteps = pArea->_graceSteps;
        rule._minSteps   = pArea->_minSteps;
        rule._maxSteps   = pArea->_maxSteps;
        rule._seed       = _seed;
        if ( _counter.roll( rule, &_random ) == false )
            return nullptr;

        const optional<int32> groupIndex = _random.pickWeightedIndex( pArea->_listGroup, []( const JRPGEncounterGroup& group )
        { return group._weight; } );
        if ( groupIndex.has_value() == false )
            return nullptr;
        _counter.markEncounter();
        return pArea->_listGroup.data() + *groupIndex;
    }

    void JRPGRandomEncounter::serializeState( StateIO& io )
    {
        int32 stepsSinceEncounter = _counter.getStepsSinceEncounter();
        int32 totalSteps          = _counter.getTotalSteps();
        io.value( _random );
        io.value( stepsSinceEncounter );
        io.value( totalSteps );
        if ( io.isReading() && io.isOk() )
            io.validate( _counter.restore( stepsSinceEncounter, totalSteps ) );
    }

} // namespace sw
