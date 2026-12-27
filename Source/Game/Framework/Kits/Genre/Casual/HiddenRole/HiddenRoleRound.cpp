#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/HiddenRole/HiddenRoleRound.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Base/GameMode/SeatMaskUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct HiddenRoleRoundInternal
        {
            static constexpr float32 kSpawnRadius = 1.0f;  ///< 시작 · 회의 때 버튼 둘레에 세우는 반지름(m)
            static constexpr float32 kCornerGap   = 0.4f;  ///< 벽 모서리를 돌아갈 때 띄우는 거리(m)
            static constexpr float32 kArrived     = 0.3f;  ///< 이만큼 가까우면 닿은 것이다(m)
            static constexpr int32   kCornerCount = 4;     ///< 벽 상자의 모서리 수
            static constexpr float32 kVoiceFade   = 0.75f; ///< 목소리가 들리는 끝에서 줄어든 몫

            static int32 countBits( uint32 mask )
            {
                int32 count = 0;
                for ( ; mask != 0; mask &= mask - 1 )
                {
                    ++count;
                }
                return count;
            }

            static bool isCrewSide( HiddenRoleRole role ) { return role == HiddenRoleRole::Crew || role == HiddenRoleRole::Sheriff; }

            static bool isInsideWall( const HiddenRoleRules& rules, const float2& point )
            {
                for ( const HiddenRoleWall& wall : rules._listWall )
                {
                    const bool bInX = MathUtil::abs( point._x - wall._center._x ) < wall._half._x;
                    const bool bInY = MathUtil::abs( point._y - wall._center._y ) < wall._half._y;
                    if ( bInX && bInY )
                        return true;
                }
                return false;
            }

            /** @brief 두 점 사이를 벽이 가리지 않으면 true 입니다. */
            static bool isClear( const HiddenRoleRules& rules, const float2& from, const float2& to )
            {
                const float32 distance = float2::getDistance( from, to );
                if ( distance < MathUtil::kLooseEpsilon )
                    return true;
                Ray ray;
                ray._origin    = float3::fromHorizontal( from );
                ray._direction = float3{ ( to._x - from._x ) / distance, 0.0f, ( to._y - from._y ) / distance };
                for ( const HiddenRoleWall& wall : rules._listWall )
                {
                    const float3 boxMin{ wall._center._x - wall._half._x, -1.0f, wall._center._y - wall._half._y };
                    const float3 boxMax{ wall._center._x + wall._half._x, 1.0f, wall._center._y + wall._half._y };
                    float32      hit = 0.0f;
                    if ( Ray::intersectAABB( ray, boxMin, boxMax, distance, hit ) )
                        return false;
                }
                return true;
            }

            static float2 computeSeat( const HiddenRoleRules& rules, int32 playerIndex )
            {
                const float32 angle = 2.0f * MathUtil::kPi * static_cast<float32>( playerIndex ) / static_cast<float32>( rules._playerCount );
                return float2{ rules._buttonPosition._x + kSpawnRadius * MathUtil::cos( angle ), rules._buttonPosition._y + kSpawnRadius * MathUtil::sin( angle ) };
            }
        };
    } // namespace

    bool HiddenRoleRound::start( const HiddenRoleRules& rules, HiddenRoleRole preferred, uint32 seed, int32 preferredSeat )
    {
        const int32 taskCount    = static_cast<int32>( rules._listTaskPosition.size() );
        const int32 specialCount = rules._impostorCount + ( rules._bSheriff ? 1 : 0 ) + ( rules._bVulture ? 1 : 0 );
        const bool  bTasksFit    = rules._taskPerPlayer <= taskCount && taskCount <= HiddenRolePlayer::kMaxTaskCount;
        const bool  bSeatFits    = 0 <= preferredSeat && preferredSeat < rules._playerCount;
        const bool  bFits        = bTasksFit && bSeatFits;
        if ( bFits == false || specialCount >= rules._playerCount )
            return false;

        _listPlayer.clear();
        _listPlayer.resize( static_cast<size_t>( rules._playerCount ) );
        _random = DeterministicRandom32{ seed };

        vector<HiddenRoleRole> listRole;
        for ( int32 index = 0; index < rules._impostorCount; ++index )
        {
            listRole.push_back( HiddenRoleRole::Impostor );
        }
        if ( rules._bSheriff )
            listRole.push_back( HiddenRoleRole::Sheriff );
        if ( rules._bVulture )
            listRole.push_back( HiddenRoleRole::Vulture );
        while ( static_cast<int32>( listRole.size() ) < rules._playerCount )
        {
            listRole.push_back( HiddenRoleRole::Crew );
        }
        for ( int32 index = rules._playerCount - 1; index > 0; --index )
        {
            const int32 other = _random.nextInt( 0, index );
            std::swap( listRole[static_cast<size_t>( index )], listRole[static_cast<size_t>( other )] );
        }
        if ( preferred != HiddenRoleRole::Random )
        {
            for ( HiddenRoleRole& role : listRole )
            {
                if ( role != preferred )
                    continue;
                std::swap( role, listRole[static_cast<size_t>( preferredSeat )] );
                break;
            }
        }

        for ( int32 index = 0; index < rules._playerCount; ++index )
        {
            HiddenRolePlayer& player = _listPlayer[static_cast<size_t>( index )];
            player._role             = listRole[static_cast<size_t>( index )];
            player._position         = HiddenRoleRoundInternal::computeSeat( rules, index );
            player._emergencyLeft    = rules._emergencyCount;
            player._killTimer.start( rules._killCooldown );
            vector<int32> listTask;
            for ( int32 task = 0; task < taskCount; ++task )
            {
                listTask.push_back( task );
            }
            for ( int32 count = 0; count < rules._taskPerPlayer; ++count )
            {
                const int32 picked = _random.nextInt( 0, static_cast<int32>( listTask.size() ) - 1 );
                player._taskMask |= 1u << listTask[static_cast<size_t>( picked )];
                listTask.erase( listTask.begin() + picked );
            }
        }
        _sabotageTimer.start( rules._sabotageCooldown );
        _discussionTimer.clear();
        _votingTimer.clear();
        _meetingCount    = 0;
        _eatenCount      = 0;
        _hiddenTaskDone  = 0;
        _hiddenTaskTotal = 0;
        _bLightsOut      = false;
        _winner          = HiddenRoleWinner::None;
        _phase           = HiddenRolePhase::Playing;
        setEvent( HiddenRoleEvent::None, kNoPlayer );
        return true;
    }

    void HiddenRoleRound::update( const HiddenRoleRules& rules, GameSeconds deltaTime, bool bControlLocal )
    {
        for ( HiddenRolePlayer& player : _listPlayer )
        {
            (void)player._speakTimer.update( deltaTime );
        }
        if ( _phase == HiddenRolePhase::Meeting )
        {
            if ( _discussionTimer.isActive() )
            {
                if ( _discussionTimer.update( deltaTime ) )
                    castBotVotes( rules );
                return;
            }
            if ( _votingTimer.update( deltaTime ) )
                closeMeeting( rules );
            return;
        }
        if ( _phase != HiddenRolePhase::Playing )
            return;
        (void)_sabotageTimer.update( deltaTime );
        for ( int32 index = 0; index < static_cast<int32>( _listPlayer.size() ); ++index )
        {
            (void)_listPlayer[static_cast<size_t>( index )]._killTimer.update( deltaTime );
            const bool bHuman = SeatMaskUtil::has( _humanMask, index );
            const bool bBot   = bHuman == false && ( index != kLocalPlayer || bControlLocal );
            if ( bBot && _bBotsFrozen == false )
                updateBot( rules, index, deltaTime );
            if ( _phase != HiddenRolePhase::Playing )
                return; // 봇이 회의를 열었거나 판이 끝났다
            updateTask( rules, index, deltaTime );
        }
    }

    void HiddenRoleRound::move( const HiddenRoleRules& rules, int32 playerIndex, const float2& direction, GameSeconds deltaTime )
    {
        if ( _phase != HiddenRolePhase::Playing || isValidPlayer( playerIndex ) == false )
            return;
        HiddenRolePlayer& player = _listPlayer[static_cast<size_t>( playerIndex )];
        player._position         = computeMove( rules, playerIndex, player._position, direction, deltaTime.count() );
    }

    float2 HiddenRoleRound::computeMove( const HiddenRoleRules& rules, int32 playerIndex, const float2& position, const float2& direction, float32 seconds ) const
    {
        const bool    bGhost = _listPlayer[static_cast<size_t>( playerIndex )]._bAlive == false;
        const float32 step   = rules._moveSpeed * seconds;
        const float32 limit  = rules._halfExtent;
        // 축마다 따로 옮겨 벽을 따라 미끄러진다. 유령은 벽을 지난다.
        float2 walked = position;
        float2 next   = walked;
        next._x       = MathUtil::clamp( walked._x + direction._x * step, -limit, limit );
        if ( bGhost || HiddenRoleRoundInternal::isInsideWall( rules, next ) == false )
            walked = next;
        next    = walked;
        next._y = MathUtil::clamp( walked._y + direction._y * step, -limit, limit );
        if ( bGhost || HiddenRoleRoundInternal::isInsideWall( rules, next ) == false )
            walked = next;
        return walked;
    }

    bool HiddenRoleRound::interact( const HiddenRoleRules& rules, int32 playerIndex, bool bMayCallMeeting )
    {
        if ( _phase != HiddenRolePhase::Playing || isValidPlayer( playerIndex ) == false )
            return false;
        HiddenRolePlayer& player = _listPlayer[static_cast<size_t>( playerIndex )];
        if ( player._bAlive )
        {
            for ( int32 index = 0; index < static_cast<int32>( _listPlayer.size() ); ++index )
            {
                HiddenRolePlayer& body = _listPlayer[static_cast<size_t>( index )];
                if ( body._bBody == false )
                    continue;
                const bool bNear  = float2::getDistance( player._position, body._bodyPosition ) <= rules._interactRange;
                const bool bClear = HiddenRoleRoundInternal::isClear( rules, player._position, body._bodyPosition );
                if ( bNear == false || bClear == false )
                    continue;
                if ( player._role == HiddenRoleRole::Vulture )
                {
                    body._bBody = false;
                    ++_eatenCount;
                    setEvent( HiddenRoleEvent::BodyEaten, index );
                    decideWinner( rules );
                    return true;
                }
                callMeeting( rules, playerIndex, HiddenRoleEvent::BodyReported );
                return true;
            }
            const bool bAtButton = float2::getDistance( player._position, rules._buttonPosition ) <= rules._interactRange;
            const bool bCanCall  = bMayCallMeeting && player._emergencyLeft > 0;
            const bool bButtonOn = bAtButton && _bLightsOut == false;
            if ( bButtonOn && bCanCall )
            {
                --player._emergencyLeft;
                callMeeting( rules, playerIndex, HiddenRoleEvent::EmergencyCalled );
                return true;
            }
            const bool bAtPanel = float2::getDistance( player._position, rules._lightPanelPosition ) <= rules._interactRange;
            if ( bAtPanel && _bLightsOut )
            {
                _bLightsOut = false;
                setEvent( HiddenRoleEvent::LightsFixed, playerIndex );
                return true;
            }
            if ( player._role == HiddenRoleRole::Impostor )
            {
                const int32 ventCount = static_cast<int32>( rules._listVentPosition.size() );
                for ( int32 vent = 0; vent < ventCount; ++vent )
                {
                    if ( float2::getDistance( player._position, rules._listVentPosition[static_cast<size_t>( vent )] ) > rules._interactRange )
                        continue;
                    player._position = rules._listVentPosition[static_cast<size_t>( ( vent + 1 ) % ventCount )];
                    return true;
                }
            }
        }
        // 임무는 시민 편만(살아 있든 유령이든) 한다
        if ( HiddenRoleRoundInternal::isCrewSide( player._role ) == false )
            return false;
        const int32 taskCount = static_cast<int32>( rules._listTaskPosition.size() );
        for ( int32 task = 0; task < taskCount; ++task )
        {
            const bool bOpen = ( player._taskMask & ( 1u << task ) ) != 0 && ( player._doneMask & ( 1u << task ) ) == 0;
            if ( bOpen == false || float2::getDistance( player._position, rules._listTaskPosition[static_cast<size_t>( task )] ) > rules._interactRange )
                continue;
            if ( player._currentTask == task )
                return true;
            player._currentTask = task;
            player._taskTimer.start( rules._taskTime );
            return true;
        }
        return false;
    }

    void HiddenRoleRound::updateTask( const HiddenRoleRules& rules, int32 playerIndex, GameSeconds deltaTime )
    {
        HiddenRolePlayer& player = _listPlayer[static_cast<size_t>( playerIndex )];
        if ( player._currentTask == HiddenRolePlayer::kNoTask )
            return;
        const float2& site = rules._listTaskPosition[static_cast<size_t>( player._currentTask )];
        if ( float2::getDistance( player._position, site ) > rules._interactRange )
        {
            player._currentTask = HiddenRolePlayer::kNoTask; // 자리를 뜨면 처음부터다
            return;
        }
        if ( player._taskTimer.update( deltaTime ) == false )
            return;
        player._doneMask |= 1u << player._currentTask;
        player._currentTask = HiddenRolePlayer::kNoTask;
        decideWinner( rules );
    }

    bool HiddenRoleRound::attack( const HiddenRoleRules& rules, int32 playerIndex )
    {
        if ( _phase != HiddenRolePhase::Playing || isValidPlayer( playerIndex ) == false )
            return false;
        HiddenRolePlayer& attacker  = _listPlayer[static_cast<size_t>( playerIndex )];
        const bool        bArmed    = attacker._role == HiddenRoleRole::Impostor || attacker._role == HiddenRoleRole::Sheriff;
        const bool        bCanSwing = attacker._bAlive && attacker._killTimer.isActive() == false;
        if ( bArmed == false || bCanSwing == false )
            return false;
        int32   target  = kNoPlayer;
        float32 nearest = rules._killRange;
        for ( int32 index = 0; index < static_cast<int32>( _listPlayer.size() ); ++index )
        {
            const HiddenRolePlayer& other          = _listPlayer[static_cast<size_t>( index )];
            const bool              bPartner       = attacker._role == HiddenRoleRole::Impostor && other._role == HiddenRoleRole::Impostor;
            const bool              bSelfOrPartner = index == playerIndex || bPartner;
            if ( bSelfOrPartner || other._bAlive == false )
                continue;
            const float32 distance = float2::getDistance( attacker._position, other._position );
            if ( distance > nearest || HiddenRoleRoundInternal::isClear( rules, attacker._position, other._position ) == false )
                continue;
            target  = index;
            nearest = distance;
        }
        if ( target == kNoPlayer )
            return false;
        attacker._killTimer.start( rules._killCooldown );
        const bool bWrongShot = attacker._role == HiddenRoleRole::Sheriff && HiddenRoleRoundInternal::isCrewSide( _listPlayer[static_cast<size_t>( target )]._role );
        // 본 사람은 범인을 알고 소리친다(근접 음성) — 들은 사람도 안다
        vector<int32> listWitness;
        for ( int32 index = 0; index < static_cast<int32>( _listPlayer.size() ); ++index )
        {
            const bool bThirdParty = index != playerIndex && index != target;
            const bool bStanding   = bThirdParty && _listPlayer[static_cast<size_t>( index )]._bAlive;
            if ( bStanding && canSee( rules, index, attacker._position ) )
                listWitness.push_back( index );
        }
        downPlayer( rules, target );
        for ( const int32 witness : listWitness )
        {
            _listPlayer[static_cast<size_t>( witness )]._suspect = playerIndex;
            speak( rules, witness );
        }
        if ( bWrongShot )
            downPlayer( rules, playerIndex );
        return true;
    }

    bool HiddenRoleRound::sabotage( const HiddenRoleRules& rules, int32 playerIndex )
    {
        if ( _phase != HiddenRolePhase::Playing || isValidPlayer( playerIndex ) == false )
            return false;
        const HiddenRolePlayer& player = _listPlayer[static_cast<size_t>( playerIndex )];
        const bool              bReady = _bLightsOut == false && _sabotageTimer.isActive() == false;
        if ( player._role != HiddenRoleRole::Impostor || bReady == false )
            return false;
        _bLightsOut = true;
        _sabotageTimer.start( rules._sabotageCooldown );
        setEvent( HiddenRoleEvent::LightsSabotaged, playerIndex );
        return true;
    }

    bool HiddenRoleRound::vote( const HiddenRoleRules& rules, int32 voterIndex, int32 target )
    {
        if ( isVotingOpen() == false || isValidPlayer( voterIndex ) == false )
            return false;
        HiddenRolePlayer& voter    = _listPlayer[static_cast<size_t>( voterIndex )];
        const bool        bTarget  = target == HiddenRolePlayer::kSkip || ( isValidPlayer( target ) && _listPlayer[static_cast<size_t>( target )]._bAlive );
        const bool        bCanVote = voter._bAlive && voter._vote == HiddenRolePlayer::kNoVote;
        if ( bCanVote == false || bTarget == false )
            return false;
        voter._vote = target;
        for ( const HiddenRolePlayer& player : _listPlayer )
        {
            if ( player._bAlive && player._vote == HiddenRolePlayer::kNoVote )
                return true;
        }
        closeMeeting( rules );
        return true;
    }

    void HiddenRoleRound::speak( const HiddenRoleRules& rules, int32 speakerIndex )
    {
        if ( isValidPlayer( speakerIndex ) == false )
            return;
        HiddenRolePlayer& speaker = _listPlayer[static_cast<size_t>( speakerIndex )];
        if ( speaker._speakTimer.isActive() )
            return; // 마이크가 계속 잡는 소리는 한 마디다
        speaker._speakTimer.start( rules._speechTime );
        setEvent( HiddenRoleEvent::Spoke, speakerIndex );
        for ( int32 index = 0; index < static_cast<int32>( _listPlayer.size() ); ++index )
        {
            if ( canHear( rules, index, speakerIndex ) == false )
                continue;
            HiddenRolePlayer& listener = _listPlayer[static_cast<size_t>( index )];
            if ( speaker._suspect >= 0 && speaker._suspect != index )
                listener._suspect = speaker._suspect;
            listener._calledPosition = speaker._position;
            listener._bCalled        = true;
        }
    }

    void HiddenRoleRound::downPlayer( const HiddenRoleRules& rules, int32 playerIndex )
    {
        if ( isValidPlayer( playerIndex ) == false || _listPlayer[static_cast<size_t>( playerIndex )]._bAlive == false )
            return;
        HiddenRolePlayer& player = _listPlayer[static_cast<size_t>( playerIndex )];
        player._bAlive           = false;
        player._bBody            = true;
        player._bodyPosition     = player._position;
        player._currentTask      = HiddenRolePlayer::kNoTask;
        setEvent( HiddenRoleEvent::Downed, playerIndex );
        decideWinner( rules );
    }

    void HiddenRoleRound::placePlayer( int32 playerIndex, const float2& position )
    {
        if ( isValidPlayer( playerIndex ) )
            _listPlayer[static_cast<size_t>( playerIndex )]._position = position;
    }

    void HiddenRoleRound::setSuspect( int32 suspect )
    {
        for ( int32 index = kLocalPlayer + 1; index < static_cast<int32>( _listPlayer.size() ); ++index )
        {
            HiddenRolePlayer& player = _listPlayer[static_cast<size_t>( index )];
            if ( player._bAlive && index != suspect )
                player._suspect = suspect;
        }
    }

    bool HiddenRoleRound::canSee( const HiddenRoleRules& rules, int32 viewerIndex, const float2& point ) const
    {
        if ( isValidPlayer( viewerIndex ) == false )
            return false;
        const HiddenRolePlayer& viewer = _listPlayer[static_cast<size_t>( viewerIndex )];
        if ( viewer._bAlive == false )
            return true;
        // 살인자는 꺼진 조명에도 본다
        const bool    bDark = _bLightsOut && viewer._role != HiddenRoleRole::Impostor;
        const float32 range = bDark ? rules._visionRange * rules._darkVisionScale : rules._visionRange;
        return float2::getDistance( viewer._position, point ) <= range && HiddenRoleRoundInternal::isClear( rules, viewer._position, point );
    }

    bool HiddenRoleRound::canHear( const HiddenRoleRules& rules, int32 listenerIndex, int32 speakerIndex ) const
    {
        const bool bPair = isValidPlayer( listenerIndex ) && isValidPlayer( speakerIndex );
        if ( bPair == false || listenerIndex == speakerIndex )
            return false;
        const HiddenRolePlayer& listener = _listPlayer[static_cast<size_t>( listenerIndex )];
        const HiddenRolePlayer& speaker  = _listPlayer[static_cast<size_t>( speakerIndex )];
        if ( speaker._bAlive == false && listener._bAlive )
            return false; // 산 사람은 유령을 못 듣는다
        if ( _phase == HiddenRolePhase::Meeting )
            return true;
        if ( float2::getDistance( listener._position, speaker._position ) > rules._voiceRange )
            return false;
        return listener._bAlive == false || HiddenRoleRoundInternal::isClear( rules, listener._position, speaker._position );
    }

    int32 HiddenRoleRound::countListeners( const HiddenRoleRules& rules, int32 speakerIndex ) const
    {
        int32 count = 0;
        for ( int32 index = 0; index < static_cast<int32>( _listPlayer.size() ); ++index )
        {
            if ( _listPlayer[static_cast<size_t>( index )]._bAlive && canHear( rules, index, speakerIndex ) )
                ++count;
        }
        return count;
    }

    optional<int32> HiddenRoleRound::findNextTask( int32 playerIndex ) const
    {
        if ( isValidPlayer( playerIndex ) == false )
            return nullopt;
        const HiddenRolePlayer& player = _listPlayer[static_cast<size_t>( playerIndex )];
        for ( int32 task = 0; task < HiddenRolePlayer::kMaxTaskCount; ++task )
        {
            if ( ( player._taskMask & ~player._doneMask & ( 1u << task ) ) != 0 )
                return optional<int32>{ task };
        }
        return nullopt;
    }

    optional<int32> HiddenRoleRound::findLivingOther( HiddenRoleRole role ) const
    {
        for ( int32 index = kLocalPlayer + 1; index < static_cast<int32>( _listPlayer.size() ); ++index )
        {
            const HiddenRolePlayer& player = _listPlayer[static_cast<size_t>( index )];
            if ( player._bAlive && player._role == role )
                return optional<int32>{ index };
        }
        return nullopt;
    }

    optional<int32> HiddenRoleRound::findBody() const
    {
        for ( int32 index = 0; index < static_cast<int32>( _listPlayer.size() ); ++index )
        {
            if ( _listPlayer[static_cast<size_t>( index )]._bBody )
                return optional<int32>{ index };
        }
        return nullopt;
    }

    int32 HiddenRoleRound::getAliveCount() const
    {
        int32 count = 0;
        for ( const HiddenRolePlayer& player : _listPlayer )
        {
            count += player._bAlive ? 1 : 0;
        }
        return count;
    }

    int32 HiddenRoleRound::getTaskDoneCount() const
    {
        int32 count = _hiddenTaskDone;
        for ( const HiddenRolePlayer& player : _listPlayer )
        {
            if ( HiddenRoleRoundInternal::isCrewSide( player._role ) )
                count += HiddenRoleRoundInternal::countBits( player._doneMask );
        }
        return count;
    }

    int32 HiddenRoleRound::getTaskTotalCount() const
    {
        int32 count = _hiddenTaskTotal;
        for ( const HiddenRolePlayer& player : _listPlayer )
        {
            if ( HiddenRoleRoundInternal::isCrewSide( player._role ) )
                count += HiddenRoleRoundInternal::countBits( player._taskMask );
        }
        return count;
    }

    float32 HiddenRoleRound::computeVoiceGain( const HiddenRoleRules& rules, int32 listenerIndex, int32 speakerIndex ) const
    {
        if ( canHear( rules, listenerIndex, speakerIndex ) == false )
            return 0.0f;
        const HiddenRolePlayer& listener = _listPlayer[static_cast<size_t>( listenerIndex )];
        const HiddenRolePlayer& speaker  = _listPlayer[static_cast<size_t>( speakerIndex )];
        if ( _phase == HiddenRolePhase::Meeting )
            return 1.0f;
        const float32 distance = float2::getDistance( listener._position, speaker._position );
        return 1.0f - HiddenRoleRoundInternal::kVoiceFade * MathUtil::min( distance / rules._voiceRange, 1.0f );
    }

    HiddenRoleRound HiddenRoleRound::makeSeatView( const HiddenRoleRules& rules, int32 seat ) const
    {
        HiddenRoleRound view = *this;
        view._random         = DeterministicRandom32{};
        view._eatenCount     = 0;
        if ( _phase == HiddenRolePhase::Finished || isValidPlayer( seat ) == false )
            return view;
        const HiddenRolePlayer& viewer      = _listPlayer[static_cast<size_t>( seat )];
        const bool              bImpostor   = viewer._role == HiddenRoleRole::Impostor;
        const bool              bHideUnseen = viewer._bAlive && _phase == HiddenRolePhase::Playing;
        const float2            unseen{ kUnseenCoordinate, kUnseenCoordinate };
        for ( int32 index = 0; index < static_cast<int32>( _listPlayer.size() ); ++index )
        {
            if ( index == seat )
                continue;
            const HiddenRolePlayer& real   = _listPlayer[static_cast<size_t>( index )];
            HiddenRolePlayer&       hidden = view._listPlayer[static_cast<size_t>( index )];
            if ( HiddenRoleRoundInternal::isCrewSide( real._role ) )
            {
                view._hiddenTaskDone += HiddenRoleRoundInternal::countBits( real._doneMask );
                view._hiddenTaskTotal += HiddenRoleRoundInternal::countBits( real._taskMask );
            }
            const bool bPartner    = bImpostor && real._role == HiddenRoleRole::Impostor;
            hidden._role           = bPartner ? HiddenRoleRole::Impostor : HiddenRoleRole::Crew;
            hidden._taskMask       = 0;
            hidden._doneMask       = 0;
            hidden._currentTask    = HiddenRolePlayer::kNoTask;
            hidden._suspect        = HiddenRolePlayer::kSkip;
            hidden._vote           = HiddenRolePlayer::kNoVote;
            hidden._bCalled        = false;
            hidden._calledPosition = float2{};
            hidden._killTimer.clear();
            hidden._taskTimer.clear();
            hidden._speakTimer.clear();
            if ( bHideUnseen == false )
                continue;
            if ( real._bAlive == false || canSee( rules, seat, real._position ) == false )
                hidden._position = unseen;
            // 시신을 못 본 죽음은 아직 모른다. 시신이 치워진 죽음(회의 · 추방)은 모두가 안다.
            if ( real._bBody && canSee( rules, seat, real._bodyPosition ) == false )
            {
                hidden._bAlive       = true;
                hidden._bBody        = false;
                hidden._bodyPosition = float2{};
            }
        }
        if ( _event == HiddenRoleEvent::Downed || _event == HiddenRoleEvent::Spoke )
        {
            const bool bHeard = _event == HiddenRoleEvent::Spoke && canHear( rules, seat, _eventSubject );
            const bool bDown  = _event == HiddenRoleEvent::Downed && isValidPlayer( _eventSubject );
            const bool bSeen  = bDown && canSee( rules, seat, _listPlayer[static_cast<size_t>( _eventSubject )]._bodyPosition );
            const bool bKnown = bHeard || bSeen;
            if ( _eventSubject != seat && bKnown == false )
                view.setEvent( HiddenRoleEvent::None, kNoPlayer );
        }
        const bool bSecretSubject = _event == HiddenRoleEvent::LightsSabotaged || _event == HiddenRoleEvent::LightsFixed || _event == HiddenRoleEvent::BodyEaten;
        if ( bSecretSubject )
            view._eventSubject = kNoPlayer;
        return view;
    }

    bool HiddenRoleRound::isWinner( int32 seat ) const
    {
        if ( isValidPlayer( seat ) == false )
            return false;
        const HiddenRoleRole role = _listPlayer[static_cast<size_t>( seat )]._role;
        if ( _winner == HiddenRoleWinner::Crew )
            return HiddenRoleRoundInternal::isCrewSide( role );
        if ( _winner == HiddenRoleWinner::Impostor )
            return role == HiddenRoleRole::Impostor;
        return _winner == HiddenRoleWinner::Vulture && role == HiddenRoleRole::Vulture;
    }

    void HiddenRoleRound::walkTo( const HiddenRoleRules& rules, int32 playerIndex, const float2& goal, GameSeconds deltaTime )
    {
        const HiddenRolePlayer& player   = _listPlayer[static_cast<size_t>( playerIndex )];
        float2                  waypoint = goal;
        if ( player._bAlive && HiddenRoleRoundInternal::isClear( rules, player._position, goal ) == false )
        {
            // 벽에 가렸으면 보이는 벽 모서리 가운데 목표까지 가장 짧은 곳을 먼저 간다
            float32 best = MathUtil::kMaxFloat;
            for ( const HiddenRoleWall& wall : rules._listWall )
            {
                for ( int32 corner = 0; corner < HiddenRoleRoundInternal::kCornerCount; ++corner )
                {
                    const float32 signX = ( corner & 1 ) != 0 ? 1.0f : -1.0f;
                    const float32 signY = ( corner & 2 ) != 0 ? 1.0f : -1.0f;
                    const float2  point{ wall._center._x + signX * ( wall._half._x + HiddenRoleRoundInternal::kCornerGap ),
                                         wall._center._y + signY * ( wall._half._y + HiddenRoleRoundInternal::kCornerGap ) };
                    const float32 toCorner = float2::getDistance( player._position, point );
                    const float32 length   = toCorner + float2::getDistance( point, goal );
                    const bool    bCloser  = toCorner > HiddenRoleRoundInternal::kArrived && length < best;
                    if ( bCloser == false || HiddenRoleRoundInternal::isClear( rules, player._position, point ) == false )
                        continue;
                    best     = length;
                    waypoint = point;
                }
            }
        }
        const float32 distance = float2::getDistance( player._position, waypoint );
        if ( distance <= HiddenRoleRoundInternal::kArrived )
            return;
        const float2 direction{ ( waypoint._x - player._position._x ) / distance, ( waypoint._y - player._position._y ) / distance };
        move( rules, playerIndex, direction, deltaTime );
    }

    void HiddenRoleRound::updateBot( const HiddenRoleRules& rules, int32 playerIndex, GameSeconds deltaTime )
    {
        HiddenRolePlayer& bot = _listPlayer[static_cast<size_t>( playerIndex )];
        if ( bot._currentTask != HiddenRolePlayer::kNoTask )
            return; // 임무 중에는 서 있는다
        if ( bot._bAlive )
        {
            const optional<int32> body      = findBody();
            const bool            bReporter = body.has_value() && bot._role != HiddenRoleRole::Impostor;
            if ( bReporter && canSee( rules, playerIndex, _listPlayer[static_cast<size_t>( *body )]._bodyPosition ) )
            {
                walkTo( rules, playerIndex, _listPlayer[static_cast<size_t>( *body )]._bodyPosition, deltaTime );
                (void)interact( rules, playerIndex, false );
                return;
            }
            if ( bot._role == HiddenRoleRole::Impostor )
            {
                int32 victim  = kNoPlayer;
                int32 visible = 0;
                for ( int32 index = 0; index < static_cast<int32>( _listPlayer.size() ); ++index )
                {
                    const HiddenRolePlayer& other   = _listPlayer[static_cast<size_t>( index )];
                    const bool              bTarget = other._bAlive && other._role != HiddenRoleRole::Impostor;
                    if ( bTarget == false || canSee( rules, playerIndex, other._position ) == false )
                        continue;
                    victim = index;
                    ++visible;
                }
                // 혼자 있는 사람만 노린다
                if ( visible == 1 && bot._killTimer.isActive() == false )
                {
                    walkTo( rules, playerIndex, _listPlayer[static_cast<size_t>( victim )]._position, deltaTime );
                    (void)attack( rules, playerIndex );
                    return;
                }
                (void)sabotage( rules, playerIndex );
            }
            else if ( bot._suspect >= 0 && _listPlayer[static_cast<size_t>( bot._suspect )]._bAlive )
            {
                if ( bot._role == HiddenRoleRole::Sheriff && canSee( rules, playerIndex, _listPlayer[static_cast<size_t>( bot._suspect )]._position ) )
                {
                    walkTo( rules, playerIndex, _listPlayer[static_cast<size_t>( bot._suspect )]._position, deltaTime );
                    (void)attack( rules, playerIndex );
                    return;
                }
                if ( bot._emergencyLeft > 0 && _bLightsOut == false )
                {
                    walkTo( rules, playerIndex, rules._buttonPosition, deltaTime );
                    (void)interact( rules, playerIndex );
                    return;
                }
            }
            if ( bot._bCalled )
            {
                if ( float2::getDistance( bot._position, bot._calledPosition ) <= rules._interactRange )
                {
                    bot._bCalled = false;
                }
                else
                {
                    walkTo( rules, playerIndex, bot._calledPosition, deltaTime );
                    return;
                }
            }
            if ( _bLightsOut && HiddenRoleRoundInternal::isCrewSide( bot._role ) )
            {
                walkTo( rules, playerIndex, rules._lightPanelPosition, deltaTime );
                (void)interact( rules, playerIndex, false );
                return;
            }
        }
        const int32           taskCount = static_cast<int32>( rules._listTaskPosition.size() );
        const optional<int32> nextTask  = findNextTask( playerIndex );
        const int32           task      = nextTask.has_value() ? *nextTask : playerIndex % taskCount; // 할 일이 없으면 임무 자리를 서성인다
        walkTo( rules, playerIndex, rules._listTaskPosition[static_cast<size_t>( task )], deltaTime );
        (void)interact( rules, playerIndex, false );
    }

    void HiddenRoleRound::callMeeting( const HiddenRoleRules& rules, int32 callerIndex, HiddenRoleEvent event )
    {
        _phase = HiddenRolePhase::Meeting;
        ++_meetingCount;
        _bLightsOut = false;
        _discussionTimer.start( rules._discussionTime );
        _votingTimer.start( rules._votingTime );
        for ( int32 index = 0; index < static_cast<int32>( _listPlayer.size() ); ++index )
        {
            HiddenRolePlayer& player = _listPlayer[static_cast<size_t>( index )];
            player._vote             = HiddenRolePlayer::kNoVote;
            player._bBody            = false;
            player._bCalled          = false;
            player._currentTask      = HiddenRolePlayer::kNoTask;
            if ( player._bAlive )
                player._position = HiddenRoleRoundInternal::computeSeat( rules, index );
        }
        setEvent( event, callerIndex );
    }

    void HiddenRoleRound::castBotVotes( const HiddenRoleRules& rules )
    {
        vector<int32> listCrew;
        for ( int32 index = 0; index < static_cast<int32>( _listPlayer.size() ); ++index )
        {
            const HiddenRolePlayer& player = _listPlayer[static_cast<size_t>( index )];
            if ( player._bAlive && player._role != HiddenRoleRole::Impostor )
                listCrew.push_back( index );
        }
        for ( int32 index = 0; index < static_cast<int32>( _listPlayer.size() ); ++index )
        {
            const HiddenRolePlayer& bot = _listPlayer[static_cast<size_t>( index )];
            if ( isVotingOpen() == false )
                break; // 앞 표로 회의가 닫혔다
            const bool bPerson = index == kLocalPlayer || SeatMaskUtil::has( _humanMask, index );
            if ( bPerson || bot._bAlive == false )
                continue;
            const bool bHasSuspect = isValidPlayer( bot._suspect ) && _listPlayer[static_cast<size_t>( bot._suspect )]._bAlive;
            int32      target      = bHasSuspect ? bot._suspect : HiddenRolePlayer::kSkip;
            if ( bot._role == HiddenRoleRole::Impostor && listCrew.empty() == false )
                target = listCrew[static_cast<size_t>( _random.nextInt( 0, static_cast<int32>( listCrew.size() ) - 1 ) )];
            (void)vote( rules, index, target );
        }
    }

    void HiddenRoleRound::closeMeeting( const HiddenRoleRules& rules )
    {
        // 가장 많은 표를 받은 한 사람만 나간다. 건너뛰기가 같거나 많으면, 또는 동점이면 아무도 안 나간다.
        const int32   playerCount = static_cast<int32>( _listPlayer.size() );
        vector<int32> listVoteCount;
        listVoteCount.resize( static_cast<size_t>( playerCount ), 0 );
        int32 skipCount = 0;
        for ( const HiddenRolePlayer& player : _listPlayer )
        {
            if ( player._bAlive == false || player._vote == HiddenRolePlayer::kNoVote )
                continue;
            if ( player._vote == HiddenRolePlayer::kSkip )
                ++skipCount;
            else
                ++listVoteCount[static_cast<size_t>( player._vote )];
        }
        int32 ejected = kNoPlayer;
        int32 top     = skipCount;
        for ( int32 index = 0; index < playerCount; ++index )
        {
            const int32 count = listVoteCount[static_cast<size_t>( index )];
            if ( count > top )
            {
                top     = count;
                ejected = index;
            }
            else if ( count == top )
            {
                ejected = kNoPlayer;
            }
        }
        _phase = HiddenRolePhase::Playing;
        _discussionTimer.clear();
        _votingTimer.clear();
        for ( HiddenRolePlayer& player : _listPlayer )
        {
            player._killTimer.start( rules._killCooldown );
        }
        if ( ejected == kNoPlayer )
        {
            setEvent( HiddenRoleEvent::NobodyEjected, kNoPlayer );
            return;
        }
        _listPlayer[static_cast<size_t>( ejected )]._bAlive = false; // 추방은 시신을 남기지 않는다
        setEvent( HiddenRoleEvent::Ejected, ejected );
        decideWinner( rules );
    }

    void HiddenRoleRound::decideWinner( const HiddenRoleRules& rules )
    {
        int32 impostorCount = 0;
        int32 otherCount    = 0;
        for ( const HiddenRolePlayer& player : _listPlayer )
        {
            if ( player._bAlive == false )
                continue;
            if ( player._role == HiddenRoleRole::Impostor )
                ++impostorCount;
            else
                ++otherCount;
        }
        // 사칭자가 남아 과반이면 사칭자가, 사칭자가 없거나 임무를 다 하면 승무원이 이긴다(과반이 임무 완료보다 먼저다).
        const bool bImpostorMajority = impostorCount > 0 && impostorCount >= otherCount;
        const bool bTasksDone        = getTaskTotalCount() > 0 && getTaskDoneCount() >= getTaskTotalCount();
        if ( rules._bVulture && _eatenCount >= rules._vultureBodyCount )
            _winner = HiddenRoleWinner::Vulture;
        else if ( bImpostorMajority )
            _winner = HiddenRoleWinner::Impostor;
        else if ( impostorCount == 0 || bTasksDone )
            _winner = HiddenRoleWinner::Crew;
        if ( _winner != HiddenRoleWinner::None )
            _phase = HiddenRolePhase::Finished;
    }

    void HiddenRoleRound::setEvent( HiddenRoleEvent event, int32 subject )
    {
        _event        = event;
        _eventSubject = subject;
    }

    void HiddenRoleRound::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    void HiddenRoleRound::validateRead( ValidationContext& context ) const
    {
        for ( const HiddenRolePlayer& player : _listPlayer )
        {
            const bool bSuspect = player._suspect == HiddenRolePlayer::kSkip || isValidPlayer( player._suspect );
            const bool bVote    = player._vote == HiddenRolePlayer::kNoVote || player._vote == HiddenRolePlayer::kSkip || isValidPlayer( player._vote );
            const bool bTargets = bSuspect && bVote;
            if ( bTargets == false || player._currentTask >= HiddenRolePlayer::kMaxTaskCount )
            {
                context.addError( "HiddenRole.InconsistentState", "HiddenRoleRound: 플레이어가 판 밖을 가리킵니다" );
                return;
            }
        }
    }
} // namespace sw
