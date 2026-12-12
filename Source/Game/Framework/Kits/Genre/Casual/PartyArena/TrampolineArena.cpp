#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/TrampolineArena.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"

#include "Foundation/Reflection/TypeFqn.h"

#include <utility>

namespace sw
{
    namespace
    {
        struct TrampolineArenaInternal
        {
            static constexpr float32 kTiny       = 1.0e-5f;
            static constexpr int32   kMinPlayers = 2;
            static constexpr int32   kMaxPlayers = 4;
            static constexpr uint32  kAxisSteps  = 255u;

            static float32 computeFlatLength( const float3& value ) { return MathUtil::sqrt( value._x * value._x + value._z * value._z ); }

            /** @brief 닿은 걸음 @p land 를 목표로 누른 걸음 @p press 를 판정합니다. 미리 누른 입력은 닿기 전이라 판정기에 음수 차이로 넘긴다(`TimingResult::_offset` 과 같은 부호). */
            static const TimingWindow* evaluateBounce( const TimingJudge& judge, TrampolineStep land, TrampolineStep press, StepSeconds step )
            {
                const float32 pressOffset = press >= land ? press.getElapsedSince( land, step ).count() : -land.getElapsedSince( press, step ).count();
                return judge.judge( 0.0f, pressOffset )._pWindow;
            }

            static uint32 encodeAxis( float32 value )
            {
                const float32 clamped = MathUtil::clamp( value, -1.0f, 1.0f );
                return MathUtil::roundToInt<uint32>( ( clamped + 1.0f ) * 0.5f * static_cast<float32>( kAxisSteps ) );
            }

            static float32 decodeAxis( uint32 bits )
            {
                return static_cast<float32>( MathUtil::min( bits, kAxisSteps ) ) / static_cast<float32>( kAxisSteps ) * 2.0f - 1.0f;
            }

            static const hashed_string& getTeamName( int32 player )
            {
                static const hashed_string kArrName[kMaxPlayers] = { hashed_string( "Player1" ), hashed_string( "Player2" ), hashed_string( "Player3" ),
                                                                     hashed_string( "Player4" ) };
                return kArrName[static_cast<size_t>( MathUtil::clamp( player, 0, kMaxPlayers - 1 ) )];
            }

            static const hashed_string& getSuperBounceName()
            {
                static const hashed_string name( "SuperBounce" );
                return name;
            }
            static const hashed_string& getHeavyName()
            {
                static const hashed_string name( "Heavy" );
                return name;
            }
            static const hashed_string& getDurationName()
            {
                static const hashed_string name( "duration" );
                return name;
            }
            static const hashed_string& getKnockbackTakenName()
            {
                static const hashed_string name( "knockbackTaken" );
                return name;
            }
            static const hashed_string& getKnockbackDealtName()
            {
                static const hashed_string name( "knockbackDealt" );
                return name;
            }
            static const hashed_string& getShieldName()
            {
                static const hashed_string name( "Shield" );
                return name;
            }

