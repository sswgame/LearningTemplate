#include "pch.h"

#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        float32 smoothStep( float32 edge0, float32 edge1, float32 value )
        {
            if ( edge1 <= edge0 )
                return value >= edge1 ? 1.0f : 0.0f;
            return MathUtil::smoothstep( edge0, edge1, value );
        }

    } // namespace

    WorldClock::WorldClock()
        : _settings{}
        , _eventBuffer{}
    {
    }

    bool WorldClock::initialize( const WorldClockRules& settings )
    {
        if ( ConfigRangeUtil::acceptRanges( settings, "WorldClock" ) == false )
            return false;
        _settings = settings;
        if ( _settings._listSeason.empty() )
            _settings._listSeason.push_back( hashed_string( "Default" ) );
        _eventBuffer.clear();
        _timeScale = 1.0f;
        _bPaused   = SW_FALSE;
        if ( setTime( 0, _settings._startHour ) == false )
            return false;
        return true;
    }

    bool WorldClock::validateInitialized( const utf8* pAction ) const
    {
        if ( isInitialized() )
            return true;
        SW_LOG_ERROR_ID( "WorldClock.NotInitialized", "WorldClock: refused to %# - the clock has no settings yet (call initialize first)", pAction );
        return false;
    }

    bool WorldClock::setTimeScale( float32 timeScale )
    {
        if ( MathUtil::isFinite( timeScale ) == false || timeScale < 0.0f ) // 무한 배율은 한 걸음을 끝없는 시 경계 넘기로 만든다
        {
            SW_LOG_ERROR_ID( "WorldClock.WorldClockRefusedTimeScale", "WorldClock: refused time scale %# - it must be finite and not negative", timeScale );
            return false;
        }
        _timeScale = timeScale;
        return true;
    }

    bool WorldClock::setTime( int32 day, float32 hour )
    {
        if ( validateInitialized( "set the time" ) == false )
            return false;
        const bool bInvalid = day < 0 || MathUtil::isFinite( hour ) == false || hour < 0.0f || hour >= 24.0f; // NaN 은 두 비교를 모두 지난다
        if ( bInvalid )
        {
            SW_LOG_ERROR_ID( "WorldClock.WorldClockRefusedTimeDay", "WorldClock: refused time day %# hour %# - day must not be negative and hour must be within [0, 24)", day, hour );
            return false;
        }
        _day         = day;
        _secondOfDay = static_cast<float64>( hour ) / 24.0 * _settings._dayLengthSeconds.toSeconds();
        return true;
    }

    float32 WorldClock::getHour() const
    {
        return static_cast<float32>( _secondOfDay / _settings._dayLengthSeconds.toSeconds() * 24.0 );
    }

    int32 WorldClock::getMinute() const
    {
        const float32 hour = getHour();
        return static_cast<int32>( ( hour - static_cast<float32>( static_cast<int32>( hour ) ) ) * static_cast<float32>( constant::time::kMinutesPerHour ) );
    }

    int32 WorldClock::getDayOfSeason() const
    {
        return _day % _settings._daysPerSeason + 1;
    }

    int32 WorldClock::getSeasonIndex() const
    {
        if ( validateInitialized( "read the season" ) == false )
            return 0;
        return ( _day / _settings._daysPerSeason ) % static_cast<int32>( _settings._listSeason.size() );
    }

    hashed_string WorldClock::getSeasonName() const
    {
        const size_t seasonIndex = static_cast<size_t>( getSeasonIndex() );
        return seasonIndex < _settings._listSeason.size() ? _settings._listSeason[seasonIndex] : hashed_string{}; // 설정 전이면 위가 오류를 남겼다
    }

    int32 WorldClock::getYear() const
    {
        if ( validateInitialized( "read the year" ) == false )
            return 1;
        return _day / ( _settings._daysPerSeason * static_cast<int32>( _settings._listSeason.size() ) ) + 1;
    }

    DayPhase WorldClock::computePhaseAt( const WorldClockRules& settings, float32 hour )
    {
        if ( hour >= settings._nightHour || hour < settings._dawnHour )
            return DayPhase::Night;
        if ( hour < settings._dayHour )
            return DayPhase::Dawn;
        if ( hour < settings._duskHour )
            return DayPhase::Day;
        return DayPhase::Dusk;
    }

    DayPhase WorldClock::getDayPhase() const
    {
        return computePhase( getHour() );
    }

    float32 WorldClock::computeDaylight() const
    {
        const float32 hour = getHour();
        return smoothStep( _settings._dawnHour, _settings._dayHour, hour ) *
               ( 1.0f - smoothStep( _settings._duskHour, _settings._nightHour, hour ) );
    }

    float32 WorldClock::computeSunAngle() const
    {
        return ( getHour() - 6.0f ) * 15.0f;
    }

    void WorldClock::update( float32 deltaTime )
    {
        if ( _bPaused || deltaTime <= 0.0f )
            return;
        advanceGameSeconds( deltaTime * _timeScale );
    }

    void WorldClock::advanceToHour( float32 hour )
    {
        const float32 dayLength = _settings._dayLengthSeconds.toSecondsFloat32(); // 시계 걸음(float)과 같은 자리에서 한 번 바꾼다
        const float32 target    = MathUtil::clamp( hour, 0.0f, 23.9999f ) / 24.0f * dayLength;
        float32       gap       = static_cast<float32>( target - _secondOfDay );
        if ( gap <= 0.0f )
            gap += dayLength;
        advanceGameSeconds( gap );
    }

    void WorldClock::advanceMinutes( float32 gameMinutes )
    {
        constexpr float32 kGameMinutesPerDay = static_cast<float32>( constant::time::kSecondsPerDay ) / static_cast<float32>( constant::time::kSecondsPerMinute );
        if ( gameMinutes > 0.0f )
            advanceGameSeconds( gameMinutes / kGameMinutesPerDay * _settings._dayLengthSeconds.toSecondsFloat32() );
    }

    void WorldClock::advanceGameSeconds( float32 gameSeconds )
    {
        if ( validateInitialized( "advance" ) == false )
            return;
        if ( MathUtil::isFinite( gameSeconds ) == false )
        {
            // 무한대면 아래 반복이 시 경계를 끝없이 넘으며 알림을 쌓는다(멈추지 않는다). NaN 은 말없이 아무 일도 하지 않으므로 함께 거절해 알린다.
            SW_LOG_ERROR_ID( "WorldClock.NonFiniteAdvance", "WorldClock: refused to advance by %# game seconds - the step must be finite", gameSeconds );
            return;
        }
        constexpr int32   kHoursPerDay   = 24;
        constexpr float64 kHourEpsilon   = 1.0e-9; // 경계에 올려놓은 시각을 나눈 몫이 N 바로 아래로 반올림되지 않게
        constexpr float64 kMaxStepDays   = 3650.0; // 아래 반복은 시마다 한 번 돈다. 큰 유한 배율(1e30 등)의 한 걸음이 프레임을 멈추고 날 수를 넘치게 하지 않게(유니티 maximumDeltaTime 자리)
        const float64     secondsPerHour = _settings._dayLengthSeconds.toSeconds() / kHoursPerDay;
        if ( gameSeconds > kMaxStepDays * _settings._dayLengthSeconds.toSeconds() )
        {
            SW_LOG_ERROR_ID( "WorldClock.StepTooLong", "WorldClock: refused to advance by %# game seconds - one step may cover at most %# days", gameSeconds, kMaxStepDays );
            return;
        }
        // 시 경계마다 끊어 가며 넘긴다(하루를 건너뛰어도 모든 경계를 알린다). 지금 시를 정수로 들고 경계를 넘을 때마다 하나 올린다 — 예전에는 매 걸음
        // `getHour()` 를 다시 구해, 경계에 올려놓은 시각이 N 바로 아래로 반올림되면 다음 경계까지가 0 이 되어 걸음이 1e-4 로 고정됐고 하루 길이에 따라
        // (3500 · 5000 · 7000 · 10000 …) 2048 초를 넘은 시각에서는 그 걸음이 float 에 더해지지 않아 시계가 영구히 멈췄다(감사 G-2). 매 반복은 남은 시간을
        // 다 쓰거나 시를 하나 올리므로 반드시 끝난다(언리얼 FTimespan 의 정수 틱 자리).
        int32   hour = MathUtil::clamp( static_cast<int32>( _secondOfDay / secondsPerHour + kHourEpsilon ), 0, kHoursPerDay - 1 );
        float64 left = gameSeconds;
        while ( left > 0.0 )
        {
            const DayPhase phaseBefore = computePhase( getHour() );
            const float64  boundary    = static_cast<float64>( hour + 1 ) * secondsPerHour;
            const float64  toNextHour  = boundary - _secondOfDay;
            if ( left < toNextHour - 1.0e-6 )
            {
                _secondOfDay += left; // 이 시 안에서 끝난다
                left = 0.0;
            }
            else
            {
                left         = MathUtil::max( 0.0, left - MathUtil::max( toNextHour, 0.0 ) );
                _secondOfDay = boundary;
                ++hour;
                if ( hour >= kHoursPerDay )
                {
                    hour                     = 0;
                    _secondOfDay             = 0.0;
                    const int32 seasonBefore = getSeasonIndex();
                    const int32 yearBefore   = getYear();
                    ++_day;
                    _eventBuffer.push( WorldClockEvent{ _day, WorldClockEvent::Kind::DayChanged } );
                    if ( getSeasonIndex() != seasonBefore )
                        _eventBuffer.push( WorldClockEvent{ getSeasonIndex(), WorldClockEvent::Kind::SeasonChanged } );
                    if ( getYear() != yearBefore )
                        _eventBuffer.push( WorldClockEvent{ getYear(), WorldClockEvent::Kind::YearChanged } );
                }
                _eventBuffer.push( WorldClockEvent{ hour, WorldClockEvent::Kind::HourChanged } );
            }
            const DayPhase phaseAfter = computePhase( getHour() );
            if ( phaseAfter != phaseBefore )
                _eventBuffer.push( WorldClockEvent{ static_cast<int32>( phaseAfter ), WorldClockEvent::Kind::PhaseChanged } );
        }
    }

    void WorldClock::pollEvents( vector<WorldClockEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    void WorldClock::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 하한 · 깃발은 칸의 `PROPERTY( Min · Max )` 가 지킨다(판 · 칸 배치는 리플렉션 머리)
    }

    void WorldClock::validateRead( ValidationContext& context ) const
    {
        if ( ( _secondOfDay < _settings._dayLengthSeconds.toSeconds() ) == false ) // 칸 사이 검사 — 하루 길이는 설정이다
            context.addError( "world clock time is outside the day length of its rules" );
    }

    namespace
    {
        struct WorldClockInternal
        {
            static void finishRead( void* pValuePointer ) { static_cast<WorldClock*>( pValuePointer )->discardEvents(); }
        };
    } // namespace

    // 시계를 칸으로 든 형식의 상태 읽기도 읽기 전 알림을 버리게 형식에 단다.
    SW_SERIALIZE_POST_READ( sw::WorldClock, WorldClock, &WorldClockInternal::finishRead );
} // namespace sw
