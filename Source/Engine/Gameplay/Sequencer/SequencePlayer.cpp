#include "pch.h"

#include "Engine/Gameplay/Sequencer/SequencePlayer.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

namespace sw
{
    SequencePlaybackStep SequencePlaybackStep::makeEmpty( int32 frame )
    {
        SequencePlaybackStep step;
        step._previousFrame = frame;
        step._frame         = frame;
        return step;
    }

    void SequencePlaybackStep::addSegment( int32 from, int32 to )
    {
        if ( from == to )
            return;
        SW_ASSERT( _segmentCount < kMaxSegmentCount );
        if ( _segmentCount >= kMaxSegmentCount )
            return;
        _arrSegment[_segmentCount]._from = from;
        _arrSegment[_segmentCount]._to   = to;
        ++_segmentCount;
    }

    SequencePlayer::SequencePlayer()
        : _asset{}
        , _positionTicks{ 0 }
        , _tickCarry{}
        , _framesPerSecond{ 30.0f }
        , _playRate{ 1.0f }
        , _rangeStart{ 0 }
        , _rangeEnd{ 0 }
        , _loopMode{ LoopMode::Once }
        , _direction{ PlayDirection::Forward }
        , _bPlaying{ SW_FALSE }
        , _bPaused{ SW_FALSE }
        , _bPingPongReversed{ SW_FALSE }
        , _reserved{ 0 }
    {
        resetToAsset();
    }

    void SequencePlayer::setAsset( const SequenceAsset& asset )
    {
        _asset = asset;
        resetToAsset();
    }

    void SequencePlayer::resetToAsset()
    {
        _rangeStart = _asset._frameMin;
        _rangeEnd   = _asset._frameMax;
        stop();
    }

    int32 SequencePlayer::toFrame( int64 ticks )
    {
        // 내림 나눗셈 — 음수 프레임이 있는 시퀀스에서 0 쪽으로 자르면 한 프레임 어긋난다.
        const int64 frame = ticks >= 0 ? ticks / kSequenceTicksPerFrame : -( ( -ticks + kSequenceTicksPerFrame - 1 ) / kSequenceTicksPerFrame );
        return static_cast<int32>( frame );
    }

    void SequencePlayer::resetTickCarry()
    {
        _tickCarry.reset();
        _tickCarry.add( 0.5f );
    }

    bool SequencePlayer::isReversed() const
    {
        const bool bReverse = _direction == PlayDirection::Reverse;
        return bReverse != ( _bPingPongReversed == SW_TRUE );
    }

    void SequencePlayer::play( PlayDirection direction )
    {
        _direction         = direction;
        _bPingPongReversed = SW_FALSE;
        _positionTicks     = static_cast<int64>( direction == PlayDirection::Reverse ? _rangeEnd : _rangeStart ) * kSequenceTicksPerFrame;
        resetTickCarry();
        _bPlaying = SW_TRUE;
        _bPaused  = SW_FALSE;
    }

    void SequencePlayer::playFromFrame( int32 frame, PlayDirection direction )
    {
        seekToFrame( frame );
        _direction         = direction;
        _bPingPongReversed = SW_FALSE;
        _bPlaying          = SW_TRUE;
        _bPaused           = SW_FALSE;
    }

    void SequencePlayer::stop()
    {
        _positionTicks = static_cast<int64>( _rangeStart ) * kSequenceTicksPerFrame;
        resetTickCarry();
        _bPlaying          = SW_FALSE;
        _bPaused           = SW_FALSE;
        _bPingPongReversed = SW_FALSE;
    }

    void SequencePlayer::pause()
    {
        _bPaused = SW_TRUE;
    }

    void SequencePlayer::resume()
    {
        if ( _bPlaying == SW_TRUE )
            _bPaused = SW_FALSE;
    }

    SequencePlaybackStep SequencePlayer::getStartStep() const
    {
        // 처음 프레임 하나 바깥에서 들어온 구간 — 처음 프레임에 걸린 이벤트가 "이미 지난 것" 이 되지 않는다.
        const int32          frame = getCurrentFrame();
        SequencePlaybackStep step  = SequencePlaybackStep::makeEmpty( frame );
        step._kind                 = SequencePlaybackStepKind::Start;
        step._previousFrame        = isReversed() ? frame + 1 : frame - 1;
        step.addSegment( step._previousFrame, frame );
        return step;
    }

