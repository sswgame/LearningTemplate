/**
 * @file ILocalStoreBackend.h
 * @brief 로컬 저장의 백엔드입니다. 슬롯 이름별 봉투 바이트를 실제로 두는 곳(파일, 메모리, SQLite)과, 요청 하나를 봉투와 규칙에 맞춰 실행하는 도우미를 둡니다.
 * @details 프런트(`MemoryLocalStore`, `ThreadedLocalStore`)는 언제, 어느 스레드에서 실행할지만 정하고, 무엇을 할지는 `LocalStoreRequest::execute` 하나가 정한다.
 *          그래서 저장소마다 슬롯 규칙, 상한, 봉투가 달라지지 않는다. 백엔드는 한 스레드에서만 불린다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"

#include "GameFramework/GameFrameworkExports.h"
#include "GameFramework/Runtime/Foundation/Save/Local/ILocalStore.h"
#include "GameFramework/Runtime/Foundation/Save/Local/LocalSealContext.h"

namespace sw
{
    /**
     * @class ILocalStoreBackend
     * @brief 슬롯 바닥입니다. 쓰기는 슬롯 하나 단위로 원자적이어야 한다(옛 것 아니면 새 것).
     */
    class ILocalStoreBackend
    {
    public:
        ILocalStoreBackend()          = default;
        virtual ~ILocalStoreBackend() = default;

        ILocalStoreBackend( const ILocalStoreBackend& )            = delete;
        ILocalStoreBackend& operator=( const ILocalStoreBackend& ) = delete;

        virtual LocalStoreResult readSlot( const string& slot, vector<uint8>& outEnvelopeBytes ) = 0;
        /**
         * @brief 슬롯의 직전 세대(바로 앞 쓰기가 덮은 봉투)를 읽습니다. 지금 봉투의 검사가 지면 `LocalStoreRequest::execute` 가 여기로 돌아간다.
         * @details 직전 세대를 두지 않는 바닥(쓰기가 트랜잭션인 메모리 · SQL)은 NotFound 다. 어느 쪽인지 바닥마다 정하도록 순수 가상이다.
         */
        virtual LocalStoreResult readPreviousSlot( const string& slot, vector<uint8>& outEnvelopeBytes ) = 0;
        virtual LocalStoreResult writeSlot( const string& slot, const vector<uint8>& envelopeBytes )     = 0;
        virtual LocalStoreResult eraseSlot( const string& slot )                                         = 0;
        /** @brief @p groupPrefix(빈 글 = 모두)로 시작하는 슬롯을 이름순으로 붙입니다. */
        virtual LocalStoreResult listSlots( const string& groupPrefix, vector<LocalSlotInfo>& outListSlotInfo ) = 0;
    };
} // namespace sw

namespace sw
{
    /** @brief 맡은 요청 하나입니다(앞이 바닥 스레드로 넘긴다). */
    struct SW_GF_API LocalStoreRequest
    {
        vector<uint8>          _bytes{};
        string                 _slot{};
        LocalStoreWriteOptions _options{}; ///< Read 에서는 `_seal` 만 쓴다(슬롯이 바라는 봉인)
        uint64                 _requestID{ 0 };
        LocalStoreOperation    _operation{ LocalStoreOperation::Read };

        /** @brief 백엔드에 닿기 전에 거절할 요청이면(이름, 상한) Invalid 완료를 만들고 true 입니다. */
        static bool                 makeInvalidCompletion( const LocalStoreRequest& request, LocalStoreCompletion& outCompletion );
        static LocalStoreCompletion execute( LocalStoreRequest& request, ILocalStoreBackend& storage, const LocalSealContext& sealContext );
        static LocalStoreCompletion makeCompletion( const LocalStoreRequest& request, LocalStoreResult result );
    };
} // namespace sw
