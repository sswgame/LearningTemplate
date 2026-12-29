#include "pch.h"

#include "Engine/Audio/Voice/AudioMusicPlayer.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Audio/Asset/AudioMusicDef.h"
#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/AudioMath.h"
#include "Engine/Audio/Mix/AudioMixerDef.h"

namespace sw
{
    AudioMusicPlayer::AudioMusicPlayer()
        : _playback{}
        , _bPaused{ SW_FALSE }
        , _bHeldByGamePause{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void AudioMusicPlayer::start( AudioEngine& voices, shared_ptr<const AudioMusicDef> pMusic, SoundPlayingID playingID, Duration fadeSeconds, uint32 startOffsetFrames )
    {
        if ( _playback._pDesc != nullptr )
            stop( voices, fadeSeconds );
        _playback._pDesc     = std::move( pMusic );
        _playback._playingID = playingID;

        // 시작 구간을 적지 않으면 첫 구간이다(설계 기본값). 적은 이름이 없으면 validate 가 이미 거른 데이터라 오류로 멈춘다.
        const hashed_string&   startName  = _playback._pDesc->_startSegment;
        const optional<uint32> startFound = startName.empty() ? optional<uint32>{ 0u } : _playback._pDesc->findSegmentIndex( startName );
        if ( startFound.has_value() == false )
        {
            SW_LOG_ERROR_ID( "AudioMusicPlayer.UnknownStartSegment", "Unknown music start segment '%#' - the music does not start", startName.c_str() );
            reset();
            return;
        }
        // 건너뛸 길이만큼 구간 시작을 과거에 둔다 — 레이어 보이스는 시작 프레임이 지난 만큼 클립을 건너뛰어 시작한다(클립이 늦게 온 보이스와 같은 길).
        const int32  startSegment = static_cast<int32>( *startFound );
        const uint64 now          = voices.getMusicClock();
        const uint64 segmentStart = now - MathUtil::min( static_cast<uint64>( startOffsetFrames ), now );
        _playback._segment        = startSegment;
        _playback._segmentStart   = segmentStart;
        _playback._pendingSegment = nullopt;
        scheduleSegment( voices, startSegment, segmentStart, fadeSeconds );
    }

    void AudioMusicPlayer::stop( AudioEngine& voices, Duration fadeSeconds )
    {
        const uint32 fadeFrames = AudioBlockView::secondsToFrames( fadeSeconds );
        if ( _playback._playingID.isValid() )
        {
            if ( fadeFrames == 0 || isPaused() ) // 멈춘 보이스는 페이드가 흐르지 않아 끝나지 않는다 — 이미 들리지 않으니 바로 놓는다
                voices.freeMusicVoices( _playback._playingID, kAnySegment );
            else
                voices.fadeMusicVoices( _playback._playingID, kAnySegment, fadeFrames, 0 );
        }
        reset();
    }

    void AudioMusicPlayer::reset()
    {
        _playback._pDesc.reset();
        _playback._segment        = nullopt;
        _playback._pendingSegment = nullopt;
        _bPaused                  = SW_FALSE;
    }

    void AudioMusicPlayer::setPaused( SoundPlayingID playingID, bool bPaused )
    {
        if ( _playback._pDesc != nullptr && _playback._playingID == playingID )
            _bPaused = bPaused ? SW_TRUE : SW_FALSE;
    }

    uint64 AudioMusicPlayer::computeSyncFrame( uint64 now, AudioMusicSync sync ) const
    {
        if ( _playback._segment.has_value() == false || sync == AudioMusicSync::Immediate )
            return now;
        const uint32  segmentIndex  = static_cast<uint32>( *_playback._segment );
        const float64 framesPerBeat = _playback._pDesc->computeFramesPerBeat( segmentIndex );
        float64       unit          = framesPerBeat;
        if ( sync == AudioMusicSync::NextBar )
            unit = framesPerBeat * static_cast<float64>( _playback._pDesc->getBeatsPerBar( segmentIndex ) );
        else if ( sync == AudioMusicSync::SegmentEnd )
            unit = static_cast<float64>( _playback._pDesc->computeSegmentFrames( segmentIndex ) );

        // 구간 시작에서 센 다음 경계를 구한다. 박과 마디는 지금이 경계면 지금이고, 구간 끝은 지금 돌고 있는 한 바퀴의 끝이다.
        const float64 elapsed  = MathUtil::max( 0.0, static_cast<float64>( now ) - static_cast<float64>( _playback._segmentStart ) );
        const float64 steps    = sync == AudioMusicSync::SegmentEnd ? MathUtil::floor( elapsed / unit ) + 1.0 : MathUtil::ceil( elapsed / unit );
        uint64        boundary = _playback._segmentStart + MathUtil::roundToInt<uint64>( steps * unit );
        if ( boundary < now )
            boundary += MathUtil::roundToInt<uint64>( unit );
        return boundary;
    }

    void AudioMusicPlayer::scheduleTransition( AudioEngine& voices, const hashed_string& segment, bool bAtSegmentEnd )
    {
        if ( _playback._pDesc == nullptr )
            return;
        const optional<uint32> targetFound = _playback._pDesc->findSegmentIndex( segment );
        if ( targetFound.has_value() == false )
        {
            SW_LOG_ERROR_ID( "AudioMusicPlayer.UnknownMusicSegment", "Unknown music segment '%#'", segment.c_str() );
            return;
        }
        const int32 targetSegment = static_cast<int32>( *targetFound );

        const hashed_string            currentName = _playback._segment.has_value() ? _playback._pDesc->_listSegment[static_cast<size_t>( *_playback._segment )]._name : hashed_string{};
        const AudioMusicTransitionDef* pRule       = _playback._pDesc->findTransition( currentName, segment );
        const Duration                 fadeIn      = pRule != nullptr ? pRule->_fadeIn : Duration::zero();

        // 이미 전환을 기다리는 중이면 목적지만 바꾼다. 경계와 이전 구간의 페이드는 그대로다.
        if ( _playback._pendingSegment.has_value() )
        {
            if ( _playback._pendingSegment == targetSegment )
                return;
            voices.freeMusicVoices( _playback._playingID, *_playback._pendingSegment );
            _playback._pendingSegment = targetSegment;
            scheduleSegment( voices, targetSegment, _playback._pendingFrame, fadeIn );
            return;
        }
        if ( _playback._segment == targetSegment )
            return;

        const uint64         now      = voices.getMusicClock();
        const AudioMusicSync sync     = bAtSegmentEnd ? AudioMusicSync::SegmentEnd : ( pRule != nullptr ? pRule->_sync : _playback._pDesc->_defaultSync );
        const uint64         boundary = computeSyncFrame( now, sync );
        const uint32         delay    = static_cast<uint32>( boundary - now );
        const uint32         fadeOut  = pRule != nullptr ? AudioBlockView::secondsToFrames( pRule->_fadeOut ) : 0u;

        // 옛 구간은 경계에서(샘플 단위) 빠지기 시작한다.
        if ( _playback._segment.has_value() ) // 구간이 끝나 멈춘 음악은 뺄 옛 구간이 없다
            voices.fadeMusicVoices( _playback._playingID, *_playback._segment, fadeOut, delay );
        scheduleSegment( voices, targetSegment, boundary, fadeIn );

        if ( pRule != nullptr && pRule->_stinger.empty() == false )
        {
            AudioMusicVoiceRequest stinger;
            stinger._clipPath   = pRule->_stinger.getKey();
            stinger._bus        = getBus();
            stinger._playingID  = _playback._playingID;
            stinger._startFrame = boundary;
            stinger._segment    = kStingerSegment;
            (void)voices.startMusicVoice( stinger ); // 풀이 비었으면 스팅어만 빠진다(구간 전환은 그대로)
        }
        _playback._pendingSegment = targetSegment;
        _playback._pendingFrame   = boundary;
    }

    void AudioMusicPlayer::scheduleSegment( AudioEngine& voices, int32 segmentIndex, uint64 startFrame, Duration fadeInSeconds ) const
    {
        const AudioMusicSegmentDef& segment = _playback._pDesc->_listSegment[static_cast<size_t>( segmentIndex )];
        const hashed_string         bus     = getBus();
        for ( size_t layerIndex = 0; layerIndex < segment._listLayer.size(); ++layerIndex )
        {
            AudioMusicVoiceRequest request;
            request._clipPath   = segment._listLayer[layerIndex]._path.getKey();
            request._bus        = bus;
            request._playingID  = _playback._playingID;
            request._startFrame = startFrame;
            request._segment    = segmentIndex;
            request._layer      = static_cast<int32>( layerIndex );
            request._gain       = computeLayerGain( voices, segmentIndex, static_cast<int32>( layerIndex ) );
            request._fadeIn     = fadeInSeconds;
            request._loopMode   = segment._loopMode;
            // 풀이 차 자리를 얻지 못하면 레이어를 빼고 간다 — 오디오 스레드는 로그를 남기지 않고, 버린 수는 게시 상태(`AudioEngineStats::_droppedVoiceCount`)로 나간다.
            if ( voices.startMusicVoice( request ) == false )
                return;
        }
    }

    hashed_string AudioMusicPlayer::getBus() const
    {
        return _playback._pDesc == nullptr || _playback._pDesc->_bus.empty() ? hashed_string( AudioMixerDef::kBusMusic ) : _playback._pDesc->_bus;
    }

    float32 AudioMusicPlayer::computeLayerGain( const AudioEngine& voices, int32 segmentIndex, int32 layerIndex ) const
    {
        const AudioMusicLayerDef& layer    = _playback._pDesc->_listSegment[static_cast<size_t>( segmentIndex )]._listLayer[static_cast<size_t>( layerIndex )];
        float32                   volumeDb = layer._volumeDb;
        if ( layer._parameter.empty() == false )
            volumeDb += *layer._curve.evaluate( voices.getParameterValue( layer._parameter ) ); // AudioMusicDef 검사가 빈 곡선을 거절했다
        return AudioMath::dbToLinear( volumeDb );
    }

    void AudioMusicPlayer::update( AudioEngine& voices )
    {
        if ( _playback._pDesc == nullptr || isPaused() )
            return;
        const uint64 now      = voices.getMusicClock();
        const uint64 blockEnd = now + AudioBlockView::kBlockFrameCount;

        // 경계가 이 블록 안에 들어오면 지금 구간을 넘긴다(소리는 보이스의 지연과 페이드가 샘플 단위로 맞춘다).
        if ( _playback._pendingSegment.has_value() && _playback._pendingFrame < blockEnd )
        {
            _playback._segment        = _playback._pendingSegment;
            _playback._segmentStart   = _playback._pendingFrame;
            _playback._pendingSegment = nullopt;
        }

        // 루프하지 않는 구간이다. 다음 구간이 있으면 끝에 연결하고, 없으면 끝나면 멈춘다.
        if ( _playback._segment.has_value() && _playback._pendingSegment.has_value() == false )
        {
            const AudioMusicSegmentDef& segment = _playback._pDesc->_listSegment[static_cast<size_t>( *_playback._segment )];
            if ( segment._loopMode == LoopMode::Once )
            {
                if ( segment._next.empty() == false )
                    scheduleTransition( voices, segment._next, true );
                else if ( now >= _playback._segmentStart + _playback._pDesc->computeSegmentFrames( static_cast<uint32>( *_playback._segment ) ) )
                    _playback._segment = nullopt;
            }
        }

        // 세로 레이어: 파라미터 곡선의 게인으로 `_layerFade` 동안 옮긴다.
        const float32 fadeSeconds = _playback._pDesc->_layerFade.toSecondsFloat32();
        const float32 maxStep     = fadeSeconds <= 0.0f ? MathUtil::kMaxFloat : AudioBlockView::kBlockSeconds / fadeSeconds;
        voices.stepMusicLayerGains( _playback._playingID, maxStep, *this );
    }
} // namespace sw
