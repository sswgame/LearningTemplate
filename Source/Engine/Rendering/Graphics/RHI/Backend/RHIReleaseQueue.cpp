#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Backend/RHIReleaseQueue.h"

namespace sw
{
    RHIReleaseQueue::RHIReleaseQueue()
        : _gpuEntries{}
        , _completionEntries{}
        , _readyScratchList{}
        , _completionScratchList{}
        , _spinLock{}
        , _pTracker{ nullptr }
    {
    }

    RHIReleaseQueue::RHIReleaseQueue( RHIMemoryTracker& tracker )
        : RHIReleaseQueue{}
    {
        _pTracker = &tracker;
    }

    RHIReleaseQueue::~RHIReleaseQueue()
    {
        abandonAll();
    }

    void RHIReleaseQueue::enqueueGPURelease( RHIResourceReleaseDelegate releaseDelegate, uint64 fenceValue )
    {
        if ( releaseDelegate.isBound() == false )
            return;

        ScopedLock<SpinLock> lock{ _spinLock };
        _gpuEntries.push( ReleaseEntry{ std::move( releaseDelegate ), RHIMemoryKey{} }, fenceValue );
    }

    void RHIReleaseQueue::enqueueResource( RHIResourceReleaseDelegate release, const RHIMemoryKey& key, uint64 fenceValue )
    {
        SW_ASSERT( _pTracker != nullptr && "a tracked release needs the tracker given at construction" );
        ScopedLock<SpinLock> lock{ _spinLock };
        _gpuEntries.push( ReleaseEntry{ std::move( release ), key }, fenceValue );
    }

    void RHIReleaseQueue::runReleases( const vector<ReleaseEntry>& entries )
    {
        for ( const ReleaseEntry& entry : entries )
        {
            if ( entry._release.isBound() )
                entry._release();
            if ( entry._trackedKey._id != 0 )
                _pTracker->recordFree( entry._trackedKey );
        }
    }

    void RHIReleaseQueue::enqueueCompletion( RHIFrameCompletionDelegate completionDelegate, uint64 fenceValue )
    {
        if ( completionDelegate.isBound() == false )
            return;

        ScopedLock<SpinLock> lock{ _spinLock };
        _completionEntries.push( std::move( completionDelegate ), fenceValue );
    }

    void RHIReleaseQueue::releaseCompleted( uint64 completedFence )
    {
        // 스크래치를 빌려 쓴다. 콜백이 다시 tick 을 부르는 드문 재진입에도 안전하도록 잠깐 꺼내 두고 끝나면 돌려놓는다.
        // 꺼내고 돌려놓는 것도 잠금 안에서 한다. DX12 는 렌더 스레드의 endFrame 과 리소스를 만드는 스레드의
        // 업로드 펜스 대기(D3D12RHIDevice)가 releaseCompleted 를 동시에 부를 수 있다.
        // 잠금 안에서는 할당하지 않는다. 두 목록은 한 잠금 구간에서 함께 꺼낸다 — 사이에 잠금을 놓으면 다른 스레드가 같은 펜스의 해제만 꺼내 통지보다 먼저 실행한다.
        vector<ReleaseEntry>               readyList;
        vector<RHIFrameCompletionDelegate> completions;
        {
            UniqueLock<SpinLock> lock{ _spinLock };
            readyList.swap( _readyScratchList );
            completions.swap( _completionScratchList );
            _completionEntries.extractReadyTogetherReserving( lock, completedFence, completions, _gpuEntries, readyList );
        }

        // 통지를 먼저 부른다 — 같은 프레임에 놓인 되읽기 버퍼를 읽은 뒤에 놓는다.
        for ( const RHIFrameCompletionDelegate& callback : completions )
        {
            callback( RHIFrameCompletion::Completed );
        }
        runReleases( readyList );
        readyList.clear();
        completions.clear();
        ScopedLock<SpinLock> lock{ _spinLock };
        // 그사이 다른 tick 이 돌려놓은 것이 더 크면 그것을 둔다.
        if ( readyList.capacity() > _readyScratchList.capacity() )
            _readyScratchList.swap( readyList );
        if ( completions.capacity() > _completionScratchList.capacity() )
            _completionScratchList.swap( completions );
    }

    void RHIReleaseQueue::releaseAllCompleted()
    {
        flushAll( RHIFrameCompletion::Completed );
    }

    void RHIReleaseQueue::abandonAll()
    {
        flushAll( RHIFrameCompletion::Abandoned );
    }

    void RHIReleaseQueue::flushAll( RHIFrameCompletion result )
    {
        RetireList<ReleaseEntry>               gpuFlushList;
        RetireList<RHIFrameCompletionDelegate> completionFlushList;
        {
            ScopedLock<SpinLock> lock{ _spinLock };
            gpuFlushList.swap( _gpuEntries );
            completionFlushList.swap( _completionEntries );
        }

        vector<RHIFrameCompletionDelegate> completions;
        completions.reserve( completionFlushList.size() );
        completionFlushList.takeAll( completions );
        for ( const RHIFrameCompletionDelegate& callback : completions )
        {
            callback( result );
        }
        vector<ReleaseEntry> flushes;
        flushes.reserve( gpuFlushList.size() );
        gpuFlushList.takeAll( flushes );
        runReleases( flushes );
    }

    uint32 RHIReleaseQueue::getPendingReleaseCount() const
    {
        ScopedLock<SpinLock> lock{ _spinLock };
        return static_cast<uint32>( _gpuEntries.size() + _completionEntries.size() );
    }
} // namespace sw