    SequencePlaybackStep SequencePlayer::skipToEnd()
    {
        const int32 frameBefore = getCurrentFrame();
        _positionTicks          = static_cast<int64>( isReversed() ? _rangeStart : _rangeEnd ) * kSequenceTicksPerFrame;
        resetTickCarry();
        _bPlaying                 = SW_FALSE;
        _bPaused                  = SW_FALSE;
        SequencePlaybackStep step = SequencePlaybackStep::makeEmpty( getCurrentFrame() );
        step._previousFrame       = frameBefore;
        step._kind                = SequencePlaybackStepKind::Jump;
        return step;
    }

    SequencePlaybackStep SequencePlayer::update( float32 deltaSeconds )
    {
        const int32 frameBefore   = getCurrentFrame();
        const bool  bStopped      = _bPlaying == SW_FALSE || _bPaused == SW_TRUE;
        const bool  bDeltaInvalid = MathUtil::isFinite( deltaSeconds ) == false || deltaSeconds <= 0.0f;
        if ( bStopped || bDeltaInvalid )
            return SequencePlaybackStep::makeEmpty( frameBefore );

        SequencePlaybackStep step        = SequencePlaybackStep::makeEmpty( frameBefore );
        const int64          startTicks  = static_cast<int64>( _rangeStart ) * kSequenceTicksPerFrame;
        const int64          endTicks    = static_cast<int64>( _rangeEnd ) * kSequenceTicksPerFrame;
        const int64          lengthTicks = endTicks - startTicks;
        if ( lengthTicks <= 0 )
        {
            // 길이 없는 시퀀스는 처음 프레임(시작 갱신)만 적용하고 끝난다 — 영영 끝나지 않는 재생을 두지 않는다.
            _bPlaying = SW_FALSE;
            return step;
        }

        float64 deltaTicks = static_cast<float64>( deltaSeconds ) * static_cast<float64>( _framesPerSecond ) * static_cast<float64>( MathUtil::abs( _playRate ) ) *
                             static_cast<float64>( kSequenceTicksPerFrame );
        // 두 바퀴(반복 · 왕복 모두의 주기 배수) 넘는 진행은 그 주기의 나머지로 줄인다. 바퀴 안의 위치는 같고 틱 위치가 넘치지 않는다.
        const float64 periodTicks = static_cast<float64>( 2 * lengthTicks );
        if ( deltaTicks > periodTicks )
            deltaTicks = periodTicks + MathUtil::fmod( deltaTicks, periodTicks );
        const float64 wholeTicks = MathUtil::floor( deltaTicks );
        _tickCarry.add( static_cast<float32>( deltaTicks - wholeTicks ) );
        const int64 advance = static_cast<int64>( wholeTicks ) + _tickCarry.takeWhole();
        if ( advance <= 0 )
            return step;

        const bool  bReversed = isReversed();
        const int64 position  = _positionTicks + ( bReversed ? -advance : advance );
        // 반복하지 않으면 끝에 닿는 순간이 끝이다. 반복은 끝을 넘어야 되감는다(끝 프레임을 한 번 적용한 뒤).
        const bool bInside = _loopMode == LoopMode::Once ? ( startTicks < position && position < endTicks ) : ( startTicks <= position && position <= endTicks );
        if ( bInside )
        {
            _positionTicks = position;
            step._frame    = getCurrentFrame();
            step.addSegment( frameBefore, step._frame );
            return step;
        }

        const int32 edgeFrame = bReversed ? _rangeStart : _rangeEnd;
        const int64 overTicks = bReversed ? startTicks - position : position - endTicks; // 0 이상(반복 없음은 0 도 끝이다)
        step.addSegment( frameBefore, edgeFrame );
        switch ( _loopMode )
        {
            case LoopMode::Once:
            {
                _positionTicks = bReversed ? startTicks : endTicks;
                _bPlaying      = SW_FALSE;
                break;
            }
            case LoopMode::Loop:
            {
                // 같은 방향으로 반대쪽 끝에서 이어 간다. 들어온 구간은 그 끝 하나 바깥에서 시작한다(되감은 첫 프레임의 이벤트가 빠지지 않게).
                const int64 remainder = overTicks % lengthTicks;
                _positionTicks        = bReversed ? endTicks - remainder : startTicks + remainder;
                step.addSegment( bReversed ? _rangeEnd + 1 : _rangeStart - 1, getCurrentFrame() );
                break;
            }
            case LoopMode::PingPong:
            {
                // 끝에서 꺾일 때마다 방향이 뒤집힌다. 넘은 길이가 (0, 길이] 이면 한 번, (길이, 2 × 길이] 이면 두 번 꺾였다.
                const int64 flipCount = 1 + ( overTicks - 1 ) / lengthTicks;
                const int64 remainder = overTicks - ( flipCount - 1 ) * lengthTicks;
                if ( ( flipCount % 2 ) == 1 )
                {
                    _positionTicks     = bReversed ? startTicks + remainder : endTicks - remainder;
                    _bPingPongReversed = _bPingPongReversed == SW_TRUE ? SW_FALSE : SW_TRUE;
                    step.addSegment( edgeFrame, getCurrentFrame() );
                }
                else
                {
                    _positionTicks = bReversed ? endTicks - remainder : startTicks + remainder;
                    step.addSegment( bReversed ? _rangeEnd : _rangeStart, getCurrentFrame() );
                }
                break;
            }
        }
        step._frame = getCurrentFrame();
        return step;
    }

