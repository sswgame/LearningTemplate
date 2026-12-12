#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionProgress.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

#include <algorithm>

namespace sw
{
    float32 InteractionDesc::computeParticipantScale( int32 participantCount ) const
    {
        if ( participantCount <= 0 )
            return 0.0f;
        if ( _listParticipantScale.empty() )
            return 1.0f + static_cast<float32>( participantCount - 1 ) * _extraParticipantScale;
        const size_t index = MathUtil::min( static_cast<size_t>( participantCount ), _listParticipantScale.size() ) - 1;
        return _listParticipantScale[index];
    }

    InteractionProgress::InteractionProgress()
        : _config{}
        , _eventBuffer{}
        , _pJudge{ nullptr }
    {
    }

    bool InteractionProgress::initialize( const InteractionDesc& config, const TimingJudge* pJudge, uint32 seed )
    {
        if ( config._durationSeconds < Duration::fromMilliseconds( 1 ) || config._maxParticipants < 1 )
        {
            SW_LOG_ERROR_ID( "InteractionProgress.InteractionProgressRefusedConfigDuration", "InteractionProgress: refused config - duration %# (0.001 or more), maxParticipants %# (1 or more)", config._durationSeconds.toSeconds(), config._maxParticipants );
            return false;
        }
        _config = config;
        _pJudge = pJudge;
        _seed   = seed;
        reset();
        return true;
    }

    void InteractionProgress::reset()
    {
        _listParticipant.clear();
        _eventBuffer.clear();
        _random.setSeed( _seed );
        _skillCheckParticipant = 0;
        _progress              = 0.0f;
        _time                  = 0.0f;
        _skillCheckTarget      = 0.0f;
        _bCompleted            = SW_FALSE;
        _bSkillCheckPending    = SW_FALSE;
        _bRegressing           = SW_FALSE;
        _skillCheckCountdown.clear();
        scheduleSkillCheck();
    }

    void InteractionProgress::scheduleSkillCheck()
    {
        _skillCheckCountdown.start( _config._skillCheckIntervalSeconds > Duration::zero() ? _config._skillCheckIntervalSeconds.scaledBy( _random.nextRange( 0.5f, 1.5f ) ) : Duration::zero() );
    }

    void InteractionProgress::pushEvent( InteractionEvent::Kind kind, uint32 participantID, float32 value )
    {
        InteractionEvent event;
        event._kind          = kind;
        event._participantID = participantID;
        event._value         = value;
        _eventBuffer.push( event );
    }

    bool InteractionProgress::hasParticipant( uint32 participantID ) const
    {
        return VectorUtil::contains( _listParticipant, participantID );
    }

    bool InteractionProgress::join( uint32 participantID )
    {
        const bool bFull       = static_cast<int32>( _listParticipant.size() ) >= _config._maxParticipants;
        const bool bCannotJoin = _bCompleted == SW_TRUE || bFull || hasParticipant( participantID );
        if ( bCannotJoin )
            return false;
        _listParticipant.push_back( participantID );
        _bRegressing = SW_FALSE;
        pushEvent( InteractionEvent::Kind::Joined, participantID, _progress );
        return true;
    }

    bool InteractionProgress::leave( uint32 participantID )
    {
        for ( size_t index = 0; index < _listParticipant.size(); ++index )
        {
            if ( _listParticipant[index] != participantID )
                continue;
            _listParticipant.erase( _listParticipant.begin() + static_cast<ptrdiff_t>( index ) );
            if ( _bSkillCheckPending == SW_TRUE && _skillCheckParticipant == participantID )
                _bSkillCheckPending = SW_FALSE; // 떠난 사람의 체크는 취소한다
            pushEvent( InteractionEvent::Kind::Left, participantID, _progress );
            if ( _listParticipant.empty() && _bCompleted == SW_FALSE )
            {
                if ( _config._bResetOnInterrupt == SW_TRUE )
                    _progress = 0.0f;
                pushEvent( InteractionEvent::Kind::Interrupted, participantID, _progress );
            }
            return true;
        }
        return false;
    }

    void InteractionProgress::addProgress( float32 delta )
    {
        if ( _bCompleted == SW_TRUE )
            return;
        _progress = MathUtil::clamp( _progress + delta, 0.0f, 1.0f );
        if ( _progress < 1.0f )
            return;
        _bCompleted         = SW_TRUE;
        _bSkillCheckPending = SW_FALSE;
        pushEvent( InteractionEvent::Kind::Completed, _listParticipant.empty() ? 0u : _listParticipant.front(), 1.0f );
    }

    void InteractionProgress::setProgress( float32 progress )
    {
        _progress = MathUtil::clamp( progress, 0.0f, 1.0f );
        addProgress( 0.0f );
    }

