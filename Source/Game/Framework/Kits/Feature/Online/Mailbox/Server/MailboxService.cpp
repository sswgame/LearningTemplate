#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Mailbox/Server/MailboxService.h"

#include "Core/Base/Constants.h"
#include "Core/Math/SecureRandom.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IBalanceChangedListener.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlinePushRelay.h"
#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IOfflinePushSink.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

#include "Foundation/Network/Message/INetMessageHandler.h"

namespace sw
{
    namespace
    {
        /** @brief 만료 정리의 처리 하나 — 지표 라벨과 그 수를 세는 통계 칸입니다. `MailboxService::_arrExpiredCounter` 가 같은 줄 번호로 지표를 든다. */
        struct ExpiryAction
        {
            const utf8* _pName;
            int32 MailboxSweepStats::* _pCount;
        };
        constexpr ExpiryAction kArrExpiryAction[] = {
            {"discarded", &MailboxSweepStats::_discardedCount},
            { "returned",  &MailboxSweepStats::_returnedCount},
            {  "removed",   &MailboxSweepStats::_removedCount},
        };

        /** @brief 저장소 스레드가 쓰는 요청 쪽 값입니다. 복사한 값이며 서비스 멤버를 건드리지 않습니다. */
        struct MailboxCallInput
        {
            const ILedgerPolicy&        _policy;         ///< 서비스의 `_pLedgerPolicy` 다. 참조 멤버라 `MailboxCallInput input{ policy };` 로만 만든다
            vector<ServiceMailCampaign> _listCampaign{}; ///< 목록 첫 페이지에 끼울 활성 캠페인이다
            AccountID                   _accountID{ kInvalidAccountID };
            UnixMilliseconds            _now{};
            Duration                    _claimedRetention{};
            int32                       _maxClaimAllCount{ 0 };
            int32                       _maxClaimAllScanCount{ 0 };
            uint64                      _issueSeed{ 0 }; ///< 받기가 발행하는 장비 개체의 보안 난수. 저장소 재시도 바깥에서 한 번 뽑는다
            // 아래는 소포가 쓴다. 정책은 복사본이고 포인터는 서버 조립보다 오래 사는 포트다
            MailboxParcelSettings    _parcel{};
            const IAccountNameIndex* _pNameIndex{ nullptr };
            const IAccountBlockList* _pBlockList{ nullptr };
            uint64                   _keyHigh{ 0 };
            uint64                   _keyLow{ 0 };
            int32                    _lossRoll{ 0 };
        };

        /** @brief 메서드마다의 저장 함수입니다. 오버로드라 표에 메서드를 더하고 줄을 빠뜨리면 컴파일되지 않습니다. */
        struct MailboxStoreJobs
        {
            static MailboxServiceResult run( NetMessageKey<MailboxListMethod>, IServiceStoreConnection& connection, const MailboxListRequest& request, const MailboxCallInput& input, MailboxListReply& outReply )
            {
                return MailboxStoreLogic::listMail( connection, input._accountID, input._now, input._listCampaign, request, outReply );
            }

            static MailboxServiceResult run( NetMessageKey<MailboxMarkReadMethod>, IServiceStoreConnection& connection, const MailboxMailRequest& request, const MailboxCallInput& input, MailboxResultReply& outReply )
            {
                const MailboxServiceResult serviceResult = MailboxStoreLogic::markRead( connection, input._accountID, request._mailKey );
                outReply._result                         = serviceResult._result;
                return serviceResult;
            }

            static MailboxServiceResult run( NetMessageKey<MailboxClaimMethod>, IServiceStoreConnection& connection, const MailboxMailRequest& request, const MailboxCallInput& input, MailboxClaimReply& outReply )
            {
                MailboxStoreLogic::ClaimInput claimInput;
                claimInput._mailKey                      = request._mailKey;
                claimInput._accountID                    = input._accountID;
                claimInput._now                          = input._now;
                claimInput._claimedRetention             = input._claimedRetention;
                claimInput._type                         = request._type;
                claimInput._issueSeed                    = input._issueSeed;
                const MailboxServiceResult serviceResult = MailboxStoreLogic::claim( connection, claimInput, input._policy, outReply );
                outReply._result                         = serviceResult._result;
                return serviceResult;
            }