    bool SequencePlayer::setFramesPerSecond( float32 fps )
    {
        if ( MathUtil::isFinite( fps ) == false || fps <= 0.0f )
        {
            SW_LOG_ERROR_ID( "SequencePlayer.FramesPerSecondInvalid", "Sequence frames per second must be above 0 (got %#) - keeping %#", fps, _framesPerSecond );
            return false;
        }
        _framesPerSecond = fps;
        return true;
    }

    bool SequencePlayer::setPlayRate( float32 playRate )
    {
        if ( MathUtil::isFinite( playRate ) == false || playRate <= 0.0f )
        {
            SW_LOG_ERROR_ID( "SequencePlayer.PlayRateInvalid", "Sequence play rate must be a finite number above 0 (got %#; play backwards with PlayDirection::Reverse) - keeping %#", playRate, _playRate );
            return false;
        }
        _playRate = playRate;
        return true;
    }

    bool SequencePlayer::setPlaybackRange( int32 startFrame, int32 endFrame )
    {
        const bool bOutsideAsset = startFrame < _asset._frameMin || endFrame > _asset._frameMax;
        if ( bOutsideAsset || startFrame >= endFrame )
        {
            SW_LOG_ERROR_ID( "SequencePlayer.PlaybackRangeInvalid", "Sequence playback range %#..%# must lie inside %#..%# with start before end - keeping %#..%#", startFrame, endFrame,
                             _asset._frameMin, _asset._frameMax, _rangeStart, _rangeEnd );
            return false;
        }
        _rangeStart = startFrame;
        _rangeEnd   = endFrame;
        seekToFrame( getCurrentFrame() );
        return true;
    }

    void SequencePlayer::seekToFrame( int32 frame )
    {
        const int32 clamped = MathUtil::clamp( frame, _rangeStart, _rangeEnd );
        _positionTicks      = static_cast<int64>( clamped ) * kSequenceTicksPerFrame;
        resetTickCarry();
    }

    void SequencePlayer::serializeState( StateIO& io )
    {
        int64         position   = _positionTicks;
        float32       tickCarry  = _tickCarry.getFraction();
        int32         rangeStart = _rangeStart;
        int32         rangeEnd   = _rangeEnd;
        PlayDirection direction  = _direction;
        uint8         bPlaying   = _bPlaying;
        uint8         bPaused    = _bPaused;
        uint8         bReversed  = _bPingPongReversed;
        io.value( position );
        io.value( tickCarry );
        io.value( rangeStart );
        io.value( rangeEnd );
        io.enumValue( direction, PlayDirection::Reverse );
        io.flag( bPlaying );
        io.flag( bPaused );
        io.flag( bReversed );
        if ( io.isWriting() )
            return;
        const bool bRangeInside    = _asset._frameMin <= rangeStart && rangeStart <= rangeEnd && rangeEnd <= _asset._frameMax;
        const bool bPositionInside = static_cast<int64>( rangeStart ) * kSequenceTicksPerFrame <= position && position <= static_cast<int64>( rangeEnd ) * kSequenceTicksPerFrame;
        const bool bCarryInside    = 0.0f <= tickCarry && tickCarry < 1.0f; // NaN 도 거른다
        const bool bStateValid     = bRangeInside && bPositionInside && bCarryInside;
        if ( io.validate( bStateValid ) == false )
            return;
        _positionTicks = position;
        _tickCarry.reset();
        _tickCarry.add( tickCarry );
        _rangeStart        = rangeStart;
        _rangeEnd          = rangeEnd;
        _direction         = direction;
        _bPlaying          = bPlaying;
        _bPaused           = bPaused;
        _bPingPongReversed = bReversed;
    }

    void SequencePlayer::collectActiveItems( vector<const SequenceTrackItem*>& outListItem ) const
    {
        _asset.collectActiveItems( getCurrentFrame(), outListItem );
    }
} // namespace sw
