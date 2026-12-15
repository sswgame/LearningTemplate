#include "pch.h"

#include "Core/Diagnostics/ProfilerTimeline.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/ThreadName.h"
#include "Core/Concurrency/thread.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include <thread>

namespace sw
{
    namespace
    {
        /**
         * @brief 이 스레드가 마지막으로 쓴 타임라인의 버퍼입니다. 맞는지는 타임라인 쪽 표로 확인한다 — 타임라인 주소 · 슬롯 · 버퍼가 모두 같고 그 버퍼의 주인이 이 스레드여야 쓴다.
         * @details 프로세스 고유 세대 번호(전역 발급기)로 가리지 않는다: 지워진 타임라인 자리에 새 타임라인이 서도 새 표의 그 슬롯에는 낡은 버퍼 주소가 없거나 다른 스레드의 버퍼다.
         *          낡은 `_pBuffer` 는 따라가지 않고 주소만 맞댄다(언리얼 트레이스의 스레드 버퍼도 스레드 지역 포인터를 쓰고 소유 표로 검증한다 — 기억에 의존).
         */
        struct ThreadBufferCache
        {
            const void* _pOwner{ nullptr };
            uint32      _slot{ 0 }; ///< `_arrThreadBuffer` 의 칸. 슬롯이 모자라 기록하지 않는 스레드면 `kMaxThread`
            void*       _pBuffer{ nullptr };
        };
        thread_local ThreadBufferCache t_threadBufferCache{};

        /** @brief 기록 중인 타임라인 수입니다(`ProfilerTimeline::isAnyTimelineRecording`). 네트워크 흐름 링이 메시지마다 읽는 프로세스 칸이다. */
        [[maybe_unused]] atomic<uint32> s_recordingTimelineCount{ 0 };
    } // namespace
} // namespace sw

namespace sw
{
    /** @brief 스레드 하나의 사건 링입니다(쓰는 쪽은 그 스레드 하나). */
    struct ProfilerTimeline::ThreadBuffer
    {
        RingBuffer<ProfilerTimelineEvent, kEventCapacity, RingThreading::SeqlockSingleWriter> _ring;
#if !defined( SW_SHIPPING )
        vector<ProfilerTimelineEvent> _listLong;           ///< 긴 캡처의 사건(쓰는 스레드만 덧붙인다 — 읽기는 캡처를 멈춘 뒤)
        uint32                        _longEpoch{ 0 };     ///< `_listLong` 이 속한 캡처 번호
        atomic<bool>                  _bLongBusy{ false }; ///< 덧붙이는 중 — 멈추는 쪽이 끝나기를 기다린다
#endif
        string          _name;        ///< OS 스레드 이름 또는 "Thread <번호>"(만들 때 한 번 정한다)
        std::thread::id _ownerThread; ///< 쓰는 스레드 — 스레드 지역 캐시가 빗나갔을 때 같은 스레드의 버퍼를 다시 찾는다
    };

    ProfilerTimeline::ProfilerTimeline()
        : _arrThreadBuffer{}
        , _frameBeginRing{}
        , _threadCount{ 0 }
        , _bRecording{ SW_FALSE }
#if !defined( SW_SHIPPING )
        , _longLimit{ 0 }
        , _longEpoch{ 0 }
        , _bLongTruncated{ false }
        , _bLongPreviousRecording{ false }
        , _bLongFrameBusy{ false }
#endif
    {
    }

    ProfilerTimeline::~ProfilerTimeline()
    {
        setRecording( false ); // 흐름 링의 기록 수를 되돌린다
        for ( atomic<ThreadBuffer*>& slot : _arrThreadBuffer )
        {
            sw_delete( slot.exchange( nullptr, std::memory_order_acq_rel ) );
        }
    }

