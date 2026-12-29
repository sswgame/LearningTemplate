#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/RuinTrial/RuinTrialEncounter.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Action/RuinTrial/RuinTrialCatalog.h"

namespace sw
{
    namespace
    {
        struct RuinTrialEncounterInternal
        {
            static constexpr int32    kBossTarget    = -1;
            static constexpr int32    kNoTarget      = -2;
            static constexpr uint32   kTrailPoints   = 32;
            static constexpr float32  kArriveSlack   = 0.8f; ///< 사거리의 이만큼까지 다가간다
            static constexpr float32  kFleeSpeed     = 1.5f; ///< 도주할 때 걷는 빠르기 배율
            static constexpr float32  kPhantomSpread = 1.5f; ///< 분신 · 조력자를 두는 간격(m)
            static constexpr float32  kFeintChance   = 0.5f;
            static constexpr Duration kTrailInterval = Duration::fromMilliseconds( 150 );
            static constexpr Duration kReviveGuard   = Duration::fromSeconds( 2 );
            static constexpr float32  kFlaskAt       = 0.4f;
            static constexpr float32  kArcScale      = 4.0f; ///< `x(1-x)` 의 꼭대기를 1 로 맞춘다
            static constexpr float32  kStepInDot     = 0.5f; ///< 구르는 방향이 공격자 쪽에서 60 도 안이면 파고든 것이다

            static float2 toward( const float2& from, const float2& to ) { return ( to - from ).normalizedOr( float2{ 1.0f, 0.0f }, MathUtil::kLooseEpsilon ); }
        };
    } // namespace

    const RuinTrialFoeDef& RuinTrialEncounter::findFoeDef( int32 index ) const
    {
        return _pCatalog->getFoes()[static_cast<size_t>( index )];
    }

    bool RuinTrialEncounter::start( const RuinTrialCatalog& catalog, int32 gearIndex, uint32 seed )
    {
        const bool bData = 0 <= gearIndex && gearIndex < static_cast<int32>( catalog.getGear().size() ) && seed != 0;
        if ( bData == false )
            return false;
        *this                       = RuinTrialEncounter{};
        _pCatalog                   = &catalog;
        _gear                       = gearIndex;
        _random                     = DeterministicRandom32{ seed };
        const RuinTrialRules& rules = catalog.getRules();

        HealthRules playerRules = HealthRules::fromMaxHealth( rules._playerHealth );
        const bool  bBodies     = _player.initialize( playerRules ) && _boss.initialize( catalog.getBoss()._health );
        if ( bBodies == false || _staminaGauge.initialize( catalog.getStamina() ) == false )
            return false;
        _listFoe.resize( catalog.getFoes().size() );
        resetFoes();
        _position     = float2{ rules._stakeX, rules._stakeZ };
        _bossPosition = float2{ catalog.getBoss()._x, catalog.getBoss()._z };
        _flasks       = rules._flasks;
        _revivesLeft  = rules._revives;
        _bossInterval.start( catalog.getBoss()._interval );
        return true;
    }

    bool RuinTrialEncounter::bind( const RuinTrialCatalog& catalog )
    {
        const bool bShape      = _listFoe.size() == catalog.getFoes().size() && 0 <= _gear && _gear < static_cast<int32>( catalog.getGear().size() ) &&
                                 0 <= _stance && _stance < static_cast<int32>( catalog.getStances().size() ) && _standoffFoe < static_cast<int32>( _listFoe.size() );
        const bool bDuelTarget = _cue == RuinTrialCue::None || 0 <= _standoffFoe;
        const bool bText       = 0 <= _phrase && _phrase < static_cast<int32>( catalog.getPhrases().size() ) && 0 <= _word && _word < static_cast<int32>( catalog.getWords().size() );
        const bool bIndex      = bShape && bText;
        if ( bIndex == false || bDuelTarget == false )
            return false;
        _pCatalog = &catalog;
        if ( _staminaGauge.replaceSettings( catalog.getStamina() ) == false )
            return false;
        HealthRules playerRules = HealthRules::fromMaxHealth( catalog.getRules()._playerHealth );
        if ( _player.replaceSettings( playerRules ) == false || _boss.replaceSettings( catalog.getBoss()._health ) == false )
            return false;
        for ( size_t index = 0; index < _listFoe.size(); ++index )
        {
            HealthRules foeRules;
            foeRules._maxHealth = catalog.getFoes()[index]._health;
            foeRules._poiseMax  = catalog.getFoes()[index]._poise;
            if ( _listFoe[index]._health.replaceSettings( foeRules ) == false )
                return false;
        }
        return true;
    }

    void RuinTrialEncounter::resetFoes()
    {
        for ( size_t index = 0; index < _listFoe.size(); ++index )
        {
            const RuinTrialFoeDef& def   = _pCatalog->getFoes()[index];
            RuinTrialFoeState&     state = _listFoe[index];
            HealthRules            rules;
            rules._maxHealth = def._health;
            rules._poiseMax  = def._poise;
            (void)state._health.initialize( rules );
            state._position = float2{ def._x, def._z };
            state._windup.clear();
            state._flee.clear();
            state._interval.start( def._interval );
            state._attackCount = 0;
            state._bActive     = def._bInvader == false;
        }
        _bInvaded = false;
    }

