#include "pch.h"

#include "Dev/Engine/Gameplay/Sequencer/SequencePlaybackHistory.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Log/FatalFormat.h"

#include "Engine/Base/EngineDevTable.h"
#include "Engine/Gameplay/Sequencer/ISequencePlaybackListener.h"

namespace sw
{
    namespace
    {
        /**
         * @class SequencePlaybackRecorder
         * @brief 플레이어 주소마다 기록 하나를 듭니다. 플레이어가 사라질 때 지우므로 같은 주소의 새 플레이어가 옛 기록을 잇지 않는다.
         */
        class SequencePlaybackRecorder final : public ISequencePlaybackListener
        {
        public:
            void onPlaybackRecorded( const SequencePlayerComponent& player, SequenceHistoryType type, int32 frame, uint32 bindingID, string_view name, uint8 detail ) override
            {
                scoped_lock<mutex> lock{ _mutex };
                _mapPlayerToHistory[&player].record( type, frame, bindingID, name, detail );
            }

            void onCameraSignalsCollecting( bool& inoutbCollect ) override { inoutbCollect = true; }

            void onPlayerDestroyed( const SequencePlayerComponent& player ) override
            {
                scoped_lock<mutex> lock{ _mutex };
                _mapPlayerToHistory.erase( &player );
            }

            SequencePlaybackHistory makeCopyOf( const SequencePlayerComponent& player ) const
            {
                scoped_lock<mutex> lock{ _mutex };
                const auto         found = _mapPlayerToHistory.find( &player );
                return found != _mapPlayerToHistory.end() ? found->second : SequencePlaybackHistory{};
            }

        private:
            mutable mutex                                                                              _mutex{};
            unordered_map<const SequencePlayerComponent*, SequencePlaybackHistory> _mapPlayerToHistory SW_GUARDED_BY( _mutex ){};
        };

        SequencePlaybackRecorder                                                      s_sequencePlaybackRecorder{};
        const EngineDevRegistration<&EngineDevTable::_sequencePlayback>::AutoRegister s_sequencePlaybackRecorderAutoRegister{ &s_sequencePlaybackRecorder };
    } // namespace

    SequencePlaybackHistory::SequencePlaybackHistory()
        : _listEntry{}
        , _recordedCount{ 0 }
    {
    }

    SequencePlaybackHistory SequencePlaybackHistory::makeCopyOf( const SequencePlayerComponent& player )
    {
        return s_sequencePlaybackRecorder.makeCopyOf( player );
    }

    void SequencePlaybackHistory::record( SequenceHistoryType type, int32 frame, uint32 bindingID, string_view name, uint8 detail )
    {
        HistoryEntry entry;
        entry._name.assignTruncated( name ); // 진단 표시 글이라 글자 경계에서 자르고 표지를 붙인다
        entry._binding = bindingID;
        entry._frame   = frame;
        entry._type    = type;
        entry._detail  = detail;
        _listEntry.push( entry );
        ++_recordedCount;
    }

    const SequencePlaybackHistory::HistoryEntry& SequencePlaybackHistory::getEntry( uint32 index ) const
    {
        // 링의 첨자 검사는 검사가 꺼진 구성에서 빠진다. 감시 값 · 디버거가 범위 밖을 물으면 모든 빌드에서 멈춘다.
        if ( index >= _listEntry.size() )
            FatalFormat::reportFatalError( "Sequence history entry %# is outside %# entries", index, _listEntry.size() );
        return _listEntry[index];
    }

    uint32 SequencePlaybackHistory::countOfType( SequenceHistoryType type ) const
    {
        uint32 typeCount = 0;
        for ( const HistoryEntry& entry : _listEntry )
        {
            typeCount += entry._type == type ? 1u : 0u;
        }
        return typeCount;
    }
} // namespace sw