            static MailboxServiceResult run( NetMessageKey<MailboxClaimAllMethod>, IServiceStoreConnection& connection, const OnlineNoBody& /*request*/, const MailboxCallInput& input, MailboxClaimReply& outReply )
            {
                return MailboxStoreLogic::claimAll( connection, input._accountID, input._now, input._claimedRetention, input._issueSeed, input._maxClaimAllCount, input._maxClaimAllScanCount,
                                                    input._policy, outReply );
            }

            static MailboxServiceResult run( NetMessageKey<MailboxDeleteMethod>, IServiceStoreConnection& connection, const MailboxMailRequest& request, const MailboxCallInput& input, MailboxResultReply& outReply )
            {
                const MailboxServiceResult serviceResult = MailboxStoreLogic::deleteMail( connection, input._accountID, request._mailKey );
                outReply._result                         = serviceResult._result;
                return serviceResult;
            }

            static MailboxServiceResult run( NetMessageKey<MailboxSendParcelMethod>, IServiceStoreConnection& connection, const MailboxParcelRequest& request, const MailboxCallInput& input, MailboxParcelReply& outReply )
            {
                SW_ASSERT( input._pNameIndex != nullptr ); // `initialize` 가 거절한다
                const MailboxStoreLogic::ParcelInput parcel{ input._parcel, *input._pNameIndex, input._pBlockList, input._accountID, input._keyHigh, input._keyLow, input._now, input._lossRoll };
                return MailboxStoreLogic::sendParcel( connection, request, parcel, input._policy, outReply );
            }

            static MailboxServiceResult run( NetMessageKey<MailboxReturnParcelMethod>, IServiceStoreConnection& connection, const MailboxMailRequest& request, const MailboxCallInput& input, MailboxResultReply& outReply,
                                             vector<LedgerBalanceChange>& outListChange )
            {
                const MailboxServiceResult serviceResult = MailboxStoreLogic::returnParcel( connection, input._accountID, request._mailKey, input._now, outListChange );
                outReply._result                         = serviceResult._result;
                return serviceResult;
            }
        };

        /** @brief 저장 작업의 답에 다른 계정의 잔액 변경(돌려보내기)을 더한 것입니다. */
        template <typename TReply>
        struct MailboxCallDone : ServiceStoreCallResult<MailboxServiceResult, TReply>
        {
            vector<LedgerBalanceChange> _listChange{};
        };
    } // namespace

    MailboxService::MailboxService()
        : _listCampaign{}
        , _settings{}
        , _pLedgerPolicy{ nullptr }
        , _presenceFinds{}
        , _arrExpiredCounter{}
        , _now{ 0 }
        , _sweepPass{}
        , _sweepJob{}
        , _campaignJob{}
        , _notificationJob{}
    {
    }

    MailboxService::~MailboxService()
    {
        SW_ASSERT( _calls.isEmpty() );
    }