    void RuinTrialEncounter::update( GameSeconds frameTime, const RuinTrialCommand& command )
    {
        if ( _pCatalog == nullptr || _phase != RuinTrialPhase::Explore )
            return;
        _player.update( frameTime );
        _boss.update( frameTime );
        _staminaGauge.update( frameTime );
        _defense.update( _pCatalog->getDefense(), frameTime );
        (void)_counterTimer.update( frameTime );
        (void)_transformTimer.update( frameTime );
        (void)_immobilizeTimer.update( frameTime );

        updatePlayer( frameTime, command );
        updateArts( command );
        updateStandoff( frameTime, command );
        updatePhantoms( frameTime );
        updateFoes( frameTime );
        updateBoss( frameTime );

        (void)_trailTimer.update( frameTime );
        if ( _trailTimer.isActive() == false )
        {
            _trailTimer.start( RuinTrialEncounterInternal::kTrailInterval );
            if ( _listTrail.size() >= RuinTrialEncounterInternal::kTrailPoints )
                _listTrail.erase( _listTrail.begin() );
            _listTrail.push_back( _position );
        }
    }

    void RuinTrialEncounter::startRoll( const float2& move )
    {
        const RuinTrialRules&   rules = _pCatalog->getRules();
        const RuinTrialLoadDef& load  = _pCatalog->findLoad( _pCatalog->getGear()[static_cast<size_t>( _gear )]._weight / rules._capacity );
        if ( _staminaGauge.trySpend( load._stamina ) == false )
            return;
        const float2 direction = move.getLength() > MathUtil::kLooseEpsilon ? move.normalized() : _facing * -1.0f;
        _rollStep              = direction * ( load._rollDistance / load._rollTime.toSecondsFloat32() );
        _rollOrigin            = _position;
        _rollTimer.start( load._rollTime );
        _swingTimer.clear();
        if ( load._invulnerable > Duration{} )
            _player.setInvulnerable( load._invulnerable );
        ++_stats._rolls;
    }

