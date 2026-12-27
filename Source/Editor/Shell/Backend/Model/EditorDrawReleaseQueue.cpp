#include "pch.h"

#include "Editor/Shell/Backend/Model/EditorDrawReleaseQueue.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

namespace sw::editor
{
    EditorDrawReleaseQueue::EditorDrawReleaseQueue()
        : _entryList{}
        , _mutex{}
        , _lastPublishedSequence{ 0 }
    {
    }

    EditorDrawReleaseQueue::~EditorDrawReleaseQueue() = default;

    void EditorDrawReleaseQueue::enqueue( RHIResourceReleaseDelegate releaseDelegate )
    {
        if ( releaseDelegate.isBound() == false )
            return;

        ScopedLock<mutex> lock{ _mutex };
        _entryList.push( std::move( releaseDelegate ), _lastPublishedSequence + 1 );
    }

    void EditorDrawReleaseQueue::markSnapshotPublished( uint64 snapshotSequence )
    {
        ScopedLock<mutex> lock{ _mutex };
        _lastPublishedSequence = MathUtil::max( _lastPublishedSequence, snapshotSequence );
    }

    uint32 EditorDrawReleaseQueue::handOverToDevice( IRHIDevice& device, uint64 renderedSnapshotSequence )
    {
        if ( renderedSnapshotSequence == 0 )
            return 0;

        vector<RHIResourceReleaseDelegate> readyList;
        {
            UniqueLock<mutex> lock{ _mutex };
            _entryList.extractReadyReserving( lock, renderedSnapshotSequence, readyList );
        }

        for ( RHIResourceReleaseDelegate& releaseDelegate : readyList )
        {
            device.enqueueGPURelease( std::move( releaseDelegate ) );
        }
        return static_cast<uint32>( readyList.size() );
    }

    void EditorDrawReleaseQueue::flushAll()
    {
        RetireList<RHIResourceReleaseDelegate> flushes;
        {
            ScopedLock<mutex> lock{ _mutex };
            flushes.swap( _entryList );
        }

        vector<RHIResourceReleaseDelegate> readyList;
        flushes.takeAll( readyList );
        for ( const RHIResourceReleaseDelegate& releaseDelegate : readyList )
        {
            releaseDelegate();
        }
    }

    uint32 EditorDrawReleaseQueue::getPendingCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return static_cast<uint32>( _entryList.size() );
    }
} // namespace sw::editor
