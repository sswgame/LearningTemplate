#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeService.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlinePushRelay.h"
#include "Game/Framework/Runtime/Online/Config/Server/RemoteConfig.h"

namespace sw
{
    TradeService::TradeService()
        : _callToAccount{}
        , _tradeToLedger{}
        , _completionScratchList{}
        , _updateScratchList{}
        , _foundList{}
        , _foundScratchList{}
        , _pTradeLogic{ nullptr }
        , _pDirectory{ nullptr }
        , _pBalanceNotification{ nullptr }
        , _presenceFinds{}
        , _now{ 0 }
    {
    }

    void TradeService::initialize( TradeLogic* pTradeLogic, const IAccountDirectory* pDirectory, AccountPresence* pPresence, MetricRegistry& metricRegistry )
    {
        _pTradeLogic = pTradeLogic;
        _pDirectory  = pDirectory;
        _presenceFinds.link( pPresence );
        initializeCalls( metricRegistry, OnlineServerKitName::kTrade, pTradeLogic != nullptr );
    }

    void TradeService::shutdown()
    {
        _calls.clear();
        _presenceFinds.unlink(); // 맡긴 이름 찾기를 회수한다(호출 표를 비운 뒤라 취소 완료의 실패 답은 버려진다). 접속 상태 관리자가 이 객체보다 오래 살아도 이 객체를 부르지 않게 하려는 것이다
        _callToAccount.clear();
        _foundList.clear();
        _pTradeLogic = nullptr;
        setReady( false );
    }

    uint16 TradeService::validateRequest( OnlineServiceHost& host, const OnlineCallContext& context )
    {
        _now                        = context._now;
        const RemoteConfig* pConfig = host.getRemoteConfig();
        return pConfig != nullptr && pConfig->isFeatureEnabled( kFeatureFlag, context._accountID, true ) == false ? OnlineError::kFeatureDisabled : OnlineError::kOk;
    }

    void TradeService::handleCall( OnlineServerCall<TradeInviteMethod> call, const OnlineCallContext& context, const TradeInviteRequest& request )
    {
        AccountIdentity peer;
        if ( _pDirectory != nullptr && _pDirectory->tryGetIdentityByDisplayName( request._peerDisplayName, peer ) )
        {
            _callToAccount[call._callID] = context._accountID;
            _pTradeLogic->invite( context._accountID, peer._accountID, context._now, call._callID );
            return;
        }
        const PendingLookup lookup{ call._callID, context._accountID, context._now };
        const bool          bFinding = _presenceFinds.submitFindByDisplayName( request._peerDisplayName, context._accountID, [this, lookup]( const AccountPresenceResult& found, PendingRequestEndReason end )
        {
            // 신청한 계정이 떠났으면(Cancelled) 호출을 표에 남기지 않는다 — 닫힌 연결의 답은 호스트가 버린다. 찾기가 실패하면 상대가 접속해 있는지 몰라 PeerOffline 으로 답하지 않는다.
            if ( end == PendingRequestEndReason::Cancelled || found.isLookupFailed() )
                (void)_calls.fail( lookup._callID, OnlineError::kUnavailable );
            else
                _foundList.push_back( FoundLookup{ lookup, found._identity._accountID } );
        } );
        if ( bFinding == false )
            respondImmediately( call._callID, TradeResult::PeerOffline ); // 서버가 한 대이고 이 프로세스에 없다
    }

    void TradeService::handleCall( OnlineServerCall<TradeRespondMethod> call, const OnlineCallContext& context, const TradeRespondRequest& request )
    {
        _callToAccount[call._callID] = context._accountID;
        _pTradeLogic->respondInvite( context._accountID, request._tradeID, request._bAccept == SW_TRUE, context._now, call._callID );
    }

    void TradeService::handleCall( OnlineServerCall<TradeSetOfferMethod> call, const OnlineCallContext& context, const TradeOfferRequest& request )
    {
        _callToAccount[call._callID] = context._accountID;
        _pTradeLogic->setOffer( context._accountID, request._tradeID, request._legs, context._now, call._callID );
    }

    void TradeService::handleCall( OnlineServerCall<TradeLockMethod> call, const OnlineCallContext& context, const TradeIDRequest& request )
    {
        _callToAccount[call._callID] = context._accountID;
        _pTradeLogic->lock( context._accountID, request._tradeID, context._now, call._callID );
    }

    void TradeService::handleCall( OnlineServerCall<TradeConfirmMethod> call, const OnlineCallContext& context, const TradeConfirmRequest& request )
    {
        _callToAccount[call._callID] = context._accountID;
        _pTradeLogic->confirm( context._accountID, request._tradeID, request._seenOwnRevision, request._seenPeerRevision, context._now, call._callID );
    }

    void TradeService::handleCall( OnlineServerCall<TradeCancelMethod> call, const OnlineCallContext& context, const TradeIDRequest& request )
    {
        _callToAccount[call._callID] = context._accountID;
        _pTradeLogic->cancel( context._accountID, request._tradeID, context._now, call._callID );
    }