    ProfilerTimeline::ThreadBuffer* ProfilerTimeline::ensureThreadBuffer()
    {
        ThreadBufferCache&    cache         = t_threadBufferCache;
        const std::thread::id currentThread = std::this_thread::get_id();
        if ( cache._pOwner == this )
        {
            if ( cache._slot < kMaxThread )
            {
                ThreadBuffer* pCached     = _arrThreadBuffer[cache._slot].load( std::memory_order_acquire );
                const bool    bSameBuffer = pCached != nullptr && pCached == cache._pBuffer;
                if ( bSameBuffer && pCached->_ownerThread == currentThread )
                    return pCached;
            }
            else if ( _threadCount.load( std::memory_order_acquire ) >= kMaxThread )
            {
                return nullptr; // 슬롯이 모자라 이 스레드는 기록하지 않는다
            }
        }

        // 캐시가 다른(또는 지워진 자리에 새로 선) 타임라인을 가리킨다. 이 스레드의 버퍼가 이미 있으면 그것을 쓴다(스레드 하나가 타임라인 둘을 오가도 슬롯이 늘지 않게).
        cache._pOwner           = this;
        cache._slot             = kMaxThread;
        cache._pBuffer          = nullptr;
        const uint32 registered = MathUtil::min( _threadCount.load( std::memory_order_acquire ), kMaxThread );
        for ( uint32 bufferIndex = 0; bufferIndex < registered; ++bufferIndex )
        {
            ThreadBuffer* pExisting = _arrThreadBuffer[bufferIndex].load( std::memory_order_acquire );
            if ( pExisting != nullptr && pExisting->_ownerThread == currentThread )
            {
                cache._slot    = bufferIndex;
                cache._pBuffer = pExisting;
                return pExisting;
            }
        }

        // 처음 기록하는 스레드다. 슬롯을 하나 잡고 버퍼를 만든다. 슬롯이 없으면 이 스레드는 기록하지 않는다(캐시에 nullptr 을 남겨 다시 찾지 않는다).
        const uint32 index = _threadCount.fetch_add( 1, std::memory_order_acq_rel );
        if ( index >= kMaxThread )
        {
            _threadCount.store( kMaxThread, std::memory_order_release );
            return nullptr;
        }
        ThreadBuffer* pBuffer = make_unique<ThreadBuffer>().release(); // 락 없이 읽는 표(`_arrThreadBuffer`)에 올린다. 해제는 타임라인이 한다
        pBuffer->_ownerThread = currentThread;
        utf8 arrName[constant::buffer::kMax64]{};
        if ( ThreadName::tryGetCurrentThreadName( arrName, constant::buffer::kMax64 ) )
        {
            pBuffer->_name = arrName;
        }
        else
        {
            StringBuilder<constant::buffer::kMax32> nameBuilder;
            nameBuilder.appendFormat( "Thread %#", index );
            pBuffer->_name = string( nameBuilder.view() );
        }
        _arrThreadBuffer[index].store( pBuffer, std::memory_order_release );
        cache._slot    = index;
        cache._pBuffer = pBuffer;
        return pBuffer;
    }

    void ProfilerTimeline::setRecording( bool bRecording )
    {
        const bool bWasRecording = _bRecording.exchange( bRecording, std::memory_order_relaxed );
#if !defined( SW_SHIPPING )
        // 타임라인이 기록하는 동안 네트워크 흐름도 남는다 — 흐름 링(`NetFlowLog`)이 이 수를 읽는다(트레이스 저장이 같은 구간의 흐름을 함께 쓴다).
        if ( bWasRecording != bRecording )
        {
            if ( bRecording )
                s_recordingTimelineCount.fetch_add( 1, std::memory_order_relaxed );
            else
                s_recordingTimelineCount.fetch_sub( 1, std::memory_order_relaxed );
        }
#else
        (void)bWasRecording; // 흐름 링은 트레이스 내보내기가 있는 구성에만 있다
#endif
    }

    bool ProfilerTimeline::isAnyTimelineRecording()
    {
#if !defined( SW_SHIPPING )
        return s_recordingTimelineCount.load( std::memory_order_relaxed ) != 0;
#else
        return false;
#endif
    }

    void ProfilerTimeline::recordEvent( uint32 slot, uint64 beginNanos, uint64 endNanos, uint16 depth )
    {
        if ( isRecording() == false )
            return;
        ThreadBuffer* pBuffer = ensureThreadBuffer();
        if ( pBuffer == nullptr )
            return;
        ProfilerTimelineEvent event;
        event._beginNanos = beginNanos;
        event._endNanos   = endNanos;
        event._slot       = slot;
        event._depth      = depth;
        pBuffer->_ring.push( event );

#if !defined( SW_SHIPPING )
        if ( _longLimit.load( std::memory_order_relaxed ) != 0 )
        {
            // 멈추는 쪽과 맞물린다: 바쁨 표시를 먼저 올리고 상한을 다시 읽는다(seq_cst) — 멈춘 뒤에는 덧붙이지 않거나, 멈추는 쪽이 끝나기를 기다린다.
            pBuffer->_bLongBusy.store( true, std::memory_order_seq_cst );
            const uint32 limit = _longLimit.load( std::memory_order_seq_cst );
            if ( limit != 0 )
            {
                const uint32 epoch = _longEpoch.load( std::memory_order_relaxed );
                if ( pBuffer->_longEpoch != epoch )
                {
                    pBuffer->_listLong.clear();
                    pBuffer->_longEpoch = epoch;
                    pBuffer->_listLong.reserve( MathUtil::min<uint32>( limit, 65536 ) );
                }
                if ( pBuffer->_listLong.size() < limit )
                    pBuffer->_listLong.push_back( event );
                else
                    _bLongTruncated.store( true, std::memory_order_relaxed );
            }
            pBuffer->_bLongBusy.store( false, std::memory_order_release );
        }
#endif
    }

