#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Basketball/BasketballMatch.h"

#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsTeamCatalog.h"

namespace sw
{
    namespace
    {
        constexpr float32 kArriveDistance = 0.5f;   ///< 봇은 자리에서 이만큼 안에 들면 걸음을 줄인다(m)
        constexpr float32 kDriveRatio     = 0.5f;   ///< 파고드는 봇이 멈추는 자리(가까운 슛 거리의 비율)
        constexpr float32 kPercent        = 100.0f; ///< 판정 창 `score` 의 단위
        constexpr int64   kPredictSeconds = 3;      ///< 임자 없는 공을 앞서 세는 시간. 가장 높은 슛이 떨어지고도 남는다
    } // namespace

    BasketballMatch::BasketballMatch()
        : _pCatalog{ nullptr }
        , _pBot{ nullptr }
        , _world{}
        , _listSkill{}
        , _listPath{}
        , _listOrder{}
        , _eventBuffer{}
        , _arrHuman{}
        , _bBotsHeld{ SW_FALSE }
    {
    }

    void BasketballMatch::initialize( const BasketballCatalog& catalog, const BasketballBotDef& bot, const SportsTeamDef& home, const SportsTeamDef& away, uint32 seed )
    {
        _pCatalog = &catalog;
        _pBot     = &bot;
        _timer    = FixedStepTimer{ constant::time::kDefaultFixedStepSeconds, constant::time::kDefaultMaxFrameSeconds };
        _random.setSeed( seed );
        _clock.initialize( catalog.getPeriod() );

        const BasketballFieldDef& field = catalog.getField();
        const float3              pole  = float3::fromHorizontal( field._polePosition );
        _world                          = BallShapeWorld{};
        _world.addPlane( float3{}, float3::Up, field._floorSurface );
        _world.addBox( field._boardMin, field._boardMax, field._boardSurface );
        _world.addRing( field._rimCenter, field._rimRadius, field._rimHalfThickness, field._rimSurface );
        _world.addCapsule( pole, pole + float3::Up * field._boardMin._y, field._poleRadius, field._boardSurface );

        MatchRules rules;
        rules._scoreLimit = catalog.getRules()._scoreLimit;
        _match.initialize( rules, _timer.getStep() );
        _listSkill.clear();
        for ( const SportsTeamDef* const pTeam : { &home, &away } )
        {
            (void)_match.addParticipant( _match.addTeam( pTeam->_id ), pTeam->_id ); // 방금 더한 팀이라 거절되지 않는다
            for ( int32 index = 0; index < kTeamSize; ++index )
            {
                const StatBlock& stats = pTeam->_listPlayer[index]._stats;
                Skill            skill;
                skill._shooting = stats.getValue( hashed_string( kShootingStat ) );
                skill._speed    = stats.getValue( hashed_string( kSpeedStat ) );
                skill._handling = stats.getValue( hashed_string( kHandlingStat ) );
                skill._defense  = stats.getValue( hashed_string( kDefenseStat ) );
                skill._rebound  = stats.getValue( hashed_string( kReboundStat ) );
                _listSkill.push_back( skill );
            }
        }

        _listPlayer.assign( kPlayerCount, BasketballPlayer{} );
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            // 한 걸음에 여섯 명이 함께 생각하지 않게 첫 생각을 나눠 놓는다.
            _listPlayer[player]._thinkTimer.start( bot._thinkInterval.scaledBy( static_cast<float64>( player + 1 ) / kPlayerCount ) );
        }
        _listInput.assign( SportsSide::kCount, BasketballInput{} );
        _listActive = { 0, kTeamSize };
    }

    void BasketballMatch::start()
    {
        _match.start();
        restartPlay( SportsSide::kHome );
    }

    void BasketballMatch::update( GameSeconds frameTime )
    {
        const int32 stepCount = _timer.consume( frameTime ).getCount();
        for ( int32 index = 0; index < stepCount; ++index )
        {
            step();
        }
    }

    void BasketballMatch::setHuman( int32 side, bool bHuman )
    {
        if ( isHuman( side ) == bHuman )
            return;
        _arrHuman[side]  = bHuman ? SW_TRUE : SW_FALSE;
        _listInput[side] = BasketballInput{};
    }

    void BasketballMatch::setInput( int32 side, const BasketballInput& input )
    {
        // 눌림은 다음 걸음까지 모은다. 프레임이 걸음보다 잦아도 잃지 않는다.
        BasketballInput& stored = _listInput[side];
        stored._moveX           = input._moveX;
        stored._moveZ           = input._moveZ;
        stored._bShootHeld      = input._bShootHeld;
        stored._bShootPressed |= input._bShootPressed;
        stored._bPassPressed |= input._bPassPressed;
    }

    float32 BasketballMatch::getShotCharge() const
    {
        return _bCharging == SW_TRUE ? getChargeTime().count() / _pCatalog->getShot()._chargeTime.toSecondsFloat32() : 0.0f;
    }

    float32 BasketballMatch::computeJumpLift( int32 player ) const
    {
        const Countdown& jump = _listPlayer[player]._jumpTimer;
        if ( jump.isActive() == false )
            return 0.0f;
        const BasketballHandlingDef& handling = _pCatalog->getHandling();
        return handling._jumpHeight * MathUtil::sin( jump.getProgress( handling._jumpTime ) * MathUtil::kPi );
    }

    void BasketballMatch::pollEvents( vector<BasketballEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    void BasketballMatch::serializeState( StateIO& io )
    {
        io.reflected( *this );
        if ( io.isOk() == false || io.isWriting() )
            return;
        const bool bCountsMatch = _listPlayer.size() == static_cast<size_t>( kPlayerCount ) && _listInput.size() == static_cast<size_t>( SportsSide::kCount ) &&
                                  _listActive.size() == static_cast<size_t>( SportsSide::kCount ) && _match.getTeamCount() == SportsSide::kCount;
        if ( io.validate( bCountsMatch ) == false )
            return;
        for ( int32 side = 0; side < SportsSide::kCount; ++side )
        {
            const int32 active = _listActive[side];
            io.validate( 0 <= active && active < kPlayerCount && getSide( active ) == side );
        }
        io.validate( ( _carrier != kNoPlayer ) == ( _ball._phase == BallPhase::Held ) );
        io.validate( _chargeStartStep <= _stepCount );
        _eventBuffer.clear();
    }

    void BasketballMatch::step()
    {
        if ( _match.getPhase() != MatchPhase::InProgress )
            return;
        const StepSeconds stepTime = _timer.getStep();
        _stepCount.advance();
        _match.update();
        updateActivePlayers();
        updateThinking( stepTime );

        array<BasketballInput, kPlayerCount> arrInput{};
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            arrInput[player] = makeInput( player );
        }
        movePlayers( arrInput, stepTime );

        if ( isDeadBall() )
        {
            (void)_pCatalog->getBall().step( _ball, _world, stepTime ); // 닿았는지는 산 공에서만 뜻이 있다
            if ( _deadBallTimer.update( stepTime ) )
                restartPlay( _attackSide );
        }
        else
        {
            const int32 carrier = _carrier;
            for ( int32 player = 0; player < kPlayerCount && _carrier == carrier; ++player ) // 공이 넘어가면 남은 단추는 앞 상황에서 누른 것이라 버린다
            {
                applyActions( player, arrInput[player] );
            }
            if ( _carrier != kNoPlayer )
                updateHeldBall();
            else
                updateLooseBall( stepTime );
            updateClocks( stepTime );
        }

        for ( BasketballInput& input : _listInput )
        {
            input._bShootPressed = SW_FALSE;
            input._bPassPressed  = SW_FALSE;
        }
        for ( BasketballPlayer& player : _listPlayer )
        {
            player._botInput = BasketballInput{};
        }
    }

    // --- 생각 -------------------------------------------------------------------------------------

    void BasketballMatch::updateActivePlayers()
    {
        const float3 ballPoint = _carrier != kNoPlayer ? _ball._position : _landingPoint;
        for ( int32 side = 0; side < SportsSide::kCount; ++side )
        {
            int32& active = _listActive[side];
            if ( _carrier != kNoPlayer && getSide( _carrier ) == side )
            {
                active = _carrier;
                continue;
            }
            const float32 margin       = _pCatalog->getHandling()._switchGap;
            const float32 activeGap    = float3::getHorizontalDistance( _listPlayer[active]._body._position, ballPoint );
            int32         nearest      = active;
            float32       nearestLimit = activeGap - margin;
            for ( int32 player = side * kTeamSize; player < ( side + 1 ) * kTeamSize; ++player )
            {
                const float32 gap = float3::getHorizontalDistance( _listPlayer[player]._body._position, ballPoint );
                if ( gap >= nearestLimit )
                    continue;
                nearest      = player;
                nearestLimit = gap;
            }
            active = nearest;
        }
    }

    void BasketballMatch::updateThinking( StepSeconds stepTime )
    {
        if ( _bBotsHeld == SW_TRUE )
            return;
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            if ( _listPlayer[player]._thinkTimer.updateRepeat( stepTime, _pBot->_thinkInterval, true ) == false )
                continue;
            assignOrder( player );
            if ( isDeadBall() )
                continue;
            if ( player == _carrier )
                thinkWithBall( player );
            else
                thinkWithoutBall( player );
        }
    }

    void BasketballMatch::assignOrder( int32 player )
    {
        const int32               side       = getSide( player );
        const int32               firstOwn   = side * kTeamSize;
        const int32               firstOther = SportsSide::getOther( side ) * kTeamSize;
        const BasketballFieldDef& field      = _pCatalog->getField();
        array<float3, kTeamSize>  arrTeammate{};
        array<float3, kTeamSize>  arrOpponent{};
        array<float3, kTeamSize>  arrSpot{};
        for ( int32 index = 0; index < kTeamSize; ++index )
        {
            arrTeammate[index] = _listPlayer[firstOwn + index]._body._position;
            arrOpponent[index] = _listPlayer[firstOther + index]._body._position;
            arrSpot[index]     = float3::fromHorizontal( field._listSpot[index]._position );
        }

        TeamBrain brain;
        brain._listTeammate = vector_reference<const float3>( arrTeammate.data(), kTeamSize );
        brain._listOpponent = vector_reference<const float3>( arrOpponent.data(), kTeamSize );
        brain._listSpot     = vector_reference<const float3>( arrSpot.data(), kTeamSize );
        brain._ball         = _landingPoint;
        brain._goal         = getRimGround();
        brain._markDistance = isDeadBall() ? _pCatalog->getRules()._restartGap : _pBot->_markDistance;
        brain._bBallLoose   = _carrier == kNoPlayer && isDeadBall() == false ? SW_TRUE : SW_FALSE;
        brain._bAttacking   = _attackSide == side ? SW_TRUE : SW_FALSE;
        if ( _carrier != kNoPlayer && getSide( _carrier ) == side )
            brain._carrier = _carrier - firstOwn;
        brain.assignOrders( _listOrder );
        _listPlayer[player]._order = _listOrder[player - firstOwn];
    }

    void BasketballMatch::thinkWithBall( int32 player )
    {
        if ( _bCharging == SW_TRUE )
            return;
        BasketballPlayer& self        = _listPlayer[player];
        const float32     rimDistance = computeRimDistance( player );
        int32             opponent    = kNoPlayer;
        const float32     openness    = findNearestOpponent( player, opponent );
        const bool        bLate       = _shotClock.getRemaining() <= _pBot->_lateShotTime.toSecondsFloat32();
        const bool        bOpenShot   = rimDistance <= _pBot->_shotRange && openness >= _pBot->_shotOpenness;
        const bool        bGoodShot   = bOpenShot || rimDistance <= _pBot->_closeRange;
        if ( bLate || bGoodShot )
        {
            const float32 releaseError    = _pBot->_releaseError.toSecondsFloat32() * ( 1.0f - _listSkill[player]._shooting );
            self._botHoldTime             = _pCatalog->getShot()._chargeTime.toSecondsFloat32() + _random.nextRange( -releaseError, releaseError );
            self._botInput._bShootPressed = SW_TRUE;
            return;
        }

        float32     teammateOpenness = 0.0f;
        const int32 teammate         = findOpenTeammate( player, teammateOpenness );
        const bool  bWantsPass       = openness < _pBot->_shotOpenness && teammateOpenness > openness;
        if ( bWantsPass && _random.nextChance( _pBot->_passChance ) )
        {
            self._order._target          = _listPlayer[teammate]._body._position; // 이동이 곧 패스하는 쪽이다
            self._botInput._bPassPressed = SW_TRUE;
            return;
        }
        const float3 rim    = getRimGround();
        const float3 away   = ( self._body._position - rim ).getHorizontal().normalizedOr( -float3::UnitZ, MathUtil::kEpsilon );
        self._order._target = rim + away * ( _pBot->_closeRange * kDriveRatio );
    }

    void BasketballMatch::thinkWithoutBall( int32 player )
    {
        BasketballPlayer& self = _listPlayer[player];
        if ( _carrier == kNoPlayer )
        {
            const float32 gap         = float3::getHorizontalDistance( self._body._position, _ball._position );
            const bool    bAboveHands = _bShotLive == SW_FALSE && _ball._position._y > _pCatalog->getHandling()._handHeight;
            if ( bAboveHands && gap <= _pCatalog->getHandling()._catchRadius )
                self._botInput._bShootPressed = SW_TRUE;
            return;
        }
        if ( getSide( _carrier ) == getSide( player ) )
            return;
        const float32 gap = float3::getHorizontalDistance( self._body._position, _listPlayer[_carrier]._body._position );
        if ( _bCharging == SW_TRUE )
        {
            if ( gap <= _pCatalog->getShot()._pressureRadius && _random.nextChance( _pBot->_blockTryChance ) )
                self._botInput._bShootPressed = SW_TRUE;
            return;
        }
        if ( gap <= _pCatalog->getHandling()._stealRadius && _random.nextChance( _pBot->_stealTryChance ) )
            self._botInput._bPassPressed = SW_TRUE;
    }

    BasketballInput BasketballMatch::makeInput( int32 player ) const
    {
        const int32 side = getSide( player );
        if ( isHuman( side ) && _listActive[side] == player )
            return _listInput[side];
        if ( _bBotsHeld == SW_TRUE )
            return BasketballInput{};
        const BasketballPlayer& self      = _listPlayer[player];
        BasketballInput         input     = self._botInput;
        const bool              bCharging = _bCharging == SW_TRUE && player == _carrier;
        if ( bCharging )
            input._bShootHeld = getChargeTime().count() < self._botHoldTime ? SW_TRUE : SW_FALSE;
        const float3 move = ( self._order._target - self._body._position ).getHorizontal().clampedToLength( kArriveDistance ) * ( 1.0f / kArriveDistance );
        input._moveX      = move._x;
        input._moveZ      = move._z;
        return input;
    }

    // --- 몸 ---------------------------------------------------------------------------------------

    float32 BasketballMatch::computeMaxSpeed( int32 player ) const
    {
        const BasketballHandlingDef& handling = _pCatalog->getHandling();
        const Skill&                 skill    = _listSkill[player];
        const float32                speed    = MathUtil::lerp( handling._minSpeed, handling._maxSpeed, skill._speed );
        return player == _carrier ? speed * MathUtil::lerp( handling._carrySpeedRatio, 1.0f, skill._handling ) : speed;
    }

    void BasketballMatch::movePlayers( const array<BasketballInput, kPlayerCount>& arrInput, StepSeconds stepTime )
    {
        const FieldPlayerRules& bodyRules = _pCatalog->getBody();
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            BasketballPlayer& self      = _listPlayer[player];
            const bool        bShooting = _bCharging == SW_TRUE && player == _carrier;
            const float3      move      = bShooting ? float3{} : float3{ arrInput[player]._moveX, 0.0f, arrInput[player]._moveZ };
            self._body.step( move, computeMaxSpeed( player ), bodyRules, _pCatalog->getField()._bounds, stepTime );
            if ( bShooting )
                self._body._facing = ( getRimGround() - self._body._position ).getHorizontal().normalizedOr( self._body._facing, MathUtil::kEpsilon );
            self._jumpTimer.update( stepTime );
            self._defenseCooldown.update( stepTime );
        }
        for ( int32 first = 0; first < kPlayerCount; ++first )
        {
            for ( int32 second = first + 1; second < kPlayerCount; ++second )
            {
                FieldPlayer::resolveOverlap( _listPlayer[first]._body, _listPlayer[second]._body, bodyRules );
            }
        }
    }

    // --- 공 다루기 --------------------------------------------------------------------------------

    void BasketballMatch::applyActions( int32 player, const BasketballInput& input )
    {
        if ( player == _carrier )
            applyCarrierAction( player, input );
        else
            applyDefenderAction( player, input );
    }

    void BasketballMatch::applyCarrierAction( int32 player, const BasketballInput& input )
    {
        if ( _bCharging == SW_TRUE )
        {
            const bool bReleased = input._bShootHeld == SW_FALSE || getChargeTime().count() >= _pCatalog->getShot()._maxHoldTime.toSecondsFloat32();
            if ( bReleased )
                shoot( player );
            return;
        }
        if ( input._bShootPressed == SW_TRUE )
        {
            _bCharging       = SW_TRUE;
            _chargeStartStep = _stepCount;
        }
        else if ( input._bPassPressed == SW_TRUE )
        {
            pass( player, float3{ input._moveX, 0.0f, input._moveZ } );
        }
    }

    void BasketballMatch::applyDefenderAction( int32 player, const BasketballInput& input )
    {
        BasketballPlayer& self = _listPlayer[player];
        if ( self._defenseCooldown.isActive() )
            return;
        const BasketballHandlingDef& handling = _pCatalog->getHandling();
        if ( input._bShootPressed == SW_TRUE )
        {
            self._jumpTimer.start( handling._jumpTime );
            self._defenseCooldown.start( handling._jumpTime + handling._defenseCooldown );
            return;
        }
        const bool bReachesBall = input._bPassPressed == SW_TRUE && _carrier != kNoPlayer && getSide( _carrier ) != getSide( player );
        if ( bReachesBall == false )
            return;
        self._defenseCooldown.start( handling._defenseCooldown );
        if ( float3::getHorizontalDistance( self._body._position, _listPlayer[_carrier]._body._position ) > handling._stealRadius )
            return;
        const float32 chance = handling._stealChance * ( 1.0f + _listSkill[player]._defense - _listSkill[_carrier]._handling );
        if ( _random.nextChance( chance ) == false )
            return;
        pushEvent( BasketballEventType::Stolen, player, 0 );
        gainBall( player );
    }

    float3 BasketballMatch::computeReleasePoint( int32 player ) const
    {
        const float3  rim      = getRimGround();
        const float3  offset   = ( _listPlayer[player]._body._position - rim ).getHorizontal();
        const float32 distance = MathUtil::max( offset.getLength(), _pCatalog->getShot()._minDistance );
        const float32 height   = _pCatalog->getHandling()._handHeight + computeJumpLift( player );
        return rim + offset.normalizedOr( -float3::UnitZ, MathUtil::kEpsilon ) * distance + float3::Up * height;
    }

    void BasketballMatch::shoot( int32 player )
    {
        const BasketballShotDef&  shot        = _pCatalog->getShot();
        const BasketballRules&    rules       = _pCatalog->getRules();
        const TimingJudge::Result timing      = shot._release.judge( shot._chargeTime.toSecondsFloat32(), getChargeTime().count() );
        const float32             rimDistance = computeRimDistance( player );
        int32                     opponent    = kNoPlayer;
        const float32             openness    = findNearestOpponent( player, opponent );
        const float32             pressure    = MathUtil::saturate( 1.0f - openness / shot._pressureRadius ) * _listSkill[opponent]._defense;
        const float32             bonus       = timing.isHit() ? static_cast<float32>( timing._pWindow->_score ) / kPercent : 0.0f;
        const float32             timingError = timing.isHit() ? 0.0f : MathUtil::abs( timing._offset ) * shot._timingError;
        const float32             rangeError  = rimDistance * shot._distanceError * ( 1.0f - bonus ) * ( 1.0f - _listSkill[player]._shooting );
        const float32             aimError    = timingError + rangeError + pressure * shot._pressureError;

        BallLaunchDesc desc;
        desc._from             = computeReleasePoint( player );
        desc._to               = _pCatalog->getField()._rimCenter + float3::fromHorizontal( _random.nextInDisk( aimError ) );
        desc._apexClearance    = shot._apexClearance + rimDistance * shot._apexPerDistance;
        const float3 direction = ( desc._to - desc._from ).getHorizontal().normalizedOr( float3::UnitZ, MathUtil::kEpsilon );
        desc._spin             = float3::Up.cross( direction ) * -shot._spin;

        BallState state;
        state._position = desc._from;
        state._velocity = _pCatalog->getBall().computeLaunchVelocity( desc, _timer.getStep() );
        state._spin     = desc._spin;
        _shotScore      = rimDistance > rules._arcRadius ? rules._outsideScore : rules._insideScore;
        _bShotLive      = SW_TRUE;
        launchBall( player, state );
        pushEvent( BasketballEventType::ShotTaken, player, _shotScore );
    }

    void BasketballMatch::pass( int32 player, const float3& direction )
    {
        const BasketballHandlingDef& handling = _pCatalog->getHandling();
        const FieldPlayer&           target   = _listPlayer[findPassTarget( player, direction )]._body;
        // 꼭대기 높이가 정해져 있어 날아가는 시간도 정해진다. 그동안 달려갈 만큼 앞을 겨눈다.
        const float32 flightSeconds = 2.0f * MathUtil::sqrt( 2.0f * handling._passApex / _pCatalog->getBall()._gravity );
        const float3  lead          = _pCatalog->getField()._bounds.clampInside( target._position + target._velocity * flightSeconds, _pCatalog->getBody()._bodyRadius );

        BallLaunchDesc desc;
        desc._from          = _listPlayer[player]._body._position + float3::Up * handling._passHeight;
        desc._to            = lead + float3::Up * handling._passHeight;
        desc._apexClearance = handling._passApex;

        BallState state;
        state._position = desc._from;
        state._velocity = _pCatalog->getBall().computeLaunchVelocity( desc, _timer.getStep() );
        _bPassLive      = SW_TRUE;
        launchBall( player, state );
        pushEvent( BasketballEventType::Passed, player, 0 );
    }

    void BasketballMatch::launchBall( int32 player, const BallState& state )
    {
        _ball        = state;
        _ball._phase = BallPhase::Flight;
        _carrier     = kNoPlayer;
        _lastTouch   = player;
        _bCharging   = SW_FALSE;
        _throwTimer.start( _pCatalog->getHandling()._throwDelay );
        refreshLandingPoint();
    }

    void BasketballMatch::gainBall( int32 player )
    {
        const int32 side     = getSide( player );
        const bool  bRebound = _shotScore > 0;
        if ( bRebound )
            pushEvent( BasketballEventType::Rebound, player, 0 );
        if ( bRebound || _attackSide != side )
            _shotClock.start( _pCatalog->getRules()._shotClock );
        _attackSide = side;
        _carrier    = player;
        _lastTouch  = player;
        _shotScore  = 0;
        _bShotLive  = SW_FALSE;
        _bPassLive  = SW_FALSE;
        _bCharging  = SW_FALSE;
        _throwTimer.clear();
        updateHeldBall();
    }

    void BasketballMatch::updateHeldBall()
    {
        const BasketballHandlingDef& handling = _pCatalog->getHandling();
        const FieldPlayer&           body     = _listPlayer[_carrier]._body;
        _ball._phase                          = BallPhase::Held;
        _ball._velocity                       = body._velocity;
        _ball._spin                           = float3{};
        if ( _bCharging == SW_TRUE )
        {
            _ball._position = body._position + float3::Up * handling._handHeight;
            return;
        }
        const float32 bounce = MathUtil::abs( MathUtil::cos( _stepCount.getElapsed( _timer.getStep() ).count() / handling._carryPeriod.toSecondsFloat32() * MathUtil::kPi ) );
        const float32 height = MathUtil::lerp( _pCatalog->getBall()._radius, handling._carryHeight, bounce );
        _ball._position      = body._position + body._facing * handling._carryOffset + float3::Up * height;
    }

    void BasketballMatch::updateLooseBall( StepSeconds stepTime )
    {
        const BallDef&            ballDef  = _pCatalog->getBall();
        const BasketballFieldDef& field    = _pCatalog->getField();
        const float3              previous = _ball._position;
        const bool                bTouched = ballDef.step( _ball, _world, stepTime );
        _throwTimer.update( stepTime );
        if ( bTouched )
            _bPassLive = SW_FALSE;
        if ( _ball._phase != BallPhase::Flight )
            _landingPoint = field._bounds.clampInside( _ball._position.getHorizontal(), _pCatalog->getBody()._bodyRadius );
        else if ( bTouched )
            refreshLandingPoint();

        const float32 openRadius = field._rimRadius - field._rimHalfThickness;
        BallOpening   rim;
        rim._center     = field._rimCenter;
        rim._direction  = float3::Down;
        rim._halfWidth  = float3::UnitX * openRadius;
        rim._halfHeight = float3::UnitZ * openRadius;
        rim._bRound     = SW_TRUE;
        if ( rim.isCrossedBy( previous, _ball._position ) )
        {
            score( getSide( _lastTouch ), _shotScore > 0 ? _shotScore : _pCatalog->getRules()._insideScore );
            return;
        }
        if ( _bShotLive == SW_TRUE )
        {
            const bool bBelowRim = _ball._velocity._y < 0.0f && _ball._position._y < field._rimCenter._y - ballDef._radius;
            if ( tryBlockShot() || bBelowRim == false )
                return;
            _bShotLive = SW_FALSE;
        }
        catchLooseBall();
        if ( _carrier != kNoPlayer )
            return;
        const bool bStuck = _ball._phase == BallPhase::Rest && _ball._position._y > _pCatalog->getHandling()._handHeight; // 백보드 위에 얹혔다
        if ( bStuck || field._bounds.contains( _ball._position ) == false )
        {
            pushEvent( BasketballEventType::OutOfBounds, _lastTouch, 0 );
            startDeadBall( SportsSide::getOther( getSide( _lastTouch ) ) );
        }
    }

    bool BasketballMatch::tryBlockShot()
    {
        if ( _ball._velocity._y <= 0.0f ) // 내려오는 슛은 건드리지 못한다(골텐딩)
            return false;
        const BasketballHandlingDef& handling = _pCatalog->getHandling();
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            const BasketballPlayer& self     = _listPlayer[player];
            const bool              bRivalUp = getSide( player ) != getSide( _lastTouch ) && self._jumpTimer.isActive();
            if ( bRivalUp == false )
                continue;
            const float3  hand  = self._body._position + float3::Up * ( handling._handHeight + computeJumpLift( player ) );
            const float32 reach = handling._blockRadius * _listSkill[player]._defense + _pCatalog->getBall()._radius;
            if ( float3::isWithinDistance( _ball._position, hand, reach ) == false )
                continue;
            BallState blocked = _ball;
            blocked._velocity = ( self._body._position - getRimGround() ).getHorizontal().normalizedOr( -float3::UnitZ, MathUtil::kEpsilon ) * handling._blockSpeed;
            _shotScore        = 0;
            _bShotLive        = SW_FALSE;
            launchBall( player, blocked );
            pushEvent( BasketballEventType::Blocked, player, 0 );
            return true;
        }
        return false;
    }

    void BasketballMatch::catchLooseBall()
    {
        const BasketballHandlingDef& handling        = _pCatalog->getHandling();
        int32                        nearest         = kNoPlayer;
        float32                      nearestDistance = MathUtil::kMaxFloat;
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            const bool bJustThrown = player == _lastTouch && _throwTimer.isActive();
            const bool bTooHigh    = _ball._position._y > handling._handHeight + computeJumpLift( player );
            if ( bJustThrown || bTooHigh )
                continue;
            const bool    bRivalPass = _bPassLive == SW_TRUE && getSide( player ) != getSide( _lastTouch );
            const float32 bonus      = bRivalPass ? 0.0f : _listSkill[player]._rebound * handling._reboundReach;
            const float32 reach      = bRivalPass ? handling._interceptRadius : handling._catchRadius;
            const float32 distance   = float3::getHorizontalDistance( _listPlayer[player]._body._position, _ball._position ) - bonus;
            if ( distance > reach || distance >= nearestDistance )
                continue;
            nearest         = player;
            nearestDistance = distance;
        }
        if ( nearest == kNoPlayer )
            return;
        if ( _bPassLive == SW_TRUE && getSide( nearest ) != getSide( _lastTouch ) )
            pushEvent( BasketballEventType::Stolen, nearest, 0 );
        gainBall( nearest );
    }

    void BasketballMatch::refreshLandingPoint()
    {
        _pCatalog->getBall().predict( _ball, _world, _timer.getStep(), Duration::fromSeconds( kPredictSeconds ), _listPath );
        float3 landing  = _ball._position;
        float3 previous = _ball._position;
        for ( const float3& position : _listPath )
        {
            const bool bReachable = position._y < previous._y && position._y <= _pCatalog->getHandling()._handHeight;
            landing               = position;
            previous              = position;
            if ( bReachable )
                break;
        }
        _landingPoint = _pCatalog->getField()._bounds.clampInside( landing.getHorizontal(), _pCatalog->getBody()._bodyRadius );
    }

    // --- 판의 흐름 --------------------------------------------------------------------------------

    void BasketballMatch::score( int32 side, int32 points )
    {
        pushEvent( BasketballEventType::Scored, _lastTouch, points );
        _match.addScore( side, points );
        if ( _clock.isOvertime() )
            _match.finishMatch( side ); // 연장은 먼저 넣은 쪽이 이긴다
        if ( isOver() == false )
            startDeadBall( SportsSide::getOther( side ) );
    }

    void BasketballMatch::startDeadBall( int32 nextSide )
    {
        if ( _ball._phase == BallPhase::Held )
            _ball._phase = BallPhase::Flight; // 손에서 놓는다
        _carrier    = kNoPlayer;
        _attackSide = nextSide;
        _shotScore  = 0;
        _bShotLive  = SW_FALSE;
        _bPassLive  = SW_FALSE;
        _bCharging  = SW_FALSE;
        _clock.pause();
        _shotClock.clear();
        _deadBallTimer.start( _pCatalog->getRules()._deadBallTime );
    }

    void BasketballMatch::restartPlay( int32 side )
    {
        const BasketballFieldDef& field      = _pCatalog->getField();
        const float3              rim        = getRimGround();
        const int32               firstOwn   = side * kTeamSize;
        const int32               firstOther = SportsSide::getOther( side ) * kTeamSize;
        for ( int32 index = 0; index < kTeamSize; ++index )
        {
            const float3 spot     = float3::fromHorizontal( field._listSpot[index]._position );
            const float3 guard    = float3::moveToward( spot, rim, _pCatalog->getRules()._restartGap );
            FieldPlayer& attacker = _listPlayer[firstOwn + index]._body;
            FieldPlayer& defender = _listPlayer[firstOther + index]._body;
            attacker._position    = spot;
            attacker._facing      = ( rim - spot ).normalizedOr( float3::UnitZ, MathUtil::kEpsilon );
            defender._position    = guard;
            defender._facing      = -attacker._facing;
        }
        for ( BasketballPlayer& player : _listPlayer )
        {
            player._body._velocity = float3{};
            player._order._target  = player._body._position;
            player._jumpTimer.clear();
            player._defenseCooldown.clear();
        }
        gainBall( firstOwn );
        _shotClock.start( _pCatalog->getRules()._shotClock );
        _clock.resume();
    }

    void BasketballMatch::updateClocks( StepSeconds stepTime )
    {
        if ( isOver() )
            return;
        if ( _clock.update( stepTime ) )
            _bPeriodOver = SW_TRUE;
        if ( _bPeriodOver == SW_TRUE && _bShotLive == SW_FALSE ) // 시간이 다 되기 전에 던진 슛은 끝까지 본다
        {
            finishPeriod();
            return;
        }
        const bool bShotClockRuns = isDeadBall() == false && _shotScore == 0;
        if ( bShotClockRuns && _shotClock.update( stepTime ) )
        {
            pushEvent( BasketballEventType::ShotClockExpired, _lastTouch, 0 );
            startDeadBall( SportsSide::getOther( _attackSide ) );
        }
    }

    void BasketballMatch::finishPeriod()
    {
        const int32 nextSide = isDeadBall() ? _attackSide : SportsSide::getOther( _attackSide ); // 죽은 공이면 받을 쪽이 이미 정해졌다
        _bPeriodOver         = SW_FALSE;
        pushEvent( BasketballEventType::PeriodEnded, nullopt, _clock.getPeriod() );
        if ( _clock.tryStartNextPeriod() )
        {
            startDeadBall( nextSide );
            return;
        }
        const int32 homeScore = _match.findTeam( SportsSide::kHome )->_score;
        const int32 awayScore = _match.findTeam( SportsSide::kAway )->_score;
        if ( homeScore != awayScore )
        {
            _match.finishMatch( homeScore > awayScore ? SportsSide::kHome : SportsSide::kAway );
            return;
        }
        if ( _clock.isOvertime() )
        {
            _match.finishMatch( nullopt );
            return;
        }
        _clock.startOvertime();
        startDeadBall( nextSide );
    }

    void BasketballMatch::pushEvent( BasketballEventType type, optional<int32> player, int32 value )
    {
        BasketballEvent event;
        event._player = player;
        event._value  = value;
        event._type   = type;
        _eventBuffer.push( event );
    }

    float3 BasketballMatch::getRimGround() const
    {
        return _pCatalog->getField()._rimCenter.getHorizontal();
    }

    float32 BasketballMatch::computeRimDistance( int32 player ) const
    {
        return float3::getHorizontalDistance( _listPlayer[player]._body._position, getRimGround() );
    }

    float32 BasketballMatch::findNearestOpponent( int32 player, int32& outOpponent ) const
    {
        const int32 firstOther      = SportsSide::getOther( getSide( player ) ) * kTeamSize;
        float32     nearestDistance = MathUtil::kMaxFloat;
        for ( int32 opponent = firstOther; opponent < firstOther + kTeamSize; ++opponent )
        {
            const float32 distance = float3::getHorizontalDistance( _listPlayer[player]._body._position, _listPlayer[opponent]._body._position );
            if ( distance >= nearestDistance )
                continue;
            nearestDistance = distance;
            outOpponent     = opponent;
        }
        return nearestDistance;
    }

    int32 BasketballMatch::findOpenTeammate( int32 player, float32& outOpenness ) const
    {
        const int32 firstOwn = getSide( player ) * kTeamSize;
        int32       best     = kNoPlayer;
        outOpenness          = -1.0f;
        for ( int32 teammate = firstOwn; teammate < firstOwn + kTeamSize; ++teammate )
        {
            int32         opponent = kNoPlayer;
            const float32 openness = findNearestOpponent( teammate, opponent );
            if ( teammate == player || openness <= outOpenness )
                continue;
            best        = teammate;
            outOpenness = openness;
        }
        return best;
    }

    int32 BasketballMatch::findPassTarget( int32 player, const float3& direction ) const
    {
        const int32  firstOwn = getSide( player ) * kTeamSize;
        const float3 facing   = direction.normalizedOr( _listPlayer[player]._body._facing, MathUtil::kLooseEpsilon );
        int32        best     = kNoPlayer;
        float32      bestFit  = -MathUtil::kMaxFloat;
        for ( int32 teammate = firstOwn; teammate < firstOwn + kTeamSize; ++teammate )
        {
            const float3  toward = ( _listPlayer[teammate]._body._position - _listPlayer[player]._body._position ).getHorizontal();
            const float32 fit    = toward.normalizedOr( facing, MathUtil::kLooseEpsilon ).dot( facing );
            if ( teammate == player || fit <= bestFit )
                continue;
            best    = teammate;
            bestFit = fit;
        }
        return best;
    }
} // namespace sw
