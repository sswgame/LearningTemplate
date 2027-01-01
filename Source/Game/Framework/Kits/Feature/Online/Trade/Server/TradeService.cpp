#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeService.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlinePushRelay.h"
#include "Game/Framework/Runtime/Online/Config/Server/RemoteConfig.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    namespace
    {
        /** @brief 보낸 신청을 세는 서버 전체 창의 키 `trade/invs/<계정 16진>` 입니다. */
        constexpr utf8 kTradeInviteSentWindowKeyLayout[] = "trade/invs/%x";
        using TradeInviteSentWindowKey                   = ServiceKey<kTradeInviteSentWindowKeyLayout>;
        /** @brief 받은 신청을 세는 서버 전체 창의 키 `trade/invr/<계정 16진>` 입니다. */
        constexpr utf8 kTradeInviteReceivedWindowKeyLayout[] = "trade/invr/%x";
        using TradeInviteReceivedWindowKey                   = ServiceKey<kTradeInviteReceivedWindowKeyLayout>;
    } // namespace

    TradeService::TradeService()
        : _mapCallToAccount{}
        , _mapWindowCall{}
        , _mapTradeToLedger{}
        , _listCompletionScratch{}
        , _listUpdateScratch{}
        , _listFound{}
        , _listFoundScratch{}
        , _pTradeLogic{ nullptr }
        , _pDirectory{ nullptr }
        , _pBalanceNotification{ nullptr }
        , _presenceFinds{}
        , _inviteSettings{}
        , _now{ 0 }
    {
    }

    void TradeService::initialize( TradeLogic* pTradeLogic, const IAccountDirectory* pDirectory, AccountPresence* pPresence, const TradeInviteSettings& inviteSettings, MetricRegistry& metricRegistry )
    {
        _pTradeLogic    = pTradeLogic;
        _pDirectory     = pDirectory;
        _inviteSettings = inviteSettings;
        _presenceFinds.link( pPresence );
        initializeCalls( metricRegistry, OnlineServerKitName::kTrade, pTradeLogic != nullptr );
    }

    void TradeService::shutdown()
    {
        detachCallWindow( [this]( uint64 callID )
        { (void)failCall( callID, OnlineError::kUnavailable ); } );
        _mapWindowCall.clear();
        _calls.clear();
        _presenceFinds.unlink(); // 맡긴 이름 찾기를 회수한다(호출 표를 비운 뒤라 취소 완료의 실패 답은 버려진다). 접속 상태 관리자가 이 객체보다 오래 살아도 이 객체를 부르지 않게 하려는 것이다
        _mapCallToAccount.clear();
        _listFound.clear();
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
        // 상대를 찾기 전에 센다 — 이름 찾기는 다른 서버까지 묻는 일이라 신청만 세면 없는 이름의 연타가 그대로 지나간다
        const PendingLookup lookup{ call._callID, context._accountID, context._now };
        recordInviteWindow( lookup, TradeInviteSentWindowKey{ context._accountID }.view(), _inviteSettings._sentLimit, [this, lookup, name = string( request._peerDisplayName )]
        { resolveInvitee( lookup, name ); } );
    }

    template <typename TAllowed>
    void TradeService::recordInviteWindow( const PendingLookup& lookup, string_view key, int32 limit, TAllowed&& onAllowed )
    {
        _mapWindowCall[lookup._callID] = lookup._accountID; // 답이 바로 올 수 있어 먼저 넣는다
        recordCallWindow( lookup._callID, key, SharedWindowLimit::fromWindow( limit, _inviteSettings._span ),
                          [this, lookup, onAllowed = std::forward<TAllowed>( onAllowed )]( const SharedWindowDecision& decision )
        {
            if ( _mapWindowCall.erase( lookup._callID ) == 0 )
                return; // 신청한 계정이 떠나 `onAccountLeft` 가 이미 끝냈다
            if ( decision.isAllowed() )
                onAllowed();
            else if ( decision._result == SharedWindowResult::OverLimit )
                (void)failRateLimited( lookup._callID, decision._retryAfter );
            else
                (void)failCall( lookup._callID, decision.getError() );
        } );
    }

    void TradeService::submitInvite( const PendingLookup& lookup, AccountID peerID )
    {
        recordInviteWindow( lookup, TradeInviteReceivedWindowKey{ peerID }.view(), _inviteSettings._receivedLimit, [this, lookup, peerID]
        {
            _mapCallToAccount[lookup._callID] = lookup._accountID;
            _pTradeLogic->invite( lookup._accountID, peerID, lookup._now, lookup._callID );
        } );
    }

    void TradeService::resolveInvitee( const PendingLookup& lookup, const string& displayName )
    {
        AccountIdentity peer;
        if ( _pDirectory != nullptr && _pDirectory->tryGetIdentityByDisplayName( displayName, peer ) )
        {
            submitInvite( lookup, peer._accountID );
            return;
        }
        const bool bFinding = _presenceFinds.submitFindByDisplayName( displayName, lookup._accountID, [this, lookup]( const AccountPresenceResult& found, PendingRequestEndReason end )
        {
            // 신청한 계정이 떠났으면(Cancelled) 호출을 표에 남기지 않는다 — 닫힌 연결의 답은 호스트가 버린다. 찾기가 실패하면 상대가 접속해 있는지 몰라 PeerOffline 으로 답하지 않는다.
            if ( end == PendingRequestEndReason::Cancelled || found.isLookupFailed() )
                (void)_calls.fail( lookup._callID, OnlineError::kUnavailable );
            else
                _listFound.push_back( FoundLookup{ lookup, found._identity._accountID } );
        } );
        if ( bFinding == false )
            respondImmediately( lookup._callID, TradeResult::PeerOffline ); // 서버가 한 대이고 이 프로세스에 없다
    }

    void TradeService::handleCall( OnlineServerCall<TradeRespondMethod> call, const OnlineCallContext& context, const TradeRespondRequest& request )
    {
        _mapCallToAccount[call._callID] = context._accountID;
        _pTradeLogic->respondInvite( context._accountID, request._tradeID, request._bAccept == SW_TRUE, context._now, call._callID );
    }

    void TradeService::handleCall( OnlineServerCall<TradeSetOfferMethod> call, const OnlineCallContext& context, const TradeOfferRequest& request )
    {
        _mapCallToAccount[call._callID] = context._accountID;
        _pTradeLogic->setOffer( context._accountID, request._tradeID, request._listLeg, context._now, call._callID );
    }

    void TradeService::handleCall( OnlineServerCall<TradeLockMethod> call, const OnlineCallContext& context, const TradeIDRequest& request )
    {
        _mapCallToAccount[call._callID] = context._accountID;
        _pTradeLogic->lock( context._accountID, request._tradeID, context._now, call._callID );
    }

    void TradeService::handleCall( OnlineServerCall<TradeConfirmMethod> call, const OnlineCallContext& context, const TradeConfirmRequest& request )
    {
        _mapCallToAccount[call._callID] = context._accountID;
        _pTradeLogic->confirm( context._accountID, request._tradeID, request._seenOwnRevision, request._seenPeerRevision, context._now, call._callID );
    }

    void TradeService::handleCall( OnlineServerCall<TradeCancelMethod> call, const OnlineCallContext& context, const TradeIDRequest& request )
    {
        _mapCallToAccount[call._callID] = context._accountID;
        _pTradeLogic->cancel( context._accountID, request._tradeID, context._now, call._callID );
    }

    void TradeService::onServiceTick( OnlineServiceHost& host, UnixMilliseconds now )
    {
        _now = now;
        if ( _pTradeLogic == nullptr )
            return;
        _calls.publishPendingCount();
        _listFoundScratch.clear();
        _listFoundScratch.swap( _listFound );
        for ( const FoundLookup& found : _listFoundScratch )
        {
            const PendingLookup& lookup = found._lookup;
            if ( found._peerID == kInvalidAccountID )
            {
                respondImmediately( lookup._callID, TradeResult::PeerOffline );
                continue;
            }
            submitInvite( lookup, found._peerID );
        }
        _pTradeLogic->update( now );
        _listCompletionScratch.clear();
        _pTradeLogic->takeCompletions( _listCompletionScratch );
        _mapTradeToLedger.clear();
        for ( const TradeCompletion& completion : _listCompletionScratch )
        {
            if ( completion._snapshot._state == TradeState::Settled && completion._ledger._listHolderBalance.empty() == false )
            {
                _mapTradeToLedger[completion._snapshot._tradeID] = completion._ledger;
                notifySettledBalances( completion._ledger );
            }
            const auto callIt = _mapCallToAccount.find( completion._requestTag );
            if ( callIt == _mapCallToAccount.end() )
                continue;
            const AccountID accountID = callIt->second;
            _mapCallToAccount.erase( callIt );
            TradeReply reply;
            reply._result   = completion._result._result;
            reply._snapshot = completion._snapshot;
            collectBalances( completion._ledger, accountID, reply._listBalance );
            (void)finishCall( completion._requestTag, completion._result, reply ); // 규칙 밖 값 · 일시 장애는 공통 범주로 끝난다
        }
        _listUpdateScratch.clear();
        _pTradeLogic->pollUpdates( _listUpdateScratch );
        for ( const TradeSnapshot& snapshot : _listUpdateScratch )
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
        VectorUtil::removeIf( _listFound, [this, accountID]( const FoundLookup& found )
        {
            if ( found._lookup._accountID != accountID )
                return false;
            (void)_calls.fail( found._lookup._callID, OnlineError::kUnavailable ); // 답했지만 아직 잇지 않은 신청도 거둔다
            return true;
        } );
        for ( auto callIt = _mapWindowCall.begin(); callIt != _mapWindowCall.end(); )
        {
            if ( callIt->second != accountID )
            {
                ++callIt;
                continue;
            }
            (void)_calls.fail( callIt->first, OnlineError::kUnavailable ); // 창의 답을 기다리던 신청도 거둔다
            callIt = _mapWindowCall.erase( callIt );
        }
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
        const auto ledgerIt = _mapTradeToLedger.find( snapshot._tradeID );
        for ( int32 sideIndex = 0; sideIndex < 2; ++sideIndex )
        {
            if ( std::is_same_v<TKey, TradeInvitedPush> && sideIndex == 0 )
                continue; // 신청한 쪽은 응답으로 알게 된다
            const AccountID   accountID = snapshot._arrSide[sideIndex]._accountID;
            TradeNotification push;
            push._snapshot = snapshot;
            if ( ledgerIt != _mapTradeToLedger.end() )
                collectBalances( ledgerIt->second, accountID, push._listBalance );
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
        vector<LedgerBalanceChange> listChange;
        ledger.appendAccountChanges( listChange );
        _pBalanceNotification->notifyChanges( listChange ); // 지갑은 서버의 잔액 변경 알림으로 맞는다 — 게임이 정산 잔액을 옮기지 않는다
    }

    void TradeService::collectBalances( const LedgerTransferResult& ledger, AccountID accountID, vector<LedgerBalance>& outListBalance )
    {
        for ( const LedgerTransferResult::HolderBalance& holderBalance : ledger._listHolderBalance )
        {
            if ( holderBalance._holder._type == LedgerHolderType::Account && holderBalance._holder._accountID == accountID )
                outListBalance.push_back( holderBalance._balance ); // `_version` 은 와이어에 싣지 않는다
        }
    }

    // 다른 서버에 접속한 계정에게 가는 알림이다. 받는 서버가 표의 `OnlineRelayedPushDesc` 줄로 자기 빌드의 번호와 B 를 만든다(OnlinePushRelay.h).
    const OnlinePushRelayEntry kTradeRelay{ "Trade", TradeProtocol::Table{} };
} // namespace sw