    void ProfilerTimeline::recordFrameBegin( uint64 nanos )
    {
        if ( isRecording() == false )
            return;
        _frameBeginRing.push( nanos );

#if !defined( SW_SHIPPING )
        if ( _longLimit.load( std::memory_order_relaxed ) != 0 )
        {
            _bLongFrameBusy.store( true, std::memory_order_seq_cst );
            const uint32 limit = _longLimit.load( std::memory_order_seq_cst );
            if ( limit != 0 )
            {
                if ( _listLongFrameBegin.size() < limit )
                    _listLongFrameBegin.push_back( nanos );
                else
                    _bLongTruncated.store( true, std::memory_order_relaxed );
            }
            _bLongFrameBusy.store( false, std::memory_order_release );
        }
#endif
    }

#if !defined( SW_SHIPPING )
    void ProfilerTimeline::beginLongCapture( uint32 maxEventsPerThread )
    {
        endLongCapture(); // 진행 중이던 것을 먼저 닫아 쓰는 쪽이 모두 멈춘 뒤에 비운다
        _listLongFrameBegin.clear();
        _bLongTruncated.store( false, std::memory_order_relaxed );
        _bLongPreviousRecording.store( isRecording(), std::memory_order_relaxed );
        _longEpoch.fetch_add( 1, std::memory_order_relaxed );
        setRecording( true );
        _longLimit.store( maxEventsPerThread == 0 ? 1 : maxEventsPerThread, std::memory_order_seq_cst );
    }

    void ProfilerTimeline::endLongCapture()
    {
        if ( _longLimit.exchange( 0, std::memory_order_seq_cst ) == 0 )
            return;
        // 덧붙이는 중인 쓰기가 끝나기를 기다린다(바쁨 표시는 상한을 읽기 전에 올라간다).
        const uint32 threadCount = MathUtil::min( _threadCount.load( std::memory_order_acquire ), kMaxThread );
        for ( uint32 threadIndex = 0; threadIndex < threadCount; ++threadIndex )
        {
            ThreadBuffer* pBuffer = _arrThreadBuffer[threadIndex].load( std::memory_order_acquire );
            while ( pBuffer != nullptr && pBuffer->_bLongBusy.load( std::memory_order_acquire ) )
            {
                ThreadUtil::yield();
            }
        }
        while ( _bLongFrameBusy.load( std::memory_order_acquire ) )
        {
            ThreadUtil::yield();
        }
        setRecording( _bLongPreviousRecording.load( std::memory_order_relaxed ) );
    }

    bool ProfilerTimeline::collectLongCapture( vector<ProfilerTimelineThread>& outListThread, vector<uint64>& outListFrameBegin,
                                               bool& outTruncated ) const
    {
        outListThread.clear();
        outListFrameBegin        = _listLongFrameBegin;
        outTruncated             = _bLongTruncated.load( std::memory_order_relaxed );
        const uint32 epoch       = _longEpoch.load( std::memory_order_relaxed );
        const uint32 threadCount = MathUtil::min( _threadCount.load( std::memory_order_acquire ), kMaxThread );
        for ( uint32 threadIndex = 0; threadIndex < threadCount; ++threadIndex )
        {
            const ThreadBuffer* pBuffer           = _arrThreadBuffer[threadIndex].load( std::memory_order_acquire );
            const bool          bSkipThreadBuffer = pBuffer == nullptr || pBuffer->_longEpoch != epoch || pBuffer->_listLong.empty();
            if ( bSkipThreadBuffer )
                continue;
            ProfilerTimelineThread thread;
            thread._name      = pBuffer->_name;
            thread._listEvent = pBuffer->_listLong;
            VectorUtil::sort<SortStability::Stable>( thread._listEvent, Ascending<&ProfilerTimelineEvent::_beginNanos>{} );
            outListThread.push_back( std::move( thread ) );
        }
        return outListThread.empty() == false;
    }
#endif

    bool ProfilerTimeline::collectRecentFrames( uint32 frameCount, vector<ProfilerTimelineThread>& outListThread, uint64& outBeginNanos,
                                                uint64& outEndNanos ) const
    {
        outListThread.clear();
        if ( tryGetRecentSpan( frameCount, outBeginNanos, outEndNanos ) == false )
            return false;
        collectSpan( outBeginNanos, outEndNanos, outListThread );
        return true;
    }