    bool MailboxService::initialize( ServiceStore& store, const ILedgerPolicy& ledgerPolicy, const Desc& settings, MetricRegistry& metricRegistry )
    {
        if ( ConfigRangeUtil::validateRanges( settings._delivery, "MailboxService (mailbox kit _delivery)" ) == false )
            return false;
        if ( settings._claimedRetentionDays <= 0 )
        {
            SW_LOG_ERROR_ID( "MailboxService.ClaimedRetentionMissing", "MailboxService needs a claimed-mail retention above zero (claimedRetentionMs %#)", settings.getClaimedRetention().toMilliseconds() );
            return false;
        }
        if ( settings._maxClaimAllCount <= 0 || settings._maxClaimAllScanCount < settings._maxClaimAllCount )
        {
            SW_LOG_ERROR_ID( "MailboxService.ClaimAllLimitsMissing", "MailboxService needs _maxClaimAllCount above zero (%#) and _maxClaimAllScanCount at least that (%#) from the mailbox kit settings",
                             settings._maxClaimAllCount, settings._maxClaimAllScanCount );
            return false;
        }
        if ( ConfigRangeUtil::validateRanges( settings._parcel, "MailboxService (mailbox kit _parcel)" ) == false )
            return false;
        const bool bTimingValid = settings._parcel._retention > Duration::zero() && settings._parcel._deliveryDelay >= Duration::zero();
        if ( bTimingValid == false || LedgerAssetID::isValid( settings._parcel._feeCurrency ) == false )
        {
            SW_LOG_ERROR_ID( "MailboxService.ParcelPolicyInvalid", "MailboxService needs a parcel retention above zero and a valid fee currency ('%#')", settings._parcel._feeCurrency );
            return false;
        }
        if ( settings._pScheduler == nullptr )
        {
            SW_LOG_ERROR_ID( "MailboxService.SchedulerMissing", "MailboxService needs the server's schedule table (expiry sweep job)" );
            return false;
        }
        _store.linkStore( &store );
        _settings      = settings;
        _pLedgerPolicy = &ledgerPolicy;
        _campaignJob.setPeriod( settings._delivery._campaignRefresh );
        _notificationJob.setPeriod( settings._delivery._notificationInterval ); // 0 이면 알림을 보내지 않는다
        _presenceFinds.link( settings._pPresence );
        static_assert( SW_COUNT_OF( _arrExpiredCounter ) == SW_COUNT_OF( kArrExpiryAction ), "만료 처리마다 지표가 하나다" );
        for ( size_t actionIndex = 0; actionIndex < SW_COUNT_OF( kArrExpiryAction ); ++actionIndex )
        {
            const vector<MetricRegistry::Label> listLabel{
                MetricRegistry::Label{ "action", kArrExpiryAction[actionIndex]._pName }
            };
            _arrExpiredCounter[actionIndex] = metricRegistry.registerCounter( "mailbox_expired_total", "Expired mail handled by the sweep", listLabel );
        }
        ServiceScheduler::ScheduleDef schedule;
        schedule._jobID    = kSweepJobID;
        schedule._type     = ScheduleType::Interval;
        schedule._interval = settings._sweepInterval;
        if ( settings._pScheduler->registerJob( schedule, SW_DELEGATE_METHOD( ScheduledJobFunction, &MailboxService::onScheduledRun, this ) ) == false )
        {
            SW_LOG_ERROR_ID( "MailboxService.MailboxServiceSweepJobCould", "MailboxService: the sweep job could not be scheduled (sweepInterval %# must be at least a minute)", schedule._interval.toMilliseconds() );
            return false;
        }
        initializeCalls( metricRegistry, OnlineServerKitName::kMailbox, true );
        return true;
    }

    void MailboxService::shutdown()
    {
        _store.flushUntilIdle( [this]
        { return isIdle(); }, []
        { return 0; } );
        _calls.abandonAll();
        setReady( false );       // 저장소를 놓은 뒤 온 요청이 빈 저장소로 가지 않게 한다
        _presenceFinds.unlink(); // 기다리던 찾기의 알림을 잃는다. 우편은 목록에 있다
        _store.linkStore( nullptr );
        detachHost();
    }

    void MailboxService::update( UnixMilliseconds now )
    {
        _now = now;
        if ( _store.hasStore() == false )
            return;
        if ( _campaignJob.tryStart( now ) )
        {
            _store.submit( []( IServiceStoreConnection& connection )
            {
                ServiceStoreRead<vector<ServiceMailCampaign>> read;
                read._result = ServiceMailCampaign::listCampaigns( connection, read._value );
                return read;
            }, [this]( ServiceStoreRead<vector<ServiceMailCampaign>>& read, ServiceStoreCompletion completion )
            { completeCampaignRefresh( read._result, read._value, completion ); } );
        }
        if ( _sweepJob.tryStart( now ) )
        {
            const int32 batchCount = _settings._delivery._sweepBatchCount;
            _store.submit( [now, batchCount, pass = _sweepPass]( IServiceStoreConnection& connection )
            {
                MailboxSweepStats stats;
                MailboxStoreLogic::sweepExpired( connection, now, batchCount, pass, stats );
                return stats;
            }, [this]( const MailboxSweepStats& stats, ServiceStoreCompletion completion )
            { completeSweep( stats, completion ); } );
        }
        if ( getAttachedHost() != nullptr && _notificationJob.tryStart( now ) )
        {
            const int32 batchCount = _settings._delivery._notificationBatchCount;
            _store.submit( [now, batchCount]( IServiceStoreConnection& connection )
            {
                ServiceStoreRead<vector<ServiceMailNotification>> read;
                read._result = ServiceMailStore::claimNotifications( connection, now, batchCount, read._value );
                return read;
            }, [this]( ServiceStoreRead<vector<ServiceMailNotification>>& read )
            { completeNotifications( read._result, read._value ); } );
        }
        _calls.publishPendingCount();
    }

