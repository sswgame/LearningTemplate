#include "pch.h"

#include "Foundation/Network/Transport/DelayedStreamTransport.h"

#include "Core/Base/Constants.h"
#include "Core/Concurrency/ThreadName.h"
#include "Core/Concurrency/thread.h"
#include "Core/Time/IClock.h"

#include "Foundation/Base/FoundationThreadAccess.h"

#include <chrono>
#include <mutex>

namespace sw
{
    DelayedStreamTransport::DelayedStreamTransport( unique_ptr<IStreamTransport> pInner, Duration sendDelay, const IClock& clock )
        : StreamTransportDecorator{ std::move( pInner ) }
        , _delay{ sendDelay > Duration::zero() ? sendDelay : Duration::zero() }
        , _clock{ clock }
        , _mutex{}
        , _listItem{}
        , _queuedBytes{ 0 }
        , _maxQueuedBytes{ StreamLimit::kDefaultMaxQueuedSendBytes }
        , _stop{}
        , _bManualPoll{ SW_FALSE }
        , _timerThread{}
    {
    }

    DelayedStreamTransport::~DelayedStreamTransport()
    {
        shutdown();
    }

    bool DelayedStreamTransport::initialize( IStreamHandler* pHandler, const StreamTransportDesc& settings )
    {
        if ( _pInner == nullptr || _timerThread.joinable() )
            return false;
        _bManualPoll = SW_FALSE;
        if ( _pInner->initialize( pHandler, settings ) == false )
            return false;
        _stop        = StopSource{};
        _bManualPoll = settings._ioThreadCount == 0 ? SW_TRUE : SW_FALSE;
        {
            ScopedLock<mutex> lock{ _mutex };
            _maxQueuedBytes = settings._maxQueuedSendBytes;
        }
        if ( _bManualPoll == SW_FALSE )
            _timerThread = sw::thread( FoundationThreadAccess::getKey(), &DelayedStreamTransport::runTimer, this );
        return true;
    }

    void DelayedStreamTransport::shutdown()
    {
        if ( _timerThread.joinable() )
        {
            _stop.requestStop();
            _timerThread.join();
        }
        {
            // 아직 지연 중인 보내기는 버린다 — 전송을 내리면 연결이 모두 닫힌다.
            ScopedLock<mutex> lock{ _mutex };
            _listItem.clear();
            _queuedBytes = 0;
        }
        if ( _pInner != nullptr )
            _pInner->shutdown();
    }

    StreamSendResult DelayedStreamTransport::send( StreamConnectionHandle handle, const uint8* pData, int32 size )
    {
        if ( size <= 0 || handle.isValid() == false )
            return StreamSendResult::Closed;
        DelayedItem item;
        item._dueTime = _clock.now() + _delay;
        item._handle  = handle;
        item._bytes.assign( pData, static_cast<size_t>( size ) );
        ScopedLock<mutex> lock{ _mutex };
        if ( _queuedBytes + size > _maxQueuedBytes )
            return StreamSendResult::QueueFull; // 지연 중인 줄이 상한이다 — 안쪽의 상한은 지연 뒤에야 걸린다
        _queuedBytes += size;
        _listItem.push_back( std::move( item ) );
        return StreamSendResult::Queued; // 한계: 안쪽 줄의 물금은 지연이 끝난 뒤에야 안다(머리말)
    }

    void DelayedStreamTransport::close( StreamConnectionHandle handle, StreamCloseMode mode )
    {
        // 지연 중인 바이트를 앞질러 닫지 않게 같은 줄을 지난다.
        DelayedItem item;
        item._dueTime   = _clock.now() + _delay;
        item._handle    = handle;
        item._closeMode = mode;
        item._bClose    = SW_TRUE;
        ScopedLock<mutex> lock{ _mutex };
        _listItem.push_back( std::move( item ) );
    }

    int32 DelayedStreamTransport::pollIO( int32 timeoutMilli )
    {
        // 수동 판은 부르는 쪽 스레드가 때가 된 것을 안쪽에 넘긴다(안쪽이 한 스레드 전용). 스레드 판은 안쪽이 스스로 돈다.
        if ( _bManualPoll == SW_TRUE )
            (void)flushDue();
        return _pInner->pollIO( timeoutMilli );
    }

    int32 DelayedStreamTransport::flushDue()
    {
        // 때가 된 것을 앞에서부터 꺼내 안쪽에 넘긴다(잠금 밖에서 넘긴다).
        const MonotonicNanoseconds now          = _clock.now();
        int32                      flushedCount = 0;
        for ( ;; )
        {
            DelayedItem item;
            {
                ScopedLock<mutex> lock{ _mutex };
                if ( _listItem.empty() || _listItem.front()._dueTime > now )
                    break;
                item = std::move( _listItem.front() );
                _listItem.pop_front();
                _queuedBytes -= static_cast<int64>( item._bytes.size() );
            }
            if ( item._bClose == SW_TRUE )
                _pInner->close( item._handle, item._closeMode );
            else
                (void)_pInner->send( item._handle, item._bytes.data(), static_cast<int32>( item._bytes.size() ) ); // 실패는 안쪽이 연결을 닫아 알린다
            ++flushedCount;
        }
        return flushedCount;
    }

    void DelayedStreamTransport::runTimer()
    {
        ThreadName::setCurrentThreadName( "DelayedStream" );
        while ( _stop.isStopRequested() == false )
        {
            (void)flushDue();
            ThreadUtil::sleep( Duration::fromMilliseconds( 1 ) ); // 1 ms 해상도 — 측정 도구라 바쁘게 돌지 않는다
        }
    }
} // namespace sw
