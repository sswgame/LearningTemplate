/**
 * @file ImmediateLocalStore.h
 * @brief 테스트 전용 로컬 저장 프런트입니다. 요청을 맡는 자리에서 바로 실행하고 완료는 `pollCompletions` 까지 쌓습니다(스레드 없음).
 * @details 데이터는 빌려 온 `MemoryLocalStoreBackend` 가 든다. 프런트를 없애고 새 프런트를 같은 데이터에 붙이면 "다시 켠 게임" 이다.
 *          운영 코드는 전용 스레드 프런트(`ThreadedLocalStore`) 하나만 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Event/EventBuffer.h"

#include "Game/Framework/Runtime/Base/Save/Local/ILocalStore.h"
#include "Game/Framework/Runtime/Base/Save/Local/ILocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/Local/LocalSealContext.h"
#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"

namespace sw::test
{
    /** @brief 요청을 그 자리에서 실행하는 테스트용 프런트입니다. @p pDatabase 와 봉인 인터페이스는 빌려 쓰므로 프런트보다 오래 살아야 합니다. */
    class ImmediateLocalStore final : public ILocalStore
    {
    public:
        ImmediateLocalStore( MemoryLocalStoreBackend* pDatabase, const LocalSealContext& sealContext )
            : _completionBuffer{}
            , _sealContext{ sealContext }
            , _pDatabase{ pDatabase }
            , _requestIDAllocator{}
            , _bShutdown{ SW_FALSE }
        {
        }

        int32 pollCompletions( vector<LocalStoreCompletion>& outListCompletion ) override { return static_cast<int32>( _completionBuffer.moveAllTo( outListCompletion ) ); }
        int32 getPendingCount() const override { return static_cast<int32>( _completionBuffer.getCount() ); }
        void  waitForCompletion( Duration /*timeout*/ ) override {} // 완료는 맡길 때 이미 쌓여 있어 기다릴 것이 없다
        void  shutdown() override { _bShutdown = SW_TRUE; }

    protected:
        uint64 submit( LocalStoreRequest&& request ) override
        {
            request._requestID = _requestIDAllocator.allocate();
            if ( _bShutdown == SW_TRUE )
                _completionBuffer.push( LocalStoreRequest::makeCompletion( request, LocalStoreResult::IOError ) );
            else
                _completionBuffer.push( LocalStoreRequest::execute( request, *_pDatabase, _sealContext ) );
            return request._requestID;
        }

    private:
        EventBuffer<LocalStoreCompletion> _completionBuffer; ///< 끝난 요청 — `pollCompletions` 가 가져간다
        LocalSealContext                  _sealContext;
        MemoryLocalStoreBackend*          _pDatabase;
        IDAllocator<uint64>               _requestIDAllocator;
        uint8                             _bShutdown;
    };
} // namespace sw::test
