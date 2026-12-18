#include "pch.h"

#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStore.h"

#include "Game/Framework/Runtime/Base/Save/Local/ILocalStore.h"
#include "Game/Framework/Runtime/Base/Save/Local/ILocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/Local/LocalSealContext.h"
#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"

namespace sw
{
    MemoryLocalStore::MemoryLocalStore( MemoryLocalStoreBackend* pDatabase, const LocalSealContext& sealContext )
        : _completionBuffer{}
        , _sealContext{ sealContext }
        , _pDatabase{ pDatabase }
        , _requestIDAllocator{}
        , _bShutdown{ SW_FALSE }
    {
    }

    int32 MemoryLocalStore::pollCompletions( vector<LocalStoreCompletion>& outListCompletion )
    {
        return static_cast<int32>( _completionBuffer.moveAllTo( outListCompletion ) );
    }

    void MemoryLocalStore::waitForCompletion( Duration timeout )
    {
        (void)timeout; // 요청을 맡는 자리에서 실행한다 — 완료는 이미 쌓여 있어 기다릴 것이 없다
    }

    void MemoryLocalStore::shutdown()
    {
        _bShutdown = SW_TRUE;
    }

    uint64 MemoryLocalStore::submit( LocalStoreRequest&& request )
    {
        request._requestID = _requestIDAllocator.allocate();
        if ( _bShutdown == SW_TRUE )
            _completionBuffer.push( LocalStoreRequest::makeCompletion( request, LocalStoreResult::IOError ) );
        else
            _completionBuffer.push( LocalStoreRequest::execute( request, *_pDatabase, _sealContext ) );
        return request._requestID;
    }
} // namespace sw