    void RuinTrialEncounter::updatePlayer( GameSeconds frameTime, const RuinTrialCommand& command )
    {
        const RuinTrialRules&   rules = _pCatalog->getRules();
        const RuinTrialGearDef& gear  = _pCatalog->getGear()[static_cast<size_t>( _gear )];
        const RuinTrialBossDef& boss  = _pCatalog->getBoss();

        const bool bMidMove = _rollTimer.isActive() || _swingTimer.isActive() || _jumpTimer.isActive();
        _bGuarding          = command._bGuardHeld && bMidMove == false;
        _defense.setStance( _bGuarding ? DefenseStance::Standing : DefenseStance::None );
        if ( command._bGuardPress )
            _defense.pressGuard( _pCatalog->getDefense() );

        if ( command._bStance )
            _stance = ( _stance + 1 ) % static_cast<int32>( _pCatalog->getStances().size() );
        if ( command._bPhrase )
            _phrase = ( _phrase + 1 ) % static_cast<int32>( _pCatalog->getPhrases().size() );
        if ( command._bWord )
            _word = ( _word + 1 ) % static_cast<int32>( _pCatalog->getWords().size() );
        if ( command._bMessage )
        {
            if ( static_cast<int32>( _listMessage.size() ) >= rules._maxMessages )
                _listMessage.erase( _listMessage.begin() );
            RuinTrialMessage message;
            message._position = _position;
            message._phrase   = _phrase;
            message._word     = _word;
            _listMessage.push_back( message );
        }
        const bool bCanDrink = _flasks > 0 && _player.getHealthRatio() < 1.0f;
        if ( command._bFlask && bCanDrink )
        {
            --_flasks;
            (void)_player.heal( rules._flaskHeal );
        }
        if ( command._bMount && _bClimbing == false )
            _bMounted = _bMounted == false;

        // 소환 표식 · 거인에 올라타기 / 내리기
        if ( command._bInteract )
        {
            const RuinTrialSummonDef& summon = _pCatalog->getSummon();
            const float2              sign{ summon._x, summon._z };
            const bool                bAtSign = _bMounted == false && float2::getDistance( _position, sign ) <= rules._interactRange;
            const bool                bAtBoss = _bMounted == false && float2::getDistance( _position, _bossPosition ) <= boss._reach;
            if ( _bClimbing )
            {
                _bClimbing = false;
            }
            else if ( bAtSign )
            {
                const bool bSummoned = static_cast<int32>( _listPhantom.size() ) > countClones();
                if ( bSummoned == false )
                {
                    RuinTrialPhantom phantom;
                    phantom._position = sign;
                    phantom._life.start( summon._duration );
                    phantom._interval.start( summon._interval );
                    _listPhantom.push_back( phantom );
                    ++_stats._summons;
                }
            }
            else if ( bAtBoss && _boss.isAlive() )
            {
                const float2 fromBoss = _position - _bossPosition;
                const bool   bBehind  = fromBoss._x * _bossFacing._x + fromBoss._y * _bossFacing._y < 0.0f;
                if ( bBehind || _boss.isPoiseBroken() )
                {
                    _bClimbing = true;
                    _shakeTimer.start( rules._shakeInterval );
                    ++_stats._climbs;
                }
            }
        }

        if ( _bClimbing )
        {
            _position = _bossPosition;
            // 매달려 있는 동안 스태미나가 줄고, 바닥나면 떨어진다
            if ( _staminaGauge.drain( rules._climbStamina, frameTime.count() ) == false || _boss.isAlive() == false )
                _bClimbing = false;
            (void)_shakeTimer.update( frameTime );
            if ( _bClimbing && _shakeTimer.isActive() == false )
            {
                _shakeTimer.start( rules._shakeInterval );
                if ( command._bGuardHeld == false && _bPacified == false )
                {
                    _bClimbing = false;
                    applyPlayerDamage( rules._shakeDamage );
                }
            }
        }

        const bool bOnFoot  = _bMounted == false && _bClimbing == false;
        const bool bCanRoll = bOnFoot && _rollTimer.isActive() == false && _jumpTimer.isActive() == false;
        if ( command._bRoll && bCanRoll )
            startRoll( command._move );
        const bool bCanJump   = bCanRoll && _rollTimer.isActive() == false && _swingTimer.isActive() == false;
        const bool bWantsJump = command._bJump && bCanJump;
        (void)_jumpTimer.update( frameTime );
        if ( bWantsJump && _staminaGauge.trySpend( rules._jumpStamina ) )
            _jumpTimer.start( rules._jumpTime );

        const bool bWasRolling = _rollTimer.isActive();
        (void)_rollTimer.update( frameTime );
        const float2 move = command._move.clampedToLength( 1.0f );
        if ( bWasRolling )
        {
            _position = ( _position + _rollStep * frameTime.count() ).clampedToLength( rules._arenaRadius );
        }
        else if ( _bClimbing == false && _swingTimer.isActive() == false )
        {
            const float32 speed = _bMounted ? rules._mountSpeed : rules._playerSpeed;
            _position           = ( _position + move * ( speed * ( _bGuarding ? 0.5f : 1.0f ) * frameTime.count() ) ).clampedToLength( rules._arenaRadius );
            if ( move.getLength() > MathUtil::kLooseEpsilon )
                _facing = move.normalized();
        }

        (void)_recoveryTimer.update( frameTime );
        if ( _swingTimer.isActive() )
        {
            if ( _swingTimer.update( frameTime ) )
            {
                resolveAttack();
                _recoveryTimer.start( gear._recovery );
            }
        }
        else if ( command._bAttack )
        {
            const bool bBusy = _recoveryTimer.isActive() || _rollTimer.isActive() || _jumpTimer.isActive();
            const bool bFree = bBusy == false && _cue == RuinTrialCue::None;
            if ( bFree && _staminaGauge.trySpend( gear._stamina ) )
            {
                // 휘두르는 동안은 못 움직이므로 돌진은 휘두르기를 시작할 때 정한다
                _bCharging = _bMounted && move.getLength() > MathUtil::kLooseEpsilon;
                _swingTimer.start( gear._windup );
            }
        }

        // 혈흔을 밟으면 잃은 재를 되찾는다
        const optional<int32> recovered = _stain.tryRecover( hashed_string{}, _position, rules._interactRange );
        if ( recovered.has_value() )
        {
            _ash += *recovered;
            _listGhost.clear();
            ++_stats._recoveries;
        }
    }

    int32 RuinTrialEncounter::findTarget( float32 reach ) const
    {
        using Internal = RuinTrialEncounterInternal;

        int32   best     = Internal::kNoTarget;
        float32 bestDist = reach;
        for ( int32 index = 0; index < static_cast<int32>( _listFoe.size() ); ++index )
        {
            const RuinTrialFoeState& foe = _listFoe[static_cast<size_t>( index )];
            if ( foe._bActive == false || foe._health.isAlive() == false )
                continue;
            const float32 dist = float2::getDistance( _position, foe._position );
            if ( dist <= bestDist )
            {
                best     = index;
                bestDist = dist;
            }
        }
        const bool bBossInReach = _bClimbing || float2::getDistance( _position, _bossPosition ) <= bestDist;
        if ( _boss.isAlive() && bBossInReach )
            best = Internal::kBossTarget;
        return best;
    }

