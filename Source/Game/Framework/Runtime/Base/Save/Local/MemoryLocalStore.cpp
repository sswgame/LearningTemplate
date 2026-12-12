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

    uint64 MemoryLocalStore::submitRead( string_view slot, LocalStoreSeal seal )
    {
        LocalStoreRequest request;
        request._slot         = string( slot );
        request._params._seal = seal;
        request._operation    = LocalStoreOperation::Read;
        return executeRequest( request );
    }

    uint64 MemoryLocalStore::submitWrite( string_view slot, vector<uint8> bytes, const LocalStoreWriteParams& params )
    {
        LocalStoreRequest request;
        request._bytes     = std::move( bytes );
        request._slot      = string( slot );
        request._params    = params;
        request._operation = LocalStoreOperation::Write;
        return executeRequest( request );
    }

    uint64 MemoryLocalStore::submitErase( string_view slot )
    {
        LocalStoreRequest request;
        request._slot      = string( slot );
        request._operation = LocalStoreOperation::Erase;
        return executeRequest( request );
    }

    uint64 MemoryLocalStore::submitList( string_view groupPrefix )
    {
        LocalStoreRequest request;
        request._slot      = string( groupPrefix );
        request._operation = LocalStoreOperation::List;
        return executeRequest( request );
    }

    int32 MemoryLocalStore::pollCompletions( vector<LocalStoreCompletion>& outListCompletion )
    {
        const int32 completionCount = static_cast<int32>( _completionBuffer.getCount() );
        _completionBuffer.moveAllTo( outListCompletion );
        return completionCount;
    }

    void MemoryLocalStore::waitForCompletion( Duration timeout )
    {
        (void)timeout; // 요청을 맡는 자리에서 실행한다 — 완료는 이미 쌓여 있어 기다릴 것이 없다
    }

    void MemoryLocalStore::shutdown()
    {
        _bShutdown = SW_TRUE;
    }

    uint64 MemoryLocalStore::executeRequest( LocalStoreRequest& request )
    {
        request._requestID = _requestIDAllocator.allocate();
        if ( _bShutdown == SW_TRUE )
            _completionBuffer.push( LocalStoreRequest::makeCompletion( request, LocalStoreResult::IOError ) );
        else
            _completionBuffer.push( LocalStoreRequest::execute( request, *_pDatabase, _sealContext ) );
        return request._requestID;
    }
} // namespace sw
