#include "pch.h"

#include "Engine/Audio/AudioPublishedState.h"

namespace sw
{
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
