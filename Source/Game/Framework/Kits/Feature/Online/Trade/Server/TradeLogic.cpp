#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Server/TradeLogic.h"

#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

namespace sw
{
    /** @brief 거래 요청 하나의 입력입니다. 저장소 스레드가 읽는 값 복사입니다. */
    struct TradeCallInput
    {
        TradeCommand     _command{};
        uint64           _tradeID{ 0 };
        AccountID        _fromID{ kInvalidAccountID };
        AccountID        _toID{ kInvalidAccountID };
        uint64           _seed{ 0 };
        uint64           _requestTag{ 0 };
        UnixMilliseconds _now{ 0 };
        TradeOperation   _operation{ TradeOperation::Invite };
    };

    namespace
    {
        /** @brief 거래 일이 완료로 넘기는 값입니다. */
        struct TradeCallResult
        {
            TradeCompletion       _completion{};
            vector<TradeSnapshot> _listChanged{};
        };

        /** @brief 저장소 스레드에서 도는 거래 일입니다. 서비스 멤버를 만지지 않고 인자로 받은 값만 씁니다. */
        struct TradeStoreJobs
        {
            static TradeCallResult runCall( IServiceStoreConnection& connection, const ITradePolicy& policy, const ILedgerPolicy& ledgerPolicy, const IAccountBlockList* pBlockList,
                                            uint64 serverID, const TradeLogicDesc& settings, const TradeCallInput& input )
            {
                TradeCallResult  done;
                TradeCompletion& completion = done._completion;
                completion._operation       = input._operation;
                completion._requestTag      = input._requestTag;
                const UnixMilliseconds now  = input._now;
                TradeStoreLogic        logic{ connection, policy, ledgerPolicy, serverID, settings };
                switch ( input._operation )
                {
                    case TradeOperation::Invite:
                    {
                        completion._result = logic.invite( input._fromID, input._toID, input._seed, now, pBlockList, completion._snapshot );
                        break;
                    }
                    case TradeOperation::Expire:
                    {
                        completion._result = logic.closeIfIdle( input._tradeID, now, completion._snapshot );
                        break;
                    }
                    case TradeOperation::Leave:
                    {
                        completion._result = logic.closeForAccount( input._fromID, input._command._reason, now, completion._snapshot );
                        break;
                    }
                    case TradeOperation::Recover:
                    {
                        completion._result = logic.recoverOwned( now, done._listChanged );
                        break;
                    }
                    case TradeOperation::Respond:
                    case TradeOperation::SetOffer:
                    case TradeOperation::Lock:
                    case TradeOperation::Confirm:
                    case TradeOperation::Cancel:
                    {
                        completion._result = logic.applyCommand( input._tradeID, input._command, now, completion._snapshot, completion._ledger );
                        break;
                    }
                }
                const bool bChanged = input._operation != TradeOperation::Recover && completion._snapshot._tradeID != 0 &&
                                      ( completion._result == TradeResult::Ok || completion._snapshot.isClosed() );
                if ( bChanged )
                    done._listChanged.push_back( completion._snapshot );
                return done;
            }
        };
    } // namespace

    TradeLogic::TradeLogic()
        : _completionBuffer{}
        , _updateBuffer{}
        , _mapTradeToDeadline{}
        , _deadlineScanCount{}
        , _nextDeadline{ UnixMilliseconds::max() }
        , _settings{}
        , _pPolicy{ nullptr }
        , _pLedgerPolicy{ nullptr }
        , _pBlockList{ nullptr }
        , _serverID{ 0 }
        , _nextSeed{ 0 }
        , _recoverAt{}
        , _store{}
    {
    }

    void TradeLogic::initialize( ServiceStore& store, const ITradePolicy& policy, const ILedgerPolicy& ledgerPolicy, uint64 serverID, const TradeLogicDesc& settings )
    {
        SW_ASSERT( settings._idleTimeout > Duration::zero() && settings._inviteTimeout > Duration::zero() ); // 거래 키트 설정의 필수 칸이다 — 0 이면 열리자마자 시한이 끝난다
        _store.linkStore( &store );
        _pPolicy       = &policy;
        _pLedgerPolicy = &ledgerPolicy;
        _serverID      = serverID;
        _settings      = settings;
        _nextSeed      = Hash::compute( serverID );
    }