            /** @brief 사람 한 명입니다. 있을 수도 없을 수도 있는 걸음(누름 · 맞음)은 길이가 달라 맨 끝에 둔다. 판 걸음 @p now 보다 뒤인 걸음은 거절한다(`getElapsedSince` 가 멈추는 값이다). */
            static void serializePlayer( StateIO& io, int32 playerCount, int32 maxCombo, TrampolineStep now, TrampolinePlayer& body )
            {
                io.value( body._position );
                io.value( body._velocity );
                io.value( body._facing );
                io.value( body._input._moveX );
                io.value( body._input._moveZ );
                io.flag( body._input._bJumpPressed );
                io.flag( body._input._bAttackPressed );
                io.flag( body._input._bPoundPressed );
                io.value( body._landStep );
                io.value( body._contactTimer );
                io.value( body._attackTimer );
                io.value( body._attackCooldown );
                io.value( body._stunTimer );
                io.value( body._invulnerableTimer );
                io.value( body._heavyTimer );
                io.value( body._knockbackTaken );
                io.value( body._knockbackDealt );
                io.value( body._combo );
                io.value( body._lastHitter );
                io.flag( body._bPounding );
                io.flag( body._bSuperBounce );
                io.flag( body._bShield );
                io.flag( body._bHitThisDash );
                io.enumValue( body._state, TrampolinePlayerState::Respawning );
                io.value( body._jumpPressStep );
                io.value( body._lastHitStep );
                io.check( constant::invalid_index::kInt32 <= body._lastHitter && body._lastHitter < playerCount && 0 <= body._combo && body._combo <= maxCombo && body._knockbackTaken >= 0.0f && body._knockbackDealt >= 0.0f );
                io.check( body._landStep <= now && ( body._jumpPressStep.has_value() == false || *body._jumpPressStep <= now ) && ( body._lastHitStep.has_value() == false || *body._lastHitStep <= now ) );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    TrampolineArena::TrampolineArena()
        : _listPlayer{}
        , _eventBuffer{}
        , _settings{}
        , _judge{}
        , _itemSpawner{}
        , _pItemCatalog{ nullptr }
    {
    }

    bool TrampolineArena::initialize( const TrampolineRules& settings, int32 playerCount, Duration roundTime, int32 scoreLimit, uint32 seed, const ItemCatalog* pItemCatalog )
    {
        using Internal = TrampolineArenaInternal;
        if ( playerCount < Internal::kMinPlayers || playerCount > Internal::kMaxPlayers )
        {
            SW_LOG_ERROR_ID( "TrampolineArena.TrampolineArenaRefusedPlayerCount", "TrampolineArena: refused %# players (%# to %#)", playerCount, Internal::kMinPlayers, Internal::kMaxPlayers );
            return false;
        }
        if ( ConfigRangeUtil::acceptRanges( settings, "TrampolineArena" ) == false )
            return false;
        if ( roundTime < Duration::zero() || scoreLimit < 0 )
        {
            SW_LOG_ERROR_ID( "TrampolineArena.TrampolineArenaRefusedRoundTimeScoreLimit", "TrampolineArena: refused roundTime %# or scoreLimit %# (0 means no limit, negative is not a limit)", roundTime.toSeconds(), scoreLimit );
            return false;
        }
        // 넓은 창이 좁은 창보다 좁으면 Good 이 나올 자리가 없다 — 맞추지 않고 거절한다.
        if ( settings._goodWindowSeconds < settings._perfectWindowSeconds )
        {
            SW_LOG_ERROR_ID( "TrampolineArena.TrampolineArenaRefusedWindows", "TrampolineArena: refused - goodWindow %# is narrower than perfectWindow %#", settings._goodWindowSeconds.toSeconds(), settings._perfectWindowSeconds.toSeconds() );
            return false;
        }
        // 나오는 아이템 표와 아이템은 다른 파일이라 여기서 대조한다. 주워도 아무 일이 없는 아이템을 놓지 않는다.
        bool bItemsComplete = true;
        for ( const SpawnEntryDef& entry : _itemSpawner.getEntries() )
        {
            if ( pItemCatalog != nullptr && pItemCatalog->findFragment<PartyItemFragment>( entry._id ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "TrampolineArena.ItemNotPartyItem", "TrampolineArena: refused - spawn item '%#' has no <PartyItem> fragment in the item catalog (%#)", entry._id.c_str(),
                             pItemCatalog != nullptr ? "given" : "missing" );
            bItemsComplete = false;
        }
        if ( bItemsComplete == false )
            return false;
        _settings     = settings;
        _pItemCatalog = pItemCatalog;
        // 튕김 판정 창은 설정(디렉터의 PROPERTY)이 정한다 — 좁은 것부터.
        vector<TimingWindow> listWindow( 2 );
        listWindow[0]._grade             = hashed_string( "Perfect" );
        listWindow[0]._earlyWidthSeconds = settings._perfectWindowSeconds;
        listWindow[0]._lateWidthSeconds  = settings._perfectWindowSeconds;
        listWindow[1]._grade             = hashed_string( "Good" );
        listWindow[1]._earlyWidthSeconds = settings._goodWindowSeconds;
        listWindow[1]._lateWidthSeconds  = settings._goodWindowSeconds;
        _judge.setWindows( listWindow );

        MatchRules match;
        match._timeLimitSeconds    = roundTime;
        match._scoreLimit          = scoreLimit;
        match._respawnDelaySeconds = _settings._respawnDelaySeconds;
        match._assistWindowSeconds = _settings._creditWindowSeconds;
        match._scorePerKill        = _settings._ringOutScore;
        _match.initialize( match, StepSeconds{ _settings._step } );
        _listPlayer.clear();
        _listPlayer.resize( static_cast<size_t>( playerCount ) );
        for ( int32 player = 0; player < playerCount; ++player )
        {
            const int32 team = _match.addTeam( Internal::getTeamName( player ) );
            (void)_match.addParticipant( team, Internal::getTeamName( player ) );
        }

        PartyItemSpawnRules item = _itemSpawner.getSettings();
        item._center             = float3{};
        item._spawnRadius        = _settings._arenaRadius * 0.75f;
        if ( _itemSpawner.initialize( item, seed ) == false )
            return false;
        _eventBuffer.clear();
        _timer     = FixedStepTimer( _settings._step, constant::time::kDefaultMaxFrameSeconds );
        _stepCount = TrampolineStep{};
        return true;
    }

    void TrampolineArena::start()
    {
        _match.start();
        for ( int32 player = 0; player < getPlayerCount(); ++player )
        {
            respawn( player );
        }
        _eventBuffer.clear(); // 첫 출발은 부활로 알리지 않는다
    }

    void TrampolineArena::setInput( int32 player, const TrampolineInput& input )
    {
        if ( isValidPlayer( player ) == false )
            return;
        // 눌림은 다음 걸음까지 모은다(프레임이 걸음보다 잦아도 잃지 않게 하려는 것이다).
        TrampolineInput& stored = _listPlayer[static_cast<size_t>( player )]._input;
        stored._moveX           = input._moveX;
        stored._moveZ           = input._moveZ;
        stored._bJumpPressed |= input._bJumpPressed;
        stored._bAttackPressed |= input._bAttackPressed;
        stored._bPoundPressed |= input._bPoundPressed;
    }

    int32 TrampolineArena::update( GameSeconds frameTime )
    {
        const int32 stepCount = _timer.consume( frameTime );
        for ( int32 index = 0; index < stepCount; ++index )
        {
            step();
        }
        return stepCount;
    }

    void TrampolineArena::step()
    {
        // `start` 전에도 돌면 몸이 스폰 지점 없이 원점에서 떨어지고 아이템이 나왔다.
        if ( _match.getPhase() != MatchPhase::InProgress )
            return;
        const StepSeconds step{ _settings._step };
        _stepCount.advance();
        for ( int32 player = 0; player < getPlayerCount(); ++player )
        {
            updatePlayer( player, step );
        }
        updateAttacks();
        _itemSpawner.update( step );
        pickUpItems();

        _match.update();
        for ( const MatchEvent& event : _match.takeEvents() )
        {
            const bool bRespawnEvent = event._kind == MatchEvent::Kind::Respawned && event._participant.has_value();
            if ( bRespawnEvent && isValidPlayer( *event._participant ) )
                respawn( *event._participant );
        }
        for ( TrampolinePlayer& body : _listPlayer )
        {
            body._input._bJumpPressed   = SW_FALSE;
            body._input._bAttackPressed = SW_FALSE;
            body._input._bPoundPressed  = SW_FALSE;
        }
    }

    void TrampolineArena::writeInput( BitWriter& writer, const TrampolineInput& input )
    {
        using Internal = TrampolineArenaInternal;
        writer.writeBool( input._bJumpPressed == SW_TRUE );
        writer.writeBool( input._bAttackPressed == SW_TRUE );
        writer.writeBool( input._bPoundPressed == SW_TRUE );
        writer.writeBits( Internal::encodeAxis( input._moveX ), 8 );
        writer.writeBits( Internal::encodeAxis( input._moveZ ), 8 );
    }

    TrampolineInput TrampolineArena::readInput( BitReader& reader )
    {
        using Internal = TrampolineArenaInternal;
        TrampolineInput input;
        input._bJumpPressed   = reader.readBits( 1 ) != 0u ? SW_TRUE : SW_FALSE;
        input._bAttackPressed = reader.readBits( 1 ) != 0u ? SW_TRUE : SW_FALSE;
        input._bPoundPressed  = reader.readBits( 1 ) != 0u ? SW_TRUE : SW_FALSE;
        input._moveX          = Internal::decodeAxis( reader.readBits( 8 ) );
        input._moveZ          = Internal::decodeAxis( reader.readBits( 8 ) );
        return input;
    }

    float32 TrampolineArena::computeBounceHeight( int32 combo ) const
    {
        const int32 clamped = MathUtil::clamp( combo, 0, _settings._maxCombo );
        return _settings._baseBounceHeight + static_cast<float32>( clamped ) * _settings._comboHeightStep;
    }

    void TrampolineArena::computeRoundScores( vector<int32>& outListScore ) const
    {
        outListScore.clear();
        for ( int32 player = 0; player < getPlayerCount(); ++player )
        {
            const MatchTeam* pTeam = _match.findTeam( player );
            outListScore.push_back( pTeam != nullptr ? pTeam->_score : 0 );
        }
    }

    const TrampolinePlayer* TrampolineArena::findPlayer( int32 player ) const
    {
        return isValidPlayer( player ) ? &_listPlayer[static_cast<size_t>( player )] : nullptr;
    }

    void TrampolineArena::pollEvents( vector<TrampolineEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    void TrampolineArena::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 판 걸음 수 · 고정 걸음 타이머 · 경기(번호 검사는 경기의 `ReadValidate`)
        io.expect( static_cast<uint32>( _listPlayer.size() ) );
        if ( io.isOk() == false )
            return;
        const int32 peopleCount = static_cast<int32>( _listPlayer.size() );
        for ( TrampolinePlayer& body : _listPlayer )
        {
            TrampolineArenaInternal::serializePlayer( io, peopleCount, _settings._maxCombo, _stepCount, body );
        }
        io.value( _itemSpawner );
        if ( io.isOk() == false || io.isWriting() )
            return;
        // 사람마다 팀과 참가자가 하나다. `reportKill` 과 점수가 사람 번호를 그대로 쓴다.
        if ( io.check( _match.getTeamCount() == peopleCount && _match.getParticipantCount() == peopleCount ) == false )
            return;
        if ( _match.getPhase() == MatchPhase::InProgress )
        {
            // 진행 중이면 몸과 경기가 함께 움직인다. 어긋나면 탈락한 몸이 오지 않을 부활을 기다리거나, 산 몸이 부활 지점으로 튄다.
            for ( int32 player = 0; player < peopleCount; ++player )
            {
                const bool bRespawning = _listPlayer[static_cast<size_t>( player )]._state == TrampolinePlayerState::Respawning;
                io.check( bRespawning != ( _match.findParticipant( player )->_bAlive == SW_TRUE ) );
            }
        }
        _eventBuffer.clear();
    }

    // --- 걸음 -------------------------------------------------------------------------------------

    float3 TrampolineArena::makeSpawnPosition( int32 player ) const
    {
        const float32 angle  = MathUtil::kPi * 2.0f * static_cast<float32>( player ) / static_cast<float32>( MathUtil::max( 1, getPlayerCount() ) );
        const float32 radius = _settings._arenaRadius * 0.5f;
        return float3{ MathUtil::cos( angle ) * radius, _settings._spawnHeight, MathUtil::sin( angle ) * radius };
    }

    void TrampolineArena::updatePlayer( int32 player, StepSeconds step )
    {
        const float32     deltaTime = step.count();
        TrampolinePlayer& body      = _listPlayer[static_cast<size_t>( player )];
        body._attackCooldown.update( step );
        body._stunTimer.update( step );
        body._invulnerableTimer.update( step );
        if ( body._heavyTimer.isActive() )
        {
            if ( body._heavyTimer.update( step ) )
            {
                body._knockbackTaken = 1.0f;
                body._knockbackDealt = 1.0f;
            }
        }

        switch ( body._state )
        {
            case TrampolinePlayerState::Respawning:
            {
                return;
            }
            case TrampolinePlayerState::Falling:
            {
                body._velocity._y -= _settings._gravity * deltaTime;
                body._position += body._velocity * deltaTime;
                if ( body._position._y < _settings._fallDepth )
                    ringOut( player );
                return;
            }
            case TrampolinePlayerState::Contact:
            {
                updateContact( player, step );
                return;
            }
            case TrampolinePlayerState::Air:
            {
                updateAir( player, step );
                return;
            }
        }
    }

    void TrampolineArena::updateContact( int32 player, StepSeconds step )
    {
        using Internal         = TrampolineArenaInternal;
        TrampolinePlayer& body = _listPlayer[static_cast<size_t>( player )];
        // 닿기 전 창 안에서 미리 누른 입력이 있으면 그것을, 없으면 닿은 뒤 처음 누른 입력을 쓴다(연타해도 늦어지지 않게 하려는 것이다).
        const bool bTooEarly = body._jumpPressStep.has_value() && *body._jumpPressStep < body._landStep &&
                               body._landStep.getElapsedSince( *body._jumpPressStep, step ).count() > _judge.getEarliestWidth();
        const bool bNoPressYet = body._jumpPressStep.has_value() == false || bTooEarly;
        if ( body._input._bJumpPressed == SW_TRUE && bNoPressYet )
            body._jumpPressStep = _stepCount;
        body._contactTimer.update( step );
        if ( body._contactTimer.isActive() )
            return;
        // 눌림이 끝났다. 닿은 순간을 목표로 점프 입력을 판정한다. 누르지 않았으면 창 밖이다.
        launch( player, body._jumpPressStep.has_value() ? Internal::evaluateBounce( _judge, body._landStep, *body._jumpPressStep, step ) : nullptr );
    }

    void TrampolineArena::updateAir( int32 player, StepSeconds step )
    {
        const float32 deltaTime      = step.count();
        using Internal               = TrampolineArenaInternal;
        TrampolinePlayer&      body  = _listPlayer[static_cast<size_t>( player )];
        const TrampolineInput& input = body._input;
        if ( input._bJumpPressed == SW_TRUE )
            body._jumpPressStep = _stepCount;
        const bool bCanControl  = body._stunTimer.isActive() == false && body._bPounding == SW_FALSE;
        const bool bStartAttack = bCanControl && input._bAttackPressed == SW_TRUE && body._attackCooldown.isActive() == false;
        const bool bCanPound    = bCanControl && input._bPoundPressed == SW_TRUE && body._position._y >= _settings._poundMinHeight;
        if ( bCanPound )
        {
            body._bPounding = SW_TRUE;
            body._attackTimer.clear();
            body._velocity = float3{ 0.0f, -_settings._poundSpeed, 0.0f };
        }
        else if ( bStartAttack )
        {
            float3        direction{ input._moveX, 0.0f, input._moveZ };
            const float32 length = Internal::computeFlatLength( direction );
            direction            = length > Internal::kTiny ? direction / length : body._facing;
            body._facing         = direction;
            body._attackTimer.start( _settings._attackDurationSeconds );
            body._attackCooldown.start( _settings._attackCooldownSeconds );
            body._bHitThisDash = SW_FALSE;
            body._velocity._x  = direction._x * _settings._attackDashSpeed;
            body._velocity._z  = direction._z * _settings._attackDashSpeed;
            body._velocity._y  = MathUtil::max( body._velocity._y, 0.0f );
            pushEvent( TrampolineEvent::Kind::Attacked, player, nullopt, 0 );
        }

        if ( body._attackTimer.isActive() )
        {
            if ( body._attackTimer.update( step ) )
            {
                // 돌진이 끝나면 공중 이동 속도로 돌아온다.
                const float32 speed = Internal::computeFlatLength( body._velocity );
                if ( speed > _settings._airMoveSpeed )
                {
                    body._velocity._x *= _settings._airMoveSpeed / speed;
                    body._velocity._z *= _settings._airMoveSpeed / speed;
                }
            }
        }
        else if ( bCanControl )
        {
            updateAirControl( body, deltaTime );
        }
        else if ( body._bPounding == SW_FALSE )
        {
            // 밀려나는 중에는 수평 속도가 서서히 줄어든다.
            const float32 keep = MathUtil::max( 0.0f, 1.0f - _settings._knockbackDrag * deltaTime );
            body._velocity._x *= keep;
            body._velocity._z *= keep;
        }

        if ( body._bPounding == SW_FALSE && body._attackTimer.isActive() == false )
            body._velocity._y -= _settings._gravity * deltaTime;
        body._position += body._velocity * deltaTime;

        const bool bOverArena = Internal::computeFlatLength( body._position ) <= _settings._arenaRadius;
        if ( body._position._y <= 0.0f && body._velocity._y <= 0.0f )
        {
            if ( bOverArena )
                land( player );
            else
                body._state = TrampolinePlayerState::Falling;
        }
    }

    void TrampolineArena::updateAirControl( TrampolinePlayer& body, float32 deltaTime ) const
    {
        using Internal = TrampolineArenaInternal;
        float3        target{ body._input._moveX, 0.0f, body._input._moveZ };
        const float32 length = Internal::computeFlatLength( target );
        if ( length > Internal::kTiny )
            body._facing = target / length;
        if ( length > 1.0f )
            target = target / length;
        target                 = target * _settings._airMoveSpeed;
        const float32 maxDelta = _settings._airAcceleration * deltaTime;
        const float32 deltaX   = target._x - body._velocity._x;
        const float32 deltaZ   = target._z - body._velocity._z;
        const float32 distance = MathUtil::sqrt( deltaX * deltaX + deltaZ * deltaZ );
        const float32 scale    = distance > maxDelta ? maxDelta / distance : 1.0f;
        body._velocity._x += deltaX * scale;
        body._velocity._z += deltaZ * scale;
    }

    void TrampolineArena::land( int32 player )
    {
        using Internal         = TrampolineArenaInternal;
        TrampolinePlayer& body = _listPlayer[static_cast<size_t>( player )];
        body._position._y      = 0.0f;
        body._velocity         = float3{};
        body._state            = TrampolinePlayerState::Contact;
        body._attackTimer.clear(); // 남겨 두면 튀어 오른 뒤 돌진이 이어져 중력 없이 떠올랐다
        body._landStep = _stepCount;
        body._contactTimer.start( _settings._contactTimeSeconds );
        if ( body._bPounding == SW_FALSE )
            return;

        // 내려찍기: 둘레의 낮은 상대를 밀어내고 콤보를 끊는다.
        body._bPounding = SW_FALSE;
        int32 pushed    = 0;
        for ( int32 other = 0; other < getPlayerCount(); ++other )
        {
            TrampolinePlayer& target           = _listPlayer[static_cast<size_t>( other )];
            const bool        bOnBoard         = target._state == TrampolinePlayerState::Air || target._state == TrampolinePlayerState::Contact;
            const bool        bSkipPoundTarget = other == player || bOnBoard == false || target._invulnerableTimer.isActive() || target._position._y >= _settings._poundHitHeight;
            if ( bSkipPoundTarget )
                continue;
            float3        away     = float3{ target._position._x - body._position._x, 0.0f, target._position._z - body._position._z };
            const float32 distance = Internal::computeFlatLength( away );
            if ( distance > _settings._poundRadius )
                continue;
            away = distance > Internal::kTiny ? away / distance : float3{ 1.0f, 0.0f, 0.0f };
            if ( knockBack( other, player, away, _settings._poundKnockback * body._knockbackDealt ) )
                ++pushed;
        }
        pushEvent( TrampolineEvent::Kind::GroundPound, player, nullopt, pushed );
        if ( body._combo > 0 )
            pushEvent( TrampolineEvent::Kind::ComboBroken, player, nullopt, body._combo );
        body._combo = 0;
        body._jumpPressStep.reset();
    }

    void TrampolineArena::launch( int32 player, const TimingWindow* pWindow )
    {
        TrampolinePlayer& body     = _listPlayer[static_cast<size_t>( player )];
        const bool        bSuccess = pWindow != nullptr && pWindow->_bBreaksCombo == SW_FALSE;
        if ( bSuccess )
        {
            body._combo = MathUtil::min( body._combo + 1, _settings._maxCombo );
        }
        else
        {
            if ( body._combo > 0 )
                pushEvent( TrampolineEvent::Kind::ComboBroken, player, nullopt, body._combo );
            body._combo = 0;
        }
        float32 height = computeBounceHeight( body._combo );
        if ( body._bSuperBounce == SW_TRUE )
        {
            height *= 2.0f;
            body._bSuperBounce = SW_FALSE;
        }
        body._velocity._y = MathUtil::sqrt( 2.0f * _settings._gravity * height );
        body._state       = TrampolinePlayerState::Air;
        body._jumpPressStep.reset();
        TrampolineEvent event;
        event._kind   = TrampolineEvent::Kind::Bounced;
        event._player = player;
        event._value  = body._combo;
        event._grade  = bSuccess ? pWindow->_grade : hashed_string{};
        _eventBuffer.push( event );
    }

    void TrampolineArena::updateAttacks()
    {
        using Internal      = TrampolineArenaInternal;
        const float32 reach = _settings._bodyRadius * 2.0f + _settings._attackRadius;
        for ( int32 attacker = 0; attacker < getPlayerCount(); ++attacker )
        {
            TrampolinePlayer& body              = _listPlayer[static_cast<size_t>( attacker )];
            const bool        bSkipDashAttacker = body._attackTimer.isActive() == false || body._bHitThisDash == SW_TRUE || body._state != TrampolinePlayerState::Air;
            if ( bSkipDashAttacker )
                continue;
            for ( int32 victim = 0; victim < getPlayerCount(); ++victim )
            {
                TrampolinePlayer& target          = _listPlayer[static_cast<size_t>( victim )];
                const bool        bOnBoard        = target._state == TrampolinePlayerState::Air || target._state == TrampolinePlayerState::Contact;
                const bool        bSkipDashTarget = victim == attacker || bOnBoard == false || target._invulnerableTimer.isActive();
                if ( bSkipDashTarget )
                    continue;
                if ( float3::getDistance( body._position, target._position ) > reach )
                    continue;
                body._bHitThisDash      = SW_TRUE;
                float3        direction = float3{ target._position._x - body._position._x, 0.0f, target._position._z - body._position._z };
                const float32 length    = Internal::computeFlatLength( direction );
                direction               = length > Internal::kTiny ? direction / length : body._facing;
                if ( knockBack( victim, attacker, direction, _settings._attackKnockback * body._knockbackDealt ) )
                    pushEvent( TrampolineEvent::Kind::Hit, victim, attacker, 0 );
                break;
            }
        }
    }

    bool TrampolineArena::knockBack( int32 victim, int32 attacker, const float3& direction, float32 strength )
    {
        TrampolinePlayer& target = _listPlayer[static_cast<size_t>( victim )];
        // 방패 검사를 돌진에만 두어 내려찍기가 방패를 뚫었다.
        if ( target._bShield == SW_TRUE )
        {
            target._bShield = SW_FALSE;
            pushEvent( TrampolineEvent::Kind::ShieldBlocked, victim, attacker, 0 );
            return false;
        }
        const float32 power = strength * target._knockbackTaken;
        target._velocity._x = direction._x * power;
        target._velocity._z = direction._z * power;
        target._velocity._y = MathUtil::max( target._velocity._y, power * 0.3f );
        target._stunTimer.start( _settings._stunTimeSeconds );
        target._attackTimer.clear();
        target._bPounding   = SW_FALSE;
        target._lastHitter  = attacker;
        target._lastHitStep = _stepCount;
        if ( target._state == TrampolinePlayerState::Contact )
            target._state = TrampolinePlayerState::Air; // 면에서 떠밀려 난다
        _match.reportDamage( attacker, victim, 1.0f );
        return true;
    }

    void TrampolineArena::ringOut( int32 player )
    {
        TrampolinePlayer& body    = _listPlayer[static_cast<size_t>( player )];
        const bool        bCredit = body._lastHitter >= 0 && body._lastHitStep.has_value() &&
                             _stepCount.getElapsedSince( *body._lastHitStep, StepSeconds{ _settings._step } ).count() <= _settings._creditWindowSeconds.toSecondsFloat32();
        const optional<int32> credit = bCredit ? optional<int32>( body._lastHitter ) : nullopt;
        _match.reportKill( player, credit );
        if ( credit.has_value() == false && _settings._selfOutPenalty > 0 )
            _match.addScore( player, -_settings._selfOutPenalty );
        body._state    = TrampolinePlayerState::Respawning;
        body._velocity = float3{};
        body._combo    = 0;
        pushEvent( TrampolineEvent::Kind::RingOut, player, credit, 0 );
    }

    void TrampolineArena::respawn( int32 player )
    {
        TrampolinePlayer&     body  = _listPlayer[static_cast<size_t>( player )];
        const TrampolineInput input = body._input;
        body                        = TrampolinePlayer{};
        body._input                 = input;
        body._position              = makeSpawnPosition( player );
        body._invulnerableTimer.start( _settings._spawnInvulnerableSeconds );
        body._state = TrampolinePlayerState::Air;
        pushEvent( TrampolineEvent::Kind::Respawned, player, nullopt, 0 );
    }

    void TrampolineArena::pickUpItems()
    {
        for ( int32 player = 0; player < getPlayerCount(); ++player )
        {
            const TrampolinePlayer& body     = _listPlayer[static_cast<size_t>( player )];
            const bool              bOnBoard = body._state == TrampolinePlayerState::Air || body._state == TrampolinePlayerState::Contact;
            PartyItemInstance       item;
            if ( bOnBoard == false || _itemSpawner.tryPickUp( body._position, _settings._pickupRadius + _settings._bodyRadius, item ) == false )
                continue;
            const ItemDef*           pItem  = _pItemCatalog != nullptr ? _pItemCatalog->find( item._itemID ) : nullptr;
            const PartyItemFragment* pParty = pItem != nullptr ? pItem->findFragment<PartyItemFragment>() : nullptr;
            if ( pParty != nullptr )
                applyItem( player, *pItem, *pParty );
            TrampolineEvent event;
            event._kind   = TrampolineEvent::Kind::ItemPicked;
            event._player = player;
            event._itemID = item._itemID;
            _eventBuffer.push( event );
        }
    }

    void TrampolineArena::applyItem( int32 player, const ItemDef& def, const PartyItemFragment& party )
    {
        TrampolinePlayer& body = _listPlayer[static_cast<size_t>( player )];
        if ( party._effect == TrampolineArenaInternal::getSuperBounceName() )
        {
            body._bSuperBounce = SW_TRUE;
        }
        else if ( party._effect == TrampolineArenaInternal::getHeavyName() )
        {
            // Heavy 의 세 수치는 아이템 데이터(`<Stats>`)가 반드시 적는다 — 코드가 대신 정한 값으로 효과를 내지 않는다.
            // 시간이 0 이하면 타이머가 돌지 않아 배율이 부활할 때까지 남았고, 음수 배율은 밀림을 뒤집었다.
            const optional<float32> duration       = def._stats.findValue( TrampolineArenaInternal::getDurationName() );
            const optional<float32> knockbackTaken = def._stats.findValue( TrampolineArenaInternal::getKnockbackTakenName() );
            const optional<float32> knockbackDealt = def._stats.findValue( TrampolineArenaInternal::getKnockbackDealtName() );
            const bool              bComplete      = duration.has_value() && knockbackTaken.has_value() && knockbackDealt.has_value() && *duration > 0.0f && *knockbackTaken >= 0.0f && *knockbackDealt >= 0.0f;
            if ( bComplete == false )
            {
                SW_LOG_ERROR_ID( "TrampolineArena.ItemHeavyNeedsDuration", "item '%#' (Heavy) needs a positive duration and knockbackTaken and knockbackDealt of 0 or more - not applied", def._id.c_str() );
                return;
            }
            body._heavyTimer.start( Duration::fromSeconds( *duration ) );
            body._knockbackTaken = *knockbackTaken;
            body._knockbackDealt = *knockbackDealt;
        }
        else if ( party._effect == TrampolineArenaInternal::getShieldName() )
        {
            body._bShield = SW_TRUE;
        }
        else
        {
            // 주웠는데 아무 일도 없는 아이템은 데이터 오타다(언리얼의 없는 GameplayEffect 와 같이 알린다).
            SW_LOG_ERROR_ID( "TrampolineArena.ItemUnknownEffect", "item '%#' has effect '%#', which this arena does not know - not applied", def._id.c_str(), party._effect.c_str() );
        }
    }

    void TrampolineArena::pushEvent( TrampolineEvent::Kind kind, int32 player, optional<int32> other, int32 value )
    {
        TrampolineEvent event;
        event._kind   = kind;
        event._player = player;
        event._other  = std::move( other );
        event._value  = value;
        _eventBuffer.push( event );
    }
} // namespace sw

namespace sw
{
    namespace
    {
        struct TrampolineBotInternal
        {
            static bool isOnBoard( const TrampolinePlayer& body ) { return body._state == TrampolinePlayerState::Air || body._state == TrampolinePlayerState::Contact; }
        };
    } // namespace

    TrampolineInput TrampolineArena::computeBotInput( int32 player ) const
    {
        using Internal = TrampolineBotInternal;
        TrampolineInput               input;
        const TrampolinePlayer* const pBody = findPlayer( player );
        if ( pBody == nullptr || Internal::isOnBoard( *pBody ) == false )
            return input;
        const TrampolineRules& settings = getSettings();

        // 점프: 닿는 순간을 겨눈다. 닿기 전에 눌러 둔 입력도 판정 창 안이면 인정된다.
        const bool bLandingSoon = pBody->_velocity._y < 0.0f && pBody->_position._y <= -pBody->_velocity._y * settings._botJumpLeadSeconds.toSecondsFloat32();
        input._bJumpPressed     = pBody->_state == TrampolinePlayerState::Contact || bLandingSoon ? SW_TRUE : SW_FALSE;

        // 가장자리면 먼저 가운데로 — 떠밀리지 않고 스스로 떨어지지 않는다.
        const float3  flat{ pBody->_position._x, 0.0f, pBody->_position._z };
        const float32 radius = flat.getLength();
        if ( radius > settings._arenaRadius * settings._botSafeRadiusRatio )
        {
            input._moveX = -flat._x / radius;
            input._moveZ = -flat._z / radius;
            return input;
        }

        const TrampolinePlayer* pTarget  = nullptr;
        float32                 distance = MathUtil::kMaxFloat;
        for ( int32 other = 0; other < getPlayerCount(); ++other )
        {
            const TrampolinePlayer* const pOther = findPlayer( other );
            if ( other == player || Internal::isOnBoard( *pOther ) == false )
                continue;
            const float32 otherDistance = float3::getDistance( pBody->_position, pOther->_position );
            if ( otherDistance >= distance )
                continue;
            pTarget  = pOther;
            distance = otherDistance;
        }
        if ( pTarget == nullptr )
            return input;
        const float3  toTarget{ pTarget->_position._x - pBody->_position._x, 0.0f, pTarget->_position._z - pBody->_position._z };
        const float32 flatDistance = toTarget.getLength();
        if ( flatDistance > MathUtil::kEpsilon )
        {
            input._moveX = toTarget._x / flatDistance;
            input._moveZ = toTarget._z / flatDistance;
        }
        const float32 attackRange = settings._attackDashSpeed * settings._attackDurationSeconds.toSecondsFloat32() * settings._botAttackRangeRatio + settings._bodyRadius * 2.0f + settings._attackRadius;
        const bool    bAttack     = pTarget->_invulnerableTimer.isActive() == false && distance <= attackRange && pBody->_attackCooldown.isActive() == false;
        input._bAttackPressed     = bAttack ? SW_TRUE : SW_FALSE;
        return input;
    }
} // namespace sw