    void RuinTrialEncounter::resolveAttack()
    {
        const RuinTrialRules&   rules  = _pCatalog->getRules();
        const RuinTrialGearDef& gear   = _pCatalog->getGear()[static_cast<size_t>( _gear )];
        const int32             target = findTarget( gear._reach );
        if ( target == RuinTrialEncounterInternal::kNoTarget )
            return;

        float32 damage = gear._damage;
        float32 poise  = gear._poise;
        if ( _bMounted )
            damage *= rules._mountDamageScale * ( _bCharging ? rules._chargeScale : 1.0f );
        if ( _bClimbing )
            damage *= rules._climbDamageScale;
        if ( _transformTimer.isActive() )
            damage *= _pCatalog->getTransform()._damageScale;
        if ( _counterTimer.isActive() )
        {
            _counterTimer.clear();
            damage *= rules._guardCounterScale;
            poise *= rules._guardCounterScale;
            ++_stats._guardCounters;
        }
        damage *= _defense.takeRiposte( _pCatalog->getDefense() );

        const RuinTrialStanceDef& stance = _pCatalog->getStances()[static_cast<size_t>( _stance )];
        const hashed_string&      type   = target < 0 ? _pCatalog->getBoss()._type : findFoeDef( target )._type;
        damage *= stance._damageScale;
        if ( stance._strongAgainst == type )
            poise *= stance._poiseScale;

        _focus = MathUtil::min( rules._focusMax, _focus + rules._focusPerHit );
        strike( target, damage, poise );
    }

    void RuinTrialEncounter::strike( int32 foeIndex, float32 damage, float32 poise )
    {
        const RuinTrialRules& rules   = _pCatalog->getRules();
        HealthStateMachine&   health  = foeIndex < 0 ? _boss : _listFoe[static_cast<size_t>( foeIndex )]._health;
        const bool            bBroken = health.isPoiseBroken();
        if ( bBroken )
        {
            damage *= rules._criticalScale;
            ++_stats._criticals;
        }
        const HealthStateMachine::DamageResult applied = health.applyDamage( damage, poise );
        if ( foeIndex < 0 && _immobilizeTimer.isActive() )
        {
            _immobilizeDamage += applied._healthDamage;
            if ( _immobilizeDamage >= _pCatalog->getImmobilize()._breakDamage )
                _immobilizeTimer.clear();
        }
        if ( applied._bDied != SW_TRUE )
            return;
        if ( foeIndex < 0 )
        {
            _ash += _pCatalog->getBoss()._ash;
            _bClimbing = false;
            _phase     = RuinTrialPhase::Cleared;
            return;
        }
        killFoe( foeIndex );
    }

    void RuinTrialEncounter::killFoe( int32 foeIndex )
    {
        const RuinTrialFoeDef& def = findFoeDef( foeIndex );
        ++_stats._kills;
        _ash += def._ash;
        if ( def._bLeader )
            terrify( _listFoe[static_cast<size_t>( foeIndex )]._position );
    }

    void RuinTrialEncounter::terrify( const float2& center )
    {
        const RuinTrialRules& rules = _pCatalog->getRules();
        for ( RuinTrialFoeState& foe : _listFoe )
        {
            const bool bStanding = foe._bActive && foe._health.isAlive();
            if ( bStanding == false || float2::getDistance( center, foe._position ) > rules._terrifyRadius )
                continue;
            foe._flee.start( rules._terrifyDuration );
            foe._windup.clear();
            ++_stats._terrified;
        }
    }

    CounterMove RuinTrialEncounter::findAttackCounter( int32 foeIndex ) const
    {
        const bool                 bBoss      = foeIndex < 0;
        const vector<CounterMove>& listAttack = bBoss ? _pCatalog->getBoss()._listAttack : findFoeDef( foeIndex )._listAttack;
        const uint32               count      = bBoss ? _bossAttackCount : _listFoe[static_cast<size_t>( foeIndex )]._attackCount;
        return listAttack.empty() ? CounterMove::None : listAttack[count % listAttack.size()];
    }

    CounterMove RuinTrialEncounter::findPlayerMove( const float2& attacker ) const
    {
        if ( _jumpTimer.isActive() )
            return CounterMove::Jump;
        if ( _rollTimer.isActive() == false )
            return CounterMove::None;
        const float2  toAttacker = RuinTrialEncounterInternal::toward( _rollOrigin, attacker );
        const float2  direction  = _rollStep.normalizedOr( _facing, MathUtil::kLooseEpsilon );
        const float32 dot        = direction._x * toAttacker._x + direction._y * toAttacker._y;
        return dot >= RuinTrialEncounterInternal::kStepInDot ? CounterMove::StepIn : CounterMove::None;
    }

    CounterMove RuinTrialEncounter::findCounterMove() const
    {
        if ( _pCatalog == nullptr )
            return CounterMove::None;
        const bool bBossAims = _bossWindup.isActive() && float2::getDistance( _bossPosition, _position ) <= _pCatalog->getBoss()._reach;
        if ( bBossAims && findAttackCounter( RuinTrialEncounterInternal::kBossTarget ) != CounterMove::None )
            return findAttackCounter( RuinTrialEncounterInternal::kBossTarget );
        for ( int32 index = 0; index < static_cast<int32>( _listFoe.size() ); ++index )
        {
            const RuinTrialFoeState& foe   = _listFoe[static_cast<size_t>( index )];
            const bool               bAims = foe._health.isAlive() && foe._windup.isActive() && float2::getDistance( foe._position, _position ) <= findFoeDef( index )._reach;
            if ( bAims && findAttackCounter( index ) != CounterMove::None )
                return findAttackCounter( index );
        }
        return CounterMove::None;
    }