    void TradeLogic::shutdown()
    {
        _mapTradeToDeadline.clear();
        _nextDeadline = UnixMilliseconds::max();
        _store.linkStore( nullptr );
    }

    void TradeLogic::recoverOwnedTrades( UnixMilliseconds now )
    {
        _recoverAt         = UnixMilliseconds{};
        TradeCallInput job = makeCallInput( TradeOperation::Recover, uint64{ 0 }, now );
        submitCall( std::move( job ) );
    }

    void TradeLogic::invite( AccountID fromID, AccountID toID, UnixMilliseconds now, uint64 requestTag )
    {
        TradeCallInput job = makeCallInput( TradeOperation::Invite, requestTag, now );
        job._fromID        = fromID;
        job._toID          = toID;
        job._seed          = ++_nextSeed ^ static_cast<uint64>( now.count() );
        submitCall( std::move( job ) );
    }

    void TradeLogic::respondInvite( AccountID responderID, uint64 tradeID, bool bAccept, UnixMilliseconds now, uint64 requestTag )
    {
        TradeCommand command;
        command._instigatorID = responderID;
        command._kind         = bAccept ? TradeCommandKind::Accept : TradeCommandKind::Decline;
        submitCommand( TradeOperation::Respond, tradeID, command, now, requestTag );
    }

    void TradeLogic::setOffer( AccountID instigatorID, uint64 tradeID, const vector<LedgerAssetAmount>& listLeg, UnixMilliseconds now, uint64 requestTag )
    {
        TradeCommand command;
        command._instigatorID = instigatorID;
        command._kind         = TradeCommandKind::SetOffer;
        command._listLeg      = listLeg;
        submitCommand( TradeOperation::SetOffer, tradeID, command, now, requestTag );
    }

    void TradeLogic::lock( AccountID instigatorID, uint64 tradeID, UnixMilliseconds now, uint64 requestTag )
    {
        TradeCommand command;
        command._instigatorID = instigatorID;
        command._kind         = TradeCommandKind::Lock;
        submitCommand( TradeOperation::Lock, tradeID, command, now, requestTag );
    }

    void TradeLogic::confirm( AccountID instigatorID, uint64 tradeID, uint32 seenOwnRevision, uint32 seenPeerRevision, UnixMilliseconds now, uint64 requestTag )
    {
        TradeCommand command;
        command._instigatorID     = instigatorID;
        command._kind             = TradeCommandKind::Confirm;
        command._seenOwnRevision  = seenOwnRevision;
        command._seenPeerRevision = seenPeerRevision;
        submitCommand( TradeOperation::Confirm, tradeID, command, now, requestTag );
    }

    void TradeLogic::cancel( AccountID instigatorID, uint64 tradeID, UnixMilliseconds now, uint64 requestTag )
    {
        TradeCommand command;
        command._instigatorID = instigatorID;
        command._kind         = TradeCommandKind::Cancel;
        command._reason       = TradeCloseReason::CancelledByParty;
        submitCommand( TradeOperation::Cancel, tradeID, command, now, requestTag );
    }

    void TradeLogic::closeForAccount( AccountID accountID, TradeCloseReason reason, UnixMilliseconds now )
    {
        TradeCallInput job   = makeCallInput( TradeOperation::Leave, uint64{ 0 }, now );
        job._fromID          = accountID;
        job._command._reason = reason;
        submitCall( std::move( job ) );
    }

    void TradeLogic::update( UnixMilliseconds now )
    {
        if ( _recoverAt.count() != 0 && now >= _recoverAt )
            recoverOwnedTrades( now );
        if ( now < _nextDeadline )
            return;
        _deadlineScanCount.add();
        _nextDeadline = UnixMilliseconds::max(); // 훑으며 남은 것 가운데 가장 이른 것으로 다시 정한다
        for ( auto tradeIt = _mapTradeToDeadline.begin(); tradeIt != _mapTradeToDeadline.end(); )
        {
            if ( now < tradeIt->second )
            {
                _nextDeadline = MathUtil::min( _nextDeadline, tradeIt->second );
                ++tradeIt;
                continue;
            }
            TradeCallInput job = makeCallInput( TradeOperation::Expire, uint64{ 0 }, now );
            job._tradeID       = tradeIt->first;
            tradeIt            = _mapTradeToDeadline.erase( tradeIt ); // 결과가 닫힘이면 그대로 두고, 아직이면 다시 넣는다
            submitCall( std::move( job ) );
        }
    }