    void MailboxService::completeNotifications( ServiceStoreResult result, vector<ServiceMailNotification>& inoutListNotification )
    {
        _notificationJob.finish();
        if ( result == ServiceStoreResult::Invalid )
            SW_LOG_ERROR_ID( "MailboxService.MailboxServiceNewMailNotification", "MailboxService: a new-mail notice record is corrupt - notices stop until it is fixed" );
        OnlineServiceHost* const pHost = getAttachedHost();
        if ( result != ServiceStoreResult::Ok || pHost == nullptr )
            return; // Conflict 는 다른 서버가 가져갔다. 그 밖은 다음 주기에 다시 한다
        if ( static_cast<int32>( inoutListNotification.size() ) == _settings._delivery._notificationBatchCount )
            _notificationJob.request(); // 더 있을 수 있으므로 다음 틱에 바로 다시 가져간다
        for ( ServiceMailNotification& notification : inoutListNotification )
        {
            const AccountID accountID = notification._recipientAccountID;
            MailboxNewMail  newMail{ std::move( notification._mailKey ), std::move( notification._titleKey ) };
            BitWriter       body;
            const bool      bWritten = MailboxProtocol::MessageTypes::write( body, newMail );
            if ( bWritten && pHost->sendPush( accountID, MailboxProtocol::Table::getPushTypeOf<MailboxNewMailPush>(), body ) )
                continue; // 이 서버에 붙어 있다
            const bool bFinding = _presenceFinds.submitFindByAccount( accountID, accountID, [this, accountID, newMail = std::move( newMail )]( const AccountPresenceResult& result )
            { handleMailPresenceResult( accountID, result, newMail ); } );
            if ( bFinding == false )
                sendOfflinePush( accountID ); // 서버가 하나이고 붙어 있지 않다
        }
    }

    void MailboxService::notifyAccountBalances( AccountID accountID, const MailboxServiceResult& serviceResult, const vector<LedgerBalance>& listBalance ) const
    {
        const bool bNothingChanged = serviceResult.isFailed() || listBalance.empty() || _settings._pBalanceNotification == nullptr;
        if ( bNothingChanged )
            return;
        _settings._pBalanceNotification->notifyBalancesChanged( accountID, listBalance ); // 지갑은 서버의 잔액 변경 알림으로 맞는다 — 게임이 응답의 잔액을 옮기지 않는다
    }

    void MailboxService::handleMailPresenceResult( AccountID accountID, const AccountPresenceResult& result, const MailboxNewMail& newMail )
    {
        // 계정은 찾기 결과가 아니라 맡길 때 잡은 값이다. 결과의 계정 id 는 접속해 있지 않으면 0 이라 기기 푸시가 나가지 않았다
        const bool bOnOtherServer = result.isOnline() && _presenceFinds.hasPresence();
        if ( bOnOtherServer && _presenceFinds.getPresence()->sendRemotePush<MailboxProtocol::Table, MailboxNewMailPush>( accountID, newMail ) )
            return; // 다른 서버에 붙어 있다
        // 찾기 실패(접속 여부를 모름)도 기기 푸시로 알린다. 접속해 있었다면 한 번 더 받을 뿐이고, 알림 기록은 이미 가져와 다시 돌지 않는다
        sendOfflinePush( accountID );
    }

