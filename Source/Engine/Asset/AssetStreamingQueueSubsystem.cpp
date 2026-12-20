#include "pch.h"

#include "Engine/Asset/AssetStreamingQueueSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetIO.h"

#include "Foundation/File/AsyncFileIOSubsystem.h"

namespace sw
{
    AssetStreamingQueueSubsystem::AssetStreamingQueueSubsystem()
        : _mutex{}
        , _mapPath{}
        , _mapActivePath{}
        , _requestIDAllocator{}
        , _lastGeneration{ 0 }
        , _listDetachedIO{}
        , _completedMutex{}
        , _listCompleted{}
        , _bInitialized{ SW_FALSE }
    {
    }

    AssetStreamingQueueSubsystem::~AssetStreamingQueueSubsystem()
    {
        shutdown();
    }

    void AssetStreamingQueueSubsystem::initialize()
    {
        ScopedLock<mutex> lock{ _mutex };
        _bInitialized = SW_TRUE;
    }

    void AssetStreamingQueueSubsystem::waitForOwnTasks( const string_view owner )
    {
        if ( engine::isEveryEngineSubsystemBound() == false )
            return; // 태스크는 엔진 서비스가 묶여 있을 때만 낸다
        TaskStageHandle stage;
        {
            ScopedLock<mutex> lock{ _mutex };
            stage = _taskStage;
        }
        engine::getSubsystem<TaskSubsystem>().waitStage( stage, owner );
    }

    uint32 AssetStreamingQueueSubsystem::getOwnTaskPendingCount() const
    {
        if ( engine::isEveryEngineSubsystemBound() == false )
            return 0;
        TaskStageHandle stage;
        {
            ScopedLock<mutex> lock{ _mutex };
            stage = _taskStage;
        }
        return engine::getSubsystem<TaskSubsystem>().getStagePendingCount( stage );
    }

    void AssetStreamingQueueSubsystem::shutdown()
    {
        // 순서: 찾기 태스크가 읽기를 다 걸게 둔다 → 걸린 바이트 읽기를 멈추고 완료(태스크 워커가 이 큐를 부른다)까지 기다린다. 핸들은 잠금 밖에서
        // 다룬다 — 취소의 완료가 이 스레드에서 바로 올 수 있고, 그 완료가 `_mutex` 를 잡는다.
        waitForOwnTasks( "AssetStreamingQueueSubsystem::shutdown" ); // 오래 걸리면 남은 태스크 이름이 주기적으로 오류로 남는다
        vector<AsyncReadHandle> listIO;
        {
            ScopedLock<mutex> lock{ _mutex };
            for ( auto& [path, state] : _mapPath )
            {
                if ( state._io.isValid() )
                    listIO.push_back( state._io );
            }
            listIO.insert( listIO.end(), _listDetachedIO.begin(), _listDetachedIO.end() );
        }
        for ( const AsyncReadHandle& handle : listIO )
        {
            (void)handle.cancel();
        }
        for ( const AsyncReadHandle& handle : listIO )
        {
            handle.wait();
        }

        waitForOwnTasks( "AssetStreamingQueueSubsystem::shutdown" );

        {
            ScopedLock<mutex> lock{ _mutex };
            // 끝난 결과는 남긴다(`isLoaded`). 진행 상태만 비운다 — 세대를 올려 아직 오지 않은 완료를 버린다.
            for ( auto& [path, state] : _mapPath )
            {
                state._bActive = false;
                state._listCallback.clear();
                state._io         = AsyncReadHandle{};
                state._generation = ++_lastGeneration;
            }
            _mapActivePath.clear();
            _listDetachedIO.clear();
            _bInitialized = SW_FALSE;
        }
        ScopedLock<mutex> completedLock{ _completedMutex };
        _listCompleted.clear();
    }

    StreamingRequest AssetStreamingQueueSubsystem::requestAssetData( string_view assetPath, Priority priority, OnStreamingDataCompleteDelegate onComplete )
    {
        if ( assetPath.empty() )
            return StreamingRequest{};

        const string     pathString = string( assetPath );
        uint64           generation{ 0 };
        bool             bIssueRead{ false };
        StreamingRequest request{ pathString, 0 };
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       lock{ _mutex };
            request._requestID = _requestIDAllocator.allocate();

            // 같은 경로를 읽는 중이면 그 읽기에 편승한다(읽기는 하나, 요청자는 따로).
            PathState& state = _mapPath[pathString];
            state._listCallback.push_back( RequestCallback{ request._requestID, std::move( onComplete ) } );
            if ( state._bActive )
                return request;

            state._bActive             = true;
            state._generation          = ++_lastGeneration;
            state._priority            = priority;
            generation                 = state._generation;
            _mapActivePath[generation] = pathString;
            if ( AssetLoadOperation::canLoadOnWorker() )
                bIssueRead = true;
            else
                completeOnCallingThreadLocked( pathString );
        }