    void TradeService::onServiceTick( OnlineServiceHost& host, UnixMilliseconds now )
    {
        _now = now;
        if ( _pTradeLogic == nullptr )
            return;
        _calls.publishPendingCount();
        _foundScratchList.clear();
        _foundScratchList.swap( _foundList );
        for ( const FoundLookup& found : _foundScratchList )
        {
            const PendingLookup& lookup = found._lookup;
            if ( found._peerID == kInvalidAccountID )
            {
                respondImmediately( lookup._callID, TradeResult::PeerOffline );
                continue;
            }
            _callToAccount[lookup._callID] = lookup._accountID;
            _pTradeLogic->invite( lookup._accountID, found._peerID, lookup._now, lookup._callID );
        }
        _pTradeLogic->update( now );
        _completionScratchList.clear();
        _pTradeLogic->takeCompletions( _completionScratchList );
        _tradeToLedger.clear();
        for ( const TradeCompletion& completion : _completionScratchList )
        {
            if ( completion._snapshot._state == TradeState::Settled && completion._ledger._holderBalances.empty() == false )
            {
                _tradeToLedger[completion._snapshot._tradeID] = completion._ledger;
                notifySettledBalances( completion._ledger );
            }
            const auto callIt = _callToAccount.find( completion._requestTag );
            if ( callIt == _callToAccount.end() )
                continue;
            const AccountID accountID = callIt->second;
            _callToAccount.erase( callIt );
            TradeReply reply;
            reply._result   = completion._result._result;
            reply._snapshot = completion._snapshot;
            collectBalances( completion._ledger, accountID, reply._balances );
            (void)finishCall( completion._requestTag, completion._result, reply ); // 규칙 밖 값 · 일시 장애는 공통 범주로 끝난다
        }
        _updateScratchList.clear();
        _pTradeLogic->pollUpdates( _updateScratchList );
        for ( const TradeSnapshot& snapshot : _updateScratchList )
        {
            sendSnapshot( host, snapshot );
        }
    }

    void TradeService::onAccountLeft( OnlineServiceHost& /*host*/, AccountID accountID )
    {
        if ( _pTradeLogic == nullptr )
            return;
        // 이름 찾기를 기다리던 신청도 함께 거둔다 — 찾기가 뒤에 끝나면 떠난 계정이 신청한 거래가 열려 아무도 닫지 않는다(초대 시한까지 양쪽이 "거래 중" 이다).
        _presenceFinds.cancelOwnedBy( accountID ); // 답을 기다리는 찾기 — 취소 완료가 호출을 실패로 끝낸다
        VectorUtil::removeIf( _foundList, [this, accountID]( const FoundLookup& found )
        {
            if ( found._lookup._accountID != accountID )
                return false;
            (void)_calls.fail( found._lookup._callID, OnlineError::kUnavailable ); // 답했지만 아직 잇지 않은 신청도 거둔다
            return true;
        } );
        _pTradeLogic->closeForAccount( accountID, TradeCloseReason::PartyLeft, _now );
    }

    void TradeService::sendSnapshot( OnlineServiceHost& host, const TradeSnapshot& snapshot )
    {
        if ( snapshot._state == TradeState::Invited )
            sendSnapshotPush<TradeInvitedPush>( host, snapshot );
        else if ( snapshot.isClosed() )
            sendSnapshotPush<TradeClosedPush>( host, snapshot );
        else
            sendSnapshotPush<TradeUpdatePush>( host, snapshot );
    }

    template <typename TKey>
    void TradeService::sendSnapshotPush( OnlineServiceHost& host, const TradeSnapshot& snapshot )
    {
        const auto ledgerIt = _tradeToLedger.find( snapshot._tradeID );
        for ( int32 sideIndex = 0; sideIndex < 2; ++sideIndex )
        {
            if ( std::is_same_v<TKey, TradeInvitedPush> && sideIndex == 0 )
                continue; // 신청한 쪽은 응답으로 알게 된다
            const AccountID   accountID = snapshot._sides[sideIndex]._accountID;
            TradeNotification push;
            push._snapshot = snapshot;
            if ( ledgerIt != _tradeToLedger.end() )
                collectBalances( ledgerIt->second, accountID, push._balances );
            sendPushOrRelay<TKey>( host, _presenceFinds.getPresence(), accountID, push );
        }
    }

    void TradeService::respondImmediately( uint64 callID, TradeServiceResult result )
    {
        TradeReply reply;
        reply._result = result._result;
        (void)finishCall( callID, result, reply );
    }

    void TradeService::notifySettledBalances( const LedgerTransferResult& ledger )
    {
        if ( _pBalanceNotification == nullptr )
            return;
        vector<LedgerBalanceChange> changes;
        ledger.appendAccountChanges( changes );
        _pBalanceNotification->notifyChanges( changes ); // 지갑은 서버의 잔액 변경 알림으로 맞는다 — 게임이 정산 잔액을 옮기지 않는다
    }

    void TradeService::collectBalances( const LedgerTransferResult& ledger, AccountID accountID, vector<LedgerBalance>& outBalances )
    {
        for ( const LedgerTransferResult::HolderBalance& holderBalance : ledger._holderBalances )
        {
            if ( holderBalance._holder._type == LedgerHolderType::Account && holderBalance._holder._accountID == accountID )
                outBalances.push_back( holderBalance._balance ); // `_version` 은 와이어에 싣지 않는다
        }
    }

    // 다른 서버에 접속한 계정에게 가는 알림이다. 받는 서버가 이 항목으로 자기 빌드의 번호와 B 를 만든다(OnlinePushRelay.h).
    const OnlinePushRelayEntry kTradeInvitedRelay{ "Trade.Invited", NetMessageKey<TradeInvitedPush>{}, TradeProtocol::Table{} };
    const OnlinePushRelayEntry kTradeUpdateRelay{ "Trade.Update", NetMessageKey<TradeUpdatePush>{}, TradeProtocol::Table{} };
    const OnlinePushRelayEntry kTradeClosedRelay{ "Trade.Closed", NetMessageKey<TradeClosedPush>{}, TradeProtocol::Table{} };
} // namespace sw
