#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Golf/GolfMatch.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Kits/Genre/Sports/Golf/GolfCatalog.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsTeamCatalog.h"

namespace sw
{
    namespace
    {
        constexpr float32 kMinPower            = 0.02f;  ///< 누르자마자 떼도 공은 움직인다
        constexpr float32 kMinPlannedPower     = 0.08f;  ///< 후보를 고치다 세기가 0 으로 가라앉지 않게 한다
        constexpr float32 kMinPlannedDistance  = 0.3f;   ///< 거의 안 움직인 후보로 세기를 나눌 때의 하한(m)
        constexpr float32 kLayUpRatio          = 0.85f;  ///< 후보가 벌타 자리에 떨어질 때마다 목표를 이 비율로 당긴다
        constexpr float32 kInitialGap          = 1.0e6f; ///< 아직 선 후보가 없다
        constexpr float32 kPercent             = 100.0f; ///< 판정 창 `score` 의 단위
        constexpr float32 kCentimetersPerMeter = 100.0f; ///< 차례는 구멍까지의 거리를 cm 로 견준다
        constexpr int32   kHonorSpan           = 100;    ///< 앞 홀 타수(99 까지)가 1 cm 보다 앞서지 않게 띄우는 폭
    } // namespace

    GolfMatch::GolfMatch()
        : _pCatalog{ nullptr }
        , _pBot{ nullptr }
        , _course{}
        , _arrSkill{}
        , _eventBuffer{}
        , _arrHuman{}
        , _bBotsHeld{ SW_FALSE }
    {
    }

    void GolfMatch::initialize( const GolfCatalog& catalog, const GolfBotDef& bot, const SportsTeamDef& home, const SportsTeamDef& away, uint32 seed )
    {
        _pCatalog = &catalog;
        _pBot     = &bot;
        _timestep = FixedTimestep{ constant::time::kDefaultFixedStepSeconds, constant::time::kDefaultMaxFrameSeconds };
        _random.setSeed( seed );
        _match.initialize( MatchRules{}, _timestep.getStep() );
        _turnOrder.initialize( TurnOrderMode::Rounds, _random.nextUint() );
        _listPlayer.assign( SportsSide::kCount, GolfPlayer{} );
        _listInput.assign( SportsSide::kCount, GolfInput{} );
        const array<const SportsTeamDef*, SportsSide::kCount> arrTeam{ &home, &away };
        for ( int32 side = 0; side < SportsSide::kCount; ++side )
        {
            const SportsTeamDef& team = *arrTeam[side];
            (void)_match.addParticipant( _match.addTeam( team._id ), team._id ); // 방금 더한 팀이라 거절되지 않는다
            const StatBlock& stats    = team._listPlayer.front()._stats;
            _arrSkill[side]._power    = stats.getValue( hashed_string( kPowerStat ) );
            _arrSkill[side]._accuracy = stats.getValue( hashed_string( kAccuracyStat ) );
            _arrSkill[side]._putter   = stats.getValue( hashed_string( kPutterStat ) );
        }
        openHole( 0 );
    }

    void GolfMatch::start()
    {
        _match.start();
        startNextTurn();
    }

    void GolfMatch::update( GameSeconds frameTime )
    {
        const int32 stepCount = _timestep.consume( frameTime ).getCount();
        for ( int32 index = 0; index < stepCount; ++index )
        {
            step();
        }
    }

    void GolfMatch::setHuman( int32 side, bool bHuman )
    {
        if ( isHuman( side ) == bHuman )
            return;
        _arrHuman[side]  = bHuman ? SW_TRUE : SW_FALSE;
        _listInput[side] = GolfInput{};
    }

    void GolfMatch::setInput( int32 side, const GolfInput& input )
    {
        // 눌림은 다음 걸음까지 모은다. 프레임이 걸음보다 잦아도 잃지 않는다.
        GolfInput merged = input;
        merged._bSwingPressed |= _listInput[side]._bSwingPressed;
        merged._bClubPressed |= _listInput[side]._bClubPressed;
        _listInput[side] = merged;
    }

    float32 GolfMatch::computeShotTimeLeft() const
    {
        return _phase == GolfPhase::Aiming ? MathUtil::max( 0.0f, _pCatalog->getRules()._shotTime.toSecondsFloat32() - getPhaseTime() ) : 0.0f;
    }

