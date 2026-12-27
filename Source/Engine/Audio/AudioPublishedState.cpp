#include "pch.h"

#include "Engine/Audio/AudioPublishedState.h"

#include "Core/Base/Constants.h"

#include "Engine/Audio/AudioBlockBuffer.h"

namespace sw
{
    AudioMusicStatus AudioMusicPlayback::makeStatus( uint64 musicClock ) const
    {
        AudioMusicStatus status{};
        if ( _pDesc == nullptr || _segment.has_value() == false )
            return status;
        const uint32  segmentIndex  = static_cast<uint32>( *_segment );
        const float64 framesPerBeat = _pDesc->computeFramesPerBeat( segmentIndex );
        const float64 elapsed       = static_cast<float64>( musicClock ) - static_cast<float64>( _segmentStart );
        status._segment             = _pDesc->_segments[segmentIndex]._name;
        status._beat                = elapsed / framesPerBeat;
        status._bar                 = elapsed <= 0.0 ? 0u : static_cast<uint64>( status._beat ) / _pDesc->getBeatsPerBar( segmentIndex );
        status._tempo               = static_cast<float32>( static_cast<float64>( constant::time::kSecondsPerMinute ) * static_cast<float64>( AudioBlockView::kSampleRate ) / framesPerBeat );
        status._bPlaying            = SW_TRUE;
        return status;
    }

    void AudioPublishedState::clear()
    {
        ScopedLock<mutex> lock{ _mutex };
        _playingList.clear();
        _busStatuses.clear();
        _instanceStatuses.clear();
        _subtitleCues.clear();
        _droppedSubtitleCueCount = 0;
        _stats                   = AudioEngineStats{};
    }

    bool AudioPublishedState::isPlaying( SoundPlayingID playingID, uint64 nextPlayingID ) const
    {
        // 아직 오디오 스레드가 보지 못한 재생은 살아 있는 것으로 친다.
        if ( playingID.getValue() > _appliedPlayingID.load( std::memory_order_acquire ) )
            return playingID.getValue() < nextPlayingID;
        ScopedLock<mutex> lock{ _mutex };
        return std::binary_search( _playingList.begin(), _playingList.end(), playingID );
    }

    AudioEngineStats AudioPublishedState::getStats() const
    {
        ScopedLock<mutex> lock{ _mutex };
        AudioEngineStats  stats        = _stats;
        stats._droppedSubtitleCueCount = _droppedSubtitleCueCount;
        return stats;
    }

    void AudioPublishedState::addSubtitleCue( const AudioSubtitleCue& cue )
    {
        ScopedLock<mutex> lock{ _mutex };
        if ( _subtitleCues.size() >= kMaxSubtitleCueCount )
        {
            _subtitleCues.erase( _subtitleCues.begin() );
            ++_droppedSubtitleCueCount;
        }
        _subtitleCues.push_back( cue );
    }

    void AudioPublishedState::takeSubtitleCues( vector<AudioSubtitleCue>& outCues )
    {
        outCues.clear();
        ScopedLock<mutex> lock{ _mutex };
        outCues.swap( _subtitleCues );
    }

    AudioMusicStatus AudioPublishedState::getMusicStatus() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _music;
    }

    void AudioPublishedState::getBusStatuses( vector<AudioBusStatus>& outStatuses ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        outStatuses = _busStatuses;
    }

    void AudioPublishedState::getInstanceStatuses( vector<AudioInstanceStatus>& outStatuses ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        outStatuses = _instanceStatuses;
    }
} // namespace sw
