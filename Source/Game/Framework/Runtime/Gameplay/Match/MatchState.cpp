#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/MatchState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <utility>

namespace sw
{
    MatchState::MatchState()
        : _eventBuffer{}
        , _settings{}
        , _winningTeam{ kNoTeam }
    {
    }

    void MatchState::initialize( const MatchRules& settings, StepSeconds step )
    {
        SW_ASSERT( step.count() > 0.0f && "the owner simulation passes its fixed step" );
        _settings = settings;
        _step     = step;
        _teams.clear();
        _participants.clear();
        _eventBuffer.clear();
        _elapsedStep    = MatchStepCount{};
        _phaseStartStep = MatchStepCount{};
        _winningTeam    = kNoTeam;
        _phase          = MatchPhase::Waiting;
    }

    int32 MatchState::addTeam( const hashed_string& name, int32 costPool )
    {
        MatchTeam team;
        team._name        = name;
        team._costPool    = MathUtil::max( 0, costPool );
        team._bIgnoreCost = costPool <= 0 ? SW_TRUE : SW_FALSE;
        _teams.push_back( team );
        return static_cast<int32>( _teams.size() ) - 1;
    }

    expected<int32> MatchState::addParticipant( int32 team, const hashed_string& role, int32 respawnCost )
    {
        if ( VectorUtil::isValidIndex( _teams, team ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the team does not exist" } );
        MatchParticipant participant;
        participant._team        = team;
        participant._role        = role;
        participant._respawnCost = MathUtil::max( 0, respawnCost );
        _participants.push_back( participant );
        return static_cast<int32>( _participants.size() ) - 1;
    }

    void MatchState::setPhase( MatchPhase phase )
    {
        if ( _phase == phase )
            return;
        _phase          = phase;
        _phaseStartStep = _elapsedStep;
        pushEvent( MatchEvent::Type::PhaseChanged, nullopt, nullopt, nullopt, static_cast<int32>( phase ) );
    }

    void MatchState::start()
    {
        if ( _phase != MatchPhase::Waiting )
            return;
        setPhase( _settings._warmup > Duration::zero() ? MatchPhase::Warmup : MatchPhase::InProgress );
    }

    float32 MatchState::getRemaining() const
    {
        if ( _settings._timeLimit <= Duration::zero() )
            return 0.0f;
        float32 played = 0.0f;
        if ( _phase == MatchPhase::InProgress )
            played = computePhaseSeconds();
        else if ( _phase == MatchPhase::Ended ) // 끝난 판은 걸음이 멈춰 끝난 때의 남은 시간이 그대로다
            played = MathUtil::max( 0.0f, getElapsed() - _settings._warmup.toSecondsFloat32() );
        return MathUtil::max( 0.0f, _settings._timeLimit.toSecondsFloat32() - played );
    }

    void MatchState::update()
    {
        const bool bNotRunning = _phase == MatchPhase::Waiting || _phase == MatchPhase::Ended;
        if ( bNotRunning )
            return;
        _elapsedStep.advance();
        const float32 phaseSeconds = computePhaseSeconds();
        if ( _phase == MatchPhase::Warmup )
        {
            if ( phaseSeconds >= _settings._warmup.toSecondsFloat32() )
                setPhase( MatchPhase::InProgress );
            return;
        }
        for ( size_t index = 0; index < _participants.size(); ++index )
        {
            MatchParticipant& participant = _participants[index];
            if ( participant._bAlive || participant._bEliminated )
                continue;
            participant._respawnTimer.update( _step );
            if ( participant._respawnTimer.isActive() == false )
            {
                participant._bAlive = SW_TRUE;
                pushEvent( MatchEvent::Type::Respawned, static_cast<int32>( index ), nullopt, participant._team, 0 );
            }
        }
        if ( _settings._timeLimit > Duration::zero() && phaseSeconds >= _settings._timeLimit.toSecondsFloat32() )
            finishByScore();
    }

    void MatchState::reportDamage( optional<int32> attacker, int32 victim, float32 amount )
    {
        const bool bIgnoreDamage = VectorUtil::isValidIndex( _participants, victim ) == false || amount <= 0.0f || attacker.has_value() == false || VectorUtil::isValidIndex( _participants, *attacker ) == false;
        if ( bIgnoreDamage )
            return;
        const int32 source = *attacker;
        _participants[static_cast<size_t>( source )]._damageDealt += amount;
        vector<MatchDamageRecord>& damages = _participants[static_cast<size_t>( victim )]._damages;
        MatchDamageRecord*         pRecord = VectorUtil::findBy<&MatchDamageRecord::_attacker>( damages, source );
        if ( pRecord != nullptr )
            pRecord->_time = getElapsed();
        else
            damages.push_back( MatchDamageRecord{ source, getElapsed() } );
    }

    void MatchState::reportKill( int32 victim, optional<int32> killer )
    {
        if ( _phase != MatchPhase::InProgress || VectorUtil::isValidIndex( _participants, victim ) == false )
            return;
        MatchParticipant& dead = _participants[static_cast<size_t>( victim )];
        if ( dead._bAlive == SW_FALSE )
            return;
        dead._bAlive = SW_FALSE;
        ++dead._deaths;
        pushEvent( MatchEvent::Type::Killed, victim, killer, dead._team, 0 );

        const bool bEnemyKill = killer.has_value() && VectorUtil::isValidIndex( _participants, *killer ) && TeamAttitudeInfo::isHostileTeam( _participants[static_cast<size_t>( *killer )]._team, dead._team );
        if ( bEnemyKill )
        {
            MatchParticipant& slayer = _participants[static_cast<size_t>( *killer )];
            ++slayer._kills;
            if ( _settings._scorePerKill != 0 )
                addScore( slayer._team, _settings._scorePerKill );
        }
        for ( const MatchDamageRecord& record : dead._damages )
        {
            if ( killer == record._attacker || getElapsed() - record._time > _settings._assistSpan.toSecondsFloat32() )
                continue;
            MatchParticipant& helper = _participants[static_cast<size_t>( record._attacker )];
            if ( TeamAttitudeInfo::isHostileTeam( helper._team, dead._team ) == false )
                continue;
            ++helper._assists;
            pushEvent( MatchEvent::Type::Assisted, record._attacker, victim, helper._team, 0 );
        }
        dead._damages.clear();

        MatchTeam& team = _teams[static_cast<size_t>( dead._team )];
        if ( team._bIgnoreCost == SW_FALSE )
            team._costPool -= dead._respawnCost;
        if ( _settings._bRespawn == SW_FALSE )
        {
            eliminate( victim );
        }
        else
        {
            dead._respawnTimer.start( _settings._respawnDelay );
            if ( team._bIgnoreCost == SW_FALSE && team._costPool <= 0 )
                eliminateTeam( dead._team ); // 전력 게이지가 바닥났다
        }
        resolveEndConditions();
    }

    void MatchState::eliminate( int32 participant )
    {
        if ( VectorUtil::isValidIndex( _participants, participant ) == false )
            return;
        MatchParticipant& target = _participants[static_cast<size_t>( participant )];
        if ( target._bEliminated )
            return;
        target._bEliminated = SW_TRUE;
        target._bAlive      = SW_FALSE;
        pushEvent( MatchEvent::Type::ParticipantEliminated, participant, nullopt, target._team, 0 );
        if ( countStanding( target._team ) == 0 )
            eliminateTeam( target._team );
        resolveEndConditions();
    }

    void MatchState::eliminateTeam( int32 team )
    {
        MatchTeam& target = _teams[static_cast<size_t>( team )];
        if ( target._bEliminated )
            return;
        target._bEliminated = SW_TRUE;
        for ( MatchParticipant& participant : _participants )
        {
            if ( participant._team == team && participant._bEliminated == SW_FALSE )
            {
                participant._bEliminated = SW_TRUE;
                participant._bAlive      = SW_FALSE;
            }
        }
        const int32 remaining = ContainerUtil::countIf( _teams, []( const MatchTeam& other )
        { return other._bEliminated == SW_FALSE; } );
        target._placement     = remaining + 1;
        pushEvent( MatchEvent::Type::TeamEliminated, nullopt, nullopt, team, target._placement );
    }

    void MatchState::addScore( int32 team, int32 amount )
    {
        const bool bIgnoreScore = VectorUtil::isValidIndex( _teams, team ) == false || amount == 0 || _phase == MatchPhase::Ended;
        if ( bIgnoreScore )
            return;
        MatchTeam& target = _teams[static_cast<size_t>( team )];
        target._score += amount;
        pushEvent( MatchEvent::Type::ScoreChanged, nullopt, nullopt, team, target._score );
        if ( _settings._scoreLimit > 0 && target._score >= _settings._scoreLimit )
            finishMatch( team );
    }

    void MatchState::resolveEndConditions()
    {
        if ( _phase == MatchPhase::Ended )
            return;
        optional<int32> standingTeam{};
        int32           standingCount = 0;
        for ( size_t index = 0; index < _teams.size(); ++index )
        {
            if ( _teams[index]._bEliminated == SW_FALSE )
            {
                standingTeam = static_cast<int32>( index );
                ++standingCount;
            }
        }
        // 게이지가 바닥난 팀이 생기면 항상 끝난다(기체 대전). 섬멸 규칙이면 팀이 하나 남을 때 끝난다.
        const bool bAnyCostLoss      = ContainerUtil::containsIf( _teams, []( const MatchTeam& team )
        { return team._bEliminated && team._bIgnoreCost == SW_FALSE && team._costPool <= 0; } );
        const bool bLastTeamStanding = standingCount == 1 && ( _settings._bLastTeamStandingWins || bAnyCostLoss ) && _teams.size() > 1;
        if ( standingCount == 0 )
            finishMatch( nullopt );
        else if ( bLastTeamStanding )
            finishMatch( standingTeam );
    }

    void MatchState::finishByScore()
    {
        // 탈락하지 않은 팀 중 점수가 가장 높은 한 팀이 이긴다. 동점이면 승자가 없다. 코스트제에서는 남은 게이지가 점수이다.
        const MaxIndexResult best = VectorUtil::findMaxIndex(
            static_cast<int32>( _teams.size() ),
            [this]( int32 index )
        {
            const MatchTeam& team = _teams[static_cast<size_t>( index )];
            return team._bIgnoreCost ? team._score : team._costPool;
        },
            [this]( int32 index )
        { return _teams[static_cast<size_t>( index )]._bEliminated == SW_FALSE; } );
        const int32 winner = best.findUniqueIndex();
        finishMatch( winner < 0 ? optional<int32>{} : optional<int32>{ winner } );
    }

    void MatchState::finishMatch( optional<int32> winningTeam )
    {
        if ( _phase == MatchPhase::Ended )
            return;
        const bool bHasWinner = winningTeam.has_value() && VectorUtil::isValidIndex( _teams, *winningTeam );
        _winningTeam          = bHasWinner ? *winningTeam : kNoTeam;
        if ( bHasWinner )
            _teams[static_cast<size_t>( _winningTeam )]._placement = 1;
        setPhase( MatchPhase::Ended );
        pushEvent( MatchEvent::Type::MatchEnded, nullopt, nullopt, getWinningTeam(), 0 );
    }

    optional<int32> MatchState::getWinningTeam() const
    {
        return _winningTeam != kNoTeam ? optional<int32>( _winningTeam ) : nullopt;
    }

    const MatchTeam* MatchState::findTeam( int32 team ) const
    {
        return VectorUtil::isValidIndex( _teams, team ) ? &_teams[static_cast<size_t>( team )] : nullptr;
    }

    const MatchParticipant* MatchState::findParticipant( int32 participant ) const
    {
        return VectorUtil::isValidIndex( _participants, participant ) ? &_participants[static_cast<size_t>( participant )] : nullptr;
    }

    int32 MatchState::countStanding( int32 team ) const
    {
        return ContainerUtil::countIf( _participants, [team]( const MatchParticipant& participant )
        { return participant._team == team && participant._bEliminated == SW_FALSE; } );
    }

    void MatchState::pushEvent( MatchEvent::Type type, optional<int32> participant, optional<int32> other, optional<int32> team, int32 value )
    {
        MatchEvent event;
        event._type        = type;
        event._participant = std::move( participant );
        event._other       = std::move( other );
        event._team        = std::move( team );
        event._value       = value;
        _eventBuffer.push( event );
    }

    void MatchState::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 깃발 · 단계 열거자 · 승리 팀 하한은 칸이 지킨다. 부활 타이머(`Countdown`)는 값 형식의 상태 코덱으로 늦음까지 실린다
    }

    void MatchState::validateRead( ValidationContext& context ) const
    {
        // 단계에 들어온 걸음이 지금 걸음보다 뒤면 단계 시간 셈(`getStepsSince`)이 멈춘다
        if ( ( _phaseStartStep <= _elapsedStep ) == false )
        {
            context.addError( "match phase starts after the current step" );
            return;
        }
        // 칸 사이 검사 — 번호는 목록 안이다
        const int32 participantCount = static_cast<int32>( _participants.size() );
        const int32 teamCount        = static_cast<int32>( _teams.size() );
        for ( const MatchParticipant& participant : _participants )
        {
            // 팀 없는 참가자는 `addParticipant` 가 만들지 않는다. −1 을 받으면 `reportKill` 이 팀 목록 밖을 읽는다.
            if ( participant._team < 0 || participant._team >= teamCount )
                context.addError( "match participant names a team outside the team list" );
            for ( const MatchDamageRecord& record : participant._damages )
            {
                // `reportKill` 이 이 번호로 참가자 목록을 그대로 찾는다. 범위 밖 번호는 목록 밖을 읽는다.
                if ( record._attacker < 0 || record._attacker >= participantCount )
                    context.addError( "match damage record names an attacker outside the participant list" );
            }
        }
        if ( _winningTeam >= teamCount )
            context.addError( "match winning team is outside the team list" );
    }

    // 점수판을 칸으로 든 형식의 상태 읽기도 읽기 전 알림을 버리게 형식에 단다.
    SW_SERIALIZE_POST_READ( sw::MatchState, MatchState, &sw::MatchState::discardEvents );
} // namespace sw
