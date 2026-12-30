#include "pch.h"

#include "Game/Framework/Runtime/Base/Save/Local/ILocalStoreBackend.h"

#include "Core/Container/EnumArray.h"

#include "Game/Framework/Runtime/Base/Save/Local/LocalSealContext.h"

namespace sw
{
    namespace
    {
        struct LocalStoreOperationRow
        {
            bool ( *_isValid )( const LocalStoreRequest& request );
            void ( *_run )( LocalStoreRequest& request, ILocalStoreBackend& storage, const LocalSealContext& sealContext, LocalStoreCompletion& outCompletion );
        };

        struct LocalStoreOperationOps
        {
            /** @brief 요청 종류 하나의 거절 조건(`isValid`)과 실행(`run`, 거절 조건을 지난 요청만 받는다)입니다. 종류를 더하면 아래에 특수화 하나를 더한다. */
            template <LocalStoreOperation kOperation>
            struct Of;

            static bool isValidSlot( const LocalStoreRequest& request ) { return ILocalStore::isValidSlotName( request._slot ); }
        };

        template <>
        struct LocalStoreOperationOps::Of<LocalStoreOperation::Read> : LocalStoreOperationOps
        {
            static bool isValid( const LocalStoreRequest& request ) { return isValidSlot( request ); }

            static void run( LocalStoreRequest& request, ILocalStoreBackend& storage, const LocalSealContext& sealContext, LocalStoreCompletion& outCompletion )
            {
                vector<uint8> envelopeBytes;
                outCompletion._result = storage.readSlot( request._slot, envelopeBytes );
                if ( outCompletion._result == LocalStoreResult::Ok )
                {
                    outCompletion._result = LocalSealContext::open( sealContext, request._params._seal, envelopeBytes.data(), envelopeBytes.size(), outCompletion._bytes,
                                                                    outCompletion._formatVersion );
                }
                // 봉인 슬롯은 직전 세대로 돌아가지 않는다. 지금 파일을 일부러 깨면 앞서 봉인한 옛 내용으로 되감을 수 있기 때문이다.
                if ( outCompletion._result == LocalStoreResult::Corrupt && request._params._seal == LocalStoreSeal::None )
                {
                    // 지금 봉투가 깨졌다(장치 결함 · 밖에서 고친 파일) — 바닥이 남긴 직전 세대로 돌아간다. 그것도 지면 Corrupt 그대로다.
                    vector<uint8> previousBytes;
                    vector<uint8> previousBody;
                    uint32        previousVersion = 0;
                    const bool    bRecovered      = storage.readPreviousSlot( request._slot, previousBytes ) == LocalStoreResult::Ok &&
                                                    LocalSealContext::open( sealContext, LocalStoreSeal::None, previousBytes.data(), previousBytes.size(), previousBody, previousVersion ) ==
                                                        LocalStoreResult::Ok;
                    if ( bRecovered )
                    {
                        SW_LOG_WARNING_ID( "LocalStore.ReadPreviousGeneration", "Local store slot '%#' is corrupt - read its previous generation instead (the last write is lost)",
                                           request._slot.c_str() );
                        outCompletion._result        = LocalStoreResult::Ok;
                        outCompletion._bytes         = std::move( previousBody );
                        outCompletion._formatVersion = previousVersion;
                    }
                }
            }
        };

        template <>
        struct LocalStoreOperationOps::Of<LocalStoreOperation::Write> : LocalStoreOperationOps
        {
            static bool isValid( const LocalStoreRequest& request ) { return isValidSlot( request ) && static_cast<int64>( request._bytes.size() ) <= ILocalStore::kMaxSlotSize; }

            static void run( LocalStoreRequest& request, ILocalStoreBackend& storage, const LocalSealContext& sealContext, LocalStoreCompletion& outCompletion )
            {
                vector<uint8> envelopeBytes;
                outCompletion._result = LocalSealContext::seal( sealContext, request._bytes.data(), request._bytes.size(), request._params, envelopeBytes );
                if ( outCompletion._result == LocalStoreResult::Ok )
                    outCompletion._result = storage.writeSlot( request._slot, envelopeBytes );
            }
        };

        template <>
        struct LocalStoreOperationOps::Of<LocalStoreOperation::Erase> : LocalStoreOperationOps
        {
            static bool isValid( const LocalStoreRequest& request ) { return isValidSlot( request ); }

            static void run( LocalStoreRequest& request, ILocalStoreBackend& storage, const LocalSealContext&, LocalStoreCompletion& outCompletion )
            {
                outCompletion._result = storage.eraseSlot( request._slot );
            }
        };

        template <>
        struct LocalStoreOperationOps::Of<LocalStoreOperation::List> : LocalStoreOperationOps
        {
            static bool isValid( const LocalStoreRequest& request ) { return ILocalStore::isValidGroupPrefix( request._slot ); }

            static void run( LocalStoreRequest& request, ILocalStoreBackend& storage, const LocalSealContext&, LocalStoreCompletion& outCompletion )
            {
                outCompletion._result = storage.listSlots( request._slot, outCompletion._listSlotEntry );
            }
        };

        constexpr auto kArrLocalStoreOperationRow = EnumArray<LocalStoreOperation, LocalStoreOperationRow>::makeEach( []( auto key )
        { return LocalStoreOperationRow{ &LocalStoreOperationOps::Of<decltype( key )::value>::isValid, &LocalStoreOperationOps::Of<decltype( key )::value>::run }; } );

        /** @brief 백엔드에 닿기 전에 거절할 요청이면(이름, 상한) Invalid 완료를 만들고 true 입니다. */
        bool tryMakeInvalidCompletion( const LocalStoreRequest& request, LocalStoreCompletion& outCompletion )
        {
            const bool bValid = request._operation < LocalStoreOperation::Count && kArrLocalStoreOperationRow[request._operation]._isValid( request );
            if ( bValid )
                return false;
            outCompletion = LocalStoreRequest::makeCompletion( request, LocalStoreResult::Invalid );
            return true;
        }
    } // namespace

    LocalStoreCompletion LocalStoreRequest::execute( LocalStoreRequest& request, ILocalStoreBackend& storage, const LocalSealContext& sealContext )
    {
        LocalStoreCompletion completion;
        if ( tryMakeInvalidCompletion( request, completion ) )
            return completion;
        completion = makeCompletion( request, LocalStoreResult::Ok );
        kArrLocalStoreOperationRow[request._operation]._run( request, storage, sealContext, completion );
        return completion;
    }

    LocalStoreCompletion LocalStoreRequest::makeCompletion( const LocalStoreRequest& request, LocalStoreResult result )
    {
        LocalStoreCompletion completion;
        completion._slot      = request._slot;
        completion._requestID = request._requestID;
        completion._result    = result;
        completion._operation = request._operation;
        return completion;
    }
} // namespace sw
