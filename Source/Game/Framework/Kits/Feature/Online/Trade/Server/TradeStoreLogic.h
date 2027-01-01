/**
 * @file TradeStoreLogic.h
 * @brief 거래의 저장 부분입니다. 저장소 스레드에서 거래 레코드를 버전과 함께 읽고, 상태 기계로 새 레코드를 만들어 버전 조건으로 씁니다. 정산일 때만 원장 이동을 같은 트랜잭션에 붙입니다.
 * @details 저장소 테이블은 다음과 같다.
 *          - `trade_session`: 거래 id(16진)에서 형식 버전, 주인 서버, 스냅샷으로 가는 테이블이다.
 *          - `trade_active`: 계정(16진)에서 거래 id 로 가는 테이블이다. 계정마다 든 거래(열린 거래 · 보낸 신청)는 하나이며 읽은 판을 조건으로 넣으므로 서버가 여러 대여도 하나뿐이다. 받은 신청은 수락할 때 들어간다.
 *          - `trade_owner`: `<주인 서버 16진>/<거래 16진>` 키이며 재시작 복구에 쓰는 인덱스이다.
 *          - `trade_session_expiry`: 닫힌 거래의 TTL 색인 `<닫은 시각 16진>/<거래 16진>` 이다. 거래를 닫아 쓰는 트랜잭션(`stageSession`)이 함께 넣고,
 *            TTL 규칙(`makeTTLRule`, 기간은 `TradeKitConfig::_closedSessionTTL`)이 닫은 뒤 기간이 지난 거래 레코드를 지운다. 열린 거래는 지우지 않는다.
 *            지워도 다른 합 · 멱등이 깨지지 않는다: 정산 멱등은 원장 분개 `trade/<id>` 가 맡고(분개는 원장 보존 기간을 따른다), 남은 활성 링크는 다음 신청이
 *            "거래 없음" 으로 정리한다. 닫힌 거래의 확정 재시도는 기간 뒤에 NotFound 가 된다.
 *
 *          정산은 두 방향의 항목을 한 분개(키는 `trade/<거래 id 16진의 16진>`)로 `LedgerStore::stageTransfer` 에 넣고, 거래 레코드(Settled), 활성 링크 지우기, 감사 기록을 한 커밋으로 쓴다.
 *          잔액이 모자라면 원장 부분을 붙이지 않고 Failed 로 닫으며 아무것도 움직이지 않는다. 커밋이 Conflict 나 Unavailable 이면 분개로 확인한다. 응답이 유실됐거나 다른 서버가 먼저 처리한 경우이다.
 *          시한이 지난 거래와 닫혔는데 남은 활성 링크는 다음 신청이 정리한다(지연 만료). 서비스 틱도 아는 거래의 시한을 확인한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeTypes.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeStateMachine.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"

namespace sw
{
    struct TradeSessionRecord;
    struct TradeSessionSettings;
    template <typename TRecord>
    class ServiceRecordTable;

    struct ServiceRecord;
    struct ServiceTTLRule;

    class IAccountBlockList;
    class ServiceIndexTable;
    class ServiceLinkTable;
    class IServiceStoreConnection;
    class ServiceCommitAttempt;
    class ServiceTransaction;

    /**
     * @class TradeStoreLogic
     * @brief 거래 흐름의 저장 부분입니다. 작업 하나가 도는 동안만 사는 객체입니다.
     */
    class SW_KIT_SERVER_API TradeStoreLogic
    {
    public:
        TradeStoreLogic( IServiceStoreConnection& connection, const ITradePolicy& policy, const ILedgerPolicy& ledgerPolicy, uint64 serverID, const TradeSessionSettings& settings );

        static const ServiceRecordTable<TradeSessionRecord>& getSessionTable();
        static const ServiceIndexTable&                      getSessionExpiryTable(); ///< "trade_session_expiry"

        /** @brief 닫힌 거래 레코드의 TTL 규칙입니다(TTL 색인 규칙). 키트 조립이 `IOnlineServerKit::addTTLRule` 로 올립니다. */
        static ServiceTTLRule makeTTLRule( Duration expireAfter );

        /**
         * @brief 거래를 신청합니다(Invited). @p seed 로 거래 id 를 만들며 겹치면 다음 값을 씁니다. 신청한 쪽의 활성 링크만 잡고(상대의 링크는 수락이 잡는다), 닫혔거나 시한이 지난 이전 거래는 이때 정리합니다.
         * @details 상대가 이미 거래 중이면 PeerBusy 이지만, 신청만 받은 상대는 바쁘지 않다. 신청한 쪽에 거래 제한(`ServiceSanctionType::TradeBan`)이 걸려 있으면 `kForbidden` 이다.
         * @param pBlockList 친구 키트의 차단 목록(없으면 null, 차단이 없는 조립)이다. 신청한 쪽이 막았으면 YouBlocked, 상대가 막았으면 PeerOffline 이다(친구 신청과 같은 규칙).
         *        차단을 읽지 못하면 `kUnavailable` 이다. 읽은 차단 줄은 시도 연결이 커밋 조건으로 붙인다.
         */
        TradeServiceResult invite( AccountID fromID, AccountID toID, uint64 seed, UnixMilliseconds now, const IAccountBlockList* pBlockList, TradeSnapshot& outSnapshot );
        /**
         * @brief 명령 하나를 처리합니다. 둘 다 확정하면 같은 트랜잭션에서 정산합니다. 닫힌 거래의 확정을 재시도하면 그 결과를 돌려주며 Settled 이면 Ok 입니다.
         * @details 수락이 받은 쪽의 활성 링크를 잡는다 — 그사이 다른 거래에 들었으면 AlreadyTrading 이다. 수락과 확정은 거래 제한이 걸린 계정이면 `kForbidden` 이다.
         * @param outbChanged 이 호출이 거래를 바꿨는가이다(결과가 Ok 가 아니어도 시한 만료 · 실패 정산으로 닫으면 true). 이미 닫힌 거래의 재시도는 Ok 여도 false 라 두 당사자에게 다시 알리지 않는다.
         */
        TradeServiceResult applyCommand( uint64 tradeID, const TradeCommand& command, UnixMilliseconds now, TradeSnapshot& outSnapshot, LedgerTransferResult& outLedger, bool& outbChanged );
        /** @brief 시한이 지났으면 닫습니다(Timeout). 닫았으면 Ok 이고 아직이면 WrongState 입니다. */
        TradeServiceResult closeIfIdle( uint64 tradeID, UnixMilliseconds now, TradeSnapshot& outSnapshot );
        /** @brief 계정이 든 거래(보낸 신청 포함)를 @p reason 이유로 닫습니다. 떠남과 제재가 해당하며 없으면 NotFound 입니다. 답하지 않은 받은 신청은 자리를 잡지 않아 신청 시한이 닫는다. */
        TradeServiceResult closeForAccount( AccountID accountID, TradeCloseReason reason, UnixMilliseconds now, TradeSnapshot& outSnapshot );
        /** @brief 이 서버가 주인인 열린 거래를 모두 닫습니다(ServerRestart). 아무것도 움직이지 않았으므로 안전합니다. 닫은 거래는 @p outListClosed 에 담습니다. */
        TradeServiceResult recoverOwned( UnixMilliseconds now, vector<TradeSnapshot>& outListClosed );

    private:
        /**
         * @brief 거래 정책에 원장의 이전 가능 여부를 더한 제시 규칙입니다. 거래 정책이 허용한 화폐라도 원장이 이전 불가로 답한 자산(유료 재화)은 거래하지 못한다.
         * @details 제시 검사(`TradeStateMachine::validateOffer`)가 이것만 보므로 제시와 정산 재검사가 같은 규칙을 쓴다(PlayFab Economy v2 의 이전 불가 아이템과 같은 자리).
         */
        class OfferPolicy final : public ITradePolicy
        {
        public:
            OfferPolicy( const ITradePolicy& tradePolicy, const ILedgerPolicy& ledgerPolicy )
                : _tradePolicy{ tradePolicy }
                , _ledgerPolicy{ ledgerPolicy }
            {
            }

            bool  isTradable( const LedgerAssetID& assetID ) const override { return _tradePolicy.isTradable( assetID ) && _ledgerPolicy.isTransferable( assetID.getText() ); }
            int32 getMaxLegsPerSide() const override { return _tradePolicy.getMaxLegsPerSide(); }

        private:
            const ITradePolicy&  _tradePolicy;
            const ILedgerPolicy& _ledgerPolicy;
        };

        struct SessionRead;

        struct StagedSettlement;

        /** @brief 거래 레코드를 읽습니다. 시도 안에서는 시도 연결(@p connection)로 읽어 그 커밋의 조건이 되게 한다. */
        TradeServiceResult readSession( IServiceStoreConnection& connection, uint64 tradeID, SessionRead& outSession );
        /**
         * @brief @p accountID 가 새 거래에 들 수 있으면 Ok, 열린 거래에 들어 있으면 @p busy 입니다. 남은 링크의 거래가 시한을 넘겼으면 닫는 쓰기를 @p inoutTransaction 에 붙입니다.
         * @param inoutClosedTradeID 이 시도가 이미 닫기로 한 거래이다(두 사람의 이전 거래가 같을 수 있다).
         * @param outLinkVersion 그 계정의 링크 판이다. 자리를 잡는 쪽이 이 판을 조건으로 링크를 쓴다.
         */
        TradeServiceResult releaseStaleLink( ServiceCommitAttempt& attempt, AccountID accountID, UnixMilliseconds now, TradeResult busy, uint64& inoutClosedTradeID, uint64& outLinkVersion,
                                             ServiceTransaction& inoutTransaction );
        /** @brief 주인 줄 @p owned 의 거래가 열려 있으면 ServerRestart 로 닫고, 이미 닫혔거나 없으면 주인 줄만 지웁니다. */
        TradeServiceResult recoverOne( const ServiceRecord& owned, UnixMilliseconds now, vector<TradeSnapshot>& outListClosed );
        /** @brief 거래를 @p reason 이유로 Cancelled 로 닫아 커밋합니다. 커밋이 Ok 일 때만 닫은 스냅숏을 @p outClosed 에 담습니다(실패면 그대로 둔다). */
        optional<TradeServiceResult> closeSession( ServiceCommitAttempt& attempt, const SessionRead& session, TradeCloseReason reason, UnixMilliseconds now, TradeSnapshot& outClosed );
        /**
         * @brief 둘 다 확정한 거래의 정산 분개를 @p inoutTransaction 에 붙이고 @p inoutNext 를 닫습니다(Settled 또는 Failed).
         * @details 정산할 항목이 없으면 원장을 건드리지 않고 Settled 로 닫습니다. 잔액이나 상한이 모자라면 원장 부분을 붙이지 않고 Failed 로 닫습니다. Ok 가 아니면 호출부가 그 결과로 끝냅니다.
         */
        TradeServiceResult stageSettlement( ServiceCommitAttempt& attempt, uint64 tradeID, const TradeCommand& command, UnixMilliseconds now, TradeSnapshot& inoutNext, ServiceTransaction& inoutTransaction, StagedSettlement& outStage,
                                            LedgerTransferResult& outLedger );
        /** @brief 닫힌 거래를 트랜잭션에 붙이고 정산 감사 기록을 남깁니다(취소는 남기지 않습니다). 레코드를 못 쓰면 false 입니다. */
        [[nodiscard]] bool stageClosedTrade( const SessionRead& session, const TradeSnapshot& closed, uint64 tradeID, UnixMilliseconds now, ServiceTransaction& inoutTransaction );
        /** @brief 닫힌 레코드, 활성 링크 지우기, 주인 인덱스 지우기를 트랜잭션에 붙입니다. 레코드를 못 쓰면 false 이며 호출부는 요청을 Invalid 로 끝냅니다. */
        [[nodiscard]] bool stageClose( const SessionRead& session, const TradeSnapshot& closed, ServiceTransaction& inoutTransaction );
        /** @brief 잠그는 쪽의 항목을 원장 잔액과 비교합니다. 미리 확인하는 것이며 정산할 때 다시 확인합니다. */
        TradeServiceResult evaluateFunds( ServiceCommitAttempt& attempt, const TradeSide& side );
        /** @brief 올린 장비 개체마다 소유를 보고 원장의 상태를 `_listItem` 에 채웁니다. 가지지 않았으면 kInsufficientFunds, 상태가 없거나 귀속 · 이전 횟수 0 이면 NotTradable 입니다. */
        TradeServiceResult fillOfferedItems( ServiceCommitAttempt& attempt, TradeSide& inoutSide );
        /** @brief 올린 장비마다 `_listItem` 의 상태가 지금 원장과 같은지 @p outbSame 에 담습니다(강화된 장비를 보이고 확정 직전에 상태를 바꾸는 바꿔치기를 막는다). 읽지 못하면 false 입니다. */
        [[nodiscard]] static bool       hasSameOfferedItems( ServiceCommitAttempt& attempt, const TradeSnapshot& snapshot, bool& outbSame );
        static const ServiceLinkTable&  getActiveTable();
        static const ServiceIndexTable& getOwnerTable();

    private:
        IServiceStoreConnection&    _connection; ///< 시도를 만들고(`ServiceCommitRunner::run`) 시도 밖 읽기를 한다. 시도 안의 읽기는 시도 연결로 해 그 커밋의 조건이 된다
        OfferPolicy                 _policy;     ///< 거래 정책과 원장 정책을 함께 본다
        const ILedgerPolicy&        _ledgerPolicy;
        const TradeSessionSettings& _settings;
        uint64                      _serverID;
    };
} // namespace sw