        // 찾기(낱개 파일의 존재 확인 — 검색 루트마다 파일 시스템 조회 한 번)는 부른 스레드가 아니라 워커에서 한다. 게임 스레드가 요청 천 개를 내면
        // 그 조회만 수백 ms 다. 찾은 뒤의 바이트 읽기는 비동기 IO 이므로 워커를 막지 않는다.
        if ( bIssueRead )
        {
            // 캡처는 포인터 + 세대다. 경로 · 우선순위는 세대로 칸(`_mapActivePath` · `PathState`)에서 읽는다.
            TaskHandle handle = engine::getSubsystem<TaskSubsystem>().emplaceTask( "AssetStreamingResolve", SW_DELEGATE_LAMBDA( TaskDelegate, [this, generation]()
            { issueDataRead( generation ); } ) );
            handle.setPriority( AsyncFileIOSubsystem::toTaskPriority( priority ) );
            {
                const ScopedDeferredLog deferredLog;
                ScopedLock<mutex>       lock{ _mutex };
                engine::getSubsystem<TaskSubsystem>().addToStage( _taskStage, handle, "AssetStreaming" ); // 제출 전에 넣는다
            }
            handle.submit();
        }
        return request;
    }

    void AssetStreamingQueueSubsystem::completeOnCallingThreadLocked( const string& pathString )
    {
        // 엔진 서비스가 없거나(테스트 · 툴) 쿠킹 중이면 그 자리에서 읽어 끝낸다. 비동기 읽기가 끝났을 때와 같은 완료 절차다.
        vector<uint8> bytes;
        const bool    bSuccess = AssetIO::readBinaryAsset( AssetID{ pathString }, ByteRange::whole(), bytes );
        completeRequestLocked( pathString, bSuccess, std::move( bytes ) );
    }

    AssetStreamingQueueSubsystem::PathState* AssetStreamingQueueSubsystem::findActivePathStateLocked( const string& pathString, uint64 generation )
    {
        const auto itState = _mapPath.find( pathString );
        if ( itState == _mapPath.end() )
            return nullptr;
        PathState& state = itState->second;
        return ( state._bActive && state._generation == generation ) ? &state : nullptr;
    }

    void AssetStreamingQueueSubsystem::issueDataRead( uint64 generation )
    {
        // 찾기 태스크가 도는 사이 취소 · 다시 요청됐으면 걸지 않는다(취소가 이미 콜백을 실패로 돌려보냈다).
        Priority priority{ Priority::Normal };
        string   pathString;
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        itActive = _mapActivePath.find( generation );
            if ( itActive == _mapActivePath.end() )
                return;
            pathString                     = itActive->second;
            const PathState* const pActive = findActivePathStateLocked( pathString, generation );
            if ( pActive == nullptr )
                return;
            priority = pActive->_priority;
        }
        const AsyncReadHandle handle = AssetIO::readBinaryAssetAsync( AssetID{ pathString }, ByteRange::whole(), priority,
                                                                      SW_DELEGATE_LAMBDA( AssetReadCompleteDelegate, [this, generation]( bool bSuccess, vector<uint8>& bytes )
        { onDataRead( generation, bSuccess, bytes ); } ) );

        ScopedLock<mutex> lock{ _mutex };
        PathState* const  pState = findActivePathStateLocked( pathString, generation );
        if ( handle.isValid() == false )
        {
            // 어디에도 없다(낱개 파일 · 팩 모두). 읽기를 걸지 않았으니 여기서 실패로 끝낸다.
            if ( pState != nullptr )
                completeRequestLocked( pathString, false, vector<uint8>{} );
            return;
        }
        // 이미 끝났으면(빠른 읽기 · 취소) 칸에 적지 않는다 — 완료가 진행 상태를 먼저 지웠다. 그래도 완료 콜백이 이 큐를 부르므로
        // `shutdown` 이 기다리도록 떨어진 핸들로 든다.
        if ( pState != nullptr )
            pState->_io = handle;
        else
            retainDetachedIOLocked( handle );
    }

    void AssetStreamingQueueSubsystem::onDataRead( uint64 generation, bool bSuccess, vector<uint8>& bytes )
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        itActive = _mapActivePath.find( generation );
        if ( itActive == _mapActivePath.end() )
            return;
        const string pathString = itActive->second; // 완료가 세대 칸을 지운다 — 사본으로 넘긴다
        if ( findActivePathStateLocked( pathString, generation ) == nullptr )
            return;
        completeRequestLocked( pathString, bSuccess, std::move( bytes ) );
    }

    void AssetStreamingQueueSubsystem::completeRequestLocked( const string& pathString, bool bSuccess, vector<uint8>&& bytes )
    {
        PathState& state = _mapPath[pathString];
        _mapActivePath.erase( state._generation );
        state._bActive    = false;
        state._bHasResult = true;
        state._bSucceeded = bSuccess;
        state._io         = AsyncReadHandle{};

        vector<RequestCallback> listCallback = std::move( state._listCallback );
        state._listCallback.clear();
        // 콜백은 옮긴다 — 복사하면 완료마다 델리게이트 복사가 한 번 더 든다.
        const auto pushData = [&]( RequestCallback& callback, vector<uint8>&& itemBytes )
        {
            CompletedItem item{};
            item._requestID = callback._requestID;
            item._path      = pathString;
            item._callback  = std::move( callback._callback );
            item._bSuccess  = bSuccess;
            item._bytes     = std::move( itemBytes );
            pushCompleted( std::move( item ) );
        };
        // 마지막 콜백만 바이트를 옮겨 간다. 64 KB 항목을 콜백마다 복사하지 않는다.
        for ( size_t index = 0; index + 1 < listCallback.size(); ++index )
        {
            pushData( listCallback[index], vector<uint8>( bytes ) );
        }
        if ( listCallback.empty() == false )
            pushData( listCallback.back(), std::move( bytes ) );
    }

    void AssetStreamingQueueSubsystem::pushCompleted( CompletedItem&& item )
    {
        ScopedLock<mutex> lock{ _completedMutex };
        _listCompleted.push_back( std::move( item ) );
    }

    void AssetStreamingQueueSubsystem::cancelRequest( const StreamingRequest& request )
    {
        if ( request.isValid() == false )
            return;
        AsyncReadHandle ioHandle;
        {
            ScopedLock<mutex> lock{ _mutex };
            // 이 요청자의 콜백만 거둬 실패로 한 번 부른다. 같은 경로의 다른 요청자는 그대로 읽기 결과를 받는다.
            bool       bRemoved = false;
            const auto itState  = _mapPath.find( request._path );
            if ( itState != _mapPath.end() )
            {
                vector<RequestCallback>& listPendingRequest = itState->second._listCallback;
                for ( RequestCallback& pending : listPendingRequest )
                {
                    if ( pending._requestID != request._requestID )
                        continue;
                    CompletedItem item{};
                    item._requestID = request._requestID;
                    item._path      = request._path;
                    item._callback  = std::move( pending._callback ); // 바로 아래에서 이 칸을 지운다
                    item._bSuccess  = false;
                    pushCompleted( std::move( item ) );
                }
                bRemoved = VectorUtil::removeIf( listPendingRequest, [&request]( const RequestCallback& pending )
                { return pending._requestID == request._requestID; } ) > 0;
            }

            // 이미 끝나 `update` 를 기다리는 이 요청자의 완료도 실패로 바꾼다 — 취소가 돌아온 뒤 이 요청자에게 성공이 오지 않는다는 것이 계약이다.
            {
                ScopedLock<mutex> completedLock{ _completedMutex };
                for ( CompletedItem& item : _listCompleted )
                {
                    if ( item._requestID != request._requestID )
                        continue;
                    item._bSuccess = false;
                    item._bytes.clear();
                }
            }

            // 마지막 요청자였으면 읽기 자체를 거둔다.
            if ( bRemoved && itState->second._listCallback.empty() )
                cancelPathLocked( itState->second, ioHandle );
        }

        // 아직 OS 에 넘기지 않은 읽기는 큐에서 빠지고, 걸린 읽기는 결과를 버린다(세대가 올라 완료는 무시된다). 잠금 밖이다 — 취소의 완료가 이 스레드에서
        // 바로 올 수 있다.
        if ( ioHandle.isValid() )
            (void)ioHandle.cancel();
    }

    void AssetStreamingQueueSubsystem::cancelPathLocked( PathState& state, AsyncReadHandle& outIOHandle )
    {
        _mapActivePath.erase( state._generation );
        state._bActive = false;
        state._listCallback.clear();
        outIOHandle       = state._io;
        state._io         = AsyncReadHandle{};
        state._generation = ++_lastGeneration;
        if ( outIOHandle.isValid() )
            retainDetachedIOLocked( outIOHandle );
    }

    void AssetStreamingQueueSubsystem::retainDetachedIOLocked( const AsyncReadHandle& handle )
    {
        // 끝난 것은 버리고 남은 것만 든다 — 취소가 잦아도 목록이 자라지 않는다.
        VectorUtil::removeIf( _listDetachedIO, []( const AsyncReadHandle& detached )
        { return detached.isDone(); } );
        _listDetachedIO.push_back( handle );
    }

    void AssetStreamingQueueSubsystem::clearCompletionRecord()
    {
        ScopedLock<mutex> lock{ _mutex };
        // 진행 중인 칸은 남긴다(그 읽기가 끝나면 결과를 다시 적는다). 세대는 큐 전체에서 늘어 지운 칸의 늦은 완료가 새 칸과 맞지 않는다.
        for ( auto itState = _mapPath.begin(); itState != _mapPath.end(); )
        {
            itState->second._bHasResult = false;
            itState                     = itState->second._bActive ? std::next( itState ) : _mapPath.erase( itState );
        }
    }

    bool AssetStreamingQueueSubsystem::isStreaming( string_view assetPath ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        itState = ContainerUtil::find( _mapPath, assetPath );
        return itState != _mapPath.end() && itState->second._bActive;
    }

    bool AssetStreamingQueueSubsystem::isLoaded( string_view assetPath ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        itState = ContainerUtil::find( _mapPath, assetPath );
        return itState != _mapPath.end() && itState->second._bHasResult && itState->second._bSucceeded;
    }

    size_t AssetStreamingQueueSubsystem::getPendingCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        size_t            count = 0;
        for ( const auto& [path, state] : _mapPath )
        {
            count += state._bActive ? 1 : 0;
        }
        return count;
    }

    size_t AssetStreamingQueueSubsystem::getCompletedCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        size_t            count = 0;
        for ( const auto& [path, state] : _mapPath )
        {
            count += state._bHasResult ? 1 : 0;
        }
        return count;
    }

    void AssetStreamingQueueSubsystem::update( const FrameCountLimit maxCompletions )
    {
        // 한 번에 꺼내 잠금 밖에서 부른다 — 콜백이 다시 요청을 넣어도(같은 잠금) 막히지 않는다.
        const size_t          maxCompletionsPerFrame = maxCompletions.isUnlimited() ? SIZE_MAX : maxCompletions.getMaxCount();
        vector<CompletedItem> listReady;
        {
            ScopedLock<mutex> lock{ _completedMutex };
            const size_t      readyCount = _listCompleted.size() < maxCompletionsPerFrame ? _listCompleted.size() : maxCompletionsPerFrame;
            listReady.reserve( readyCount );
            for ( size_t index = 0; index < readyCount; ++index )
            {
                listReady.push_back( std::move( _listCompleted.front() ) );
                _listCompleted.pop_front();
            }
        }
        for ( CompletedItem& item : listReady )
        {
            if ( item._callback.isBound() )
                item._callback( item._path, item._bSuccess, item._bytes );
        }
    }
} // namespace sw

namespace sw
{
    SubsystemInitResult AssetStreamingQueueSubsystem::initializeSubsystem()
    {
        initialize();
        return SubsystemInitResult::Succeeded;
    }

    span<const utf8* const> AssetStreamingQueueSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { AsyncFileIOSubsystem::kSubsystemName, TaskSubsystem::kSubsystemName };
        return kArrDependency;
    }
} // namespace sw

namespace sw
{
    // 스트리밍 큐의 소멸자는 태스크를 기다리므로 Task 보다 먼저 놓는다(그 의존은 `getSubsystemDependencies` 가 선언한다).
    SW_ENGINE_SUBSYSTEM_SLOT( AssetStreamingQueueSubsystem );
    SW_ENGINE_SUBSYSTEM( AssetStreamingQueueSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