    float32 RuinTrialEncounter::getJumpHeight() const
    {
        if ( _jumpTimer.isActive() == false )
            return 0.0f;
        const float32 ratio = _jumpTimer.getRemaining() / _pCatalog->getRules()._jumpTime.toSecondsFloat32();
        return _pCatalog->getRules()._jumpHeight * RuinTrialEncounterInternal::kArcScale * ratio * ( 1.0f - ratio );
    }

    void RuinTrialEncounter::strikePlayer( int32 foeIndex )
    {
        const RuinTrialRules& rules    = _pCatalog->getRules();
        const bool            bBoss    = foeIndex < 0;
        HealthStateMachine&   attacker = bBoss ? _boss : _listFoe[static_cast<size_t>( foeIndex )]._health;
        DefenseState::Attack  attack;
        attack._damage       = ( bBoss ? _pCatalog->getBoss()._damage : findFoeDef( foeIndex )._damage ) * ( _transformTimer.isActive() ? _pCatalog->getTransform()._takenScale : 1.0f );
        attack._counter      = findAttackCounter( foeIndex );
        attack._move         = findPlayerMove( bBoss ? _bossPosition : _listFoe[static_cast<size_t>( foeIndex )]._position );
        attack._bUnblockable = attack._counter != CounterMove::None ? SW_TRUE : SW_FALSE;
        // 파고드는 구르기에도 무적이 있다. 되받기를 먼저 보지 않으면 찌르기가 무적에 흘러 반격이 열리지 않는다
        if ( _player.shouldIgnoreDamage() && attack.isCountered() == false )
            return;
        const DefenseResult result = _defense.resolve( _pCatalog->getDefense(), attack, nullptr );
        if ( result._type == DefenseType::Countered )
        {
            ++_stats._counters;
            (void)attacker.applyDamage( 0.0f, _pCatalog->getDefense()._counterPoise );
            return;
        }
        if ( result._type == DefenseType::Parried )
        {
            ++_stats._parries;
            return;
        }
        const bool bBlocked = result._type == DefenseType::Blocked || result._type == DefenseType::JustBlocked;
        if ( bBlocked )
            _counterTimer.start( rules._guardCounterWindow );
        applyPlayerDamage( attack._damage * result._damageScale );
    }

    void RuinTrialEncounter::applyPlayerDamage( float32 damage )
    {
        if ( _player.shouldIgnoreDamage() )
            return;
        if ( _bMounted && damage > _pCatalog->getRules()._mountThrowDamage )
        {
            _bMounted = false;
            ++_stats._dismounts;
        }
        const HealthStateMachine::DamageResult applied = _player.applyDamage( damage );
        if ( applied._bDied == SW_TRUE )
            die();
    }

    void RuinTrialEncounter::die()
    {
        const RuinTrialRules& rules = _pCatalog->getRules();
        _bClimbing                  = false;
        _bMounted                   = false;
        _cue                        = RuinTrialCue::None;
        // 하던 동작은 쓰러지며 끊긴다. 남기면 일어선 자리에서 구르기 · 휘두르기 · 반격 창이 이어진다
        _rollTimer.clear();
        _jumpTimer.clear();
        _swingTimer.clear();
        _recoveryTimer.clear();
        _counterTimer.clear();
        _defense = DefenseState{};
        if ( _revivesLeft > 0 )
        {
            // 회생: 그 자리에서 일어선다
            --_revivesLeft;
            ++_stats._revives;
            _player.reset();
            (void)_player.applyDamage( rules._playerHealth * ( 1.0f - rules._reviveRatio ) );
            _player.setInvulnerable( RuinTrialEncounterInternal::kReviveGuard );
            return;
        }
        ++_stats._deaths;
        // 이전 혈흔은 사라지고 가진 재를 이 자리에 남긴다
        _stain.drop( hashed_string{}, _position, _ash );
        _ash       = 0;
        _listGhost = _listTrail;
        if ( _stats._deaths > rules._maxDeaths )
        {
            _phase = RuinTrialPhase::Failed;
            return;
        }
        respawn();
    }

    void RuinTrialEncounter::respawn()
    {
        const RuinTrialRules& rules = _pCatalog->getRules();
        _player.reset();
        _boss.reset();
        _staminaGauge.refill();
        _position     = float2{ rules._stakeX, rules._stakeZ };
        _bossPosition = float2{ _pCatalog->getBoss()._x, _pCatalog->getBoss()._z };
        _flasks       = rules._flasks;
        _revivesLeft  = rules._revives;
        _listPhantom.clear();
        _listTrail.clear();
        _bossWindup.clear();
        _immobilizeTimer.clear();
        _transformTimer.clear();
        _bossInterval.start( _pCatalog->getBoss()._interval );
        _bossAttackCount = 0;
        resetFoes();
    }

