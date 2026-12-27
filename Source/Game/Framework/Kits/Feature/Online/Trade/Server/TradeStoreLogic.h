/**
 * @file TradeStoreLogic.h
 * @brief 거래의 저장 부분입니다. 저장소 스레드에서 거래 레코드를 버전과 함께 읽고, 상태 기계로 새 레코드를 만들어 버전 조건으로 씁니다. 정산일 때만 원장 이동을 같은 트랜잭션에 붙입니다.
 * @details 저장소 테이블은 다음과 같다.
 *          - `trade_session`: 거래 id(16진)에서 형식 버전, 주인 서버, 스냅샷으로 가는 테이블이다.
 *          - `trade_active`: 계정(16진)에서 거래 id 로 가는 테이블이다. 계정마다 열린 거래는 하나이며 "없어야 함" 조건으로 넣으므로 서버가 여러 대여도 하나뿐이다.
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

    /** @brief 거래 서비스 설정입니다. 둘 다 필수(거래 키트 설정)이며 코드 기본값이 없다 — 0 이면 `TradeLogic::initialize` 가 멈춘다(감사 O-18). */
    struct TradeLogicDesc
    {
        Duration _idleTimeout{};   ///< 수락한 거래가 움직임 없이 열려 있을 수 있는 시간이다(키트 설정 `_idleTimeout`)
        Duration _inviteTimeout{}; ///< 신청이 답을 기다리는 시간이다(키트 설정 `_inviteTimeout`)

        /** @brief 열린 거래 @p trade 가 움직임 없이 닫히는 시각입니다. 신청 중이면 신청 시한, 아니면 유휴 시한이다. */
        UnixMilliseconds computeIdleDeadline( const TradeSnapshot& trade ) const { return trade._updated + ( trade._state == TradeState::Invited ? _inviteTimeout : _idleTimeout ); }
    };

    /**
     * @class TradeStoreLogic
     * @brief 거래 흐름의 저장 부분입니다. 작업 하나가 도는 동안만 사는 객체입니다.
     */
    class SW_KIT_SERVER_API TradeStoreLogic
    {
    public:
        TradeStoreLogic( IServiceStoreConnection& connection, const ITradePolicy& policy, const ILedgerPolicy& ledgerPolicy, uint64 serverID, const TradeLogicDesc& settings );

        static const ServiceRecordTable<TradeSessionRecord>& getSessionTable();
        static const ServiceLinkTable&                       getActiveTable();
        static const ServiceIndexTable&                      getOwnerTable();
        static const ServiceIndexTable&                      getSessionExpiryTable(); ///< "trade_session_expiry"

        /** @brief 닫힌 거래 레코드의 TTL 규칙입니다(TTL 색인 규칙). 키트 조립이 `IOnlineServerKit::addTTLRule` 로 올립니다. */
        static ServiceTTLRule makeTTLRule( Duration expireAfter );

        /**
         * @brief 거래를 엽니다(Invited). @p seed 로 거래 id 를 만들며 겹치면 다음 값을 씁니다. 양쪽 활성 링크는 "없어야 함" 조건이며, 닫혔거나 시한이 지난 이전 거래는 이때 정리합니다.
         * @param pBlockList 친구 키트의 차단 목록(없으면 null, 차단이 없는 조립)이다. 신청한 쪽이 막았으면 YouBlocked, 상대가 막았으면 PeerOffline 이다(친구 신청과 같은 규칙).
         *        두 차단 줄은 시도 연결로 읽어 커밋 조건이 된다.
         */
        TradeServiceResult invite( AccountID fromID, AccountID toID, uint64 seed, UnixMilliseconds now, const IAccountBlockList* pBlockList, TradeSnapshot& outSnapshot );
        /** @brief 명령 하나를 처리합니다. 둘 다 확정하면 같은 트랜잭션에서 정산합니다. 닫힌 거래의 확정을 재시도하면 그 결과를 돌려주며 Settled 이면 Ok 입니다. */
        TradeServiceResult applyCommand( uint64 tradeID, const TradeCommand& command, UnixMilliseconds now, TradeSnapshot& outSnapshot, LedgerTransferResult& outLedger );
        /** @brief 시한이 지났으면 닫습니다(Timeout). 닫았으면 Ok 이고 아직이면 WrongState 입니다. */
        TradeServiceResult closeIfIdle( uint64 tradeID, UnixMilliseconds now, TradeSnapshot& outSnapshot );
        /** @brief 계정의 열린 거래를 @p reason 이유로 닫습니다. 떠남과 제재가 해당하며 없으면 NotFound 입니다. */
        TradeServiceResult closeForAccount( AccountID accountID, TradeCloseReason reason, UnixMilliseconds now, TradeSnapshot& outSnapshot );
        /** @brief 이 서버가 주인인 열린 거래를 모두 닫습니다(ServerRestart). 아무것도 움직이지 않았으므로 안전합니다. 닫은 거래는 @p outListClosed 에 담습니다. */
        TradeServiceResult recoverOwned( UnixMilliseconds now, vector<TradeSnapshot>& outListClosed );

        static bool isIdleExpired( const TradeSnapshot& trade, const TradeLogicDesc& settings, UnixMilliseconds now );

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

        struct SessionRead
        {
            TradeSnapshot _snapshot{};
            uint64        _ownerServerID{ 0 };
            uint64        _version{ 0 };
        };

        /** @brief 정산을 붙인 트랜잭션이 커밋에서 충돌했을 때 분개로 확인하려고 남기는 값입니다. */
        struct StagedSettlement
        {
            LedgerTransferRequest _request;
            bool                  _bStaged{ false }; ///< 이 시도가 분개를 새로 붙였으면 true 이다(이미 있던 분개를 되풀이한 것이면 false)
        };

        /** @brief 거래 레코드를 읽습니다. 시도 안에서는 시도 연결(@p connection)로 읽어 그 커밋의 조건이 되게 한다. */
        TradeServiceResult readSession( IServiceStoreConnection& connection, uint64 tradeID, SessionRead& outSession );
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
        [[nodiscard]] static bool hasSameOfferedItems( ServiceCommitAttempt& attempt, const TradeSnapshot& snapshot, bool& outbSame );

    private:
        IServiceStoreConnection& _connection; ///< 시도를 만들고(`ServiceCommitRunner::run`) 시도 밖 읽기를 한다. 시도 안의 읽기는 시도 연결로 해 그 커밋의 조건이 된다
        OfferPolicy              _policy;     ///< 거래 정책과 원장 정책을 함께 본다
        const ILedgerPolicy&     _ledgerPolicy;
        const TradeLogicDesc&    _settings;
        uint64                   _serverID;
    };
} // namespace sw
