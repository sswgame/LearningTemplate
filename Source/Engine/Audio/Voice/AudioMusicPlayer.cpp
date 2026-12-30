#include "pch.h"

#include "Engine/Audio/Voice/AudioMusicPlayer.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Audio/Asset/AudioMusicDef.h"
#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/AudioEventState.h"
#include "Engine/Audio/AudioMath.h"
#include "Engine/Audio/AudioPublishedState.h"
#include "Engine/Audio/Mix/AudioMixerDef.h"
#include "Engine/Audio/Voice/AudioVoicePool.h"

namespace sw
{
    AudioMusicPlayer::AudioMusicPlayer( AudioVoicePool& voicePool, const AudioEventState& eventState )
        : _voicePool{ voicePool }
        , _eventState{ eventState }
        , _pDesc{ nullptr }
        , _playingID{ 0 }
        , _clock{ 0 }
        , _segmentStart{ 0 }
        , _pendingFrame{ 0 }
        , _segment{}
        , _pendingSegment{}
        , _bPaused{ SW_FALSE }
        , _bHeldByGamePause{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    optional<AudioMusicPlayer::StartRequest> AudioMusicPlayer::start( shared_ptr<const AudioMusicDef> pMusic, SoundPlayingID playingID, Duration fadeSeconds, uint32 startOffsetFrames )
    {
        if ( _pDesc != nullptr )
            stop( fadeSeconds );
        _pDesc     = std::move( pMusic );
        _playingID = playingID;

        // 시작 구간을 적지 않으면 첫 구간이다(설계 기본값). 적은 이름이 없으면 validate 가 이미 거른 데이터라 오류로 멈춘다.
        const hashed_string&   startName  = _pDesc->_startSegment;
        const optional<uint32> startFound = startName.empty() ? optional<uint32>{ 0u } : _pDesc->findSegmentIndex( startName );
        if ( startFound.has_value() == false )
        {
            SW_LOG_ERROR_ID( "AudioMusicPlayer.UnknownStartSegment", "Unknown music start segment '%#' - the music does not start", startName.c_str() );
            resetPosition();
            return nullopt;
        }
        // 건너뛸 길이만큼 구간 시작을 과거에 둔다 — 레이어 보이스는 시작 프레임이 지난 만큼 클립을 건너뛰어 시작한다(클립이 늦게 온 보이스와 같은 길).
        _segment        = static_cast<int32>( *startFound );
        _segmentStart   = _clock - MathUtil::min( static_cast<uint64>( startOffsetFrames ), _clock );
        _pendingSegment = nullopt;
        return StartRequest{ _segmentStart, *_segment, fadeSeconds, hashed_string{} };
    }

    void AudioMusicPlayer::stop( Duration fadeSeconds )
    {
        const uint32 fadeFrames = AudioBlockView::secondsToFrames( fadeSeconds );
        if ( _playingID.isValid() )
        {
            if ( fadeFrames == 0 || isPaused() ) // 멈춘 보이스는 페이드가 흐르지 않아 끝나지 않는다 — 이미 들리지 않으니 바로 놓는다
                _voicePool.freeMusicVoices( _playingID, AudioVoicePool::kAnyMusicSegment );
            else
                _voicePool.fadeMusicVoices( _playingID, AudioVoicePool::kAnyMusicSegment, fadeFrames, 0 );
        }
        resetPosition();
    }

    void AudioMusicPlayer::resetPosition()
    {
        _pDesc.reset();
        _segment        = nullopt;
        _pendingSegment = nullopt;
        _bPaused        = SW_FALSE;
    }

    void AudioMusicPlayer::clear()
    {
        resetPosition();
        _clock = 0;
    }

    void AudioMusicPlayer::setPaused( SoundPlayingID playingID, bool bPaused )
    {
        if ( _pDesc != nullptr && _playingID == playingID )
            _bPaused = bPaused ? SW_TRUE : SW_FALSE;
    }

    void AudioMusicPlayer::advanceClock()
    {
        if ( isPaused() == false )
            _clock += AudioBlockView::kBlockFrameCount;
    }

    uint64 AudioMusicPlayer::computeSyncFrame( AudioMusicSync sync ) const
    {
        if ( _segment.has_value() == false || sync == AudioMusicSync::Immediate )
            return _clock;
        const uint32  segmentIndex  = static_cast<uint32>( *_segment );
        const float64 framesPerBeat = _pDesc->computeFramesPerBeat( segmentIndex );
        float64       unit          = framesPerBeat;
        if ( sync == AudioMusicSync::NextBar )
            unit = framesPerBeat * static_cast<float64>( _pDesc->getBeatsPerBar( segmentIndex ) );
        else if ( sync == AudioMusicSync::SegmentEnd )
            unit = static_cast<float64>( _pDesc->computeSegmentFrames( segmentIndex ) );

        // 구간 시작에서 센 다음 경계를 구한다. 박과 마디는 지금이 경계면 지금이고, 구간 끝은 지금 돌고 있는 한 바퀴의 끝이다.
        const float64 elapsed  = MathUtil::max( 0.0, static_cast<float64>( _clock ) - static_cast<float64>( _segmentStart ) );
        const float64 steps    = sync == AudioMusicSync::SegmentEnd ? MathUtil::floor( elapsed / unit ) + 1.0 : MathUtil::ceil( elapsed / unit );
        uint64        boundary = _segmentStart + MathUtil::roundToInt<uint64>( steps * unit );
        if ( boundary < _clock )
            boundary += MathUtil::roundToInt<uint64>( unit );
        return boundary;
    }

    optional<AudioMusicPlayer::StartRequest> AudioMusicPlayer::requestSegment( const hashed_string& segment, bool bAtSegmentEnd )
    {
        if ( _pDesc == nullptr )
            return nullopt;
        const optional<uint32> targetFound = _pDesc->findSegmentIndex( segment );
        if ( targetFound.has_value() == false )
        {
            SW_LOG_ERROR_ID( "AudioMusicPlayer.UnknownMusicSegment", "Unknown music segment '%#'", segment.c_str() );
            return nullopt;
        }
        const int32 targetSegment = static_cast<int32>( *targetFound );

        const hashed_string            currentName = _segment.has_value() ? _pDesc->_listSegment[static_cast<size_t>( *_segment )]._name : hashed_string{};
        const AudioMusicTransitionDef* pRule       = _pDesc->findTransition( currentName, segment );
        const Duration                 fadeIn      = pRule != nullptr ? pRule->_fadeIn : Duration::zero();

        // 이미 전환을 기다리는 중이면 목적지만 바꾼다. 경계와 이전 구간의 페이드는 그대로다.
        if ( _pendingSegment.has_value() )
        {
            if ( _pendingSegment == targetSegment )
                return nullopt;
            _voicePool.freeMusicVoices( _playingID, *_pendingSegment );
            _pendingSegment = targetSegment;
            return StartRequest{ _pendingFrame, targetSegment, fadeIn, hashed_string{} };
        }
        if ( _segment == targetSegment )
            return nullopt;

        const AudioMusicSync sync    = bAtSegmentEnd ? AudioMusicSync::SegmentEnd : ( pRule != nullptr ? pRule->_sync : _pDesc->_defaultSync );
        const uint32         fadeOut = pRule != nullptr ? AudioBlockView::secondsToFrames( pRule->_fadeOut ) : 0u;
        _pendingFrame                = computeSyncFrame( sync );
        _pendingSegment              = targetSegment;

        // 옛 구간은 경계에서(샘플 단위) 빠지기 시작한다.
        if ( _segment.has_value() ) // 구간이 끝나 멈춘 음악은 뺄 옛 구간이 없다
            _voicePool.fadeMusicVoices( _playingID, *_segment, fadeOut, static_cast<uint32>( _pendingFrame - _clock ) );
        return StartRequest{ _pendingFrame, targetSegment, fadeIn, pRule != nullptr ? pRule->_stinger.getKey() : hashed_string{} };
    }

    int32 AudioMusicPlayer::getLayerCount( int32 segmentIndex ) const
    {
        return static_cast<int32>( _pDesc->_listSegment[static_cast<size_t>( segmentIndex )]._listLayer.size() );
    }

    AudioMusicPlayer::VoiceRequest AudioMusicPlayer::makeLayerRequest( const StartRequest& request, int32 layerIndex ) const
    {
        const AudioMusicSegmentDef& segment = _pDesc->_listSegment[static_cast<size_t>( request._segment )];
        VoiceRequest                voice;
        voice._clipPath   = segment._listLayer[static_cast<size_t>( layerIndex )]._path.getKey();
        voice._bus        = getBus();
        voice._playingID  = _playingID;
        voice._startFrame = request._startFrame;
        voice._segment    = request._segment;
        voice._layer      = layerIndex;
        voice._gain       = computeLayerGain( request._segment, layerIndex );
        voice._fadeIn     = request._fadeIn;
        voice._loopMode   = segment._loopMode;
        return voice;
    }

    AudioMusicPlayer::VoiceRequest AudioMusicPlayer::makeStingerRequest( const StartRequest& request ) const
    {
        VoiceRequest voice;
        voice._clipPath   = request._stingerPath;
        voice._bus        = getBus();
        voice._playingID  = _playingID;
        voice._startFrame = request._startFrame;
        voice._segment    = kStingerSegment;
        return voice;
    }

    hashed_string AudioMusicPlayer::getBus() const
    {
        return _pDesc == nullptr || _pDesc->_bus.empty() ? hashed_string( AudioMixerDef::kBusMusic ) : _pDesc->_bus;
    }

    float32 AudioMusicPlayer::computeLayerGain( int32 segmentIndex, int32 layerIndex ) const
    {
        const AudioMusicLayerDef& layer    = _pDesc->_listSegment[static_cast<size_t>( segmentIndex )]._listLayer[static_cast<size_t>( layerIndex )];
        float32                   volumeDb = layer._volumeDb;
        if ( layer._parameter.empty() == false )
            volumeDb += *layer._curve.evaluate( _eventState.getParameterValue( layer._parameter ) ); // AudioMusicDef 검사가 빈 곡선을 거절했다
        return AudioMath::dbToLinear( volumeDb );
    }

    optional<AudioMusicPlayer::StartRequest> AudioMusicPlayer::update()
    {
        if ( _pDesc == nullptr || isPaused() )
            return nullopt;

        // 경계가 이 블록 안에 들어오면 지금 구간을 넘긴다(소리는 보이스의 지연과 페이드가 샘플 단위로 맞춘다).
        if ( _pendingSegment.has_value() && _pendingFrame < _clock + AudioBlockView::kBlockFrameCount )
        {
            _segment        = _pendingSegment;
            _segmentStart   = _pendingFrame;
            _pendingSegment = nullopt;
        }
        updateLayerGains(); // 새 구간의 보이스는 목표 게인으로 시작하므로 아래 요청보다 먼저 옮겨도 같다

        // 루프하지 않는 구간이다. 다음 구간이 있으면 끝에 연결하고, 없으면 끝나면 멈춘다.
        if ( _segment.has_value() == false || _pendingSegment.has_value() )
            return nullopt;
        const AudioMusicSegmentDef& segment = _pDesc->_listSegment[static_cast<size_t>( *_segment )];
        if ( segment._loopMode != LoopMode::Once )
            return nullopt;
        if ( segment._next.empty() == false )
            return requestSegment( segment._next, true );
        if ( _clock >= _segmentStart + _pDesc->computeSegmentFrames( static_cast<uint32>( *_segment ) ) )
            _segment = nullopt;
        return nullopt;
    }

    void AudioMusicPlayer::updateLayerGains()
    {
        const float32 fadeSeconds = _pDesc->_layerFade.toSecondsFloat32();
        const float32 maxStep     = fadeSeconds <= 0.0f ? MathUtil::kMaxFloat : AudioBlockView::kBlockSeconds / fadeSeconds;
        for ( AudioVoiceSlot& slot : _voicePool )
        {
            const bool bLayeredMusicVoice = slot.isMusicVoice( _playingID, AudioVoicePool::kAnyMusicSegment ) && slot._musicSegment >= 0 && slot._musicLayer >= 0;
            if ( bLayeredMusicVoice == false )
                continue;
            const float32 target = computeLayerGain( slot._musicSegment, slot._musicLayer );
            const float32 delta  = target - slot._musicGain;
            slot._musicGain      = MathUtil::abs( delta ) <= maxStep ? target : slot._musicGain + ( delta > 0.0f ? maxStep : -maxStep );
        }
    }

    AudioMusicStatus AudioMusicPlayer::makeStatus() const
    {
        AudioMusicStatus status{};
        if ( _pDesc == nullptr || _segment.has_value() == false )
            return status;
        const uint32  segmentIndex  = static_cast<uint32>( *_segment );
        const float64 framesPerBeat = _pDesc->computeFramesPerBeat( segmentIndex );
        const float64 elapsed       = static_cast<float64>( _clock ) - static_cast<float64>( _segmentStart );
        status._segment             = _pDesc->_listSegment[segmentIndex]._name;
        status._beat                = elapsed / framesPerBeat;
        status._bar                 = elapsed <= 0.0 ? 0u : static_cast<uint64>( status._beat ) / _pDesc->getBeatsPerBar( segmentIndex );
        status._tempo               = static_cast<float32>( static_cast<float64>( constant::time::kSecondsPerMinute ) * static_cast<float64>( AudioBlockView::kSampleRate ) / framesPerBeat );
        status._bPlaying            = SW_TRUE;
        return status;
    }
} // namespace sw
