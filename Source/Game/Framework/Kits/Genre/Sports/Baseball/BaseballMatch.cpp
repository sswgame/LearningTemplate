#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Baseball/BaseballMatch.h"

#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsTeamCatalog.h"

namespace sw
{
    namespace
    {
        constexpr float32 kArriveDistance = 0.5f;   ///< 수비는 자리에서 이만큼 안에 들면 걸음을 줄인다(m)
        constexpr float32 kPercent        = 100.0f; ///< 판정 창 `score` 의 단위
        constexpr float32 kReachShare     = 0.6f;   ///< 쫓아갈 자리는 글러브가 닿는 거리의 이만큼만 믿고 고른다(빠듯하면 놓친다)
        constexpr float32 kThrowAimLength = 0.5f;   ///< 이동 축을 이만큼 밀면 던질 베이스를 고른 것으로 본다
        constexpr float32 kRollingLead    = 0.25f;  ///< 구르는 공은 이만큼(초) 앞을 쫓는다
        constexpr float32 kApexShare      = 0.125f; ///< 같은 높이로 돌아오는 포물선의 꼭대기 = 중력 × 시간² ÷ 8
        constexpr int64   kPitchSeconds   = 2;      ///< 투구를 앞서 세는 시간. 가장 느린 공이 지나고도 남는다
        constexpr int64   kChaseSeconds   = 6;      ///< 타구를 앞서 세는 시간. 가장 높은 뜬공이 떨어지고도 남는다
        constexpr int32   kSecondBase     = 2;
        constexpr int32   kThirdBase      = 3;
    } // namespace

    BaseballMatch::BaseballMatch()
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

    void BaseballMatch::initialize( const BaseballCatalog& catalog, const BaseballBotDef& bot, const SportsTeamDef& home, const SportsTeamDef& away, uint32 seed )
    {
        _pCatalog = &catalog;
        _pBot     = &bot;
        _timestep = FixedTimestep{ constant::time::kDefaultFixedStepSeconds, constant::time::kDefaultMaxFrameSeconds };
        _random.setSeed( seed );

        const BaseballFieldDef& field     = catalog.getField();
        const float2            minimum   = field._bounds._min;
        const float2            maximum   = field._bounds._max;
        const float32           thickness = field._fenceThickness;
        const float32           height    = field._fenceHeight;
        _world                            = BallShapeWorld{};
        _world.addPlane( float3{}, float3::Up, field._groundSurface );
        _world.addBox( float3{ minimum._x, 0.0f, maximum._y }, float3{ maximum._x, height, maximum._y + thickness }, field._fenceSurface );
        _world.addBox( float3{ minimum._x, 0.0f, minimum._y - thickness }, float3{ maximum._x, height, minimum._y }, field._fenceSurface );
        _world.addBox( float3{ minimum._x - thickness, 0.0f, minimum._y }, float3{ minimum._x, height, maximum._y }, field._fenceSurface );
        _world.addBox( float3{ maximum._x, 0.0f, minimum._y }, float3{ maximum._x + thickness, height, maximum._y }, field._fenceSurface );

        _match.initialize( MatchRules{}, _timestep.getStep() ); // 끝은 이닝이 정한다. 점수 · 시간 제한이 없다
        _listSkill.clear();
        for ( const SportsTeamDef* const pTeam : { &home, &away } )
        {
            (void)_match.addParticipant( _match.addTeam( pTeam->_id ), pTeam->_id ); // 방금 더한 팀이라 거절되지 않는다
            for ( int32 index = 0; index < kTeamSize; ++index )
            {
                const StatBlock& stats = pTeam->_listPlayer[index]._stats;
                Skill            skill;
                skill._contact = stats.getValue( hashed_string( kContactStat ) );
                skill._power   = stats.getValue( hashed_string( kPowerStat ) );
                skill._speed   = stats.getValue( hashed_string( kSpeedStat ) );
                skill._arm     = stats.getValue( hashed_string( kArmStat ) );
                skill._control = stats.getValue( hashed_string( kControlStat ) );
                _listSkill.push_back( skill );
            }
        }

        _listDefender.assign( kTeamSize, BaseballDefender{} );
        _listInput.assign( SportsSide::kCount, BaseballInput{} );
        _listNextBatter.assign( SportsSide::kCount, 0 );
    }

    void BaseballMatch::start()
    {
        _match.start();
        startPitchSelect();
    }

    void BaseballMatch::update( GameSeconds frameTime )
    {
        const int32 stepCount = _timestep.consume( frameTime ).getCount();
        for ( int32 index = 0; index < stepCount; ++index )
        {
            step();
        }
    }

    void BaseballMatch::setHuman( int32 side, bool bHuman )
    {
        if ( isHuman( side ) == bHuman )
            return;
        _arrHuman[side]  = bHuman ? SW_TRUE : SW_FALSE;
        _listInput[side] = BaseballInput{};
    }

    void BaseballMatch::setInput( int32 side, const BaseballInput& input )
    {
        // 눌림은 다음 걸음까지 모은다. 프레임이 걸음보다 잦아도 잃지 않는다.
        BaseballInput& stored = _listInput[side];
        stored._moveX         = input._moveX;
        stored._moveZ         = input._moveZ;
        stored._bActionHeld   = input._bActionHeld;
        stored._bActionPressed |= input._bActionPressed;
        stored._bSpecialPressed |= input._bSpecialPressed;
    }

    float32 BaseballMatch::getPitchCharge() const
    {
        return _phase == BaseballPhase::Windup ? getPhaseTime() / _pCatalog->getDelivery()._windupTime.toSecondsFloat32() : 0.0f;
    }

    float32 BaseballMatch::getSwingCue() const
    {
        const float32 swingStart = _arriveTime - _pCatalog->getSwing()._swingTime.toSecondsFloat32();
        const bool    bWaiting   = _phase == BaseballPhase::PitchFlight && _bSwingStarted == SW_FALSE && swingStart > 0.0f;
        return bWaiting ? getPhaseTime() / swingStart : 0.0f;
    }

