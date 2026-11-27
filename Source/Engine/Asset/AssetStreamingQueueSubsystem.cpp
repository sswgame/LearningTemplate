#include "pch.h"

#include "Engine/Asset/AssetStreamingQueueSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/AsyncFileIOSubsystem.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Foundation/EngineSubsystemRegistration.h"
#include "Engine/Foundation/EngineSubsystems.h"

namespace sw
{
    AssetStreamingQueueSubsystem::AssetStreamingQueueSubsystem()
        : _mutex{}
        , _mapAssetResult{}
        , _uniqueActiveRequest{}
        , _uniqueActiveDataRequest{}
        , _mapInFlightCallback{}
        , _mapInFlightDataCallback{}
        , _nextRequestID{ 0 }
        , _mapRequestGeneration{}
        , _mapInFlightIO{}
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
        if ( engine::areEngineSubsystemsBound() == false )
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
        if ( engine::areEngineSubsystemsBound() == false )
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
            for ( auto& [path, handle] : _mapInFlightIO )
            {
                listIO.push_back( handle );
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
            _uniqueActiveRequest.clear();
            _uniqueActiveDataRequest.clear();
            _mapInFlightCallback.clear();
            _mapInFlightDataCallback.clear();
            _mapRequestGeneration.clear();
            _mapInFlightIO.clear();
            _listDetachedIO.clear();
            _bInitialized = SW_FALSE;
        }
        ScopedLock<mutex> completedLock{ _completedMutex };
        _listCompleted.clear();
    }

    StreamingRequest AssetStreamingQueueSubsystem::requestAsset( string_view assetPath, StreamingPriority priority, const OnStreamingCompleteDelegate& onComplete )
    {
        if ( assetPath.empty() )
            return StreamingRequest{};

        const string pathStr = string( assetPath );

        // 성공한 것만 여기서 끝낸다. 실패는 기록돼 있어도 아래로 흘려보내 다시 요청한다
        // (아직 쿠킹하지 않은 셰이더, 늦게 마운트되는 팩 — 한 번 실패한 경로가 영영 실패가 되지 않게).
        // 콜백은 락 밖에서 부른다(비동기 완료 `update` 와 같다). 락을 쥔 채 부르면 콜백이 이 큐에 다시 물을 때(`isLoaded` ·
        // `requestAsset`) 같은 뮤텍스에 재진입해 스레드가 스스로 멈춘다.
        bool             bAlreadyLoaded{ false };
        StreamingRequest request{ pathStr, 0 };
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        itResult = _mapAssetResult.find( pathStr );
            bAlreadyLoaded             = ( itResult != _mapAssetResult.end() && itResult->second );
            request._requestID         = ++_nextRequestID;
        }
        if ( bAlreadyLoaded )
        {
            if ( onComplete.isBound() )
                onComplete( pathStr, true );
            return request;
        }

        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _mutex };

        if ( _uniqueActiveRequest.find( pathStr ) != _uniqueActiveRequest.end() )
        {
            _mapInFlightCallback[pathStr].push_back( RequestCallback{ request._requestID, onComplete } );
            return request;
        }

        _uniqueActiveRequest.insert( pathStr );
        const uint64 generation = ++_mapRequestGeneration[pathStr];
        _mapInFlightCallback[pathStr].push_back( RequestCallback{ request._requestID, onComplete } );

        startRequestLocked( pathStr, generation, false, priority );
        return request;
    }

    StreamingRequest AssetStreamingQueueSubsystem::requestAssetData( string_view assetPath, StreamingPriority priority, const OnStreamingDataCompleteDelegate& onComplete )
    {
        if ( assetPath.empty() )
            return StreamingRequest{};

        const string     pathStr = string( assetPath );
        uint64           generation{ 0 };
        bool             bIssueRead{ false };
        StreamingRequest request{ pathStr, 0 };
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       lock{ _mutex };
            request._requestID = ++_nextRequestID;

            // 바이트를 읽는 요청에만 편승한다. 존재 확인 태스크(`requestAsset`)는 파일을 읽지
            // 않으므로, 거기 붙으면 `bSuccess = true` 에 빈 버퍼를 받는다. 그때는 세대를 올려
            // 그 태스크의 완료를 버리고 데이터 읽기를 새로 건다. `processAssetTask` 는 세대가
            // 어긋나면 콜백 표에 손대기 전에 돌아가므로, 먼저 등록된 존재 확인 콜백도 그대로 살아
            // 새 읽기의 완료에 함께 실린다.
            const bool bAlreadyFetchingData = _uniqueActiveDataRequest.find( pathStr ) != _uniqueActiveDataRequest.end();
            if ( bAlreadyFetchingData )
            {
                _mapInFlightDataCallback[pathStr].push_back( RequestDataCallback{ request._requestID, onComplete } );
                return request;
            }

            _uniqueActiveRequest.insert( pathStr );
            _uniqueActiveDataRequest.insert( pathStr );
            generation = ++_mapRequestGeneration[pathStr];
            _mapInFlightDataCallback[pathStr].push_back( RequestDataCallback{ request._requestID, onComplete } );

            if ( AssetLoadOperation::canLoadOnWorker() )
                bIssueRead = true;
            else
                startRequestLocked( pathStr, generation, true, priority );
        }

        // 찾기(낱개 파일의 존재 확인 — 검색 루트마다 파일 시스템 조회 한 번)는 부른 스레드가 아니라 워커에서 한다. 게임 스레드가 요청 천 개를 내면
        // 그 조회만 수백 ms 다. 찾은 뒤의 바이트 읽기는 비동기 IO 이므로 워커를 막지 않는다.
        if ( bIssueRead )
        {
            TaskHandle handle = engine::getSubsystem<TaskSubsystem>().emplaceTask(
                "AssetStreamingResolve",
                SW_DELEGATE_LAMBDA( TaskDelegate, [this, pathStr, generation, priority]()
            {
                issueDataRead( pathStr, generation, priority );
            } ) );
            handle.setPriority( toTaskPriority( priority ) );
            {
                const ScopedDeferredLog deferredLog;
                ScopedLock<mutex>       lock{ _mutex };
                engine::getSubsystem<TaskSubsystem>().addToStage( _taskStage, handle, "AssetStreaming" ); // 제출 전에 넣는다
            }
            handle.submit();
        }
        return request;
    }

    TaskFuture<bool> AssetStreamingQueueSubsystem::requestAssetFuture( string_view assetPath, StreamingPriority priority )
    {
        auto                   pPromise = sw::make_shared<TaskPromise<bool>>();
        const StreamingRequest request  = requestAsset(
            assetPath,
            priority,
            SW_DELEGATE_LAMBDA(
                OnStreamingCompleteDelegate,
                [pPromise]( string_view /*path*/, bool bSuccess )
        {
            pPromise->setValue( bSuccess );
        } ) );

        if ( request.isValid() == false )
            pPromise->setValue( false );
        return pPromise->getFuture();
    }

    TaskPriority AssetStreamingQueueSubsystem::toTaskPriority( StreamingPriority priority )
    {
        switch ( priority )
        {
            case StreamingPriority::Low:
            case StreamingPriority::Normal:
                return TaskPriority::Low;
            case StreamingPriority::High:
            case StreamingPriority::Immediate:
                return TaskPriority::Normal;
        }
        return TaskPriority::Low;
    }

    AsyncIOPriority AssetStreamingQueueSubsystem::toIOPriority( StreamingPriority priority )
    {
        switch ( priority )
        {
            case StreamingPriority::Low:
                return AsyncIOPriority::Low;
            case StreamingPriority::Normal:
                return AsyncIOPriority::Normal;
            case StreamingPriority::High:
                return AsyncIOPriority::High;
            case StreamingPriority::Immediate:
                return AsyncIOPriority::Critical;
        }
        return AsyncIOPriority::Normal;
    }

    void AssetStreamingQueueSubsystem::startRequestLocked( const string& pathStr, uint64 generation, bool bFetchData, StreamingPriority priority )
    {
        if ( AssetLoadOperation::canLoadOnWorker() )
        {
            TaskHandle handle = engine::getSubsystem<TaskSubsystem>().emplaceTask(
                "AssetStreamingTask",
                SW_DELEGATE_METHOD( TaskArgsDelegate, &AssetStreamingQueueSubsystem::processAssetTask, this ),
                MakeTaskArgs( pathStr, generation, bFetchData ),
                TaskThreadAffinity::Any );
            handle.setPriority( toTaskPriority( priority ) );
            engine::getSubsystem<TaskSubsystem>().addToStage( _taskStage, handle, "AssetStreaming" ); // 잠금을 쥔 자리다(`...Locked`) — 제출 전에 넣는다
            handle.submit();
            return;
        }

        // 엔진 서비스가 없거나(테스트 · 툴) 쿠킹 중이면 그 자리에서 끝낸다. 태스크가 끝났을 때와 같은 완료 절차다.
        vector<uint8> bytes;
        const bool    bSuccess = bFetchData ? AssetIO::readBinaryAsset( AssetID{ pathStr }, bytes ) : AssetIO::hasAsset( AssetID{ pathStr } );
        completeRequestLocked( pathStr, bSuccess, std::move( bytes ) );
    }

    void AssetStreamingQueueSubsystem::issueDataRead( const string& pathStr, uint64 generation, StreamingPriority priority )
    {
        // 찾기 태스크가 도는 사이 취소 · 다시 요청됐으면 걸지 않는다(취소가 이미 콜백을 실패로 돌려보냈다).
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        itGeneration = _mapRequestGeneration.find( pathStr );
            if ( itGeneration == _mapRequestGeneration.end() || itGeneration->second != generation )
                return;
        }
        const AsyncReadHandle handle = AssetIO::readBinaryAssetAsync( AssetID{ pathStr }, toIOPriority( priority ),
                                                                      SW_DELEGATE_LAMBDA( AssetReadCompleteDelegate, [this, pathStr, generation]( bool bSuccess, vector<uint8>& bytes )
        {
            onDataRead( pathStr, generation, bSuccess, bytes );
        } ) );

        ScopedLock<mutex> lock{ _mutex };
        const auto        itGeneration = _mapRequestGeneration.find( pathStr );
        const bool        bCurrent     = itGeneration != _mapRequestGeneration.end() && itGeneration->second == generation;
        if ( handle.isValid() == false )
        {
            // 어디에도 없다(낱개 파일 · 팩 모두). 읽기를 걸지 않았으니 여기서 실패로 끝낸다.
            if ( bCurrent && _uniqueActiveDataRequest.find( pathStr ) != _uniqueActiveDataRequest.end() )
                completeRequestLocked( pathStr, false, vector<uint8>{} );
            return;
        }
        // 이미 끝났으면(빠른 읽기 · 취소) 진행 표에 적지 않는다 — 완료가 진행 표를 먼저 지웠다. 그래도 완료 콜백이 이 큐를 부르므로
        // `shutdown` 이 기다리도록 떨어진 핸들로 든다.
        if ( bCurrent && _uniqueActiveDataRequest.find( pathStr ) != _uniqueActiveDataRequest.end() )
            _mapInFlightIO[pathStr] = handle;
        else
            retainDetachedIOLocked( handle );
    }

    void AssetStreamingQueueSubsystem::onDataRead( const string& pathStr, uint64 generation, bool bSuccess, vector<uint8>& bytes )
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        itGeneration = _mapRequestGeneration.find( pathStr );
        if ( itGeneration == _mapRequestGeneration.end() || itGeneration->second != generation )
            return;
        completeRequestLocked( pathStr, bSuccess, std::move( bytes ) );
    }

    void AssetStreamingQueueSubsystem::completeRequestLocked( const string& pathStr, bool bSuccess, vector<uint8>&& bytes )
    {
        _mapAssetResult[pathStr] = bSuccess;
        _uniqueActiveRequest.erase( pathStr );
        _uniqueActiveDataRequest.erase( pathStr );
        _mapInFlightIO.erase( pathStr );

        auto itCallbacks = _mapInFlightCallback.find( pathStr );
        if ( itCallbacks != _mapInFlightCallback.end() )
        {
            for ( const RequestCallback& pendingRequest : itCallbacks->second )
            {
                CompletedItem item{};
                item._requestID = pendingRequest._requestID;
                item._path      = pathStr;
                item._callback  = pendingRequest._callback;
                item._bSuccess  = bSuccess;
                pushCompleted( std::move( item ) );
            }
            _mapInFlightCallback.erase( itCallbacks );
        }

        auto itDataCallbacks = _mapInFlightDataCallback.find( pathStr );
        if ( itDataCallbacks != _mapInFlightDataCallback.end() )
        {
            const vector<RequestDataCallback>& listCallback = itDataCallbacks->second;
            for ( size_t index = 0; index < listCallback.size(); ++index )
            {
                CompletedItem item{};
                item._requestID    = listCallback[index]._requestID;
                item._path         = pathStr;
                item._dataCallback = listCallback[index]._callback;
                item._bSuccess     = bSuccess;
                // 마지막 콜백이 바이트를 옮겨 간다 — 64 KB 항목을 콜백마다 복사하지 않는다.
                if ( index + 1 == listCallback.size() )
                    item._bytes = std::move( bytes );
                else
                    item._bytes = bytes;
                pushCompleted( std::move( item ) );
            }
            _mapInFlightDataCallback.erase( itDataCallbacks );
        }
    }

    void AssetStreamingQueueSubsystem::pushCompleted( CompletedItem&& item )
    {
        ScopedLock<mutex> lock{ _completedMutex };
        _listCompleted.push_back( std::move( item ) );
    }

    void AssetStreamingQueueSubsystem::processAssetTask( const TaskArgs& args )
    {
        const string pathStr    = args.get<string>( 0 );
        const uint64 generation = args.get<uint64>( 1 );
        const bool   bFetchData = args.getCount() > 2 ? args.get<bool>( 2 ) : false;

        vector<uint8> bytes;
        bool          bSuccess = false;
        if ( bFetchData )
            bSuccess = AssetIO::readBinaryAsset( AssetID{ pathStr }, bytes );
        else
            bSuccess = AssetIO::hasAsset( AssetID{ pathStr } );

        ScopedLock<mutex> innerLock{ _mutex };

        const auto itGeneration = _mapRequestGeneration.find( pathStr );
        if ( itGeneration == _mapRequestGeneration.end() || itGeneration->second != generation )
            return;

        completeRequestLocked( pathStr, bSuccess, std::move( bytes ) );
    }

    void AssetStreamingQueueSubsystem::cancelRequest( const StreamingRequest& request )
    {
        if ( request.isValid() == false )
            return;
        AsyncReadHandle ioHandle;
        {
            ScopedLock<mutex> lock{ _mutex };
            // 이 요청자의 콜백만 거둬 실패로 한 번 부른다. 같은 경로의 다른 요청자는 그대로 읽기 결과를 받는다.
            bool       bRemoved    = false;
            bool       bOthersLeft = false;
            const auto itCallbacks = _mapInFlightCallback.find( request._path );
            if ( itCallbacks != _mapInFlightCallback.end() )
            {
                vector<RequestCallback>& listPendingRequest = itCallbacks->second;
                for ( size_t index = 0; index < listPendingRequest.size(); )
                {
                    if ( listPendingRequest[index]._requestID != request._requestID )
                    {
                        ++index;
                        continue;
                    }
                    CompletedItem item{};
                    item._requestID = request._requestID;
                    item._path      = request._path;
                    item._callback  = listPendingRequest[index]._callback;
                    item._bSuccess  = false;
                    pushCompleted( std::move( item ) );
                    listPendingRequest.erase( listPendingRequest.begin() + static_cast<ptrdiff_t>( index ) );
                    bRemoved = true;
                }
                bOthersLeft = listPendingRequest.empty() == false;
            }
            const auto itDataCallbacks = _mapInFlightDataCallback.find( request._path );
            if ( itDataCallbacks != _mapInFlightDataCallback.end() )
            {
                vector<RequestDataCallback>& listPendingRequest = itDataCallbacks->second;
                for ( size_t index = 0; index < listPendingRequest.size(); )
                {
                    if ( listPendingRequest[index]._requestID != request._requestID )
                    {
                        ++index;
                        continue;
                    }
                    CompletedItem item{};
                    item._requestID    = request._requestID;
                    item._path         = request._path;
                    item._dataCallback = listPendingRequest[index]._callback;
                    item._bSuccess     = false;
                    pushCompleted( std::move( item ) );
                    listPendingRequest.erase( listPendingRequest.begin() + static_cast<ptrdiff_t>( index ) );
                    bRemoved = true;
                }
                bOthersLeft = bOthersLeft || listPendingRequest.empty() == false;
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
            if ( bRemoved && bOthersLeft == false )
                cancelPathLocked( request._path, ioHandle );
        }

        // 아직 OS 에 넘기지 않은 읽기는 큐에서 빠지고, 걸린 읽기는 결과를 버린다(세대가 올라 완료는 무시된다). 잠금 밖이다 — 취소의 완료가 이 스레드에서
        // 바로 올 수 있다.
        if ( ioHandle.isValid() )
            (void)ioHandle.cancel();
    }

    void AssetStreamingQueueSubsystem::cancelPathLocked( const string& pathStr, AsyncReadHandle& outIOHandle )
    {
        _uniqueActiveRequest.erase( pathStr );
        _uniqueActiveDataRequest.erase( pathStr );
        _mapInFlightCallback.erase( pathStr );
        _mapInFlightDataCallback.erase( pathStr );
        const auto itIO = _mapInFlightIO.find( pathStr );
        if ( itIO != _mapInFlightIO.end() )
        {
            outIOHandle = itIO->second;
            _mapInFlightIO.erase( itIO );
        }
        ++_mapRequestGeneration[pathStr];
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
        _mapAssetResult.clear();
    }

    bool AssetStreamingQueueSubsystem::isStreaming( string_view assetPath ) const
    {
        const string      pathStr = string( assetPath );
        ScopedLock<mutex> lock{ _mutex };
        return _uniqueActiveRequest.find( pathStr ) != _uniqueActiveRequest.end();
    }

    bool AssetStreamingQueueSubsystem::isLoaded( string_view assetPath ) const
    {
        const string      pathStr = string( assetPath );
        ScopedLock<mutex> lock{ _mutex };
        const auto        itResult = _mapAssetResult.find( pathStr );
        return itResult != _mapAssetResult.end() && itResult->second;
    }

    size_t AssetStreamingQueueSubsystem::getPendingCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _uniqueActiveRequest.size();
    }

    size_t AssetStreamingQueueSubsystem::getCompletedCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _mapAssetResult.size();
    }

    void AssetStreamingQueueSubsystem::update( size_t maxCompletionsPerFrame )
    {
        // 한 번에 꺼내 잠금 밖에서 부른다 — 콜백이 다시 요청을 넣어도(같은 잠금) 막히지 않는다.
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
                item._callback( item._path, item._bSuccess );
            if ( item._dataCallback.isBound() )
                item._dataCallback( item._path, item._bSuccess, item._bytes );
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
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( AssetStreamingQueueSubsystem, HostOnly, Process, Startup, (), SW_ENGINE_DEFAULT_FACTORY( AssetStreamingQueueSubsystem ) );
} // namespace sw