    bool ProfilerTimeline::tryGetRecentSpan( uint32 frameCount, uint64& outBeginNanos, uint64& outEndNanos ) const
    {
        outBeginNanos = 0;
        outEndNanos   = 0;

        // 구간 = 끝난 프레임 N 개. 마지막 프레임 시작(지금 도는 프레임)이 끝이고, 그 N 개 앞의 시작이 처음이다.
        uint64 arrFrameBegin[kFrameCapacity]{};
        uint32 frameBeginCount = 0;
        _frameBeginRing.forEach( [&]( const uint64 nanos )
        { arrFrameBegin[frameBeginCount++] = nanos; } );
        if ( frameBeginCount < 2 )
            return false;
        const uint32 span      = MathUtil::clamp<uint32>( frameCount, 1, frameBeginCount - 1 );
        const uint32 lastIndex = frameBeginCount - 1;
        outEndNanos            = arrFrameBegin[lastIndex];
        outBeginNanos          = arrFrameBegin[lastIndex - span];
        return true;
    }

    void ProfilerTimeline::collectSpan( uint64 beginNanos, uint64 endNanos, vector<ProfilerTimelineThread>& outListThread ) const
    {
        outListThread.clear();
        const uint32 threadCount = MathUtil::min( _threadCount.load( std::memory_order_acquire ), kMaxThread );
        for ( uint32 threadIndex = 0; threadIndex < threadCount; ++threadIndex )
        {
            const ThreadBuffer* pBuffer = _arrThreadBuffer[threadIndex].load( std::memory_order_acquire );
            if ( pBuffer == nullptr )
                continue;
            ProfilerTimelineThread thread;
            thread._name = pBuffer->_name;
            pBuffer->_ring.forEach( [&]( const ProfilerTimelineEvent& event )
            {
                if ( event._beginNanos < endNanos && event._endNanos > beginNanos )
                    thread._listEvent.push_back( event );
            } );
            if ( thread._listEvent.empty() )
                continue;
            VectorUtil::sort<SortStability::Stable>( thread._listEvent, Ascending<&ProfilerTimelineEvent::_beginNanos>{} );
            outListThread.push_back( std::move( thread ) );
        }
    }

    void ProfilerTimeline::collectFrameBegins( uint64 beginNanos, uint64 endNanos, vector<uint64>& outListFrameBegin ) const
    {
        outListFrameBegin.clear();
        _frameBeginRing.forEach( [&]( const uint64 nanos )
        {
            if ( beginNanos <= nanos && nanos <= endNanos )
                outListFrameBegin.push_back( nanos );
        } );
    }

    uint32 ProfilerTimeline::countActiveThreads( uint32 frameCount ) const
    {
        // 감시 값이 프레임마다 읽는다 — 사건을 모으고 정렬하지 않고, 구간과 겹치는 사건이 있는 스레드만 센다(담는 규칙은 `collectSpan` 과 같다).
        uint64 beginNanos{ 0 };
        uint64 endNanos{ 0 };
        if ( tryGetRecentSpan( frameCount, beginNanos, endNanos ) == false )
            return 0;
        uint32       activeCount = 0;
        const uint32 threadCount = MathUtil::min( _threadCount.load( std::memory_order_acquire ), kMaxThread );
        for ( uint32 threadIndex = 0; threadIndex < threadCount; ++threadIndex )
        {
            const ThreadBuffer* pBuffer = _arrThreadBuffer[threadIndex].load( std::memory_order_acquire );
            if ( pBuffer == nullptr )
                continue;
            bool bOverlaps = false;
            pBuffer->_ring.forEach( [&]( const ProfilerTimelineEvent& event )
            { bOverlaps = bOverlaps || ( event._beginNanos < endNanos && event._endNanos > beginNanos ); } );
            activeCount += bOverlaps ? 1u : 0u;
        }
        return activeCount;
    }

    void ProfilerTimeline::clear()
    {
        const uint32 threadCount = MathUtil::min( _threadCount.load( std::memory_order_acquire ), kMaxThread );
        for ( uint32 threadIndex = 0; threadIndex < threadCount; ++threadIndex )
        {
            ThreadBuffer* pBuffer = _arrThreadBuffer[threadIndex].load( std::memory_order_acquire );
            if ( pBuffer != nullptr )
                pBuffer->_ring.clear();
        }
        _frameBeginRing.clear();
    }
} // namespace sw