    void RuinTrialEncounter::updateArts( const RuinTrialCommand& command )
    {
        using Internal = RuinTrialEncounterInternal;

        const auto trySpendFocus = [this]( float32 cost )
        {
            if ( _focus < cost )
                return false;
            _focus -= cost;
            return true;
        };
        const RuinTrialArtDef& transform       = _pCatalog->getTransform();
        const bool             bWantsTransform = command._bTransform && _transformTimer.isActive() == false;
        if ( bWantsTransform && trySpendFocus( transform._focusCost ) )
            _transformTimer.start( transform._duration );
        const RuinTrialArtDef& clone       = _pCatalog->getClone();
        const bool             bWantsClone = command._bClone && countClones() == 0;
        if ( bWantsClone && trySpendFocus( clone._focusCost ) )
        {
            for ( int32 index = 0; index < clone._count; ++index )
            {
                RuinTrialPhantom phantom;
                const float32    side = index % 2 == 0 ? 1.0f : -1.0f;
                phantom._position     = _position + float2{ -_facing._y, _facing._x } * ( side * Internal::kPhantomSpread );
                phantom._life.start( clone._duration );
                phantom._interval.start( clone._interval );
                phantom._bClone = true;
                _listPhantom.push_back( phantom );
            }
        }
        const RuinTrialArtDef& immobilize = _pCatalog->getImmobilize();
        const bool             bInRange   = _boss.isAlive() && float2::getDistance( _position, _bossPosition ) <= _pCatalog->getBoss()._aggroRange;
        const bool             bWantsHold = command._bImmobilize && _immobilizeTimer.isActive() == false;
        const bool             bCanHold   = bWantsHold && bInRange;
        if ( bCanHold && trySpendFocus( immobilize._focusCost ) )
        {
            _immobilizeTimer.start( immobilize._duration );
            _immobilizeDamage = 0.0f;
            _bossWindup.clear();
        }
    }

    void RuinTrialEncounter::updateStandoff( GameSeconds frameTime, const RuinTrialCommand& command )
    {
        using Internal = RuinTrialEncounterInternal;

        const RuinTrialRules& rules = _pCatalog->getRules();
        if ( _cue == RuinTrialCue::None )
        {
            const bool bOccupied = _bMounted || _bClimbing;
            if ( command._bStandoff == false || bOccupied )
                return;
            for ( int32 index = 0; index < static_cast<int32>( _listFoe.size() ); ++index )
            {
                const RuinTrialFoeState& foe       = _listFoe[static_cast<size_t>( index )];
                const bool               bStanding = foe._bActive && foe._health.isAlive();
                const bool               bDuelist  = bStanding && findFoeDef( index )._bDuelist;
                const bool               bReady    = bDuelist && float2::getDistance( _position, foe._position ) <= rules._standoffRange;
                if ( bReady == false )
                    continue;
                _standoffFoe = index;
                _cue         = RuinTrialCue::Ready;
                _feintsLeft  = _random.nextInt( 0, rules._standoffMaxFeints );
                _standoffTimer.start( rules._standoffDelay );
                _swingTimer.clear(); // 칼을 거둔다. 휘두르던 칼이 신호 전에 상대를 베면 죽은 상대와 겨루게 된다
                return;
            }
            return;
        }
        RuinTrialFoeState& foe = _listFoe[static_cast<size_t>( _standoffFoe )];
        if ( command._bStandoff )
        {
            const bool bWon = _cue == RuinTrialCue::Strike;
            _cue            = RuinTrialCue::None;
            if ( bWon )
            {
                ++_stats._standoffWins;
                if ( foe._health.applyDamage( foe._health.getHealth() )._bDied == SW_TRUE )
                    killFoe( _standoffFoe );
                if ( findFoeDef( _standoffFoe )._bLeader == false ) // 우두머리는 쓰러질 때 이미 겁을 줬다
                    terrify( foe._position );
                return;
            }
            applyPlayerDamage( findFoeDef( _standoffFoe )._damage );
            return;
        }
        if ( _standoffTimer.update( frameTime ) == false )
            return;
        switch ( _cue )
        {
            case RuinTrialCue::Ready:
            {
                const bool bFeint = _feintsLeft > 0 && _random.nextChance( Internal::kFeintChance );
                _feintsLeft -= bFeint ? 1 : 0;
                _cue = bFeint ? RuinTrialCue::Feint : RuinTrialCue::Strike;
                _standoffTimer.start( rules._standoffWindow );
                break;
            }
            case RuinTrialCue::Feint:
            {
                _cue = RuinTrialCue::Ready;
                _standoffTimer.start( rules._standoffDelay );
                break;
            }
            case RuinTrialCue::Strike:
            {
                // 늦었다
                _cue = RuinTrialCue::None;
                applyPlayerDamage( findFoeDef( _standoffFoe )._damage );
                break;
            }
            case RuinTrialCue::None:
            {
                break;
            }
        }
    }

