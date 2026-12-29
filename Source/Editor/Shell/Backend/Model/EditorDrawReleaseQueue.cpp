#include "pch.h"

#include "Editor/Shell/Backend/Model/EditorDrawReleaseQueue.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

namespace sw::editor
{
    EditorDrawReleaseQueue::EditorDrawReleaseQueue()
        : _listEntry{}
        , _mutex{}
        , _lastPublishedSequence{ 0 }
    {
    }

    EditorDrawReleaseQueue::~EditorDrawReleaseQueue() = default;

    void EditorDrawReleaseQueue::enqueue( RHIResourceReleaseDelegate releaseDelegate )
    {
        if ( releaseDelegate.isBound() == false )
            return;

        scoped_lock<mutex> lock{ _mutex };
        _listEntry.push( std::move( releaseDelegate ), _lastPublishedSequence + 1 );
    }

    void EditorDrawReleaseQueue::markSnapshotPublished( uint64 snapshotSequence )
    {
        scoped_lock<mutex> lock{ _mutex };
        _lastPublishedSequence = MathUtil::max( _lastPublishedSequence, snapshotSequence );
    }

    uint32 EditorDrawReleaseQueue::handOverToDevice( IRHIDevice& device, uint64 renderedSnapshotSequence )
    {
        if ( renderedSnapshotSequence == 0 )
            return 0;

        vector<RHIResourceReleaseDelegate> listReady;
        {
            unique_lock<mutex> lock{ _mutex };
            _listEntry.extractReadyReserving( lock, renderedSnapshotSequence, listReady );
        }

        for ( RHIResourceReleaseDelegate& releaseDelegate : listReady )
        {
            device.enqueueGPURelease( std::move( releaseDelegate ) );
        }
        return static_cast<uint32>( listReady.size() );
    }

    void EditorDrawReleaseQueue::flushAll()
    {
        RetireList<RHIResourceReleaseDelegate> listFlush;
        {
            scoped_lock<mutex> lock{ _mutex };
            listFlush.swap( _listEntry );
        }

        vector<RHIResourceReleaseDelegate> listReady;
        listFlush.takeAll( listReady );
        for ( const RHIResourceReleaseDelegate& releaseDelegate : listReady )
        {
            releaseDelegate();
        }
    }
} // namespace sw::editor
