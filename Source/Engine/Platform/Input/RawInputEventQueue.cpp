#include "pch.h"

#include "Engine/Platform/Input/RawInputEventQueue.h"

#include "Core/Base/Constants.h"
#include "Core/Time/MonotonicClock.h"

namespace sw
{
    RawInputEventQueue::RawInputEventQueue()
        : _queue{}
        , _droppedCount{ 0 }
        , _collectingFrame{ 1 }
        , _listTaken{}
    {
    }

    bool RawInputEventQueue::enqueue( const RawInputEvent& rawEvent, uint32 inputFrame, RawInputEventOrigin origin )
    {
        Entry entry{ rawEvent, inputFrame, origin };
        entry._event._timeMicroseconds = measureNowMicroseconds();
        const bool bPushed             = _queue.enqueue( entry );
        if ( bPushed == false )
            _droppedCount.fetch_add( 1, std::memory_order_relaxed );
        return bPushed;
    }

    void RawInputEventQueue::takeFrame( bool bDropPlatformEvents, vector<RawInputEvent>& outListEvent )
    {
        // 번호를 먼저 올린다 — 올리기 전에 번호를 읽고 꺼낸 뒤에 넣은 이벤트는 지난 번호라 다음 프레임에 적용된다(잃지 않는다).
        const uint32 inputFrame = _collectingFrame.fetch_add( 1, std::memory_order_acq_rel );
        _queue.takeAll( _listTaken );
        outListEvent.clear();
        size_t keptCount = 0;
        for ( const Entry& entry : _listTaken )
        {
            if ( entry._inputFrame > inputFrame )
                _listTaken[keptCount++] = entry;
            else if ( bDropPlatformEvents == false || entry._origin == RawInputEventOrigin::EditorUI )
                outListEvent.push_back( entry._event );
        }
        _listTaken.resize( keptCount );
    }

    void RawInputEventQueue::clear()
    {
        _queue.clear();
        _listTaken.clear();
    }

    int64 RawInputEventQueue::measureNowMicroseconds()
    {
        return MonotonicClock::now().count() / constant::time::kNanosecondsPerMicrosecond;
    }
} // namespace sw