    void RuinTrialEncounter::updatePhantoms( GameSeconds frameTime )
    {
        using Internal = RuinTrialEncounterInternal;

        for ( RuinTrialPhantom& phantom : _listPhantom )
        {
            (void)phantom._life.update( frameTime );
            // 일기토는 일대일이다 — 끼어들면 상대가 신호 전에 죽는다. 간격은 흘리지 않는다(끝난 스텝을 놓치면 다시 걸리지 않는다)
            if ( _cue != RuinTrialCue::None )
                continue;
            if ( phantom._interval.update( frameTime ) == false )
                continue;
            const float32  damage   = phantom._bClone ? _pCatalog->getClone()._damage : _pCatalog->getSummon()._damage;
            const Duration interval = phantom._bClone ? _pCatalog->getClone()._interval : _pCatalog->getSummon()._interval;
            phantom._interval.start( interval );
            const bool bBossNear = _boss.isAlive() && float2::getDistance( _position, _bossPosition ) <= _pCatalog->getBoss()._aggroRange;
            if ( bBossNear )
            {
                phantom._position = _bossPosition - Internal::toward( phantom._position, _bossPosition ) * Internal::kPhantomSpread;
                strike( Internal::kBossTarget, damage, 0.0f );
                continue;
            }
            for ( int32 index = 0; index < static_cast<int32>( _listFoe.size() ); ++index )
            {
                RuinTrialFoeState& foe       = _listFoe[static_cast<size_t>( index )];
                const bool         bStanding = foe._bActive && foe._health.isAlive();
                if ( bStanding && float2::getDistance( _position, foe._position ) <= findFoeDef( index )._aggroRange )
                {
                    phantom._position = foe._position;
                    strike( index, damage, 0.0f );
                    break;
                }
            }
        }
        VectorUtil::removeIf( _listPhantom, []( const RuinTrialPhantom& phantom )
        { return phantom._life.isActive() == false; } );
    }

    void RuinTrialEncounter::updateFoes( GameSeconds frameTime )
    {
        using Internal = RuinTrialEncounterInternal;

        for ( int32 index = 0; index < static_cast<int32>( _listFoe.size() ); ++index )
        {
            RuinTrialFoeState&     foe = _listFoe[static_cast<size_t>( index )];
            const RuinTrialFoeDef& def = findFoeDef( index );
            if ( foe._bActive == false || foe._health.isAlive() == false )
                continue;
            foe._health.update( frameTime );
            if ( foe._flee.isActive() )
            {
                (void)foe._flee.update( frameTime );
                foe._position = ( foe._position - Internal::toward( foe._position, _position ) * ( def._speed * Internal::kFleeSpeed * frameTime.count() ) )
                                    .clampedToLength( _pCatalog->getRules()._arenaRadius );
                continue;
            }
            // 일기토 동안에는 나머지도 지켜본다
            const bool bHeld = _bPacified || foe._health.isPoiseBroken();
            if ( bHeld || _cue != RuinTrialCue::None )
                continue;
            const float32 dist = float2::getDistance( foe._position, _position );
            if ( foe._windup.isActive() )
            {
                if ( foe._windup.update( frameTime ) && dist <= def._reach )
                    strikePlayer( index );
                if ( foe._windup.isActive() == false )
                {
                    foe._interval.start( def._interval );
                    ++foe._attackCount;
                }
                continue;
            }
            if ( dist > def._aggroRange )
                continue;
            if ( dist > def._reach * Internal::kArriveSlack )
                foe._position += Internal::toward( foe._position, _position ) * ( def._speed * frameTime.count() );
            (void)foe._interval.update( frameTime );
            if ( foe._interval.isActive() == false && dist <= def._reach )
                foe._windup.start( def._windup );
        }
    }