    void MailboxService::sendOfflinePush( AccountID accountID )
    {
        if ( _settings._pOfflinePush == nullptr || accountID == kInvalidAccountID )
            return;
        _settings._pOfflinePush->sendOfflinePush( accountID, "push.mail.title", "push.mail.body", "mailbox", _now ); // 도배 제한에 걸리면 보내지 않는다. 우편은 목록에 있다
    }

    void MailboxService::onScheduledRun( const ScheduledRun& run )
    {
        _sweepJob.holdRun( run );
    }

    void MailboxService::onServiceTick( OnlineServiceHost& host, UnixMilliseconds now )
    {
        (void)attachHostOnce( host );
        update( now );
    }

    template <typename TKey>
    void MailboxService::handleCall( OnlineServerCall<TKey> call, const OnlineCallContext& context, const typename MethodOf<TKey>::Request& request )
    {
        if ( _store.hasStore() == false )
        {
            (void)fail( call, OnlineError::kUnavailable ); // 내려가는 중이다
            return;
        }
        SW_ASSERT( _pLedgerPolicy != nullptr ); // 저장소가 있으면 `initialize` 를 지났다
        if constexpr ( std::is_same_v<TKey, MailboxSendParcelMethod> )
        {
            if ( _settings._pNameIndex == nullptr )
            {
                (void)fail( call, OnlineError::kUnavailable ); // 계정 키트가 없는 구성은 받는 사람을 이름으로 찾지 못한다
                return;
            }
        }
        MailboxCallInput input{ *_pLedgerPolicy };
        input._accountID            = context._accountID;
        input._now                  = context._now;
        input._claimedRetention     = _settings.getClaimedRetention();
        input._maxClaimAllCount     = _settings._maxClaimAllCount;
        input._maxClaimAllScanCount = _settings._maxClaimAllScanCount;
        if constexpr ( std::is_same_v<TKey, MailboxClaimMethod> || std::is_same_v<TKey, MailboxClaimAllMethod> )
            input._issueSeed = SecureRandom::nextUint64();
        if constexpr ( std::is_same_v<TKey, MailboxListMethod> )
        {
            if ( request._cursor.empty() ) // 캠페인은 첫 페이지 앞에 끼운다
                input._listCampaign = _listCampaign;
        }
        if constexpr ( std::is_same_v<TKey, MailboxSendParcelMethod> )
        {
            // 요금 · 분실 · 받는 사람은 서버가 정한다. 요청 본문에는 이름 · 첨부 · 착불 · 보험만 있다
            input._parcel     = _settings._parcel;
            input._pNameIndex = _settings._pNameIndex;
            input._pBlockList = _settings._pBlockList;
            input._keyHigh    = context._idempotencyKey.getHigh();
            input._keyLow     = context._idempotencyKey.getLow();
            input._lossRoll   = static_cast<int32>( SecureRandom::nextUint64() % constant::ratio::kPermille<uint64> );
        }
        _store.submit( [request, input = std::move( input )]( IServiceStoreConnection& connection )
        {
            MailboxCallDone<typename MethodOf<TKey>::Reply> done;
            if constexpr ( std::is_same_v<TKey, MailboxReturnParcelMethod> )
                done._serviceResult = MailboxStoreJobs::run( NetMessageKey<TKey>{}, connection, request, input, done._reply, done._listChange );
            else
                done._serviceResult = MailboxStoreJobs::run( NetMessageKey<TKey>{}, connection, request, input, done._reply );
            return done;
        }, [this, call, accountID = context._accountID]( const MailboxCallDone<typename MethodOf<TKey>::Reply>& done )
        {
            if constexpr ( std::is_same_v<typename MethodOf<TKey>::Reply, MailboxClaimReply> || std::is_same_v<typename MethodOf<TKey>::Reply, MailboxParcelReply> )
                notifyAccountBalances( accountID, done._serviceResult, done._reply._listBalance );
            else
                (void)accountID; // 잔액 알림이 있는 메서드만 쓴다(캡처에는 [[maybe_unused]] 를 달 수 없다)
            if ( _settings._pBalanceNotification != nullptr && done._listChange.empty() == false )
                _settings._pBalanceNotification->notifyChanges( done._listChange ); // 돌려받은 보낸 계정이 접속해 있으면 지갑이 바로 맞는다
            (void)finish( call, done._serviceResult, done._reply );                 // 모르는 표지는 호출 표가 경고한다
        } );
    }