    void InteractionProgress::update( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( _bCompleted == SW_TRUE || deltaTime <= 0.0f )
            return;
        _time += deltaTime;

        if ( _listParticipant.empty() )
        {
            const bool bCanRegress = _config._regressionRate > 0.0f && _progress > 0.0f;
            if ( bCanRegress && _bRegressing == SW_FALSE )
            {
                _bRegressing = SW_TRUE;
                pushEvent( InteractionEvent::Kind::RegressionStarted, 0, _progress );
            }
            if ( bCanRegress )
                _progress = MathUtil::max( 0.0f, _progress - _config._regressionRate * deltaTime );
            return;
        }

        // 응답 없이 창이 닫힌 체크는 실패로 처리한다.
        const bool bSkillCheckExpired = _bSkillCheckPending == SW_TRUE && _pJudge != nullptr && _pJudge->hasExpired( _skillCheckTarget, _time );
        if ( bSkillCheckExpired )
            resolveSkillCheck( nullptr );

        const int32 participantCount = static_cast<int32>( _listParticipant.size() );
        addProgress( _config.computeParticipantScale( participantCount ) / _config._durationSeconds.toSecondsFloat32() * deltaTime );
        if ( _bCompleted == SW_TRUE )
            return;

        const bool bSkillChecks = _pJudge != nullptr && _config._skillCheckIntervalSeconds > Duration::zero();
        if ( bSkillChecks && _bSkillCheckPending == SW_FALSE )
        {
            _skillCheckCountdown.update( frameTime );
            if ( _skillCheckCountdown.isActive() == false )
            {
                const int32 pick       = _random.nextInt( 0, participantCount - 1 );
                _skillCheckParticipant = _listParticipant[static_cast<size_t>( pick )];
                _skillCheckTarget      = _time + MathUtil::max( 0.0f, _config._skillCheckLeadTimeSeconds.toSecondsFloat32() );
                _bSkillCheckPending    = SW_TRUE;
                pushEvent( InteractionEvent::Kind::SkillCheckStarted, _skillCheckParticipant, _skillCheckTarget );
            }
        }
    }

    bool InteractionProgress::respondSkillCheck( uint32 participantID, float32 pressTime )
    {
        const bool bNoPendingSkillCheck = _bSkillCheckPending == SW_FALSE || _skillCheckParticipant != participantID || _pJudge == nullptr;
        if ( bNoPendingSkillCheck )
            return false;
        const TimingResult result = _pJudge->judge( _skillCheckTarget, pressTime );
        resolveSkillCheck( result._pWindow );
        return true;
    }

    void InteractionProgress::resolveSkillCheck( const TimingWindow* pWindow )
    {
        const uint32 participantID = _skillCheckParticipant;
        _bSkillCheckPending        = SW_FALSE;
        scheduleSkillCheck();
        if ( pWindow != nullptr )
        {
            // 등급별 보너스가 없는 등급은 설정의 기본 보너스다(둘 다 데이터).
            const optional<float32> gradeBonus = _config._gradeBonus.findValue( pWindow->_grade );
            const float32           bonus      = gradeBonus.has_value() ? *gradeBonus : _config._skillCheckBonus;
            InteractionEvent        event;
            event._kind          = InteractionEvent::Kind::SkillCheckSucceeded;
            event._participantID = participantID;
            event._grade         = pWindow->_grade;
            event._value         = bonus;
            _eventBuffer.push( event );
            addProgress( bonus );
            return;
        }
        InteractionEvent event;
        event._kind          = InteractionEvent::Kind::SkillCheckFailed;
        event._participantID = participantID;
        event._value         = -_config._skillCheckPenalty;
        event._bNoise        = _config._bSkillCheckFailNoise;
        _eventBuffer.push( event );
        addProgress( -_config._skillCheckPenalty );
    }

    void InteractionProgress::pollEvents( vector<InteractionEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    void InteractionProgress::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 진행량 0..1 과 깃발은 칸의 `PROPERTY( Min · Max )` 가 지킨다
    }

    void InteractionProgress::validateRead( ValidationContext& context ) const
    {
        if ( _listParticipant.size() > static_cast<size_t>( _config._maxParticipants ) ) // 칸 사이 검사 — 상한은 규칙이다
            context.addError( "interaction holds more participants than its rules allow" );
        // `join` 은 같은 id 를 두 번 넣지 않고 `leave` · 완료는 체크를 거둔다. 어긋난 바이트는 한 사람을 두 몫으로 세거나 없는 사람의 체크에 벌점을 준다.
        for ( size_t index = 0; index < _listParticipant.size(); ++index )
        {
            if ( std::find( _listParticipant.begin() + static_cast<ptrdiff_t>( index ) + 1, _listParticipant.end(), _listParticipant[index] ) != _listParticipant.end() )
            {
                context.addError( "interaction lists a participant twice" );
                break;
            }
        }
        const bool bCheckOwnerGone = _bCompleted != SW_FALSE || hasParticipant( _skillCheckParticipant ) == false;
        if ( _bSkillCheckPending != SW_FALSE && bCheckOwnerGone )
            context.addError( "interaction has a pending skill check for someone who is not interacting" );
    }

    namespace
    {
        struct InteractionProgressInternal
        {
            static void finishRead( void* pValuePointer ) { static_cast<InteractionProgress*>( pValuePointer )->discardEvents(); }
        };
    } // namespace

    // 상호작용을 칸으로 든 형식의 상태 읽기도 읽기 전 알림을 버리게 형식에 단다.
    SW_SERIALIZE_POST_READ( sw::InteractionProgress, InteractionProgress, &InteractionProgressInternal::finishRead );
} // namespace sw
