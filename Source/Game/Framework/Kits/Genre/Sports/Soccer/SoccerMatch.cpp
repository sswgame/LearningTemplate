#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Soccer/SoccerMatch.h"

#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsTeamCatalog.h"

namespace sw
{
    namespace
    {
        constexpr int64   kPathMilliseconds = 2500; ///< 임자 없는 공을 앞서 세는 시간. 길이 끝나면 그 자리에서 다시 센다
        constexpr int32   kPathStride       = 6;    ///< 닿는 곳을 찾을 때 길을 이만큼씩 건너 본다(0.1 초)
        constexpr float32 kArriveDistance   = 0.5f; ///< 봇은 자리에서 이만큼 안에 들면 걸음을 줄인다(m)
        constexpr float32 kSpotMargin       = 1.5f; ///< 공격 대형의 자리가 골라인에서 떨어지는 거리(m)
        constexpr float32 kFieldMargin      = 0.5f; ///< 공을 모는 봇의 목표가 벽에서 떨어지는 거리(m)
    } // namespace

    SoccerMatch::SoccerMatch()
        : _pCatalog{ nullptr }
        , _pBot{ nullptr }
        , _world{}
        , _bounds{}
        , _listSkill{}
        , _listOrder{}
        , _eventBuffer{}
        , _arrHuman{}
        , _bBotsHeld{ SW_FALSE }
    {
    }