    TradeCallInput TradeLogic::makeCallInput( TradeOperation operation, uint64 requestTag, UnixMilliseconds now )
    {
        TradeCallInput input;
        input._operation  = operation;
        input._requestTag = requestTag;
        input._now        = now;
        return input;
    }

    void TradeLogic::submitCall( TradeCallInput&& input )
    {
        const ITradePolicy*      pPolicy       = _pPolicy;
        const ILedgerPolicy*     pLedgerPolicy = _pLedgerPolicy;
        const IAccountBlockList* pBlockList    = _pBlockList;
        const uint64             serverID      = _serverID;
        const uint64             tradeID       = input._tradeID; // 인자 평가 순서가 정해져 있지 않아 이동 전에 꺼낸다
        const UnixMilliseconds   now           = input._now;
        SW_ASSERT( pPolicy != nullptr && pLedgerPolicy != nullptr ); // `initialize` 앞의 요청이다
        _store.submit( [pPolicy, pLedgerPolicy, pBlockList, serverID, settings = _settings, input = std::move( input )]( IServiceStoreConnection& connection )
        { return TradeStoreJobs::runCall( connection, *pPolicy, *pLedgerPolicy, pBlockList, serverID, settings, input ); },
                       [this, tradeID, now]( TradeCallResult& done )
        {
            const bool bRetryLater = OnlineError::isRetryable( done._completion._result._errorCode ); // 저장소에 닿지 못했거나(kUnavailable) 충돌에 거듭 졌다(kBusy)
            if ( bRetryLater && done._completion._operation == TradeOperation::Expire )
                retryExpiry( tradeID, now );
            if ( bRetryLater && done._completion._operation == TradeOperation::Recover )
                _recoverAt = now + TradeConstant::kExpiryRetry;
            applyCompletion( std::move( done._completion ), done._listChanged );
        } );
    }

    void TradeLogic::applyCompletion( TradeCompletion&& completion, const vector<TradeSnapshot>& listChanged )
    {
        for ( const TradeSnapshot& changed : listChanged )
        {
            trackTrade( changed );
            _updateBuffer.push( changed );
        }
        if ( completion._operation == TradeOperation::Expire && completion._result == TradeResult::WrongState )
            trackTrade( completion._snapshot ); // 아직 시한 전이다. 그사이 바뀌었으므로 새 시한으로 다시 확인한다
        if ( completion._requestTag != 0 )
            _completionBuffer.push( std::move( completion ) );
    }

    void TradeLogic::retryExpiry( uint64 tradeID, UnixMilliseconds now )
    {
        setDeadline( tradeID, now + TradeConstant::kExpiryRetry ); // 잊으면 당사자가 시한을 알림으로 받지 못한다. 저장소가 돌아오면 닫힌다
    }

    void TradeLogic::submitCommand( TradeOperation operation, uint64 tradeID, const TradeCommand& command, UnixMilliseconds now, uint64 requestTag )
    {
        TradeCallInput job = makeCallInput( operation, requestTag, now );
        job._tradeID       = tradeID;
        job._command       = command;
        submitCall( std::move( job ) );
    }

    void TradeLogic::trackTrade( const TradeSnapshot& snapshot )
    {
        if ( snapshot._tradeID == 0 )
            return;
        if ( snapshot.isClosed() )
        {
            _mapTradeToDeadline.erase( snapshot._tradeID );
            return;
        }
        setDeadline( snapshot._tradeID, _settings.computeIdleDeadline( snapshot ) );
    }

    void TradeLogic::setDeadline( uint64 tradeID, UnixMilliseconds deadline )
    {
        _mapTradeToDeadline[tradeID] = deadline;
        _nextDeadline                = MathUtil::min( _nextDeadline, deadline );
    }
} // namespace sw
