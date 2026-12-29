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
        status._segment             = _pDesc->_listSegment[segmentIndex]._name;
        status._beat                = elapsed / framesPerBeat;
        status._bar                 = elapsed <= 0.0 ? 0u : static_cast<uint64>( status._beat ) / _pDesc->getBeatsPerBar( segmentIndex );
        status._tempo               = static_cast<float32>( static_cast<float64>( constant::time::kSecondsPerMinute ) * static_cast<float64>( AudioBlockView::kSampleRate ) / framesPerBeat );
        status._bPlaying            = SW_TRUE;
        return status;
    }

    void AudioPublishedState::clear()
    {
        scoped_lock<mutex> lock{ _mutex };
        _listPlaying.clear();
        _listBusStatus.clear();
        _listInstanceStatus.clear();
        _listSubtitleCue.clear();
        _droppedSubtitleCueCount = 0;
        _stats                   = AudioEngineStats{};
    }

    bool AudioPublishedState::isPlaying( SoundPlayingID playingID, uint64 nextPlayingID ) const
    {
        // 아직 오디오 스레드가 보지 못한 재생은 살아 있는 것으로 친다.
        if ( playingID.getValue() > _appliedPlayingID.load( std::memory_order_acquire ) )
            return playingID.getValue() < nextPlayingID;
        scoped_lock<mutex> lock{ _mutex };
        return std::binary_search( _listPlaying.begin(), _listPlaying.end(), playingID );
    }

    AudioEngineStats AudioPublishedState::getStats() const
    {
        scoped_lock<mutex> lock{ _mutex };
        AudioEngineStats   stats       = _stats;
        stats._droppedSubtitleCueCount = _droppedSubtitleCueCount;
        return stats;
    }

    void AudioPublishedState::addSubtitleCue( const AudioSubtitleCue& cue )
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( _listSubtitleCue.size() >= kMaxSubtitleCueCount )
        {
            _listSubtitleCue.erase( _listSubtitleCue.begin() );
            ++_droppedSubtitleCueCount;
        }
        _listSubtitleCue.push_back( cue );
    }

    void AudioPublishedState::takeSubtitleCues( vector<AudioSubtitleCue>& outListCue )
    {
        outListCue.clear();
        scoped_lock<mutex> lock{ _mutex };
        outListCue.swap( _listSubtitleCue );
    }

    AudioMusicStatus AudioPublishedState::getMusicStatus() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _music;
    }

    void AudioPublishedState::getBusStatuses( vector<AudioBusStatus>& outListStatus ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        outListStatus = _listBusStatus;
    }

    void AudioPublishedState::getInstanceStatuses( vector<AudioInstanceStatus>& outListStatus ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        outListStatus = _listInstanceStatus;
    }
} // namespace sw