    void RuinTrialEncounter::updateBoss( GameSeconds frameTime )
    {
        using Internal = RuinTrialEncounterInternal;

        if ( _boss.isAlive() == false )
            return;
        const RuinTrialBossDef& def = _pCatalog->getBoss();
        if ( _bInvaded == false && _boss.getHealthRatio() <= def._invasionRatio )
        {
            _bInvaded = true;
            for ( size_t index = 0; index < _listFoe.size(); ++index )
            {
                if ( _pCatalog->getFoes()[index]._bInvader )
                {
                    _listFoe[index]._bActive = true;
                    ++_stats._invasions;
                }
            }
        }
        const bool bStunned = _boss.isPoiseBroken() || _immobilizeTimer.isActive();
        const bool bWaiting = _bClimbing || _cue != RuinTrialCue::None;
        if ( _bPacified || bStunned )
            return;
        if ( bWaiting )
            return;

        const float32 dist = float2::getDistance( _bossPosition, _position );
        if ( _bossWindup.isActive() )
        {
            if ( _bossWindup.update( frameTime ) )
            {
                // 분신이 있으면 그만큼 확률로 헛친다(분신 하나가 사라진다)
                const int32 clones = countClones();
                if ( clones > 0 && _random.nextChance( static_cast<float32>( clones ) / static_cast<float32>( clones + 1 ) ) )
                {
                    for ( size_t index = 0; index < _listPhantom.size(); ++index )
                    {
                        if ( _listPhantom[index]._bClone )
                        {
                            _listPhantom.erase( _listPhantom.begin() + static_cast<ptrdiff_t>( index ) );
                            break;
                        }
                    }
                }
                else if ( dist <= def._reach )
                {
                    strikePlayer( Internal::kBossTarget );
                }
                _bossInterval.start( def._interval );
                ++_bossAttackCount;
            }
            return;
        }
        if ( dist > def._aggroRange )
            return;
        _bossFacing = Internal::toward( _bossPosition, _position );
        if ( dist > def._reach * Internal::kArriveSlack )
            _bossPosition += _bossFacing * ( def._speed * frameTime.count() );
        (void)_bossInterval.update( frameTime );
        if ( _bossInterval.isActive() == false && dist <= def._reach )
            _bossWindup.start( def._windup );
    }

    void RuinTrialEncounter::placeByBoss( bool bBehind )
    {
        if ( _pCatalog == nullptr )
            return;
        const float32 reach = _pCatalog->getGear()[static_cast<size_t>( _gear )]._reach * RuinTrialEncounterInternal::kArriveSlack;
        _position           = _bossPosition + _bossFacing * ( bBehind ? -reach : reach );
        _facing             = RuinTrialEncounterInternal::toward( _position, _bossPosition );
    }

    void RuinTrialEncounter::placeByFoe( int32 foeIndex )
    {
        const bool bValid = _pCatalog != nullptr && 0 <= foeIndex && foeIndex < static_cast<int32>( _listFoe.size() );
        if ( bValid == false )
            return;
        const float2& foe = _listFoe[static_cast<size_t>( foeIndex )]._position;
        _position         = foe - float2{ _pCatalog->getGear()[static_cast<size_t>( _gear )]._reach * RuinTrialEncounterInternal::kArriveSlack, 0.0f };
        _facing           = RuinTrialEncounterInternal::toward( _position, foe );
    }

    void RuinTrialEncounter::weakenBoss( float32 ratio )
    {
        if ( _pCatalog == nullptr )
            return;
        const float32 target = _pCatalog->getBoss()._health._maxHealth * ratio;
        if ( _boss.getHealth() > target )
            (void)_boss.applyDamage( _boss.getHealth() - target );
    }

    void RuinTrialEncounter::hurtPlayer( float32 damage )
    {
        if ( _pCatalog != nullptr && _phase == RuinTrialPhase::Explore )
            applyPlayerDamage( damage );
    }

    void RuinTrialEncounter::fillFocus()
    {
        if ( _pCatalog != nullptr )
            _focus = _pCatalog->getRules()._focusMax;
    }

    int32 RuinTrialEncounter::countClones() const
    {
        int32 count = 0;
        for ( const RuinTrialPhantom& phantom : _listPhantom )
        {
            count += phantom._bClone ? 1 : 0;
        }
        return count;
    }

    float2 RuinTrialEncounter::computeWind() const
    {
        using Internal = RuinTrialEncounterInternal;

        if ( _pCatalog == nullptr )
            return float2{ 0.0f, 0.0f };
        float2  goal = _bossPosition;
        float32 best = -1.0f;
        for ( int32 index = 0; index < static_cast<int32>( _listFoe.size() ); ++index )
        {
            const RuinTrialFoeState& foe = _listFoe[static_cast<size_t>( index )];
            if ( foe._bActive == false || foe._health.isAlive() == false )
                continue;
            const float32 dist = float2::getDistance( _position, foe._position );
            if ( best < 0.0f || dist < best )
            {
                best = dist;
                goal = foe._position;
            }
        }
        return Internal::toward( _position, goal );
    }

    RuinTrialCommand RuinTrialEncounter::makeBotCommand() const
    {
        using Internal = RuinTrialEncounterInternal;

        RuinTrialCommand command;
        if ( _pCatalog == nullptr || _phase != RuinTrialPhase::Explore )
            return command;
        const RuinTrialGearDef& gear   = _pCatalog->getGear()[static_cast<size_t>( _gear )];
        const int32             target = findTarget( gear._reach );
        command._bFlask                = _player.getHealthRatio() < Internal::kFlaskAt;
        command._bRoll                 = _bossWindup.isActive() && float2::getDistance( _position, _bossPosition ) <= _pCatalog->getBoss()._reach;
        command._bAttack               = target != Internal::kNoTarget;
        if ( command._bAttack == false )
            command._move = computeWind();
        return command;
    }
} // namespace sw
