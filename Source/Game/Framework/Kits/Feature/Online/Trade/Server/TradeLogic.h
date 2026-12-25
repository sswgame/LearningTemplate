/**
 * @file TradeLogic.h
 * @brief 거래 서비스입니다. 상태 기계는 저장소 위의 거래 레코드에서 동작하고, 요청마다 저장 작업 하나를 만듭니다. 서버 프로세스마다 하나입니다.
 * @details 저장 작업은 읽기, 상태 기계, 버전 조건 쓰기 순서로 진행하며 정산이면 원장 분개를 같은 커밋에 넣는다.
 *          - 서비스 스레드 하나에서 부른다. 결과는 요청 태그와 함께 `takeCompletions` 로, 바뀐 거래는 `pollUpdates` 로 회수한다. 바인딩이 두 당사자에게 알리며 다른 서버의 상대에게는 버스로 알린다.
 *          - 상태가 저장소에 있으므로 상대가 다른 서버에 접속해 있어도 그 서버의 서비스가 같은 레코드를 버전 조건으로 바꾼다. 주인 서버를 거치지 않는다.
 *          - 기동할 때 `recoverOwnedTrades` 가 이 서버가 연 열린 거래를 ServerRestart 로 닫는다. 아무것도 움직이지 않았으므로 안전하다.
 *          - 시한은 이 서비스가 본 거래의 마지막 변경 시각에 시한을 더한 값이다. 지나면 `tick` 이 닫기를 맡긴다. 다른 서버가 연 거래도 다음 신청 때 지연해서 닫힌다.
 *
 *          자체 MMO 서버가 거래 확정을 DB 트랜잭션 하나(두 인벤토리와 거래 기록)로 처리하는 것과 같은 구조이다. 언리얼에는 거래 시스템이 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeStoreLogic.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStoreTracker.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct TradeCallInput;

    class ServiceStore;

    /** @brief 거래 서비스의 작업 종류입니다. */
    enum class TradeOperation : uint8
    {
        Invite = 0,
        Respond,
        SetOffer,
        Lock,
        Confirm,
        Cancel,
        Expire,
        Leave,
        Recover
    };

    /** @brief 끝난 요청 하나입니다. */
    struct TradeCompletion
    {
        TradeSnapshot        _snapshot{};
        LedgerTransferResult _ledger{}; ///< 정산 결과이다. 이동 뒤 잔액이며 게임이 미러에 넣는다
        uint64               _requestTag{ 0 };
        TradeServiceResult   _result{ TradeResult::Ok };
        TradeOperation       _operation{ TradeOperation::Invite };
    };

    /**
     * @class TradeLogic
     * @brief 거래 서비스입니다.
     */
    REFLECT( DevOnly )
    class SW_KIT_SERVER_API TradeLogic
    {
    public:
        REFLECT_BODY( DevOnly );

        TradeLogic();

        /**
         * @brief 넘긴 객체는 모두 빌려 씁니다. @p serverID 는 이 서버 프로세스의 id 이며 0이 아니어야 합니다. 재시작 복구 인덱스에 씁니다.
         * @param ledgerPolicy 정산이 볼 계정 상한과 이전 가능 여부(화폐 카탈로그)다. 참조로 받는다. 정책 없이 서면 유료 재화가 상대 계정으로 넘어간다.
         */
        void initialize( ServiceStore& store, const ITradePolicy& policy, const ILedgerPolicy& ledgerPolicy, uint64 serverID, const TradeLogicDesc& settings );
        void shutdown();
        /** @brief 신청이 볼 차단 목록(친구 키트)을 겁니다. 빌려 쓰며 저장소 스레드에서 읽는다. 친구 키트가 없는 조립은 걸지 않고 차단이 없다. */
        void setBlockList( const IAccountBlockList* pBlockList ) { _pBlockList = pBlockList; }
        /** @brief 이 서버가 연 열린 거래를 모두 닫습니다. 기동할 때 한 번 부르며 닫힌 거래는 `pollUpdates` 로 회수합니다. 저장소 실패 · 충돌로 다 닫지 못하면 `update` 가 다시 합니다. */
        void recoverOwnedTrades( UnixMilliseconds now );

        void invite( AccountID fromID, AccountID toID, UnixMilliseconds now, uint64 requestTag );
        void respondInvite( AccountID responderID, uint64 tradeID, bool bAccept, UnixMilliseconds now, uint64 requestTag );
        void setOffer( AccountID instigatorID, uint64 tradeID, const vector<LedgerAssetAmount>& listLeg, UnixMilliseconds now, uint64 requestTag );
        void lock( AccountID instigatorID, uint64 tradeID, UnixMilliseconds now, uint64 requestTag );
        void confirm( AccountID instigatorID, uint64 tradeID, uint32 seenOwnRevision, uint32 seenPeerRevision, UnixMilliseconds now, uint64 requestTag );
        void cancel( AccountID instigatorID, uint64 tradeID, UnixMilliseconds now, uint64 requestTag );
        /** @brief 계정이 떠나거나 제재됐을 때 부릅니다. 그 계정의 열린 거래를 닫으며 완료는 없고 변경만 발생합니다. */
        void closeForAccount( AccountID accountID, TradeCloseReason reason, UnixMilliseconds now );
        /** @brief 아는 거래의 시한을 확인합니다. */
        void update( UnixMilliseconds now );

        void takeCompletions( vector<TradeCompletion>& outListCompletion ) { _completionBuffer.takeAll( outListCompletion ); }
        void pollUpdates( vector<TradeSnapshot>& outListUpdate ) { _updateBuffer.takeAll( outListUpdate ); }

        int32 getPendingCount() const { return _store.getOpenCount(); }

        /** @brief 이 서비스가 보고 있는 열린 거래 수입니다(시한 감시 대상). 서버 종료 드레인이 끝나기를 기다린다. */
        int32 getOpenTradeCount() const { return static_cast<int32>( _mapTradeToDeadline.size() ); }

    private:
        static TradeCallInput makeCallInput( TradeOperation operation, uint64 requestTag, UnixMilliseconds now );
        /** @brief 거래 일 하나를 맡깁니다. 완료가 `applyCompletion` 으로 간다. */
        void submitCall( TradeCallInput&& input );
        /** @brief 저장소 일의 완료입니다. */
        void applyCompletion( TradeCompletion&& completion, const vector<TradeSnapshot>& listChanged );
        /** @brief 시한 처리가 저장소 실패로 졌습니다. 시한을 다시 넣는다. */
        void retryExpiry( uint64 tradeID, UnixMilliseconds now );
        void submitCommand( TradeOperation operation, uint64 tradeID, const TradeCommand& command, UnixMilliseconds now, uint64 requestTag );
        void trackTrade( const TradeSnapshot& snapshot );
        /** @brief 열린 거래의 시한을 적습니다. 가장 이른 시한(`_nextDeadline`)도 함께 앞당긴다. */
        void setDeadline( uint64 tradeID, UnixMilliseconds deadline );

    private:
        EventBuffer<TradeCompletion>            _completionBuffer;
        EventBuffer<TradeSnapshot>              _updateBuffer;
        unordered_map<uint64, UnixMilliseconds> _mapTradeToDeadline; ///< 이 서비스가 본 열린 거래에서 시한으로 가는 맵이다. `setDeadline` 으로만 적는다
        PROPERTY( Transient )
        DevCounter               _deadlineScanCount; ///< 열린 거래를 훑은 횟수다(테스트가 반사 칸으로 읽는다)
        UnixMilliseconds         _nextDeadline;      ///< 열린 거래의 시한 가운데 가장 이른 것이거나 그보다 앞이다. 그 전의 틱은 거래를 훑지 않는다
        TradeLogicDesc           _settings;
        const ITradePolicy*      _pPolicy;       ///< `initialize` 의 것이다. 그 전에만 null 이다
        const ILedgerPolicy*     _pLedgerPolicy; ///< `initialize` 의 것이다. 그 전에만 null 이다
        const IAccountBlockList* _pBlockList;    ///< 신청의 차단 확인(`setBlockList`)이다. 친구 키트가 없으면 null 이다
        uint64                   _serverID;
        uint64                   _nextSeed;
        UnixMilliseconds         _recoverAt; ///< 다 하지 못한 기동 복구를 다시 할 시각이다(0 이면 없다)
        ServiceStoreTracker      _store;     ///< 저장소에 맡긴 일의 앞이다
    };
} // namespace sw
