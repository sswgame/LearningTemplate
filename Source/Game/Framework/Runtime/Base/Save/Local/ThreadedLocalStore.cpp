#include "pch.h"

#include "Game/Framework/Runtime/Base/Save/Local/ThreadedLocalStore.h"

#include "Game/Framework/Runtime/Base/GameFrameworkThreadAccess.h"
#include "Game/Framework/Runtime/Base/Save/Local/ILocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/Local/LocalSealContext.h"

namespace sw
{
    ThreadedLocalStore::ThreadedLocalStore( unique_ptr<ILocalStoreBackend> storage, const LocalSealContext& sealContext )
        : _listCompletion{}
        , _sealContext{ sealContext }
        , _storage{ std::move( storage ) }
        , _worker{}
        , _mutex{}
        , _completionReady{}
        , _requestIDAllocator{}
        , _pendingCount{ 0 }
    {
        _worker.start( GameFrameworkThreadAccess::getKey(), "LocalStore", SW_DELEGATE_METHOD( DedicatedWorker<LocalStoreRequest>::ProcessDelegate, &ThreadedLocalStore::processRequest, this ) );
    }

    ThreadedLocalStore::~ThreadedLocalStore()
    {
        shutdown();
    }

    int32 ThreadedLocalStore::pollCompletions( vector<LocalStoreCompletion>& outListCompletion )
    {
        vector<LocalStoreCompletion> listCompletion;
        {
            scoped_lock<mutex> lock{ _mutex };
            listCompletion.swap( _listCompletion );
            _pendingCount -= static_cast<int32>( listCompletion.size() );
        }
        for ( LocalStoreCompletion& completion : listCompletion )
        {
            outListCompletion.push_back( std::move( completion ) );
        }
        return static_cast<int32>( listCompletion.size() );
    }

    int32 ThreadedLocalStore::getPendingCount() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _pendingCount;
    }

    void ThreadedLocalStore::waitForCompletion( Duration timeout )
    {
        unique_lock<mutex> lock{ _mutex };
        (void)_completionReady.wait_for( lock, timeout.toWaitChrono(), [this]() SW_REQUIRES_LOCK( _mutex )
        { return _listCompletion.empty() == false || _pendingCount == 0; } );
    }

    void ThreadedLocalStore::shutdown()
    {
        _worker.stop();
    }

    // NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): `DedicatedWorker::submit` 이 왼값 참조로 받아 옮겨 간다(거절하면 옮기지 않는다는 약속을 그 형식이 진다)
    uint64 ThreadedLocalStore::submit( LocalStoreRequest&& request )
    {
        uint64 requestID = 0;
        {
            scoped_lock<mutex> lock{ _mutex };
            requestID          = _requestIDAllocator.allocate();
            request._requestID = requestID;
            ++_pendingCount;
        }
        if ( _worker.submit( request ) == false )
        {
            // 종료한 뒤에 들어온 요청이다. 실행하지 않고 실패로 끝낸다(거절된 request 는 그대로 남는다).
            {
                scoped_lock<mutex> lock{ _mutex };
                _listCompletion.push_back( LocalStoreRequest::makeCompletion( request, LocalStoreResult::IOError ) );
            }
            _completionReady.notify_all();
        }
        return requestID;
    }

    void ThreadedLocalStore::processRequest( LocalStoreRequest& request, bool bStopping )
    {
        // 종료하는 중에도 쓰기 · 지우기는 끝까지 한다(종료 때 세이브를 잃지 않는다) — 읽기 · 나열은 받을 사람이 없다.
        const bool           bDropped   = bStopping && ( request._operation == LocalStoreOperation::Read || request._operation == LocalStoreOperation::List );
        LocalStoreCompletion completion = bDropped ? LocalStoreRequest::makeCompletion( request, LocalStoreResult::IOError )
                                                   : LocalStoreRequest::execute( request, *_storage, _sealContext );
        {
            scoped_lock<mutex> lock{ _mutex };
            _listCompletion.push_back( std::move( completion ) );
        }
        _completionReady.notify_all(); // 완료를 기다리는 `waitForCompletion` 을 깨운다
    }
} // namespace sw