    void SoccerMatch::initialize( const SoccerCatalog& catalog, const SoccerBotDef& bot, const SportsTeamDef& home, const SportsTeamDef& away, uint32 seed )
    {
        _pCatalog = &catalog;
        _pBot     = &bot;
        _timestep = FixedTimestep{ constant::time::kDefaultFixedStepSeconds, constant::time::kDefaultMaxFrameSeconds };
        _random.setSeed( seed );
        _clock.initialize( catalog.getPeriod() );

        const SoccerFieldDef& field   = catalog.getField();
        const float32         netLine = field._halfLength + field._goalDepth;
        _bounds                       = field.computeBounds();
        _world                        = BallShapeWorld{};
        _world.addPlane( float3{}, float3::Up, field._floorSurface );
        _world.addPlane( float3::Up * field._roofHeight, float3::Down, field._wallSurface );
        for ( const float32 sign : { 1.0f, -1.0f } )
        {
            _world.addPlane( float3::UnitX * ( sign * field._halfWidth ), float3::UnitX * -sign, field._wallSurface );
            _world.addPlane( float3::UnitZ * ( sign * netLine ), float3::UnitZ * -sign, field._netSurface );
            // 끝벽은 골대 양옆과 가로대 위의 상자 셋이고, 두께가 골대의 깊이라 골대의 옆면과 천장이 저절로 생긴다.
            const float32 minZ = sign > 0.0f ? field._halfLength : -netLine;
            const float32 maxZ = minZ + field._goalDepth;
            _world.addBox( float3{ -field._halfWidth, 0.0f, minZ }, float3{ -field._goalHalfWidth, field._roofHeight, maxZ }, field._wallSurface );
            _world.addBox( float3{ field._goalHalfWidth, 0.0f, minZ }, float3{ field._halfWidth, field._roofHeight, maxZ }, field._wallSurface );
            _world.addBox( float3{ -field._goalHalfWidth, field._goalHeight, minZ }, float3{ field._goalHalfWidth, field._roofHeight, maxZ }, field._wallSurface );
        }

        _match.initialize( MatchRules{}, _timestep.getStep() );
        _listSkill.clear();
        for ( const SportsTeamDef* const pTeam : { &home, &away } )
        {
            (void)_match.addParticipant( _match.addTeam( pTeam->_id ), pTeam->_id ); // 방금 더한 팀이라 거절되지 않는다
            for ( int32 index = 0; index < kTeamSize; ++index )
            {
                const StatBlock& stats = pTeam->_listPlayer[index]._stats;
                Skill            skill;
                skill._speed  = stats.getValue( hashed_string( kSpeedStat ) );
                skill._shot   = stats.getValue( hashed_string( kShotStat ) );
                skill._pass   = stats.getValue( hashed_string( kPassStat ) );
                skill._tackle = stats.getValue( hashed_string( kTackleStat ) );
                skill._keeper = stats.getValue( hashed_string( kKeeperStat ) );
                _listSkill.push_back( skill );
            }
        }

        _listPlayer.assign( kPlayerCount, SoccerPlayer{} );
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            // 한 걸음에 열 명이 함께 생각하지 않게 첫 생각을 나눠 놓는다.
            _listPlayer[player]._thinkTimer.start( bot._thinkInterval.scaledBy( static_cast<float64>( player + 1 ) / kPlayerCount ) );
        }
        _listInput.assign( SportsSide::kCount, SoccerInput{} );
        _listActive = { getFirstField( SportsSide::kHome ), getFirstField( SportsSide::kAway ) };
    }

    void SoccerMatch::start()
    {
        _match.start();
        _attackSide = SportsSide::kHome;
        restartPlay();
    }

    void SoccerMatch::update( GameSeconds frameTime )
    {
        const int32 stepCount = _timestep.consume( frameTime ).getCount();
        for ( int32 index = 0; index < stepCount; ++index )
        {
            step();
        }
    }

    void SoccerMatch::setHuman( int32 side, bool bHuman )
    {
        if ( isHuman( side ) == bHuman )
            return;
        _arrHuman[side]  = bHuman ? SW_TRUE : SW_FALSE;
        _listInput[side] = SoccerInput{};
    }

    void SoccerMatch::setInput( int32 side, const SoccerInput& input )
    {
        // 눌림은 다음 걸음까지 모은다. 프레임이 걸음보다 잦아도 잃지 않는다.
        SoccerInput& stored = _listInput[side];
        stored._moveX       = input._moveX;
        stored._moveZ       = input._moveZ;
        stored._bShootHeld  = input._bShootHeld;
        stored._bCurlHeld   = input._bCurlHeld;
        stored._bShootPressed |= input._bShootPressed;
        stored._bPassPressed |= input._bPassPressed;
    }

    float32 SoccerMatch::getShotCharge() const
    {
        return _bCharging == SW_TRUE ? MathUtil::saturate( getChargeTime().count() / _pCatalog->getShot()._chargeTime.toSecondsFloat32() ) : 0.0f;
    }

    float32 SoccerMatch::computeGoalDistance( int32 player ) const
    {
        return float3::getHorizontalDistance( _listPlayer[player]._body._position, getTargetGoal( getSide( player ) ) );
    }

    float32 SoccerMatch::computeOpenness( int32 player ) const
    {
        float32 distance = 0.0f;
        (void)FieldPlayerSearch::findNearest( _listPlayer, getFirstField( SportsSide::getOther( getSide( player ) ) ), SoccerCatalog::kFieldCount, _listPlayer[player]._body._position, distance );
        return distance;
    }

    void SoccerMatch::pollEvents( vector<SoccerEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    void SoccerMatch::serializeState( StateIO& io )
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
            io.validate( 0 <= active && active < kPlayerCount && getSide( active ) == side && isKeeper( active ) == false );
        }
        io.validate( ( _carrier != kNoPlayer ) == ( _ball._phase == BallPhase::Held ) );
        io.validate( isLooseBall() == false || _listPath.empty() == false );
        io.validate( _chargeStartStep <= _stepCount && _pathStartStep <= _stepCount );
        _eventBuffer.clear();
    }

    void SoccerMatch::step()
    {
        if ( _match.getPhase() != MatchPhase::InProgress )
            return;
        const StepSeconds stepTime = _timestep.getStep();
        _stepCount.advance();
        _match.update();
        updateActivePlayers();
        updateThinking( stepTime );

        array<SoccerInput, kPlayerCount> arrInput{};
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            arrInput[player] = makeInput( player );
        }
        movePlayers( arrInput, stepTime );

        if ( isDeadBall() )
        {
            (void)_pCatalog->getBall().step( _ball, _world, stepTime ); // 닿았는지는 쓰지 않는다
            if ( _deadBallTimer.update( stepTime ) )
                restartPlay();
        }
        else
        {
            stepLiveBall( arrInput, stepTime );
        }

        for ( SoccerInput& input : _listInput )
        {
            input._bShootPressed = SW_FALSE;
            input._bPassPressed  = SW_FALSE;
        }
        for ( SoccerPlayer& player : _listPlayer )
        {
            player._botInput = SoccerInput{};
        }
    }

    void SoccerMatch::stepLiveBall( const array<SoccerInput, kPlayerCount>& arrInput, StepSeconds stepTime )
    {
        const int32 carrier = _carrier;
        for ( int32 player = 0; player < kPlayerCount && _carrier == carrier; ++player ) // 공이 넘어가면 남은 단추는 앞 상황에서 누른 것이라 버린다
        {
            if ( player == carrier )
                applyCarrierAction( player, arrInput[player] );
            else if ( arrInput[player]._bPassPressed == SW_TRUE )
                tackle( player );
        }
        if ( isDeadBall() )
            return;
        if ( _carrier != kNoPlayer )
            updateHeldBall( stepTime );
        else
            updateLooseBall( stepTime );
        const bool bClockStopped = isDeadBall() || isOver();
        if ( bClockStopped == false && _clock.update( stepTime ) )
            finishPeriod();
    }

    // --- 생각 -------------------------------------------------------------------------------------

    void SoccerMatch::updateActivePlayers()
    {
        if ( isDeadBall() )
            return;
        const auto computeTime = [this]( int32 player ) -> float32
        {
            if ( _carrier == kNoPlayer )
                return computeArrival( player )._seconds;
            return float3::getHorizontalDistance( _listPlayer[player]._body._position, _ball._position ) / computeMaxSpeed( player );
        };
        for ( int32 side = 0; side < SportsSide::kCount; ++side )
        {
            int32& active = _listActive[side];
            if ( _carrier != kNoPlayer && getSide( _carrier ) == side )
            {
                if ( isKeeper( _carrier ) == false )
                    active = _carrier;
                continue;
            }
            int32       fastest    = active;
            float32     limit      = computeTime( active ) - _pCatalog->getHandling()._switchTime.toSecondsFloat32();
            const int32 firstField = getFirstField( side );
            for ( int32 player = firstField; player < firstField + SoccerCatalog::kFieldCount; ++player )
            {
                const float32 seconds = computeTime( player );
                if ( seconds >= limit )
                    continue;
                fastest = player;
                limit   = seconds;
            }
            active = fastest;
        }
    }

    void SoccerMatch::updateThinking( StepSeconds stepTime )
    {
        if ( _bBotsHeld == SW_TRUE )
            return;
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            if ( _listPlayer[player]._thinkTimer.updateRepeat( stepTime, _pBot->_thinkInterval, true ) == false )
                continue;
            if ( isKeeper( player ) )
            {
                assignKeeperOrder( player );
                continue;
            }
            assignOrder( player );
            if ( isDeadBall() )
                continue;
            if ( player == _carrier )
                thinkWithBall( player );
            else
                thinkWithoutBall( player );
        }
    }

    void SoccerMatch::assignOrder( int32 player )
    {
        constexpr int32       kFieldCount = SoccerCatalog::kFieldCount;
        const SoccerFieldDef& field       = _pCatalog->getField();
        const int32           side        = getSide( player );
        const int32           firstOwn    = getFirstField( side );
        const int32           firstOther  = getFirstField( SportsSide::getOther( side ) );
        const float32         spotShift   = _ball._position._z * getAttackSign( side ) * _pBot->_followRatio;
        const float32         spotLimit   = field._halfLength - kSpotMargin;

        array<float3, kFieldCount> arrTeammate{};
        array<float3, kFieldCount> arrOpponent{};
        array<float3, kFieldCount> arrSpot{};
        for ( int32 index = 0; index < kFieldCount; ++index )
        {
            const float2& spot = field._listSpot[index]._position;
            arrTeammate[index] = _listPlayer[firstOwn + index]._body._position;
            arrOpponent[index] = _listPlayer[firstOther + index]._body._position;
            arrSpot[index]     = toField( side, float2{ spot._x, MathUtil::clamp( spot._y + spotShift, -spotLimit, spotLimit ) } );
        }

        TeamBrain brain;
        brain._listTeammate = vector_reference<const float3>( arrTeammate.data(), kFieldCount );
        brain._listOpponent = vector_reference<const float3>( arrOpponent.data(), kFieldCount );
        brain._listSpot     = vector_reference<const float3>( arrSpot.data(), kFieldCount );
        brain._goal         = getOwnGoal( side );
        brain._markDistance = _pBot->_markDistance;
        brain._bAttacking   = _attackSide == side ? SW_TRUE : SW_FALSE;
        if ( isLooseBall() )
        {
            brain._bBallLoose = SW_TRUE;
            brain._ball       = computeFirstArrival( side )._position;
        }
        const int32 carrierIndex = _carrier - firstOwn;
        if ( 0 <= carrierIndex && carrierIndex < kFieldCount )
            brain._carrier = carrierIndex;
        brain.assignOrders( _listOrder );

        FieldOrder& order        = _listPlayer[player]._order;
        order                    = _listOrder[player - firstOwn];
        const bool bMarksCarrier = order._type == FieldOrderType::Mark && firstOther + order._opponent == _carrier;
        if ( bMarksCarrier )
            order._target = float3::moveToward( _listPlayer[_carrier]._body._position, brain._goal, _pBot->_pressDistance );
    }

    void SoccerMatch::assignKeeperOrder( int32 player )
    {
        const SoccerKeeperDef& keeper = _pCatalog->getKeeper();
        const int32            side   = getSide( player );
        const int32            other  = SportsSide::getOther( side );
        const float3           goal   = getOwnGoal( side );
        FieldOrder&            order  = _listPlayer[player]._order;
        order                         = FieldOrder{};

        const float3 toBall = ( _ball._position - goal ).getHorizontal().normalizedOr( float3::UnitZ * getAttackSign( side ), MathUtil::kEpsilon );
        order._target       = goal + toBall * keeper._standDistance;
        if ( isLooseBall() == false )
            return;
        if ( _bShotLive == SW_TRUE && getSide( _lastTouch ) == other )
        {
            const optional<float3> crossing = findShotCrossing( side );
            if ( crossing.has_value() )
            {
                order._target = *crossing;
                return;
            }
        }
        const Arrival own     = computeArrival( player );
        const bool    bClaims = float3::getHorizontalDistance( own._position, goal ) <= keeper._claimRadius && own._seconds < computeFirstArrival( other )._seconds;
        if ( bClaims )
        {
            order._type   = FieldOrderType::Chase;
            order._target = own._position;
        }
    }

    optional<float3> SoccerMatch::findShotCrossing( int32 side ) const
    {
        const SoccerFieldDef& field    = _pCatalog->getField();
        const float32         sign     = -getAttackSign( side );
        const float32         line     = field._halfLength - _pCatalog->getKeeper()._standDistance;
        const uint64          elapsed  = _stepCount.getStepsSince( _pathStartStep );
        float3                previous = _ball._position;
        for ( size_t index = static_cast<size_t>( elapsed ); index < _listPath.size(); ++index )
        {
            const float3& position = _listPath[index];
            const float32 before   = previous._z * sign;
            const float32 after    = position._z * sign;
            if ( before < line && line <= after )
            {
                const float32 across = MathUtil::lerp( previous._x, position._x, ( line - before ) / ( after - before ) );
                return float3{ MathUtil::clamp( across, -field._goalHalfWidth, field._goalHalfWidth ), 0.0f, sign * line };
            }
            previous = position;
        }
        return nullopt;
    }

    void SoccerMatch::thinkWithBall( int32 player )
    {
        if ( _bCharging == SW_TRUE )
            return;
        SoccerPlayer& self         = _listPlayer[player];
        const int32   side         = getSide( player );
        const float3  position     = self._body._position;
        const float3  goal         = getTargetGoal( side );
        const float32 goalDistance = computeGoalDistance( player );
        const float32 openness     = computeOpenness( player );
        const bool    bAngleOpen   = MathUtil::abs( position._x ) <= MathUtil::abs( goal._z - position._z ) * _pBot->_shotAngleSlope + _pBot->_shotAngleWidth;
        const bool    bOpenShot    = goalDistance <= _pBot->_shotRange && openness >= _pBot->_shotOpenness && bAngleOpen;
        if ( bOpenShot || goalDistance <= _pBot->_closeRange )
        {
            const float32 power           = MathUtil::clamp( goalDistance / _pBot->_shotRange, _pBot->_minShotPower, 1.0f ) * _random.nextRange( _pBot->_powerSpread, 1.0f );
            const float32 aim             = _random.nextRange( _pBot->_minAim, 1.0f );
            self._botHoldTime             = _pCatalog->getShot()._chargeTime.toSecondsFloat32() * power;
            self._botAim                  = _random.nextChance( 0.5f ) ? aim : -aim;
            self._bBotCurl                = _random.nextChance( _pBot->_curlChance ) ? SW_TRUE : SW_FALSE;
            self._botInput._bShootPressed = SW_TRUE;
            return;
        }

        const bool bWantsPass = openness < _pBot->_shotOpenness + _pBot->_passOpenness && _random.nextChance( _pBot->_passChance );
        if ( bWantsPass )
        {
            const int32 firstOwn     = getFirstField( side );
            int32       teammate     = kNoPlayer;
            float32     bestOpenness = openness;
            for ( int32 other = firstOwn; other < firstOwn + SoccerCatalog::kFieldCount; ++other )
            {
                const float32 ahead = ( _listPlayer[other]._body._position._z - position._z ) * getAttackSign( side );
                const float32 value = computeOpenness( other ) + ahead * _pBot->_forwardBonus;
                if ( other == player || value <= bestOpenness )
                    continue;
                teammate     = other;
                bestOpenness = value;
            }
            if ( teammate != kNoPlayer )
            {
                self._order._target          = _listPlayer[teammate]._body._position; // 이동이 곧 패스하는 쪽이다
                self._botInput._bPassPressed = SW_TRUE;
                return;
            }
        }

        const float3 forward = ( goal - position ).getHorizontal().normalizedOr( float3::UnitZ * getAttackSign( side ), MathUtil::kEpsilon );
        float3       target  = position + forward * _pBot->_driveDistance;
        float32      gap     = 0.0f;
        const int32  blocker = FieldPlayerSearch::findNearest( _listPlayer, getFirstField( SportsSide::getOther( side ) ), SoccerCatalog::kFieldCount, position, gap );
        const float3 offset  = ( _listPlayer[blocker]._body._position - position ).getHorizontal();
        if ( gap < _pBot->_dodgeRadius && offset.dot( forward ) > 0.0f )
        {
            const float3 sideways = float3::Up.cross( forward );
            target                = target + sideways * ( offset.dot( sideways ) > 0.0f ? -_pBot->_dodgeOffset : _pBot->_dodgeOffset );
        }
        self._order._target = _bounds.clampInside( target, kFieldMargin );
    }

    void SoccerMatch::thinkWithoutBall( int32 player )
    {
        if ( canTackleCarrier( player ) == false )
            return;
        SoccerPlayer& self = _listPlayer[player];
        const float32 gap  = float3::getHorizontalDistance( self._body._position, _ball._position );
        if ( gap <= _pCatalog->getHandling()._tackleRadius && _random.nextChance( _pBot->_tackleTryChance ) )
            self._botInput._bPassPressed = SW_TRUE;
    }

    SoccerInput SoccerMatch::makeInput( int32 player ) const
    {
        const int32 side = getSide( player );
        if ( isHuman( side ) && _listActive[side] == player )
            return _listInput[side];
        if ( _bBotsHeld == SW_TRUE )
            return SoccerInput{};
        const SoccerPlayer& self  = _listPlayer[player];
        SoccerInput         input = self._botInput;
        if ( _bCharging == SW_TRUE && player == _carrier )
        {
            input._moveX      = self._botAim;
            input._moveZ      = getAttackSign( side ) * MathUtil::sqrt( 1.0f - self._botAim * self._botAim );
            input._bShootHeld = getChargeTime().count() < self._botHoldTime ? SW_TRUE : SW_FALSE;
            input._bCurlHeld  = self._bBotCurl;
            return input;
        }
        const float3 move = ( self._order._target - self._body._position ).getHorizontal().clampedToLength( kArriveDistance ) * ( 1.0f / kArriveDistance );
        input._moveX      = move._x;
        input._moveZ      = move._z;
        return input;
    }

    // --- 공의 앞날 --------------------------------------------------------------------------------

    void SoccerMatch::refreshPath()
    {
        _pCatalog->getBall().predict( _ball, _world, _timestep.getStep(), Duration::fromMilliseconds( kPathMilliseconds ), _listPath );
        if ( _listPath.empty() )
            _listPath.push_back( _ball._position ); // 멈춘 공은 선 자리가 길이다
        _pathStartStep = _stepCount;
    }

    SoccerMatch::Arrival SoccerMatch::computeArrival( int32 player ) const
    {
        const SoccerHandlingDef& handling  = _pCatalog->getHandling();
        const float3&            position  = _listPlayer[player]._body._position;
        const float32            speed     = computeMaxSpeed( player );
        const float32            stepTime  = _timestep.getStep().count();
        const int32              elapsed   = static_cast<int32>( _stepCount.getStepsSince( _pathStartStep ) );
        const int32              pathCount = static_cast<int32>( _listPath.size() );
        for ( int32 index = kPathStride - 1; index < pathCount; index += kPathStride )
        {
            const float3& ball      = _listPath[index];
            const int32   stepsLeft = index + 1 - elapsed;
            if ( stepsLeft < 0 || ball._y > handling._controlHeight )
                continue;
            const float32 seconds = static_cast<float32>( stepsLeft ) * stepTime;
            if ( float3::getHorizontalDistance( position, ball ) <= speed * seconds + handling._controlRadius )
                return Arrival{ ball.getHorizontal(), seconds };
        }
        // 센 길 안에서는 닿지 못한다. 길 끝에 멈춘 것으로 친다.
        const float3& last = _listPath.back();
        const float32 wait = static_cast<float32>( MathUtil::max( 0, pathCount - elapsed ) ) * stepTime;
        return Arrival{ last.getHorizontal(), wait + float3::getHorizontalDistance( position, last ) / speed };
    }

    SoccerMatch::Arrival SoccerMatch::computeFirstArrival( int32 side ) const
    {
        const int32 firstField = getFirstField( side );
        Arrival     first      = computeArrival( firstField );
        for ( int32 player = firstField + 1; player < firstField + SoccerCatalog::kFieldCount; ++player )
        {
            const Arrival arrival = computeArrival( player );
            if ( arrival._seconds < first._seconds )
                first = arrival;
        }
        return first;
    }

    // --- 몸 ---------------------------------------------------------------------------------------

    float32 SoccerMatch::computeMaxSpeed( int32 player ) const
    {
        const SoccerHandlingDef& handling = _pCatalog->getHandling();
        const float32            speed    = MathUtil::lerp( handling._minSpeed, handling._maxSpeed, _listSkill[player]._speed );
        return player == _carrier ? speed * handling._carrySpeedRatio : speed;
    }

    void SoccerMatch::movePlayers( const array<SoccerInput, kPlayerCount>& arrInput, StepSeconds stepTime )
    {
        const FieldPlayerRules& bodyRules = _pCatalog->getBody();
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            SoccerPlayer& self = _listPlayer[player];
            const float3  move = self._recoverTimer.isActive() ? float3{} : float3{ arrInput[player]._moveX, 0.0f, arrInput[player]._moveZ };
            self._body.step( move, computeMaxSpeed( player ), bodyRules, _bounds, stepTime );
            self._recoverTimer.update( stepTime );
            self._tackleCooldown.update( stepTime );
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

    void SoccerMatch::applyCarrierAction( int32 player, const SoccerInput& input )
    {
        if ( isKeeper( player ) ) // 골키퍼는 규칙이 정한 때에 굴려 준다(`updateHeldBall`)
            return;
        if ( _bCharging == SW_TRUE )
        {
            const bool bReleased = input._bShootHeld == SW_FALSE || getChargeTime().count() >= _pCatalog->getShot()._maxHoldTime.toSecondsFloat32();
            if ( bReleased )
                shoot( player, input );
            return;
        }
        if ( input._bShootPressed == SW_TRUE )
        {
            _bCharging       = SW_TRUE;
            _chargeStartStep = _stepCount;
        }
        else if ( input._bPassPressed == SW_TRUE )
        {
            const float3 direction{ input._moveX, 0.0f, input._moveZ };
            rollPass( player, FieldPlayerSearch::findToward( _listPlayer, getFirstField( getSide( player ) ), SoccerCatalog::kFieldCount, player, direction ) );
        }
    }

    void SoccerMatch::tackle( int32 player )
    {
        SoccerPlayer& self = _listPlayer[player];
        if ( canTackleCarrier( player ) == false || self._tackleCooldown.isActive() )
            return;
        const SoccerHandlingDef& handling = _pCatalog->getHandling();
        const FieldPlayer&       target   = _listPlayer[_carrier]._body;
        self._tackleCooldown.start( handling._tackleCooldown );
        const bool    bReaches = float3::getHorizontalDistance( self._body._position, _ball._position ) <= handling._tackleRadius;
        const float32 chance   = handling._tackleChance * ( 1.0f + _listSkill[player]._tackle - _listSkill[_carrier]._pass );
        if ( bReaches && _random.nextChance( chance ) )
        {
            pushEvent( SoccerEventType::Stolen, player, getSide( player ) );
            gainBall( player );
            return;
        }
        self._recoverTimer.start( handling._recoverTime );
        const float3 toTarget = ( target._position - self._body._position ).getHorizontal().normalizedOr( float3{}, MathUtil::kEpsilon );
        const bool   bBehind  = toTarget.dot( target._facing ) > handling._behindDot;
        const bool   bRough   = bReaches && bBehind;
        if ( bRough && _random.nextChance( handling._foulChance ) )
        {
            pushEvent( SoccerEventType::Foul, player, getSide( player ) );
            startDeadBall( getSide( _carrier ), _carrier );
        }
    }

    void SoccerMatch::shoot( int32 player, const SoccerInput& input )
    {
        const SoccerShotDef&  shot  = _pCatalog->getShot();
        const SoccerFieldDef& field = _pCatalog->getField();
        const int32           side  = getSide( player );
        const int32           other = SportsSide::getOther( side );
        const float3          from  = _ball._position;
        const float3          goal  = getTargetGoal( side );
        const float32         power = getShotCharge();

        float32       openness  = 0.0f;
        const int32   opponent  = FieldPlayerSearch::findNearest( _listPlayer, getKeeper( other ), kTeamSize, _listPlayer[player]._body._position, openness );
        const float32 pressure  = MathUtil::saturate( 1.0f - openness / shot._pressureRadius ) * _listSkill[opponent]._tackle;
        const float32 ownError  = ( float3::getHorizontalDistance( from, goal ) * shot._distanceError + power * power * shot._powerError ) * ( 1.0f - _listSkill[player]._shot );
        const float2  error     = _random.nextInDisk( ownError + pressure * shot._pressureError );
        const float32 aimX      = MathUtil::clamp( input._moveX, -1.0f, 1.0f ) * ( field._goalHalfWidth - shot._postInset ) + error._x;
        const float32 aimHeight = MathUtil::lerp( shot._minHeight, shot._maxHeight, power ) + error._y;
        const float3  to        = float3{ aimX, MathUtil::max( aimHeight, _pCatalog->getBall()._radius ), goal._z };

        BallState state;
        state._position = from;
        state._phase    = BallPhase::Flight;
        if ( input._bCurlHeld == SW_TRUE ) // 겨눈 기둥 밖으로 돌았다 안으로 휜다
            state._spin = float3::Up * ( aimX * getAttackSign( side ) >= 0.0f ? -shot._curlSpin : shot._curlSpin );
        const float32 seconds = float3::getDistance( from, to ) / MathUtil::lerp( shot._minSpeed, shot._maxSpeed, power );
        state._velocity       = _pCatalog->getBall().computeTimedVelocity( from, to, state._spin, Duration::fromSeconds( seconds ), _timestep.getStep() );
        launchBall( player, state );
        _bShotLive = SW_TRUE;
        _listPlayer[getKeeper( other )]._thinkTimer.start( _pBot->_reactionTime );
        pushEvent( SoccerEventType::ShotTaken, player, side );
    }

    void SoccerMatch::rollPass( int32 player, int32 target )
    {
        const SoccerHandlingDef& handling          = _pCatalog->getHandling();
        const float32            drag              = _pCatalog->getField()._floorSurface._rollingDrag;
        const float32            endSpeed          = handling._passArriveSpeed;
        const auto               computeStartSpeed = [drag, endSpeed]( float32 distance ) -> float32
        { return MathUtil::sqrt( endSpeed * endSpeed + 2.0f * drag * distance ); }; // 구르는 감속이 일정하다
        const float3       from     = _ball._position;
        const FieldPlayer& body     = _listPlayer[target]._body;
        const float32      distance = float3::getHorizontalDistance( from, body._position );
        const float32      seconds  = 2.0f * distance / ( computeStartSpeed( distance ) + endSpeed );
        const float3       lead     = _bounds.clampInside( body._position + body._velocity * seconds, _pCatalog->getBody()._bodyRadius );
        const float3       straight = ( lead - from ).getHorizontal().normalizedOr( _listPlayer[player]._body._facing, MathUtil::kEpsilon );
        const float32      maxError = handling._passError * ( 1.0f - _listSkill[player]._pass );
        const float32      error    = _random.nextRange( -maxError, maxError );
        const float3       aimed    = straight * MathUtil::cos( error ) + float3::Up.cross( straight ) * MathUtil::sin( error );

        BallState state;
        state._position = from;
        state._velocity = aimed * computeStartSpeed( float3::getHorizontalDistance( from, lead ) );
        state._phase    = BallPhase::Rolling;
        launchBall( player, state );
        _bPassLive = SW_TRUE;
        pushEvent( SoccerEventType::Passed, player, getSide( player ) );
    }

    void SoccerMatch::launchBall( int32 player, const BallState& state )
    {
        _ball      = state;
        _carrier   = kNoPlayer;
        _lastTouch = player;
        _bShotLive = SW_FALSE;
        _bPassLive = SW_FALSE;
        _bCharging = SW_FALSE;
        _kickTimer.start( _pCatalog->getHandling()._kickDelay );
        refreshPath();
    }

    void SoccerMatch::gainBall( int32 player )
    {
        _attackSide = getSide( player );
        _carrier    = player;
        _lastTouch  = player;
        _bShotLive  = SW_FALSE;
        _bPassLive  = SW_FALSE;
        _bCharging  = SW_FALSE;
        _kickTimer.clear();
        _listPath.clear();
        if ( isKeeper( player ) )
            _keeperHoldTimer.start( _pCatalog->getKeeper()._holdTime );
        placeHeldBall();
    }

    void SoccerMatch::placeHeldBall()
    {
        const float32      radius = _pCatalog->getBall()._radius;
        const FieldPlayer& body   = _listPlayer[_carrier]._body;
        const float3       ahead  = body._position + body._facing * _pCatalog->getHandling()._carryOffset;
        _ball._position           = _bounds.clampInside( ahead, radius ) + float3::Up * radius;
        _ball._velocity           = body._velocity;
        _ball._spin               = float3{};
        _ball._phase              = BallPhase::Held;
    }

    void SoccerMatch::updateHeldBall( StepSeconds stepTime )
    {
        placeHeldBall();
        const bool bKeeperThrows = isKeeper( _carrier ) && _keeperHoldTimer.update( stepTime );
        if ( bKeeperThrows == false )
            return;
        const int32 firstField   = getFirstField( getSide( _carrier ) );
        int32       target       = firstField;
        float32     bestOpenness = computeOpenness( firstField );
        for ( int32 player = firstField + 1; player < firstField + SoccerCatalog::kFieldCount; ++player )
        {
            const float32 openness = computeOpenness( player );
            if ( openness <= bestOpenness )
                continue;
            target       = player;
            bestOpenness = openness;
        }
        rollPass( _carrier, target );
    }

    bool SoccerMatch::isGoalScored( int32 side, const float3& previous ) const
    {
        const SoccerFieldDef& field  = _pCatalog->getField();
        const float32         radius = _pCatalog->getBall()._radius;
        BallOpening           goal;
        goal._direction  = float3::UnitZ * getAttackSign( side );
        goal._center     = getTargetGoal( side ) + goal._direction * radius + float3::Up * ( field._goalHeight * 0.5f ); // 공이 온전히 넘어야 골이다
        goal._halfWidth  = float3::UnitX * field._goalHalfWidth;
        goal._halfHeight = float3::Up * ( field._goalHeight * 0.5f );
        return goal.isCrossedBy( previous, _ball._position );
    }

    void SoccerMatch::updateLooseBall( StepSeconds stepTime )
    {
        const float3 previous = _ball._position;
        (void)_pCatalog->getBall().step( _ball, _world, stepTime ); // 벽에 닿아도 산 공이다
        _kickTimer.update( stepTime );
        for ( int32 side = 0; side < SportsSide::kCount; ++side )
        {
            if ( isGoalScored( side, previous ) )
            {
                score( side );
                return;
            }
        }
        if ( tryKeeperTouch() )
            return;
        const SoccerHandlingDef& handling    = _pCatalog->getHandling();
        const bool               bCanControl = _ball._position._y <= handling._controlHeight && _ball._velocity.getLength() <= handling._controlSpeed;
        if ( bCanControl )
            controlLooseBall();
        else
            deflectLooseBall();
        const bool bRolling = _carrier == kNoPlayer && _ball._phase != BallPhase::Rest;
        if ( bRolling && _stepCount.getStepsSince( _pathStartStep ) >= _listPath.size() ) // 센 길을 다 갔다
            refreshPath();
    }

    bool SoccerMatch::tryKeeperTouch()
    {
        const SoccerKeeperDef& keeper = _pCatalog->getKeeper();
        for ( int32 side = 0; side < SportsSide::kCount; ++side )
        {
            const int32   player   = getKeeper( side );
            const float3& position = _listPlayer[player]._body._position;
            const float32 skill    = _listSkill[player]._keeper;
            const bool    bInReach = _ball._position._y <= keeper._handHeight &&
                                     float3::getHorizontalDistance( position, _ball._position ) <= MathUtil::lerp( keeper._minReach, keeper._maxReach, skill );
            if ( isJustKickedBy( player ) || bInReach == false )
                continue;
            const bool    bSave = _bShotLive == SW_TRUE && getSide( _lastTouch ) != side;
            const float32 speed = _ball._velocity.getLength();
            if ( bSave )
                pushEvent( SoccerEventType::Saved, player, side );
            if ( bSave == false || speed <= MathUtil::lerp( keeper._minCatchSpeed, keeper._maxCatchSpeed, skill ) )
            {
                gainBall( player );
                return true;
            }
            const float3 away{ _ball._position._x >= position._x ? 1.0f : -1.0f, keeper._parryRise, getAttackSign( side ) * keeper._parryForward };
            BallState    parried;
            parried._position = _ball._position;
            parried._velocity = away.normalizedOr( float3::Up, MathUtil::kEpsilon ) * ( speed * keeper._parrySpeedRatio );
            parried._phase    = BallPhase::Flight;
            launchBall( player, parried );
            return true;
        }
        return false;
    }

    void SoccerMatch::controlLooseBall()
    {
        const SoccerHandlingDef& handling        = _pCatalog->getHandling();
        int32                    nearest         = kNoPlayer;
        float32                  nearestDistance = MathUtil::kMaxFloat;
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            if ( isKeeper( player ) || isJustKickedBy( player ) )
                continue;
            const bool    bRivalPass = _bPassLive == SW_TRUE && getSide( player ) != getSide( _lastTouch );
            const float32 reach      = bRivalPass ? handling._interceptRadius : handling._controlRadius;
            const float32 distance   = float3::getHorizontalDistance( _listPlayer[player]._body._position, _ball._position );
            if ( distance > reach || distance >= nearestDistance )
                continue;
            nearest         = player;
            nearestDistance = distance;
        }
        if ( nearest == kNoPlayer )
            return;
        if ( _bPassLive == SW_TRUE && getSide( nearest ) != getSide( _lastTouch ) )
            pushEvent( SoccerEventType::Stolen, nearest, getSide( nearest ) );
        gainBall( nearest );
    }

    void SoccerMatch::deflectLooseBall()
    {
        const SoccerHandlingDef& handling = _pCatalog->getHandling();
        if ( _ball._position._y > handling._bodyHeight )
            return;
        const float32 reach = _pCatalog->getBody()._bodyRadius + _pCatalog->getBall()._radius;
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            if ( isKeeper( player ) || isJustKickedBy( player ) )
                continue;
            const float3  offset      = ( _ball._position - _listPlayer[player]._body._position ).getHorizontal();
            const float3  normal      = offset.normalizedOr( _listPlayer[player]._body._facing, MathUtil::kEpsilon );
            const float32 normalSpeed = _ball._velocity.dot( normal );
            if ( offset.getLength() > reach || normalSpeed >= 0.0f )
                continue;
            if ( _bShotLive == SW_TRUE && getSide( player ) != getSide( _lastTouch ) )
                pushEvent( SoccerEventType::Blocked, player, getSide( player ) );
            BallState launched;
            launched._position = _ball._position;
            launched._velocity = _ball._velocity - normal * ( normalSpeed * ( 1.0f + handling._bodyRestitution ) );
            launched._phase    = BallPhase::Flight;
            launchBall( player, launched );
            return;
        }
    }

    // --- 판의 흐름 --------------------------------------------------------------------------------

    void SoccerMatch::score( int32 side )
    {
        const bool bOwnGoal = getSide( _lastTouch ) != side;
        pushEvent( SoccerEventType::Scored, bOwnGoal ? optional<int32>{} : optional<int32>{ _lastTouch }, side );
        _match.addScore( side, 1 );
        if ( _clock.isOvertime() )
            _match.finishMatch( side ); // 골든골
        else
            startDeadBall( SportsSide::getOther( side ), nullopt );
    }

    void SoccerMatch::startDeadBall( int32 nextSide, optional<int32> freeKicker )
    {
        if ( _ball._phase == BallPhase::Held )
            _ball._phase = BallPhase::Flight; // 발에서 놓는다
        _freeKicker = freeKicker.value_or( kNoPlayer );
        if ( freeKicker.has_value() )
            _freeKickPosition = _listPlayer[*freeKicker]._body._position;
        _carrier    = kNoPlayer;
        _attackSide = nextSide;
        _bShotLive  = SW_FALSE;
        _bPassLive  = SW_FALSE;
        _bCharging  = SW_FALSE;
        _clock.pause();
        _deadBallTimer.start( _pCatalog->getRules()._deadBallTime );
    }

    void SoccerMatch::restartPlay()
    {
        const int32 kicker = _freeKicker != kNoPlayer ? placeFreeKick() : placeKickOff();
        _freeKicker        = kNoPlayer;
        gainBall( kicker );
        _clock.resume();
    }

    int32 SoccerMatch::placeKickOff()
    {
        const SoccerFieldDef& field = _pCatalog->getField();
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            const int32   side    = getSide( player );
            const float3  forward = float3::UnitZ * getAttackSign( side );
            SoccerPlayer& self    = _listPlayer[player];
            self._body            = FieldPlayer{};
            self._body._facing    = forward;
            self._body._position  = isKeeper( player ) ? getOwnGoal( side ) + forward * _pCatalog->getKeeper()._standDistance
                                                       : toField( side, field._listKickOff[player - getFirstField( side )]._position );
            self._tackleCooldown.clear();
            self._recoverTimer.clear();
        }
        const int32 kicker                  = getFirstField( _attackSide );
        _listPlayer[kicker]._body._position = float3::UnitZ * ( -getAttackSign( _attackSide ) * _pCatalog->getHandling()._carryOffset ); // 공이 가운데 점에 놓인다
        for ( SoccerPlayer& self : _listPlayer )
        {
            self._order         = FieldOrder{};
            self._order._target = self._body._position;
        }
        return kicker;
    }

    int32 SoccerMatch::placeFreeKick()
    {
        FieldPlayer& kicker  = _listPlayer[_freeKicker]._body;
        kicker._position     = _freeKickPosition;
        kicker._velocity     = float3{};
        const float32 gap    = _pCatalog->getRules()._freeKickGap;
        const int32   other  = SportsSide::getOther( getSide( _freeKicker ) );
        const float3  inward = -_freeKickPosition.normalizedOr( float3::UnitZ, MathUtil::kEpsilon );
        for ( int32 player = getFirstField( other ); player < getFirstField( other ) + SoccerCatalog::kFieldCount; ++player )
        {
            FieldPlayer& body = _listPlayer[player]._body;
            if ( float3::getHorizontalDistance( body._position, _freeKickPosition ) >= gap )
                continue;
            const float3 away = ( body._position - _freeKickPosition ).getHorizontal().normalizedOr( inward, MathUtil::kEpsilon );
            body._position    = _bounds.clampInside( _freeKickPosition + away * gap, _pCatalog->getBody()._bodyRadius );
            body._velocity    = float3{};
        }
        return _freeKicker;
    }

    void SoccerMatch::finishPeriod()
    {
        pushEvent( SoccerEventType::PeriodEnded, nullopt, nullopt );
        if ( _clock.isOvertime() )
        {
            _match.finishMatch( nullopt ); // 골든골이 나오지 않았다
            return;
        }
        if ( _clock.tryStartNextPeriod() == false )
        {
            const int32 homeScore = _match.findTeam( SportsSide::kHome )->_score;
            const int32 awayScore = _match.findTeam( SportsSide::kAway )->_score;
            if ( homeScore != awayScore )
            {
                _match.finishMatch( homeScore > awayScore ? SportsSide::kHome : SportsSide::kAway );
                return;
            }
            _clock.startOvertime();
        }
        startDeadBall( _clock.getPeriod() % SportsSide::kCount, nullopt ); // 구간마다 번갈아 킥오프한다
    }

    void SoccerMatch::pushEvent( SoccerEventType type, optional<int32> player, optional<int32> side )
    {
        SoccerEvent event;
        event._player = player;
        event._side   = side;
        event._type   = type;
        _eventBuffer.push( event );
    }
} // namespace sw