    float32 GolfMatch::computePower() const
    {
        if ( _phase == GolfPhase::Aiming )
            return 0.0f;
        if ( _phase == GolfPhase::Charging )
            return MathUtil::saturate( getPhaseTime() / _pCatalog->getSwing()._chargeTime.toSecondsFloat32() );
        return _shot._power;
    }

    float32 GolfMatch::computeImpactTimeLeft() const
    {
        return _pCatalog->getSwing()._impactTime.toSecondsFloat32() - getPhaseTime();
    }

    float32 GolfMatch::computePinDistance() const
    {
        return float3::getHorizontalDistance( _ball._position, _course.getPin() );
    }

    void GolfMatch::pollEvents( vector<GolfEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    void GolfMatch::serializeState( StateIO& io )
    {
        io.reflected( *this );
        if ( io.isOk() == false || io.isWriting() )
            return;
        const int32 clubCount    = static_cast<int32>( _pCatalog->getClubs().size() );
        const bool  bCountsMatch = _listPlayer.size() == static_cast<size_t>( SportsSide::kCount ) && _listInput.size() == static_cast<size_t>( SportsSide::kCount ) &&
                                   _match.getTeamCount() == SportsSide::kCount;
        const bool  bClubsKnown  = _shot._club < clubCount && _plan._best._club < clubCount && _plan._candidate._club < clubCount;
        const bool  bHoleKnown   = _hole < static_cast<int32>( _pCatalog->getHoles().size() );
        const bool  bRowsKnown   = bClubsKnown && bHoleKnown;
        const bool  bStateValid  = bCountsMatch && bRowsKnown;
        if ( io.validate( bStateValid && _phaseStartStep <= _stepCount ) == false )
            return;
        _course.initialize( *_pCatalog, _pCatalog->getHoles()[_hole], _wind );
        _eventBuffer.clear();
    }

    void GolfMatch::step()
    {
        if ( _match.getPhase() != MatchPhase::InProgress )
            return;
        _stepCount.advance();
        _match.update();
        const GolfInput input = makeInput();
        switch ( _phase )
        {
            case GolfPhase::Aiming:
            {
                updateAiming( input );
                break;
            }
            case GolfPhase::Charging:
            {
                updateCharging( input );
                break;
            }
            case GolfPhase::Impact:
            {
                updateImpact( input );
                break;
            }
            case GolfPhase::BallMoving:
            {
                updateBall();
                break;
            }
            case GolfPhase::Settling:
            {
                if ( getPhaseTime() >= _pCatalog->getRules()._settleTime.toSecondsFloat32() )
                    startNextTurn();
                break;
            }
            case GolfPhase::Count:
            {
                break;
            }
        }
        for ( GolfInput& stored : _listInput )
        {
            stored._bSwingPressed = SW_FALSE;
            stored._bClubPressed  = SW_FALSE;
        }
    }

    void GolfMatch::setPhase( GolfPhase phase )
    {
        _phase          = phase;
        _phaseStartStep = _stepCount;
    }

    GolfInput GolfMatch::makeInput() const
    {
        if ( isHuman( _current ) )
            return _listInput[_current];
        GolfInput input;
        if ( _bBotsHeld == SW_TRUE )
            return input;
        const float32 phaseTime = getPhaseTime();
        const bool    bReady    = _phase == GolfPhase::Aiming && _plan._bDone == SW_TRUE && phaseTime >= _pBot->_reactionTime.toSecondsFloat32();
        const bool    bImpact   = _phase == GolfPhase::Impact && phaseTime >= _botPressTime;
        const bool    bHolding  = _phase == GolfPhase::Charging && phaseTime < _botHoldTime;
        input._bSwingPressed    = bReady || bImpact ? SW_TRUE : SW_FALSE;
        input._bSwingHeld       = bReady || bHolding ? SW_TRUE : SW_FALSE;
        return input;
    }

    // --- 단계 -------------------------------------------------------------------------------------

    void GolfMatch::updateAiming( const GolfInput& input )
    {
        updatePlan();
        if ( computeShotTimeLeft() <= 0.0f )
        {
            abandonHole();
            setPhase( GolfPhase::Settling );
            return;
        }
        const GolfSwingDef& swing   = _pCatalog->getSwing();
        const float32       seconds = _timestep.getStep().count();
        if ( input._bClubPressed == SW_TRUE )
        {
            _shot._club = ( _shot._club + 1 ) % static_cast<int32>( _pCatalog->getClubs().size() );
            startPlan( _shot._club );
        }
        if ( input._turn != 0.0f )
        {
            _shot._yaw += input._turn * swing._turnSpeed.radians() * seconds;
            _bAimTouched = SW_TRUE;
        }
        _shot._curve = MathUtil::clamp( _shot._curve + input._curve * swing._spinSpeed * seconds, -1.0f, 1.0f );
        _shot._lift  = MathUtil::clamp( _shot._lift + input._lift * swing._spinSpeed * seconds, -1.0f, 1.0f );
        if ( input._bSwingPressed == SW_FALSE )
            return;
        if ( isHuman( _current ) == false )
        {
            const float32 powerError = _pBot->_powerError.toSecondsFloat32();
            _botHoldTime             = _plan._best._power * swing._chargeTime.toSecondsFloat32() + _random.nextRange( -powerError, powerError );
        }
        setPhase( GolfPhase::Charging );
    }

    void GolfMatch::updateCharging( const GolfInput& input )
    {
        const float32 power = computePower();
        if ( input._bSwingHeld == SW_TRUE && power < 1.0f )
            return;
        _shot._power = MathUtil::max( power, kMinPower );
        if ( isHuman( _current ) == false )
        {
            const float32 impactError = _pBot->_impactError.toSecondsFloat32();
            _botPressTime             = _pCatalog->getSwing()._impactTime.toSecondsFloat32() + _random.nextRange( -impactError, impactError );
        }
        setPhase( GolfPhase::Impact );
    }

    void GolfMatch::updateImpact( const GolfInput& input )
    {
        const GolfSwingDef& swing    = _pCatalog->getSwing();
        const bool          bExpired = swing._impact.hasExpired( swing._impactTime.toSecondsFloat32(), getPhaseTime() );
        if ( input._bSwingPressed == SW_TRUE || bExpired )
            strikeBall( getPhaseTime() );
    }

    void GolfMatch::strikeBall( float32 pressTime )
    {
        const GolfSwingDef&       swing     = _pCatalog->getSwing();
        const TimingJudge::Result timing    = swing._impact.judge( swing._impactTime.toSecondsFloat32(), pressTime );
        const float32             bonus     = timing.isHit() ? static_cast<float32>( timing._pWindow->_score ) / kPercent : 0.0f;
        const bool                bPutter   = _pCatalog->getClubs()[_shot._club].isPutter();
        const float32             precision = bPutter ? _arrSkill[_current]._putter : _arrSkill[_current]._accuracy;
        GolfShot                  struck    = _shot;
        struck._yaw += timing._offset * swing._timingError.radians() * ( 1.0f - bonus ) * ( 1.0f - precision );
        struck._power *= timing.isHit() ? 1.0f : swing._missPower;
        _ball = makeStruckBall( _current, struck );
        ++getCurrentPlayer()._strokes;
        pushEvent( GolfEventType::ShotTaken, getCurrentPlayer()._strokes );
        if ( timing.isHit() == false )
            pushEvent( GolfEventType::ShotMissed, 0 );
        setPhase( GolfPhase::BallMoving );
    }

    BallState GolfMatch::makeStruckBall( int32 side, const GolfShot& shot ) const
    {
        const GolfClubDef&  club      = _pCatalog->getClubs()[shot._club];
        const GolfSwingDef& swing     = _pCatalog->getSwing();
        const float3&       position  = _listPlayer[side]._ball;
        const float32       strength  = club.isPutter() ? 1.0f : MathUtil::lerp( swing._weakRatio, 1.0f, _arrSkill[side]._power );
        const float32       speed     = club._speed * shot._power * strength * _course.getGround( position )._power;
        const float3        direction = OrientationUtil::computeForward( shot._yaw );
        const float32       angle     = club._launchAngle.radians();

        BallState ball;
        ball._position = position;
        ball._velocity = ( direction * MathUtil::cos( angle ) + float3::Up * MathUtil::sin( angle ) ) * speed;
        ball._phase    = club.isPutter() ? BallPhase::Rolling : BallPhase::Flight;
        if ( club.isPutter() == false )
            ball._spin = float3::Up * ( shot._curve * swing._sideSpin ) - float3::Up.cross( direction ) * ( club._backSpin * ( 1.0f + shot._lift ) );
        return ball;
    }

    void GolfMatch::updateBall()
    {
        const GolfRules&     rules  = _pCatalog->getRules();
        const GolfBallResult result = _course.advanceBall( _ball, _timestep.getStep() );
        if ( result == GolfBallResult::Moving && getPhaseTime() < rules._ballTimeLimit.toSecondsFloat32() )
            return;
        GolfPlayer& player = getCurrentPlayer();
        if ( result == GolfBallResult::InHole )
        {
            player._bDone = SW_TRUE;
            pushEvent( GolfEventType::HoleCompleted, player._strokes );
        }
        else if ( result == GolfBallResult::Penalty )
        {
            const int32 penalty = _course.computePenalty( _ball._position );
            player._strokes += penalty;
            pushEvent( GolfEventType::PenaltyTaken, penalty );
        }
        else
        {
            player._ball = _ball._position;
        }
        if ( player._bDone == SW_FALSE && player._strokes >= rules._strokeLimit )
            abandonHole();
        setPhase( GolfPhase::Settling );
    }

    // --- 알맞은 샷 찾기 ---------------------------------------------------------------------------

    int32 GolfMatch::findDefaultClub() const
    {
        const vector<GolfClubDef>& listClub = _pCatalog->getClubs();
        const int32                putter   = static_cast<int32>( listClub.size() ) - 1; // 마지막 줄이다(`GolfCatalog::loadRoot`)
        if ( _course.getGround( _ball._position )._bGreen )
            return putter;
        const float32 distance = computePinDistance();
        int32         club     = 0;
        for ( int32 index = 1; index < putter && listClub[index]._range >= distance; ++index )
        {
            club = index;
        }
        return club;
    }

    void GolfMatch::aimCandidateAtTarget()
    {
        const float3& from      = _listPlayer[_current]._ball;
        const float32 distance  = float3::getHorizontalDistance( from, _plan._target );
        const float32 range     = _pCatalog->getClubs()[_plan._candidate._club]._range;
        _plan._candidate._yaw   = OrientationUtil::computeYaw( _plan._target - from );
        _plan._candidate._power = MathUtil::clamp( MathUtil::sqrt( distance / range ), kMinPlannedPower, 1.0f );
    }

    void GolfMatch::startPlan( int32 club )
    {
        _plan                  = GolfPlan{};
        _plan._target          = _course.getPin().getHorizontal();
        _plan._bestGap         = kInitialGap;
        _plan._candidate._club = club;
        aimCandidateAtTarget();
        _plan._best = _plan._candidate;
        _plan._ball = makeStruckBall( _current, _plan._candidate );
    }

    void GolfMatch::updatePlan()
    {
        const StepSeconds stepTime     = _timestep.getStep();
        const float32     limitSeconds = _pCatalog->getRules()._ballTimeLimit.toSecondsFloat32();
        for ( int32 count = 0; count < _pCatalog->getPlan()._ballStepCount && _plan._bDone == SW_FALSE; ++count )
        {
            const GolfBallResult result = _course.advanceBall( _plan._ball, stepTime );
            ++_plan._ballStepCount;
            if ( result != GolfBallResult::Moving || static_cast<float32>( _plan._ballStepCount ) * stepTime.count() >= limitSeconds )
                finishAttempt( result );
        }
    }

    void GolfMatch::finishAttempt( GolfBallResult result )
    {
        const float3& from = _listPlayer[_current]._ball;
        const float32 gap  = result == GolfBallResult::InHole ? 0.0f : float3::getHorizontalDistance( _plan._ball._position, _course.getPin() );
        if ( result != GolfBallResult::Penalty && gap < _plan._bestGap )
        {
            _plan._best    = _plan._candidate;
            _plan._bestGap = gap;
        }
        ++_plan._attempt;
        if ( result == GolfBallResult::InHole || _plan._attempt >= _pCatalog->getPlan()._attemptCount )
        {
            _plan._bDone = SW_TRUE;
            if ( _bAimTouched == SW_FALSE )
                _shot._yaw = _plan._best._yaw;
            return;
        }
        if ( result == GolfBallResult::Penalty )
        {
            _plan._target = float3::lerp( from.getHorizontal(), _plan._target, kLayUpRatio );
            aimCandidateAtTarget();
        }
        else
        {
            // 거리는 속력의 제곱에 가깝게 늘므로 비율의 제곱근으로 고치고, 옆으로 샌 각은 그대로 되돌린다.
            const float32 wanted  = float3::getHorizontalDistance( from, _plan._target );
            const float32 reached = MathUtil::max( kMinPlannedDistance, float3::getHorizontalDistance( from, _plan._ball._position ) );
            _plan._candidate._yaw += OrientationUtil::computeYaw( _plan._target - from ) - OrientationUtil::computeYaw( _plan._ball._position - from );
            _plan._candidate._power = MathUtil::clamp( _plan._candidate._power * MathUtil::sqrt( wanted / reached ), kMinPlannedPower, 1.0f );
        }
        _plan._ball          = makeStruckBall( _current, _plan._candidate );
        _plan._ballStepCount = 0;
    }

    // --- 판의 흐름 --------------------------------------------------------------------------------

    void GolfMatch::openHole( int32 hole )
    {
        const GolfHoleDef& holeDef = _pCatalog->getHoles()[hole];
        _hole                      = hole;
        _wind                      = float3::fromHorizontal( _random.nextInDisk( holeDef._windLimit ) );
        _course.initialize( *_pCatalog, holeDef, _wind );
        for ( int32 side = 0; side < SportsSide::kCount; ++side )
        {
            GolfPlayer& player = _listPlayer[side];
            player._total += player._strokes;
            player._lastStrokes = player._strokes;
            player._strokes     = 0;
            player._bDone       = SW_FALSE;
            player._ball        = _course.computeBallPosition( holeDef._tee );
            _turnOrder.addCombatant( side, 1.0f );
        }
    }

    void GolfMatch::startNextTurn()
    {
        const optional<int32> winner = findDecidedWinner();
        if ( winner.has_value() )
        {
            _match.finishMatch( *winner );
            return;
        }
        const bool bHoleDone = _listPlayer[SportsSide::kHome]._bDone == SW_TRUE && _listPlayer[SportsSide::kAway]._bDone == SW_TRUE;
        if ( bHoleDone && _hole + 1 >= static_cast<int32>( _pCatalog->getHoles().size() ) )
        {
            _match.finishMatch( nullopt ); // 한쪽이 적었으면 위에서 끝났다
            return;
        }
        if ( bHoleDone )
            openHole( _hole + 1 );
        for ( int32 side = 0; side < SportsSide::kCount; ++side )
        {
            const GolfPlayer& player = _listPlayer[side];
            if ( player._bDone == SW_TRUE )
            {
                _turnOrder.removeCombatant( side );
                continue;
            }
            const float32 distance = float3::getHorizontalDistance( player._ball, _course.getPin() );
            _turnOrder.setPriority( side, static_cast<int32>( distance * kCentimetersPerMeter ) * kHonorSpan - player._lastStrokes );
        }
        _turnOrder.restartRound();
        _current = _turnOrder.next().value( SW_FUNCTION_SIGNATURE ); // 둘 다 마쳤으면 새 홀을 열었다

        _ball           = BallState{};
        _ball._position = getCurrentPlayer()._ball;
        _shot           = GolfShot{};
        _shot._club     = findDefaultClub();
        _shot._yaw      = OrientationUtil::computeYaw( _course.getPin() - _ball._position );
        _bAimTouched    = SW_FALSE;
        startPlan( _shot._club );
        setPhase( GolfPhase::Aiming );
    }

    void GolfMatch::abandonHole()
    {
        GolfPlayer& player = getCurrentPlayer();
        player._strokes    = _pCatalog->getRules()._strokeLimit;
        player._bDone      = SW_TRUE;
        pushEvent( GolfEventType::HoleAbandoned, player._strokes );
    }

    optional<int32> GolfMatch::findDecidedWinner() const
    {
        const int32                      strokeLimit = _pCatalog->getRules()._strokeLimit;
        const int32                      holesLeft   = static_cast<int32>( _pCatalog->getHoles().size() ) - 1 - _hole;
        array<int32, SportsSide::kCount> arrBest{};
        array<int32, SportsSide::kCount> arrWorst{};
        for ( int32 side = 0; side < SportsSide::kCount; ++side )
        {
            const GolfPlayer& player = _listPlayer[side];
            const bool        bDone  = player._bDone == SW_TRUE;
            arrBest[side]            = computeTotalStrokes( side ) + ( bDone ? 0 : 1 ) + holesLeft;
            arrWorst[side]           = ( bDone ? computeTotalStrokes( side ) : player._total + strokeLimit ) + holesLeft * strokeLimit;
        }
        if ( arrWorst[SportsSide::kHome] < arrBest[SportsSide::kAway] )
            return SportsSide::kHome;
        if ( arrWorst[SportsSide::kAway] < arrBest[SportsSide::kHome] )
            return SportsSide::kAway;
        return nullopt;
    }

    void GolfMatch::pushEvent( GolfEventType type, int32 value )
    {
        GolfEvent event;
        event._side  = _current;
        event._value = value;
        event._type  = type;
        _eventBuffer.push( event );
    }
} // namespace sw