    // 프로토콜 표의 메서드마다 한 벌 — 몸통이 이 TU 에 있어 표가 부르는 꼴을 여기서 만든다
    template void MailboxService::handleCall<MailboxListMethod>( OnlineServerCall<MailboxListMethod>, const OnlineCallContext&, const MailboxListRequest& );
    template void MailboxService::handleCall<MailboxMarkReadMethod>( OnlineServerCall<MailboxMarkReadMethod>, const OnlineCallContext&, const MailboxMailRequest& );
    template void MailboxService::handleCall<MailboxClaimMethod>( OnlineServerCall<MailboxClaimMethod>, const OnlineCallContext&, const MailboxMailRequest& );
    template void MailboxService::handleCall<MailboxClaimAllMethod>( OnlineServerCall<MailboxClaimAllMethod>, const OnlineCallContext&, const OnlineNoBody& );
    template void MailboxService::handleCall<MailboxDeleteMethod>( OnlineServerCall<MailboxDeleteMethod>, const OnlineCallContext&, const MailboxMailRequest& );
    template void MailboxService::handleCall<MailboxSendParcelMethod>( OnlineServerCall<MailboxSendParcelMethod>, const OnlineCallContext&, const MailboxParcelRequest& );
    template void MailboxService::handleCall<MailboxReturnParcelMethod>( OnlineServerCall<MailboxReturnParcelMethod>, const OnlineCallContext&, const MailboxMailRequest& );

    void MailboxService::completeSweep( const MailboxSweepStats& stats, ServiceStoreCompletion completion )
    {
        _sweepJob.finish();
        _sweepPass = stats._pass;
        for ( size_t actionIndex = 0; actionIndex < SW_COUNT_OF( kArrExpiryAction ); ++actionIndex )
        {
            const int32 count = stats.*kArrExpiryAction[actionIndex]._pCount;
            if ( _arrExpiredCounter[actionIndex] != nullptr && count > 0 )
                _arrExpiredCounter[actionIndex]->add( static_cast<uint64>( count ) );
        }
        if ( _settings._pBalanceNotification != nullptr )
            _settings._pBalanceNotification->notifyChanges( stats._listChange ); // 돌려받은 계정이 접속해 있으면 지갑이 바로 맞는다
        if ( _sweepPass.hasMore() )
        {
            _sweepJob.request(); // 바퀴가 남았으므로 다음 틱에 바로 잇는다
            return;
        }
        if ( _sweepPass._failedCount > 0 && completion.isCancelled() == false ) // 종료 때문에 취소된 정리는 경고하지 않는다
            SW_LOG_WARNING_ID( "MailboxService.MailSweepLeftExpired", "Mail sweep left %# expired mails for the next pass", _sweepPass._failedCount );
        ScheduledRun run;
        if ( _sweepJob.takeHeldRun( run ) )
            _settings._pScheduler->completeRun( run, _sweepPass._failedCount == 0 ); // 남은 것이 있으면 실패로 적어 다음 회차가 다시 본다
    }

    void MailboxService::completeCampaignRefresh( ServiceStoreResult result, vector<ServiceMailCampaign>& inoutListCampaign, ServiceStoreCompletion completion )
    {
        _campaignJob.finish();
        if ( result != ServiceStoreResult::Ok )
        {
            if ( completion.isCancelled() == false ) // 종료 때문에 취소된 읽기는 경고하지 않고 캐시를 그대로 둔다
                SW_LOG_WARNING_ID( "MailboxService.MailCampaignsCouldNot", "Mail campaigns could not be read - keeping the cached list" );
            return;
        }
        _listCampaign.clear();
        for ( ServiceMailCampaign& campaign : inoutListCampaign )
        {
            if ( campaign.isActive( _now ) || campaign._start > _now )
                _listCampaign.push_back( std::move( campaign ) );
        }
    }

    const OnlinePushRelayEntry kMailboxRelay{ "Mailbox", MailboxProtocol::Table{} };
} // namespace sw