    void BaseballMatch::pollEvents( vector<BaseballEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    void BaseballMatch::serializeState( StateIO& io )
    {
        io.reflected( *this );
        if ( io.isOk() == false || io.isWriting() )
            return;
        const bool bCountsMatch = _listDefender.size() == static_cast<size_t>( kTeamSize ) && _listInput.size() == static_cast<size_t>( SportsSide::kCount ) &&
                                  _listNextBatter.size() == static_cast<size_t>( SportsSide::kCount ) && _match.getTeamCount() == SportsSide::kCount;
        if ( io.validate( bCountsMatch ) == false )
            return;
        for ( const int32 batter : _listNextBatter )
        {
            io.validate( 0 <= batter && batter < kTeamSize );
        }
        const int32 pitchCount = static_cast<int32>( _pCatalog->getPitches().getCount() );
        io.validate( _pitch < pitchCount && _botPlan._pitch < pitchCount );
        io.validate( _listRunner.size() <= static_cast<size_t>( kHomePlate ) ); // 만루와 타자
        io.validate( _phase != BaseballPhase::Count && _phaseStartStep <= _stepCount );
        io.validate( ( _carrier != kNoPlayer ) == ( _ball._phase == BallPhase::Held ) );
        _eventBuffer.clear();
    }

    void BaseballMatch::step()
    {
        if ( _match.getPhase() != MatchPhase::InProgress )
            return;
        const StepSeconds stepTime = _timestep.getStep();
        _stepCount.advance();
        _match.update();
        const BaseballInput batting  = makeInput( getBattingSide() );
        const BaseballInput pitching = makeInput( getFieldingSide() );
        for ( BaseballInput& input : _listInput )
        {
            input._bActionPressed  = SW_FALSE;
            input._bSpecialPressed = SW_FALSE;
        }

        switch ( _phase )
        {
            case BaseballPhase::PitchSelect:
            {
                updatePitchSelect( pitching, batting, stepTime );
                break;
            }
            case BaseballPhase::Windup:
            {
                updateWindup( pitching, stepTime );
                break;
            }
            case BaseballPhase::PitchFlight:
            {
                updatePitchFlight( batting, stepTime );
                break;
            }
            case BaseballPhase::Play:
            {
                updatePlay( pitching, batting, stepTime );
                break;
            }
            case BaseballPhase::DeadBall:
            {
                updateDeadBall( stepTime );
                break;
            }
            case BaseballPhase::Count:
            {
                break;
            }
        }
    }

    void BaseballMatch::enterPhase( BaseballPhase phase )
    {
        _phase          = phase;
        _phaseStartStep = _stepCount;
    }

    // --- 입력 -------------------------------------------------------------------------------------

    BaseballInput BaseballMatch::makeInput( int32 side ) const
    {
        if ( isHuman( side ) )
            return _listInput[side];
        if ( _bBotsHeld == SW_TRUE )
            return BaseballInput{};
        return side == getBattingSide() ? makeBattingInput() : makePitchingInput();
    }

    BaseballInput BaseballMatch::makePitchingInput() const
    {
        BaseballInput input;
        if ( _phase == BaseballPhase::PitchSelect && _botTimer.isActive() == false )
        {
            const bool bPicked     = _pitch == _botPlan._pitch;
            input._bSpecialPressed = bPicked ? SW_FALSE : SW_TRUE;
            input._bActionPressed  = bPicked ? SW_TRUE : SW_FALSE;
        }
        if ( _phase == BaseballPhase::Windup )
        {
            input._moveX       = _botPlan._pitchAim._x;
            input._moveZ       = _botPlan._pitchAim._y;
            input._bActionHeld = getPhaseTime() < _botPlan._holdTime ? SW_TRUE : SW_FALSE;
        }
        return input;
    }

    BaseballInput BaseballMatch::makeBattingInput() const
    {
        BaseballInput input;
        if ( _phase == BaseballPhase::PitchSelect )
            input._bSpecialPressed = _botPlan._bSteal;
        if ( _phase == BaseballPhase::PitchFlight )
        {
            input._moveZ          = _botPlan._swingAim;
            input._bActionPressed = _botPlan._bSwing == SW_TRUE && getPhaseTime() >= _botPlan._swingStart ? SW_TRUE : SW_FALSE;
        }
        if ( _phase != BaseballPhase::Play )
            return input;
        for ( int32 runner = 0; runner < static_cast<int32>( _listRunner.size() ); ++runner )
        {
            if ( canAdvance( runner ) == false )
                continue;
            input._bSpecialPressed = computeAdvanceMargin( runner ) >= _pBot->_runMargin ? SW_TRUE : SW_FALSE;
            break;
        }
        return input;
    }

    void BaseballMatch::planPitch()
    {
        const BaseballDeliveryDef& delivery     = _pCatalog->getDelivery();
        const float32              releaseError = _pBot->_releaseError.toSecondsFloat32() * ( 1.0f - getSkill( getFieldingSide(), kPitcher )._control );
        const float32              zoneEdge     = 1.0f / delivery._aimReach; // 이동 축의 이만큼이 존의 끝이다
        const bool                 bInZone      = _random.nextChance( _pBot->_zoneChance );
        const float32              side         = _random.nextChance( 0.5f ) ? 1.0f : -1.0f;
        _botPlan                                = BaseballBotPlan{};
        _botPlan._pitch                         = _random.nextInt( 0, static_cast<int32>( _pCatalog->getPitches().getCount() ) - 1 );
        _botPlan._pitchAim._x                   = side * ( bInZone ? _random.nextRange( 0.0f, zoneEdge ) : _random.nextRange( zoneEdge, 1.0f ) );
        _botPlan._pitchAim._y                   = _random.nextRange( -zoneEdge, zoneEdge );
        _botPlan._holdTime                      = delivery._windupTime.toSecondsFloat32() + _random.nextRange( -releaseError, releaseError );

        const optional<int32> stealer = findStealer();
        if ( stealer.has_value() == false )
            return;
        const float32 speed = getSkill( getBattingSide(), _listRunner[*stealer]._batter )._speed;
        _botPlan._bSteal    = _random.nextChance( _pBot->_stealChance * ( 1.0f + speed ) ) ? SW_TRUE : SW_FALSE;
    }

    void BaseballMatch::planSwing()
    {
        const BaseballZoneDef& zone       = _pCatalog->getZone();
        const bool             bInWidth   = MathUtil::abs( _pitchTarget._x ) <= zone._halfWidth;
        const bool             bStrike    = bInWidth && zone._minHeight <= _pitchTarget._y && _pitchTarget._y <= zone._maxHeight;
        const float32          swingError = _pBot->_swingError.toSecondsFloat32();
        _botPlan._bSwing                  = _random.nextChance( bStrike ? _pBot->_swingChance : _pBot->_chaseChance ) ? SW_TRUE : SW_FALSE;
        _botPlan._swingStart              = _arriveTime - _pCatalog->getSwing()._swingTime.toSecondsFloat32() + _random.nextRange( -swingError, swingError );
        _botPlan._swingAim                = _random.nextRange( -_pBot->_aimSpread, _pBot->_aimSpread );
    }

    // --- 투구 -------------------------------------------------------------------------------------

    void BaseballMatch::startPitchSelect()
    {
        // shortcut: 수비가 제자리로 순간 이동한다, 카메라가 수비를 따라가게 되면 걸어서 돌아오게 한다
        const BaseballFieldDef& field = _pCatalog->getField();
        for ( int32 defender = 0; defender < kTeamSize; ++defender )
        {
            FieldPlayer& body = _listDefender[defender]._body;
            body._position    = float3::fromHorizontal( field._listSpot[defender]._position );
            body._velocity    = float3{};
            body._facing      = defender == kCatcher ? float3::UnitZ : ( -body._position ).normalizedOr( -float3::UnitZ, MathUtil::kEpsilon );
        }
        for ( BaseballRunner& runner : _listRunner )
        {
            runner._origin     = runner._target;
            runner._bForced    = SW_FALSE;
            runner._bReturning = SW_FALSE;
        }
        _carrier        = kPitcher;
        _lastTouch      = kPitcher;
        _ball           = BallState{};
        _ball._phase    = BallPhase::Held;
        _ball._position = _listDefender[kPitcher]._body._position + float3::Up * _pCatalog->getFielding()._throwHeight;
        _bStealing      = SW_FALSE;
        _phaseTimer.start( _pCatalog->getRules()._pitchClock );
        _botTimer.start( _pBot->_pitchDelay );
        enterPhase( BaseballPhase::PitchSelect );
        planPitch();
    }

    void BaseballMatch::updatePitchSelect( const BaseballInput& pitching, const BaseballInput& batting, StepSeconds stepTime )
    {
        const bool bClockOver = _phaseTimer.update( stepTime );
        _botTimer.update( stepTime );
        if ( batting._bSpecialPressed == SW_TRUE && findStealer().has_value() )
            _bStealing = SW_TRUE;
        if ( pitching._bSpecialPressed == SW_TRUE )
            _pitch = ( _pitch + 1 ) % static_cast<int32>( _pCatalog->getPitches().getCount() );
        if ( pitching._bActionPressed == SW_FALSE && bClockOver == false )
            return;

        _bClockPitch = pitching._bActionPressed == SW_TRUE ? SW_FALSE : SW_TRUE;
        enterPhase( BaseballPhase::Windup );
        if ( _bStealing == SW_TRUE ) // 투수가 움직이기 시작하면 뛴다
        {
            ++_listRunner[*findStealer()]._target;
            pushEvent( BaseballEventType::BaseStolen, getBattingSide(), 0 );
        }
    }

    void BaseballMatch::updateWindup( const BaseballInput& pitching, StepSeconds stepTime )
    {
        const BaseballDeliveryDef& delivery   = _pCatalog->getDelivery();
        const float32              holdTime   = getPhaseTime();
        const float32              windupTime = delivery._windupTime.toSecondsFloat32();
        moveRunners( stepTime );
        if ( _bClockPitch == SW_TRUE )
        {
            if ( holdTime >= windupTime )
                releasePitch( windupTime, float2{} );
            return;
        }
        if ( pitching._bActionHeld == SW_FALSE || holdTime >= delivery._maxHoldTime.toSecondsFloat32() )
            releasePitch( holdTime, float2{ pitching._moveX, pitching._moveZ } );
    }

    void BaseballMatch::releasePitch( float32 holdTime, const float2& aim )
    {
        const BaseballDeliveryDef& delivery    = _pCatalog->getDelivery();
        const BaseballZoneDef&     zone        = _pCatalog->getZone();
        const BaseballPitchDef&    pitch       = _pCatalog->getPitches().getAt( _pitch );
        const TimingJudge::Result  timing      = delivery._release.judge( delivery._windupTime.toSecondsFloat32(), holdTime );
        const float32              bonus       = timing.isHit() ? static_cast<float32>( timing._pWindow->_score ) / kPercent : 0.0f;
        const float32              timingError = timing.isHit() ? 0.0f : MathUtil::abs( timing._offset ) * delivery._timingError;
        const float32              scatter     = delivery._scatter * ( 1.0f - bonus ) * ( 1.0f - getSkill( getFieldingSide(), kPitcher )._control );
        const float2               error       = _random.nextInDisk( timingError + scatter );
        _pitchTarget._x                        = aim._x * zone._halfWidth * delivery._aimReach + error._x;
        _pitchTarget._y                        = MathUtil::max( delivery._minHeight, zone.getMiddle() + aim._y * zone.getHalfHeight() * delivery._aimReach + error._y );
        _pitchTarget._z                        = 0.0f;

        BallLaunchDesc desc;
        desc._from          = delivery._releasePoint;
        desc._to            = _pitchTarget;
        desc._spin          = pitch._spin;
        desc._apexClearance = pitch._apexClearance;
        _ball._position     = desc._from;
        _ball._velocity     = _pCatalog->getBall().computeLaunchVelocity( desc, _timestep.getStep() );
        _ball._spin         = desc._spin;
        _ball._phase        = BallPhase::Flight;
        _carrier            = kNoPlayer;
        _bSwingStarted      = SW_FALSE;
        updateArriveTime();
        enterPhase( BaseballPhase::PitchFlight );
        planSwing();
        pushEvent( BaseballEventType::PitchThrown, getFieldingSide(), _pitch );
    }

    void BaseballMatch::updateArriveTime()
    {
        const float32 stepSeconds = _timestep.getStep().count();
        _pCatalog->getBall().predict( _ball, _world, _timestep.getStep(), Duration::fromSeconds( kPitchSeconds ), _listPath );
        float3 previous = _ball._position;
        _arriveTime     = 0.0f;
        for ( const float3& position : _listPath )
        {
            if ( position._z <= 0.0f )
            {
                _arriveTime += stepSeconds * previous._z / ( previous._z - position._z );
                return;
            }
            previous = position;
            _arriveTime += stepSeconds;
        }
    }

    void BaseballMatch::updatePitchFlight( const BaseballInput& batting, StepSeconds stepTime )
    {
        moveRunners( stepTime );
        if ( batting._bActionPressed == SW_TRUE && _bSwingStarted == SW_FALSE )
        {
            _bSwingStarted = SW_TRUE;
            _swingAim      = batting._moveZ;
            _swingOffset   = getPhaseTime() - ( _arriveTime - _pCatalog->getSwing()._swingTime.toSecondsFloat32() );
        }
        const float3 previous = _ball._position;
        (void)_pCatalog->getBall().step( _ball, _world, stepTime ); // 홈 베이스에 닿기 전에는 아무것도 없다
        if ( _ball._position._z > 0.0f )
            return;

        const BaseballZoneDef& zone   = _pCatalog->getZone();
        const float32          radius = _pCatalog->getBall()._radius; // 공의 겉이 걸쳐도 스트라이크다
        BallOpening            plate;
        plate._center        = float3::Up * zone.getMiddle();
        plate._direction     = -float3::UnitZ;
        plate._halfWidth     = float3::UnitX * ( zone._halfWidth + radius );
        plate._halfHeight    = float3::Up * ( zone.getHalfHeight() + radius );
        const bool   bStrike = plate.isCrossedBy( previous, _ball._position );
        const float3 crossed = float3::lerp( previous, _ball._position, previous._z / ( previous._z - _ball._position._z ) );
        if ( _bSwingStarted == SW_TRUE && tryHitBall( crossed ) )
            return;
        catchPitch( bStrike || _bSwingStarted == SW_TRUE );
    }

    // --- 타석의 결과 ------------------------------------------------------------------------------

    bool BaseballMatch::tryHitBall( const float3& platePoint )
    {
        const BaseballSwingDef&   swing  = _pCatalog->getSwing();
        const BaseballZoneDef&    zone   = _pCatalog->getZone();
        const Skill&              skill  = getSkill( getBattingSide(), getBatter() );
        const float32             edge   = MathUtil::max( MathUtil::abs( platePoint._x ) / zone._halfWidth, MathUtil::abs( platePoint._y - zone.getMiddle() ) / zone.getHalfHeight() );
        const float32             offset = _swingOffset * ( 1.0f - skill._contact * swing._contactEase );
        const TimingJudge::Result timing = swing._contact.judge( 0.0f, offset );
        if ( timing.isHit() == false || edge > swing._reachRatio )
            return false;

        const float32 clean   = static_cast<float32>( timing._pWindow->_score ) / kPercent;
        const float32 error   = swing._angleError * ( 1.0f - clean ) * ( 1.0f - skill._contact );
        const float32 pitch   = MathUtil::toRadian( swing._levelAngle + _swingAim * swing._aimAngle + _random.nextRange( -error, error ) );
        const float32 yaw     = MathUtil::toRadian( offset * swing._yawPerSecond );
        const float32 speed   = MathUtil::lerp( swing._minSpeed, swing._maxSpeed, skill._power ) * clean * ( 1.0f - edge * swing._edgeLoss );
        const float3  forward = float3{ MathUtil::sin( yaw ), 0.0f, MathUtil::cos( yaw ) };

        _ball._position = platePoint;
        _ball._velocity = ( forward * MathUtil::cos( pitch ) + float3::Up * MathUtil::sin( pitch ) ) * speed;
        _ball._spin     = forward.cross( float3::Up ) * swing._spin;
        _ball._phase    = BallPhase::Flight;
        _bOffBat        = SW_TRUE;
        _bAirborne      = SW_TRUE;
        _bFairKnown     = SW_FALSE;
        _bCatchExpected = SW_FALSE;
        _lastTouch      = kCatcher;
        pushEvent( BaseballEventType::BallHit, getBattingSide(), 0 );
        addBatterRunner( true );
        startPlay();
        _throwTimer.start( _pCatalog->getFielding()._releaseLock );
        planChase( _pCatalog->getFielding()._reactionTime + _pBot->_thinkInterval );
        if ( _bCatchExpected == SW_FALSE )
            startForcedRunners();
        return true;
    }

    void BaseballMatch::catchPitch( bool bStrike )
    {
        const BaseballRules& rules = _pCatalog->getRules();
        _carrier                   = kCatcher;
        _lastTouch                 = kCatcher;
        _bOffBat                   = SW_FALSE;
        _bAirborne                 = SW_FALSE;
        _bFairKnown                = SW_TRUE;
        _bCatchExpected            = SW_FALSE;
        _ball                      = BallState{};
        _ball._phase               = BallPhase::Held;
        _ball._position            = _listDefender[kCatcher]._body._position + float3::Up * _pCatalog->getZone().getMiddle();
        if ( bStrike )
        {
            ++_strikeCount;
            pushEvent( BaseballEventType::StrikeCalled, getFieldingSide(), 0 );
        }
        else
        {
            ++_ballCount;
            pushEvent( BaseballEventType::BallCalled, getBattingSide(), 0 );
        }

        if ( _ballCount >= rules._ballLimit )
        {
            walkBatter();
            return;
        }
        if ( _strikeCount >= rules._strikeLimit )
        {
            _bBatterDone = SW_TRUE;
            addOut( BaseballEventType::StruckOut );
        }
        if ( isSideRetired() || hasMovingRunner() == false )
        {
            startDeadBall();
            return;
        }
        startPlay();
        _throwTimer.start( _pCatalog->getFielding()._throwDelay );
    }

    void BaseballMatch::walkBatter()
    {
        pushEvent( BaseballEventType::BaseOnBalls, getBattingSide(), 0 );
        int32 pushedBase = kFirstBase;
        for ( auto runnerIter = _listRunner.rbegin(); runnerIter != _listRunner.rend() && runnerIter->_origin == pushedBase; ++runnerIter )
        {
            ++pushedBase;
            runnerIter->_target = pushedBase;
        }
        if ( pushedBase == kHomePlate )
            ++_pendingScore;
        addBatterRunner( false );
        startDeadBall();
    }

    void BaseballMatch::addBatterRunner( bool bForced )
    {
        BaseballRunner runner;
        runner._batter  = getBatter();
        runner._target  = kFirstBase;
        runner._bForced = bForced ? SW_TRUE : SW_FALSE;
        _listRunner.push_back( runner );
        _bBatterDone = SW_TRUE;
    }

    bool BaseballMatch::tryCallFoul()
    {
        _bFairKnown = SW_TRUE;
        if ( BaseballFieldDef::isFair( _ball._position ) )
            return false;
        pushEvent( BaseballEventType::FoulBall, getBattingSide(), 0 );
        _listRunner.pop_back(); // 페어가 정해지기 전에는 타자가 아웃될 수 없어 늘 맨 뒤에 있다
        _bBatterDone = SW_FALSE;
        if ( _strikeCount + 1 < _pCatalog->getRules()._strikeLimit )
            ++_strikeCount;
        for ( BaseballRunner& runner : _listRunner )
        {
            runner._target = runner._origin;
        }
        startDeadBall();
        return true;
    }

    void BaseballMatch::hitHomeRun()
    {
        _pendingScore += static_cast<int32>( _listRunner.size() );
        for ( BaseballRunner& runner : _listRunner )
        {
            runner._target = kHomePlate;
        }
        pushEvent( BaseballEventType::HomeRun, getBattingSide(), _pendingScore );
        startDeadBall();
    }

    void BaseballMatch::awardBases( int32 baseCount )
    {
        for ( BaseballRunner& runner : _listRunner )
        {
            runner._target = MathUtil::max( runner._target, MathUtil::min( kHomePlate, runner._origin + baseCount ) );
            if ( runner._target == kHomePlate )
                ++_pendingScore;
        }
        startDeadBall();
    }

    // --- 살아 있는 공 -----------------------------------------------------------------------------

    void BaseballMatch::startPlay()
    {
        enterPhase( BaseballPhase::Play );
        _bRunPushed = SW_FALSE;
        _quietTimer.start( _pCatalog->getRules()._quietTime );
        const Duration reaction = _bOffBat == SW_TRUE ? _pCatalog->getFielding()._reactionTime : Duration::zero();
        for ( int32 defender = 0; defender < kTeamSize; ++defender )
        {
            // 한 걸음에 아홉 명이 함께 생각하지 않게 나눠 놓는다.
            BaseballDefender& self = _listDefender[defender];
            self._order            = FieldOrder{};
            self._order._target    = self._body._position;
            self._thinkTimer.start( reaction + _pBot->_thinkInterval.scaledBy( static_cast<float64>( defender + 1 ) / kTeamSize ) );
        }
        _carryPoint = _listDefender[kCatcher]._body._position;
    }

    void BaseballMatch::updatePlay( const BaseballInput& pitching, const BaseballInput& batting, StepSeconds stepTime )
    {
        if ( batting._bSpecialPressed == SW_TRUE )
            _bRunPushed = SW_TRUE;
        if ( _carrier == kNoPlayer )
            updateLooseBall( stepTime );
        if ( _phase != BaseballPhase::Play )
            return;
        moveDefenders( stepTime );
        if ( _carrier != kNoPlayer )
            updateHeldBall( pitching, stepTime );
        if ( _phase != BaseballPhase::Play )
            return;

        if ( _bCatchExpected == SW_FALSE )
            advanceRunners();
        const bool bMoving = moveRunners( stepTime );
        if ( bMoving || _carrier == kNoPlayer )
            _quietTimer.start( _pCatalog->getRules()._quietTime );
        else if ( _quietTimer.update( stepTime ) )
            startDeadBall();
    }

    void BaseballMatch::planChase( Duration reaction )
    {
        const BaseballFieldingDef& fielding    = _pCatalog->getFielding();
        const float32              stepSeconds = _timestep.getStep().count();
        const float32              lockTime    = _throwTimer.getRemaining();
        const float32              reach       = fielding._catchRadius * kReachShare;
        _pCatalog->getBall().predict( _ball, _world, _timestep.getStep(), Duration::fromSeconds( kChaseSeconds ), _listPath );
        float3  previous = _ball._position;
        float32 elapsed  = 0.0f;
        bool    bFalling = false;
        bool    bTouched = _bAirborne == SW_FALSE;
        bool    bFound   = false;
        _bCatchExpected  = SW_FALSE;
        for ( const float3& position : _listPath )
        {
            elapsed += stepSeconds;
            bTouched = bTouched || ( bFalling && position._y >= previous._y ); // 떨어지던 공이 더 내려가지 않으면 땅에 닿은 것이다
            bFalling = position._y < previous._y;
            previous = position;
            if ( position._y > fielding._reachHeight )
                continue;
            for ( int32 defender = 0; defender < kTeamSize && bFound == false; ++defender )
            {
                const bool    bLocked = defender == _lastTouch && elapsed < lockTime;
                const float32 gap     = float3::getHorizontalDistance( _listDefender[defender]._body._position, position ) - reach;
                bFound                = bLocked == false && gap / computeDefenderSpeed( defender ) + reaction.toSecondsFloat32() <= elapsed;
            }
            if ( bFound == false )
                continue;
            _bCatchExpected = bTouched ? SW_FALSE : SW_TRUE;
            break;
        }
        _chasePoint = _pCatalog->getField()._bounds.clampInside( previous.getHorizontal(), _pCatalog->getBody()._bodyRadius );
        _chaseTimer.start( Duration::fromSeconds( elapsed ) );
    }

    void BaseballMatch::updateLooseBall( StepSeconds stepTime )
    {
        const BaseballFieldDef& field    = _pCatalog->getField();
        const bool              bTouched = _pCatalog->getBall().step( _ball, _world, stepTime );
        _throwTimer.update( stepTime );
        _chaseTimer.update( stepTime );
        if ( field._bounds.contains( _ball._position ) == false )
        {
            resolveOutOfBounds();
            return;
        }
        if ( bTouched && _bAirborne == SW_TRUE )
        {
            _bAirborne = SW_FALSE;
            if ( _bCatchExpected == SW_TRUE )
                startForcedRunners();
            _bCatchExpected = SW_FALSE;
        }
        // 땅볼은 베이스를 지나거나 멈춘 자리, 뜬공은 처음 떨어진 자리로 가린다.
        const bool bPastBases = _ball._position.getHorizontal().getLength() > field._baseDistance;
        const bool bDecides   = _bFairKnown == SW_FALSE && _bAirborne == SW_FALSE && ( bPastBases || _ball._phase == BallPhase::Rest );
        if ( bDecides && tryCallFoul() )
            return;
        if ( _ball._phase != BallPhase::Flight )
        {
            const float3 ahead = _ball._position + _ball._velocity * kRollingLead;
            _chasePoint        = field._bounds.clampInside( ahead.getHorizontal(), _pCatalog->getBody()._bodyRadius );
            _chaseTimer.start( Duration::fromSeconds( computeReachTime( _chasePoint, kNoPlayer ) ) );
        }
        else if ( bTouched )
        {
            planChase( _pBot->_thinkInterval );
        }
        catchLooseBall();
    }

    void BaseballMatch::resolveOutOfBounds()
    {
        const bool bFair = BaseballFieldDef::isFair( _ball._position );
        if ( _bAirborne == SW_TRUE && bFair )
        {
            hitHomeRun();
            return;
        }
        if ( _bFairKnown == SW_FALSE && tryCallFoul() )
            return;
        awardBases( _bOffBat == SW_TRUE ? 2 : 1 ); // 튀어 넘은 타구는 두 베이스, 빠진 송구는 한 베이스다
    }

    void BaseballMatch::catchLooseBall()
    {
        const BaseballFieldingDef& fielding = _pCatalog->getFielding();
        if ( _ball._position._y > fielding._reachHeight )
            return;
        optional<int32> nearest;
        float32         nearestDistance = fielding._catchRadius;
        for ( int32 defender = 0; defender < kTeamSize; ++defender )
        {
            const bool    bLocked  = defender == _lastTouch && _throwTimer.isActive();
            const float32 distance = float3::getHorizontalDistance( _listDefender[defender]._body._position, _ball._position );
            if ( bLocked || distance > nearestDistance )
                continue;
            nearest         = defender;
            nearestDistance = distance;
        }
        if ( nearest.has_value() )
            gainBall( *nearest );
    }

    void BaseballMatch::gainBall( int32 defender )
    {
        const bool bCaught     = _bAirborne == SW_TRUE;
        const bool bDecideFair = bCaught == false && _bFairKnown == SW_FALSE;
        if ( bDecideFair && tryCallFoul() )
            return;
        _carrier        = defender;
        _lastTouch      = defender;
        _carryPoint     = _listDefender[defender]._body._position;
        _ball._phase    = BallPhase::Held;
        _ball._velocity = float3{};
        _ball._spin     = float3{};
        _bAirborne      = SW_FALSE;
        _bCatchExpected = SW_FALSE;
        _bFairKnown     = SW_TRUE;
        _throwTimer.start( _pCatalog->getFielding()._throwDelay );
        if ( bCaught == false )
            return;

        retireRunner( static_cast<int32>( _listRunner.size() ) - 1, BaseballEventType::CaughtOut ); // 타자는 늘 맨 뒤다
        for ( BaseballRunner& runner : _listRunner )
        {
            runner._target     = runner._origin;
            runner._bReturning = runner.isMoving() ? SW_TRUE : SW_FALSE;
        }
        if ( isSideRetired() )
            startDeadBall();
    }

    void BaseballMatch::updateHeldBall( const BaseballInput& pitching, StepSeconds stepTime )
    {
        const FieldPlayer& body = _listDefender[_carrier]._body;
        _ball._position         = body._position + float3::Up * _pCatalog->getFielding()._throwHeight;
        _ball._velocity         = body._velocity;
        if ( retireRunners() )
        {
            startDeadBall();
            return;
        }
        _throwTimer.update( stepTime );
        if ( _throwTimer.isActive() )
            return;
        const optional<int32> base = chooseThrow( pitching );
        if ( base.has_value() )
            throwBall( *base );
    }

    bool BaseballMatch::retireRunners()
    {
        const BaseballFieldingDef& fielding = _pCatalog->getFielding();
        const float3               holder   = _listDefender[_carrier]._body._position;
        int32                      index    = 0;
        while ( index < static_cast<int32>( _listRunner.size() ) )
        {
            const BaseballRunner& runner     = _listRunner[index];
            const bool            bBaseIsOut = runner._bForced == SW_TRUE || runner._bReturning == SW_TRUE;
            const bool            bOnBase    = float3::getHorizontalDistance( holder, getBasePoint( runner._target ) ) <= fielding._baseRadius;
            const bool            bTouches   = float3::getHorizontalDistance( holder, _pCatalog->getField().computeBasePoint( runner._run ) ) <= fielding._tagRadius;
            const bool            bBaseOut   = bBaseIsOut && bOnBase;
            const bool            bOut       = bBaseOut || bTouches;
            if ( runner.isMoving() == false || bOut == false )
            {
                ++index;
                continue;
            }
            retireRunner( index, bBaseOut ? BaseballEventType::ForcedOut : BaseballEventType::TaggedOut );
            if ( isSideRetired() )
                return true;
        }
        return false;
    }

    optional<int32> BaseballMatch::chooseThrow( const BaseballInput& pitching )
    {
        const BaseballFieldingDef& fielding = _pCatalog->getFielding();
        const float3               holder   = _listDefender[_carrier]._body._position;
        const float2               aim{ pitching._moveX, pitching._moveZ };
        const bool                 bAimed = aim.getLength() >= kThrowAimLength;
        _carryPoint                       = holder;
        if ( bAimed && hasMovingRunner() ) // 뛰는 주자가 없을 때도 던지면 축을 밀고 있는 동안 플레이가 끝나지 않는다
        {
            const int32 sideBase = aim._x > 0.0f ? kFirstBase : kThirdBase;
            const int32 lineBase = aim._y > 0.0f ? kSecondBase : kHomePlate;
            const int32 base     = MathUtil::abs( aim._x ) > MathUtil::abs( aim._y ) ? sideBase : lineBase;
            if ( float3::getHorizontalDistance( holder, getBasePoint( base ) ) > fielding._baseRadius )
                return base;
        }

        for ( const BaseballRunner& runner : _listRunner ) // 앞선 주자부터 본다
        {
            if ( runner.isMoving() == false )
                continue;
            const float3  point      = getBasePoint( runner._target );
            const float32 distance   = float3::getHorizontalDistance( holder, point );
            const float32 legs       = MathUtil::abs( static_cast<float32>( runner._target ) - runner._run );
            const float32 runnerTime = legs * _pCatalog->getField()._baseDistance / computeRunnerSpeed( runner );
            if ( distance <= fielding._carryRange && distance / computeDefenderSpeed( _carrier ) <= runnerTime )
            {
                _carryPoint = point;
                return nullopt;
            }
            const float32 throwTime = distance / computeThrowSpeed( _carrier );
            if ( throwTime <= runnerTime && computeReachTime( point, _carrier ) <= throwTime )
                return runner._target;
        }
        // 잡을 주자가 없으면 더 뛰지 못하게 내야로 돌린다.
        const bool bFarOut = holder.getLength() > fielding._relayDistance;
        return bFarOut && hasMovingRunner() ? optional<int32>{ kSecondBase } : nullopt;
    }

    void BaseballMatch::throwBall( int32 base )
    {
        const BaseballFieldingDef& fielding = _pCatalog->getFielding();
        const float3               holder   = _listDefender[_carrier]._body._position;
        const float3               point    = getBasePoint( base );
        const float32              flight   = float3::getHorizontalDistance( holder, point ) / computeThrowSpeed( _carrier );

        BallLaunchDesc desc;
        desc._from          = holder + float3::Up * fielding._throwHeight;
        desc._to            = point + float3::Up * fielding._throwHeight;
        desc._apexClearance = MathUtil::max( fielding._minThrowApex, _pCatalog->getBall()._gravity * flight * flight * kApexShare );
        _ball._position     = desc._from;
        _ball._velocity     = _pCatalog->getBall().computeLaunchVelocity( desc, _timestep.getStep() );
        _ball._spin         = float3{};
        _ball._phase        = BallPhase::Flight;
        _lastTouch          = _carrier;
        _carrier            = kNoPlayer;
        _bOffBat            = SW_FALSE;
        _chasePoint         = point;
        _chaseTimer.start( Duration::fromSeconds( flight ) );
        _throwTimer.start( fielding._releaseLock );
        pushEvent( BaseballEventType::Thrown, getFieldingSide(), base );
    }

    void BaseballMatch::moveDefenders( StepSeconds stepTime )
    {
        for ( int32 defender = 0; defender < kTeamSize; ++defender )
        {
            BaseballDefender& self = _listDefender[defender];
            if ( self._thinkTimer.updateRepeat( stepTime, _pBot->_thinkInterval, true ) )
                assignOrder( defender );
            const float3 target = defender == _carrier ? _carryPoint : self._order._target;
            const float3 move   = ( target - self._body._position ).getHorizontal().clampedToLength( kArriveDistance ) * ( 1.0f / kArriveDistance );
            self._body.step( move, computeDefenderSpeed( defender ), _pCatalog->getBody(), _pCatalog->getField()._bounds, stepTime );
        }
    }

    void BaseballMatch::assignOrder( int32 defender )
    {
        array<float3, kTeamSize>  arrTeammate{};
        array<float3, kHomePlate> arrBase{};
        for ( int32 index = 0; index < kTeamSize; ++index )
        {
            arrTeammate[index] = _listDefender[index]._body._position;
        }
        for ( int32 index = 0; index < kHomePlate; ++index )
        {
            arrBase[index] = getBasePoint( index + kFirstBase );
        }

        // 공을 쫓는 한 명을 빼고 베이스마다 가장 가까운 한 명이 덮는다. 공격 대형 나누기가 그 셈이라 그대로 쓴다.
        TeamBrain brain;
        brain._listTeammate = vector_reference<const float3>( arrTeammate.data(), kTeamSize );
        brain._listSpot     = vector_reference<const float3>( arrBase.data(), kHomePlate );
        brain._ball         = _chasePoint;
        brain._bBallLoose   = _carrier == kNoPlayer ? SW_TRUE : SW_FALSE;
        brain._bAttacking   = SW_TRUE;
        if ( _carrier != kNoPlayer )
            brain._carrier = _carrier;
        brain.assignOrders( _listOrder );
        _listDefender[defender]._order = _listOrder[defender];
    }

    // --- 주자 -------------------------------------------------------------------------------------

    void BaseballMatch::startForcedRunners()
    {
        int32 pushedBase = kFirstBase;
        for ( int32 index = static_cast<int32>( _listRunner.size() ) - 2; index >= 0 && _listRunner[index]._origin == pushedBase; --index ) // 맨 뒤는 타자다
        {
            ++pushedBase;
            _listRunner[index]._target  = pushedBase;
            _listRunner[index]._bForced = SW_TRUE;
        }
    }

    bool BaseballMatch::canAdvance( int32 runner ) const
    {
        const BaseballRunner& self = _listRunner[runner];
        if ( self.isMoving() || self._target >= kHomePlate )
            return false;
        const int32 nextBase = self._target + 1;
        return runner == 0 || nextBase == kHomePlate || _listRunner[runner - 1]._target > nextBase;
    }

    void BaseballMatch::advanceRunners()
    {
        for ( int32 runner = 0; runner < static_cast<int32>( _listRunner.size() ); ++runner )
        {
            if ( canAdvance( runner ) == false )
                continue;
            const bool bGoes = _bRunPushed == SW_TRUE || computeAdvanceMargin( runner ) >= _pCatalog->getRunning()._safeMargin;
            _bRunPushed      = SW_FALSE;
            if ( bGoes )
                ++_listRunner[runner]._target;
        }
    }

    optional<int32> BaseballMatch::findStealer() const
    {
        for ( int32 runner = 0; runner < static_cast<int32>( _listRunner.size() ); ++runner )
        {
            if ( canAdvance( runner ) && _listRunner[runner]._target + 1 < kHomePlate )
                return runner;
        }
        return nullopt;
    }

    bool BaseballMatch::hasMovingRunner() const
    {
        for ( const BaseballRunner& runner : _listRunner )
        {
            if ( runner.isMoving() )
                return true;
        }
        return false;
    }

    float32 BaseballMatch::computeBallTime( int32 base ) const
    {
        const BaseballFieldingDef& fielding = _pCatalog->getFielding();
        const float3               point    = getBasePoint( base );
        if ( _carrier != kNoPlayer )
            return _throwTimer.getRemaining() + float3::getHorizontalDistance( _listDefender[_carrier]._body._position, point ) / computeThrowSpeed( _carrier );
        const float32 throwSpeed = ( fielding._minThrowSpeed + fielding._maxThrowSpeed ) * 0.5f; // 누가 잡을지는 아직 모른다
        return _chaseTimer.getRemaining() + fielding._throwDelay.toSecondsFloat32() + float3::getHorizontalDistance( _chasePoint, point ) / throwSpeed;
    }

    float32 BaseballMatch::computeAdvanceMargin( int32 runner ) const
    {
        const BaseballRunner& self = _listRunner[runner];
        return computeBallTime( self._target + 1 ) - _pCatalog->getField()._baseDistance / computeRunnerSpeed( self );
    }

    float32 BaseballMatch::computeRunnerSpeed( const BaseballRunner& runner ) const
    {
        const BaseballRunningDef& running = _pCatalog->getRunning();
        if ( _phase == BaseballPhase::DeadBall )
            return running._deadBallSpeed;
        return MathUtil::lerp( running._minSpeed, running._maxSpeed, getSkill( getBattingSide(), runner._batter )._speed );
    }

    bool BaseballMatch::moveRunners( StepSeconds stepTime )
    {
        bool  bMoving = false;
        int32 index   = 0;
        while ( index < static_cast<int32>( _listRunner.size() ) )
        {
            BaseballRunner& runner = _listRunner[index];
            if ( runner.isMoving() == false )
            {
                ++index;
                continue;
            }
            bMoving              = true;
            const float32 travel = computeRunnerSpeed( runner ) * stepTime.count() / _pCatalog->getField()._baseDistance;
            const float32 target = static_cast<float32>( runner._target );
            runner._run          = runner._run < target ? MathUtil::min( target, runner._run + travel ) : MathUtil::max( target, runner._run - travel );
            if ( runner.isMoving() )
            {
                ++index;
                continue;
            }
            runner._bForced    = SW_FALSE;
            runner._bReturning = SW_FALSE;
            if ( runner._target < kHomePlate )
            {
                ++index;
                continue;
            }
            if ( _phase == BaseballPhase::Play ) // 죽은 공의 점수는 정해질 때 이미 셌다
                ++_pendingScore;
            _listRunner.erase( _listRunner.begin() + index );
        }
        return bMoving;
    }

    void BaseballMatch::retireRunner( int32 runner, BaseballEventType type )
    {
        for ( int32 ahead = 0; ahead < runner; ++ahead )
        {
            _listRunner[ahead]._bForced = SW_FALSE;
        }
        _listRunner.erase( _listRunner.begin() + runner );
        addOut( type );
    }

    // --- 판의 흐름 --------------------------------------------------------------------------------

    void BaseballMatch::addOut( BaseballEventType type )
    {
        ++_outCount;
        pushEvent( type, getFieldingSide(), _outCount );
        if ( isSideRetired() && type != BaseballEventType::TaggedOut ) // 셋째 아웃이 포스 · 뜬공이면 그 사이 밟은 홈은 점수가 아니다
            _pendingScore = 0;
    }

    void BaseballMatch::startDeadBall()
    {
        const BaseballRules& rules = _pCatalog->getRules();
        if ( _pendingScore > 0 )
        {
            _match.addScore( getBattingSide(), _pendingScore );
            pushEvent( BaseballEventType::RunScored, getBattingSide(), _pendingScore );
        }
        _pendingScore = 0;
        enterPhase( BaseballPhase::DeadBall );
        _phaseTimer.start( isSideRetired() ? rules._sideChangeTime : rules._deadBallTime );
    }

    void BaseballMatch::updateDeadBall( StepSeconds stepTime )
    {
        (void)_pCatalog->getBall().step( _ball, _world, stepTime ); // 닿았는지는 산 공에서만 뜻이 있다
        const bool bMoving = moveRunners( stepTime );
        _phaseTimer.update( stepTime );
        if ( bMoving || _phaseTimer.isActive() )
            return;
        finishDeadBall();
    }

    void BaseballMatch::finishDeadBall()
    {
        if ( _bBatterDone == SW_TRUE )
        {
            int32& nextBatter = _listNextBatter[getBattingSide()];
            nextBatter        = ( nextBatter + 1 ) % kTeamSize;
            _ballCount        = 0;
            _strikeCount      = 0;
            _bBatterDone      = SW_FALSE;
        }
        if ( tryFinishMatch() )
            return;
        if ( isSideRetired() )
            changeSides();
        startPitchSelect();
    }

    bool BaseballMatch::tryFinishMatch()
    {
        const BaseballRules& rules       = _pCatalog->getRules();
        const int32          lead        = _match.findTeam( SportsSide::kHome )->_score - _match.findTeam( SportsSide::kAway )->_score;
        const bool           bLastInning = _inning + 1 >= rules._inningCount;
        const bool           bCanEnd     = bLastInning || MathUtil::abs( lead ) >= rules._leadLimit;
        const bool           bBottom     = _bBottom == SW_TRUE;
        // 말 공격이 앞서면 그 자리에서 끝난다. 초가 끝났을 때 이미 앞섰으면 마지막 말 공격은 하지 않는다.
        const bool bHomeWins = lead > 0 && ( bBottom ? bCanEnd : isSideRetired() && bLastInning );
        if ( bHomeWins )
        {
            _match.finishMatch( SportsSide::kHome );
            return true;
        }
        if ( bBottom == false || isSideRetired() == false )
            return false;
        if ( lead < 0 && bCanEnd )
        {
            _match.finishMatch( SportsSide::kAway );
            return true;
        }
        if ( lead != 0 || _inning + 1 < rules._inningCount + rules._overtimeInningCount )
            return false;
        _match.finishMatch( nullopt );
        return true;
    }

    void BaseballMatch::changeSides()
    {
        pushEvent( BaseballEventType::SideChanged, getBattingSide(), _inning );
        if ( _bBottom == SW_TRUE )
            ++_inning;
        _bBottom     = _bBottom == SW_TRUE ? SW_FALSE : SW_TRUE;
        _outCount    = 0;
        _ballCount   = 0;
        _strikeCount = 0;
        _pitch       = 0;
        _listRunner.clear();
    }

    void BaseballMatch::pushEvent( BaseballEventType type, int32 side, int32 value )
    {
        BaseballEvent event;
        event._side  = side;
        event._value = value;
        event._type  = type;
        _eventBuffer.push( event );
    }

    float32 BaseballMatch::computeDefenderSpeed( int32 defender ) const
    {
        const BaseballRunningDef& running = _pCatalog->getRunning();
        return MathUtil::lerp( running._minSpeed, running._maxSpeed, getSkill( getFieldingSide(), defender )._speed );
    }

    float32 BaseballMatch::computeReachTime( const float3& point, int32 excluded ) const
    {
        float32 shortest = MathUtil::kMaxFloat;
        for ( int32 defender = 0; defender < kTeamSize; ++defender )
        {
            if ( defender != excluded )
                shortest = MathUtil::min( shortest, float3::getHorizontalDistance( _listDefender[defender]._body._position, point ) / computeDefenderSpeed( defender ) );
        }
        return shortest;
    }

    float32 BaseballMatch::computeThrowSpeed( int32 defender ) const
    {
        const BaseballFieldingDef& fielding = _pCatalog->getFielding();
        return MathUtil::lerp( fielding._minThrowSpeed, fielding._maxThrowSpeed, getSkill( getFieldingSide(), defender )._arm );
    }
} // namespace sw
