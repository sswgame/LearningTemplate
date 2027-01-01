#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyService.h"

#include "Core/Container/map.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/DevOnlineExtension.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/CurrencyCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyDevExtension.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyMarketLogic.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyStoreLogic.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyWorkshopJob.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/IReceiptValidator.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/LedgerAuditReport.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlinePushRelay.h"
#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Config/Server/RemoteConfig.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    /** @brief 스토어 하나의 환불 조회 기준 시각입니다. */
    struct EconomyRefundCursor
    {
        string           _storeName{};
        UnixMilliseconds _lastRead{};
    };

    namespace
    {
        struct EconomyServiceInternal
        {
            /** @brief 저장 작업이 요청의 멱등 키를 써야 하는 메서드입니다. 표에서 멱등 키가 필수인 메서드 가운데 분개 키를 거래 id 로 만드는 영수증 묶음만 뺍니다. */
            static constexpr bool needsIdempotencyKey( uint16 method )
            {
                return EconomyProtocol::Table::needsIdempotencyKey( method ) && EconomyProtocol::getMethodGroup( method ) != EconomyMethodGroup::Receipt;
            }

            /** @brief 보안 난수 하나를 @p outRoll 에 채웁니다. 난수원이 없거나 실패하면 `SW_FALSE` 입니다. */
            static uint8 fillRoll( INetSecurityProvider* pRandomSource, uint64& outRoll )
            {
                const bool bFilled = pRandomSource != nullptr && pRandomSource->fillRandomBytes( reinterpret_cast<uint8*>( &outRoll ), static_cast<int32>( sizeof( outRoll ) ) );
                return bFilled ? SW_TRUE : SW_FALSE;
            }

            static string makeJournalKey( AccountID accountID, const NetIdempotencyKey& key )
            {
                return LedgerJournalKey::makeFromIdempotency( LedgerJournalKey::makeAccountScope( accountID ), key.getHigh(), key.getLow() );
            }

            /** @brief 호스트 호출의 공통 칸을 채운 요청입니다. */
            template <typename TKey>
            static EconomyService::Call makeCall( const OnlineCallContext& context )
            {
                EconomyService::Call call{ context._now };
                call._method         = EconomyProtocol::Table::getIDOf<TKey>();
                call._accountID      = context._accountID;
                call._idempotencyKey = context._idempotencyKey;
                return call;
            }
        };

        /** @brief 계정의 서버 전체 영수증 지급 요청 창 `econ/rcpt/<계정 16진>` 입니다. */
        constexpr utf8 kReceiptRedeemWindowKeyLayout[] = "econ/rcpt/%x";
        using ReceiptRedeemWindowKey                   = ServiceKey<kReceiptRedeemWindowKeyLayout>;
        /** @brief 거래소 쓰기 요청을 세는 서버 전체 창의 키 `econ/market/<계정 16진>` 입니다. */
        constexpr utf8 kMarketRequestWindowKeyLayout[] = "econ/market/%x";
        using MarketRequestWindowKey                   = ServiceKey<kMarketRequestWindowKeyLayout>;

        /** @brief 환불 회수 한 번이 완료로 넘기는 값입니다. */
        struct EconomyRefundResult
        {
            ReceiptRefundNotification   _notification{};
            vector<LedgerBalanceChange> _listChange{};
            EconomyServiceResult        _serviceResult{ EconomyServiceResult::fail( OnlineError::kUnavailable ) };
        };

        /** @brief 거래소 구매 한 번이 완료로 넘기는 값입니다. */
        struct EconomyMarketPurchase
        {
            EconomyPurchaseReply  _reply{};
            vector<LedgerBalance> _listSellerBalance{};
            uint64                _sellerID{ 0 };
            EconomyServiceResult  _serviceResult{ EconomyServiceResult::fail( OnlineError::kUnavailable ) };
        };
    } // namespace

    SW_DEFINE_DEV_ONLINE_EXTENSION( EconomyDevExtension, "the development receipt provider type (DevFeature_Server_Economy)" )

    EconomyService::EconomyService( MetricRegistry& metricRegistry )
        : _localCalls{}
        , _mapTicketToCall{}
        , _settings{}
        , _presenceFinds{}
        , _uniqueSetDeliveryInFlight{}
        , _uniqueSetDeliveryAlarmed{}
        , _deliveryScanCursor{}
        , _balanceNotification{ *this }
        , _metricRegistry{ metricRegistry }
        , _auditJob{}
        , _refundCursorJob{}
        , _deliveryJob{}
        , _listingExpiryPass{}
        , _listingExpiryJob{}
        , _bLastAuditBalanced{ SW_FALSE }
        , _bRefundCursorsRestored{ SW_FALSE }
        , _now{ 0 }
        , _pCheckedOffers{}
        , _pRefusedOffers{}
    {
    }

    EconomyService::~EconomyService()
    {
        SW_ASSERT( _calls.isEmpty() && _localCalls.isEmpty() );
    }

    bool EconomyService::initialize( ServiceStore& store, const Desc& settings )
    {
        const bool bMissingDependencies = settings._pCurrencyCatalog == nullptr || settings._pOfferCatalog == nullptr;
        if ( bMissingDependencies )
        {
            SW_LOG_ERROR_ID( "EconomyService.EconomyServiceNeedsCatalogs", "EconomyService needs both catalogs" );
            return false;
        }
        if ( ConfigRangeUtil::validateRanges( settings._policy, "EconomyService (economy kit _policy)" ) == false )
            return false;
        // 서명 없는 개발 전용 제공자는 개발 기능 DLL(DevFeature_Server_Economy)이 확장점을 올린 구성(개발)에서만 받는다. 배포는 그 DLL 과 가짜 코드를 짓지 않고, 이 거절은 2선 방어로 남긴다.
        const bool bDevValidatorRefused = settings._pReceiptRegistry != nullptr && settings._pReceiptRegistry->hasDevelopmentValidator() && DevOnlineExtension<EconomyDevExtension>::isRegistered() == false;
        if ( bDevValidatorRefused )
        {
            SW_LOG_ERROR_ID( "EconomyService.EconomyServiceRefusesDevelopmentOnly", "EconomyService refuses a development-only receipt validator in a build without the DevOnline unit (Shipping)" );
            return false;
        }
        const bool bBuyerLinksMissing = settings._pReceiptRegistry != nullptr && settings._pReceiptRegistry->needsExternalLinks() && settings._pExternalLinks == nullptr;
        if ( bBuyerLinksMissing )
        {
            SW_LOG_ERROR_ID( "EconomyService.EconomyServiceNeedsExternalLinks", "EconomyService: a receipt validator binds buyers to linked logins but the account kit's link port is missing" );
            return false;
        }
        if ( settings._refundRecovery.has_value() == false )
        {
            SW_LOG_ERROR_ID( "EconomyService.EconomyServiceNeedsRefundRecovery", "EconomyService needs a refund recovery policy (_refundRecovery: Debt or Unspent)" );
            return false;
        }
        if ( settings._pScheduler == nullptr )
        {
            SW_LOG_ERROR_ID( "EconomyService.EconomyServiceNeedsScheduler", "EconomyService needs the server's schedule table (ledger audit job)" );
            return false;
        }
        _store.linkStore( &store );
        _settings       = settings;
        _pCheckedOffers = nullptr;
        _pRefusedOffers = nullptr;
        if ( refreshCheckedOffers() == nullptr )
        {
            _store.linkStore( nullptr );
            return false;
        }
        if ( settings._pReceiptRegistry != nullptr )
            settings._pReceiptRegistry->setPendingLimits( settings._policy._maxPendingReceiptPerAccount, settings._policy._maxPendingReceiptCount );
        _refundCursorJob.setPeriod( settings._policy._refundCursorRetry ); // 첫 틱에 읽고, 못 읽었으면 이 간격 뒤에 다시 읽는다
        _deliveryJob.setPeriod( settings._policy._deliveryScanInterval );  // 기동 직후 한 번 읽는다
        _listingExpiryJob.setPeriod( settings._market._expirySweepInterval );
        _presenceFinds.link( settings._pPresence );
        ServiceScheduler::ScheduleDef schedule;
        schedule._jobID       = kAuditJobID;
        schedule._type        = ScheduleType::Daily;
        schedule._minuteOfDay = settings._policy._auditMinuteOfDay;
        if ( settings._pScheduler->registerJob( schedule, SW_DELEGATE_METHOD( ScheduledJobFunction, &EconomyService::onScheduledRun, this ) ) == false )
        {
            SW_LOG_ERROR_ID( "EconomyService.EconomyServiceLedgerAuditJob", "EconomyService: the ledger audit job could not be scheduled (minute of day %#)", settings._policy._auditMinuteOfDay );
            return false;
        }
        initializeCalls( _metricRegistry, OnlineServerKitName::kEconomy, true );
        return true;
    }

    void EconomyService::shutdown()
    {
        // 날아가던 검증을 먼저 Retry 로 끝낸다. 스토어 응답은 `update` 만 진행하므로 그대로 두면 아래 대기는 시한까지 서고 호출을 답 없이 버린다.
        if ( _settings._pReceiptRegistry != nullptr )
            _settings._pReceiptRegistry->shutdown();
        detachCallWindow( [this]( uint64 callID )
        { failCallByID( callID, OnlineError::kUnavailable ); } );
        // 영수증 검증 완료도 호출을 끝내므로 단계마다 같이 회수한다.
        _store.flushUntilIdle( [this]
        { return getOpenJobCount() == 0; }, [this]
        { return pollReceipts(); } );
        _calls.abandonAll();
        _localCalls.clear();
        _mapTicketToCall.clear();
        setReady( false );
        _presenceFinds.unlink(); // 잔액 알림 찾기가 이 객체를 부르지 않게 한다(저장 작업을 회수한 뒤 — 그 완료가 찾기를 낼 수 있다). 기다리던 알림은 버린다
        _store.linkStore( nullptr );
    }

    void EconomyService::submitCall( const Call& call, const ReplyDelegate& onReply )
    {
        startCall( call, _localCalls.open( onReply ) );
    }

    uint16 EconomyService::validateRequest( OnlineServiceHost& host, const OnlineCallContext& context )
    {
        const bool          bPaid   = EconomyProtocol::getMethodGroup( context._method ) != EconomyMethodGroup::None; // 값이 오가는 메서드다. 읽기와 창고는 플래그가 꺼져도 받는다
        const RemoteConfig* pConfig = host.getRemoteConfig();
        return bPaid && pConfig != nullptr && pConfig->isFeatureEnabled( kFeatureFlag, context._accountID, true ) == false ? OnlineError::kFeatureDisabled : OnlineError::kOk;
    }

    void EconomyService::handleCall( OnlineServerCall<EconomyGetWalletMethod> call, const OnlineCallContext& context, const EconomyWalletRequest& request )
    {
        Call economyCall    = EconomyServiceInternal::makeCall<EconomyGetWalletMethod>( context );
        economyCall._wallet = request;
        startCall( economyCall, call._callID );
    }

    void EconomyService::handleCall( OnlineServerCall<EconomyGetHistoryMethod> call, const OnlineCallContext& context, const EconomyHistoryRequest& request )
    {
        Call economyCall     = EconomyServiceInternal::makeCall<EconomyGetHistoryMethod>( context );
        economyCall._history = request;
        startCall( economyCall, call._callID );
    }

    void EconomyService::handleCall( OnlineServerCall<EconomyPurchaseMethod> call, const OnlineCallContext& context, const EconomyPurchaseRequest& request )
    {
        Call economyCall      = EconomyServiceInternal::makeCall<EconomyPurchaseMethod>( context );
        economyCall._purchase = request;
        startCall( economyCall, call._callID );
    }

    void EconomyService::handleCall( OnlineServerCall<EconomyRedeemReceiptMethod> call, const OnlineCallContext& context, const EconomyRedeemRequest& request )
    {
        const OnlineServiceHost* const pHost = getAttachedHost();
        if ( pHost == nullptr )
        {
            failCallByID( call._callID, OnlineError::kUnavailable ); // 첫 틱 전이라 상한을 모른다
            return;
        }
        if ( request._payload.size() > static_cast<size_t>( pHost->getLimits()._maxReceiptBytes ) )
        {
            failCallByID( call._callID, OnlineError::kInvalidRequest ); // 스토어 서명을 확인하기 전에 가른다
            return;
        }
        Call economyCall    = EconomyServiceInternal::makeCall<EconomyRedeemReceiptMethod>( context );
        economyCall._redeem = request;
        startCall( economyCall, call._callID );
    }

    void EconomyService::handleCall( OnlineServerCall<EconomyWithdrawPurchaseMethod> call, const OnlineCallContext& context, const EconomyWithdrawRequest& request )
    {
        Call economyCall      = EconomyServiceInternal::makeCall<EconomyWithdrawPurchaseMethod>( context );
        economyCall._withdraw = request;
        startCall( economyCall, call._callID );
    }

    void EconomyService::handleCall( OnlineServerCall<EconomyGetStashMethod> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        startCall( EconomyServiceInternal::makeCall<EconomyGetStashMethod>( context ), call._callID );
    }

    void EconomyService::handleCall( OnlineServerCall<EconomyStashDepositMethod> call, const OnlineCallContext& context, const EconomyStashMoveRequest& request )
    {
        Call economyCall       = EconomyServiceInternal::makeCall<EconomyStashDepositMethod>( context );
        economyCall._stashMove = request;
        startCall( economyCall, call._callID );
    }

    void EconomyService::handleCall( OnlineServerCall<EconomyStashWithdrawMethod> call, const OnlineCallContext& context, const EconomyStashMoveRequest& request )
    {
        Call economyCall       = EconomyServiceInternal::makeCall<EconomyStashWithdrawMethod>( context );
        economyCall._stashMove = request;
        startCall( economyCall, call._callID );
    }

    void EconomyService::handleCall( OnlineServerCall<EconomyStashExpandMethod> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        startCall( EconomyServiceInternal::makeCall<EconomyStashExpandMethod>( context ), call._callID );
    }

    void EconomyService::handleCall( OnlineServerCall<EconomyRefundPurchaseMethod> call, const OnlineCallContext& context, const EconomyRefundRequest& request )
    {
        Call economyCall    = EconomyServiceInternal::makeCall<EconomyRefundPurchaseMethod>( context );
        economyCall._refund = request;
        startCall( economyCall, call._callID );
    }

    void EconomyService::handleCall( OnlineServerCall<EconomyGiftPurchaseMethod> call, const OnlineCallContext& context, const EconomyGiftRequest& request )
    {
        Call economyCall  = EconomyServiceInternal::makeCall<EconomyGiftPurchaseMethod>( context );
        economyCall._gift = request;
        startCall( economyCall, call._callID );
    }

    void EconomyService::handleCall( OnlineServerCall<EconomySellOnMarketMethod> call, const OnlineCallContext& context, const EconomySellRequest& request )
    {
        Call economyCall  = EconomyServiceInternal::makeCall<EconomySellOnMarketMethod>( context );
        economyCall._sell = request;
        startCall( economyCall, call._callID );
    }

    void EconomyService::handleCall( OnlineServerCall<EconomyBuyFromMarketMethod> call, const OnlineCallContext& context, const EconomyListingRequest& request )
    {
        Call economyCall     = EconomyServiceInternal::makeCall<EconomyBuyFromMarketMethod>( context );
        economyCall._listing = request;
        startCall( economyCall, call._callID );
    }

    void EconomyService::handleCall( OnlineServerCall<EconomyCancelListingMethod> call, const OnlineCallContext& context, const EconomyListingRequest& request )
    {
        Call economyCall     = EconomyServiceInternal::makeCall<EconomyCancelListingMethod>( context );
        economyCall._listing = request;
        startCall( economyCall, call._callID );
    }

    void EconomyService::handleCall( OnlineServerCall<EconomyBrowseMarketMethod> call, const OnlineCallContext& context, const EconomyMarketRequest& request )
    {
        Call economyCall    = EconomyServiceInternal::makeCall<EconomyBrowseMarketMethod>( context );
        economyCall._market = request;
        startCall( economyCall, call._callID );
    }

    void EconomyService::handleCall( OnlineServerCall<EconomyUseWorkshopMethod> call, const OnlineCallContext& context, const EconomyWorkshopRequest& request )
    {
        Call economyCall      = EconomyServiceInternal::makeCall<EconomyUseWorkshopMethod>( context );
        economyCall._workshop = request;
        startCall( economyCall, call._callID );
    }

    void EconomyService::onServiceTick( OnlineServiceHost& host, UnixMilliseconds now )
    {
        (void)attachHostOnce( host );
        update( now );
    }

    void EconomyService::update( UnixMilliseconds now )
    {
        _now = now;
        if ( _store.hasStore() == false )
            return;
        if ( _settings._pReceiptRegistry != nullptr )
            _settings._pReceiptRegistry->update( now );
        (void)pollReceipts();
        pollRefunds();
        updateRefundCursors( now );
        updateDeliveries( now );
        updateListingExpiry( now );
        _calls.publishPendingCount();
    }

    void EconomyService::updateListingExpiry( UnixMilliseconds now )
    {
        if ( _settings._market.isEnabled() == false || _listingExpiryJob.tryStart( now ) == false )
            return;
        _store.submit( [pCurrencies = _settings._pCurrencyCatalog, now, maxCount = _settings._market._expirySweepMaxCount, pass = _listingExpiryPass]( IServiceStoreConnection& connection )
        {
            EconomyMarketSweepStats stats;
            EconomyMarketLogic::sweepExpired( connection, *pCurrencies, now, maxCount, pass, stats );
            return stats;
        }, [this]( const EconomyMarketSweepStats& stats, ServiceStoreCompletion completion )
        { completeListingExpiry( stats, completion ); } );
    }

    void EconomyService::completeListingExpiry( const EconomyMarketSweepStats& stats, ServiceStoreCompletion completion )
    {
        _listingExpiryJob.finish();
        _listingExpiryPass = stats._pass;
        _balanceNotification.notifyChanges( stats._listChange );
        if ( _listingExpiryPass.hasMore() )
        {
            _listingExpiryJob.request(); // 바퀴가 남았으므로 다음 틱에 바로 잇는다
            return;
        }
        if ( _listingExpiryPass._failedCount > 0 && completion.isCancelled() == false )
            SW_LOG_WARNING_ID( "EconomyService.ListingExpiryLeft", "만료된 거래소 등록 %# 건을 돌려주지 못했습니다 - 다음 정리가 다시 합니다", _listingExpiryPass._failedCount );
    }

    void EconomyService::confirmDelivery( const ReceiptValidationResult& receipt )
    {
        ReceiptDeliveryTask task;
        if ( EconomyStoreLogic::tryMakeDeliveryTask( receipt, task ) )
            startDelivery( task );
    }

    void EconomyService::startDelivery( const ReceiptDeliveryTask& task )
    {
        if ( _settings._pReceiptRegistry == nullptr || _uniqueSetDeliveryInFlight.insert( task._recordKey ).second == false )
            return; // 이미 날아가는 중이다
        if ( _settings._pReceiptRegistry->confirmDelivery( task, _now ) )
            return;
        _uniqueSetDeliveryInFlight.erase( task._recordKey );
        SW_LOG_WARNING_ID( "EconomyService.DeliveryStoreNotConfigured", "EconomyService: a delivery record belongs to store '%#' which this server does not have - it stays until a server with that store sends it", task._storeName.c_str() );
    }

    void EconomyService::updateDeliveries( UnixMilliseconds now )
    {
        if ( _settings._pReceiptRegistry == nullptr || _settings._pReceiptRegistry->usesDeliveryConfirmation() == false )
            return;
        vector<ReceiptDeliveryResult> listDelivery;
        _settings._pReceiptRegistry->pollDeliveryResults( listDelivery );
        for ( const ReceiptDeliveryResult& delivery : listDelivery )
        {
            _uniqueSetDeliveryInFlight.erase( delivery._recordKey );
            if ( delivery._status == ReceiptDeliveryStatus::Retry )
                continue; // 레코드가 남아 다음 훑기가 다시 보낸다
            _uniqueSetDeliveryAlarmed.erase( delivery._recordKey );
            _store.submit( [recordKey = delivery._recordKey]( IServiceStoreConnection& connection )
            { return EconomyStoreLogic::removeDelivery( connection, recordKey ); },
                           [this, recordKey = delivery._recordKey]( ServiceStoreResult result, ServiceStoreCompletion completion )
            { completeDeliveryRemoval( recordKey, result, completion ); } );
        }
        if ( _deliveryJob.tryStart( now ) == false )
            return;
        const int32 maxCount = _settings._policy._deliveryScanMaxCount;
        _store.submit( [maxCount, afterKey = _deliveryScanCursor]( IServiceStoreConnection& connection )
        {
            ServiceStoreRead<ServiceScanPage<ReceiptDeliveryTask>> read;
            read._result = EconomyStoreLogic::listDeliveries( connection, afterKey, maxCount, read._value );
            return read;
        }, [this]( const ServiceStoreRead<ServiceScanPage<ReceiptDeliveryTask>>& read, ServiceStoreCompletion completion )
        { completeDeliveryList( read._value, read._result, completion ); } );
    }

    void EconomyService::completeDeliveryList( const ServiceScanPage<ReceiptDeliveryTask>& page, ServiceStoreResult result, ServiceStoreCompletion completion )
    {
        _deliveryJob.finish();
        if ( result != ServiceStoreResult::Ok )
        {
            if ( completion.isCancelled() == false )
                SW_LOG_WARNING_ID( "EconomyService.DeliveryScanFailed", "EconomyService: the delivery records could not be read - the next scan reads them again" );
            return;
        }
        _deliveryScanCursor = page._nextCursor; // 비면 다음 훑기는 처음부터다
        for ( const ReceiptDeliveryTask& task : page._listItem )
        {
            const bool bLate = _now >= task._deadline - _settings._policy._deliveryAlarmMargin;
            if ( bLate && _uniqueSetDeliveryAlarmed.insert( task._recordKey ).second )
                SW_LOG_ERROR_ID( "EconomyService.DeliveryNearDeadline", "EconomyService: store '%#' has not taken the delivery confirmation '%#' and its deadline is %# (now %#) - past it the store refunds the purchase and the refund poll takes the grant back", task._storeName.c_str(), task._recordKey.c_str(), task._deadline.count(), _now.count() );
            startDelivery( task );
        }
    }

    void EconomyService::completeDeliveryRemoval( const string& recordKey, ServiceStoreResult result, ServiceStoreCompletion completion )
    {
        if ( result != ServiceStoreResult::Ok && completion.isCancelled() == false ) // 다음 훑기가 다시 보내고 스토어가 거절하면 그때 지운다
            SW_LOG_WARNING_ID( "EconomyService.DeliveryEraseFailed", "EconomyService: the finished delivery record '%#' could not be erased", recordKey.c_str() );
    }

    void EconomyService::updateRefundCursors( UnixMilliseconds now )
    {
        if ( _settings._pReceiptRegistry == nullptr )
            return;
        if ( _bRefundCursorsRestored == SW_TRUE )
        {
            for ( IReceiptValidator* pValidator : _settings._pReceiptRegistry->getValidators() )
            {
                UnixMilliseconds lastRead;
                if ( pValidator->takeRefundCursor( lastRead ) == false )
                    continue;
                const EconomyRefundCursor cursor{ pValidator->getStoreName(), lastRead };
                _store.submit( [cursor]( IServiceStoreConnection& connection )
                { return EconomyStoreLogic::writeRefundCursor( connection, cursor._storeName, cursor._lastRead ); },
                               [this, cursor]( ServiceStoreResult result, ServiceStoreCompletion completion )
                { completeRefundCursorWrite( cursor, result, completion ); } );
            }
            return;
        }
        if ( _refundCursorJob.tryStart( now ) == false )
            return;
        vector<EconomyRefundCursor> listCursor;
        for ( const IReceiptValidator* pValidator : _settings._pReceiptRegistry->getValidators() )
        {
            if ( pValidator->usesRefundCursor() )
                listCursor.push_back( EconomyRefundCursor{ pValidator->getStoreName(), UnixMilliseconds{} } );
        }
        if ( listCursor.empty() )
        {
            _refundCursorJob.finish();
            _bRefundCursorsRestored = SW_TRUE;
            return;
        }
        _store.submit( [listCursor = std::move( listCursor )]( IServiceStoreConnection& connection ) mutable
        {
            ServiceStoreRead<vector<EconomyRefundCursor>> read;
            read._result = ServiceStoreResult::Ok;
            for ( EconomyRefundCursor& cursor : listCursor )
            {
                read._result = EconomyStoreLogic::readRefundCursor( connection, cursor._storeName, cursor._lastRead );
                if ( read._result != ServiceStoreResult::Ok )
                    break; // 하나라도 못 읽으면 다시 읽는다 — 그 스토어를 기준 없이 시작하면 구간을 건너뛴다
            }
            read._value = std::move( listCursor );
            return read;
        }, [this]( const ServiceStoreRead<vector<EconomyRefundCursor>>& read, ServiceStoreCompletion completion )
        { completeRefundCursorRead( read._value, read._result, completion ); } );
    }

    void EconomyService::completeRefundCursorRead( const vector<EconomyRefundCursor>& listCursor, ServiceStoreResult result, ServiceStoreCompletion completion )
    {
        _refundCursorJob.finish(); // 못 읽었으면 다음 주기(`_refundCursorRetry`)에 다시 읽는다
        if ( result != ServiceStoreResult::Ok )
        {
            if ( completion.isCancelled() == false )
                SW_LOG_WARNING_ID( "EconomyService.RefundCursorReadFailed", "EconomyService: the refund cursors could not be read - refund polling waits and reads them again" );
            return;
        }
        for ( const EconomyRefundCursor& cursor : listCursor )
        {
            IReceiptValidator* pValidator = _settings._pReceiptRegistry->findValidator( cursor._storeName );
            if ( pValidator != nullptr )
                pValidator->restoreRefundCursor( cursor._lastRead );
        }
        _bRefundCursorsRestored = SW_TRUE;
    }

    void EconomyService::completeRefundCursorWrite( const EconomyRefundCursor& cursor, ServiceStoreResult result, ServiceStoreCompletion completion )
    {
        if ( result != ServiceStoreResult::Ok && completion.isCancelled() == false ) // 다음 조회가 다시 쓴다. 그 사이 재시작하면 옛 기준에서 더 겹쳐 읽을 뿐이다
            SW_LOG_WARNING_ID( "EconomyService.RefundCursorWriteFailed", "EconomyService: the refund cursor of store '%#' could not be written", cursor._storeName.c_str() );
    }

    void EconomyService::startCall( const Call& call, uint64 callID )
    {
        const bool           bReady      = EconomyProtocol::Table::toIndex( call._method ) >= 0 && _store.hasStore();
        const bool           bNoAccount  = bReady && call._accountID == kInvalidAccountID;                                                         // 호스트가 이미 막지만 submitCall 경로도 같은 규칙을 따른다
        const bool           bMissingKey = EconomyServiceInternal::needsIdempotencyKey( call._method ) && call._idempotencyKey.isValid() == false; // 상태를 바꾸는 요청에는 멱등 키가 필수이다
        EconomyServiceResult refused{ EconomyResult::Ok };
        if ( bNoAccount )
            refused = EconomyServiceResult::fail( OnlineError::kUnauthenticated );
        else if ( bReady == false || bMissingKey )
            refused = EconomyServiceResult::fail( OnlineError::kInvalidRequest );
        if ( refused != EconomyResult::Ok )
        {
            failCallByID( callID, refused._errorCode );
            return;
        }
        const AccountID                      accountID   = call._accountID;
        const UnixMilliseconds               now         = call._now;
        const CurrencyCatalog*               pCurrencies = _settings._pCurrencyCatalog; // 저장소 스레드는 서비스 멤버를 만지지 않으므로 값을 잡는다
        const shared_ptr<const OfferCatalog> pOffers     = refreshCheckedOffers();      // 저장소 일감이 끝날 때까지 그 판을 쥔다
        switch ( call._method )
        {
            case EconomyProtocol::Table::getIDOf<EconomyGetWalletMethod>():
            {
                const float32 maxWear = _settings._workshop.isEnabled() ? _settings._workshop._maxWearPerReport : 0.0f;
                submitStoreCall<EconomyWalletReply>( callID, [accountID, now, pOffers, maxWear, wallet = call._wallet]( IServiceStoreConnection& connection, EconomyWalletReply& outReply ) -> EconomyServiceResult
                {
                    const EconomyServiceResult result = EconomyStoreLogic::readWallet( connection, accountID, wallet, outReply );
                    if ( result != EconomyResult::Ok || wallet._afterAssetID.isEmpty() == false )
                        return result; // 잔액이 아닌 칸은 첫 쪽만 싣는다
                    if ( EconomyStoreLogic::readMonthPaid( connection, accountID, now, outReply._monthPaid ) == false )
                        return EconomyServiceResult::fail( OnlineError::kUnavailable );
                    if ( pOffers != nullptr && EconomyStoreLogic::readPurchaseUse( connection, *pOffers, accountID, now, outReply._listPurchaseUse ) == false )
                        return EconomyServiceResult::fail( OnlineError::kUnavailable );
                    outReply._maxWearPerReport = maxWear;
                    return result;
                } );
                return;
            }
            case EconomyProtocol::Table::getIDOf<EconomyGetHistoryMethod>():
            {
                submitStoreCall<EconomyHistoryReply>( callID, [accountID, history = call._history]( IServiceStoreConnection& connection, EconomyHistoryReply& outReply )
                { return EconomyStoreLogic::readHistory( connection, accountID, history, outReply ); } );
                return;
            }
            case EconomyProtocol::Table::getIDOf<EconomyPurchaseMethod>():
            {
                EconomyStoreLogic::PurchaseInput purchase;
                purchase._offerID    = call._purchase._offerID;
                purchase._count      = call._purchase._count;
                purchase._accountID  = accountID;
                purchase._now        = now;
                purchase._journalKey = EconomyServiceInternal::makeJournalKey( accountID, call._idempotencyKey );
                // 추첨 난수는 서버가 만든다. 멱등 키로 정하면 클라이언트가 키를 골라 좋은 항목을 찾을 수 있다
                purchase._bRandomReady = EconomyServiceInternal::fillRoll( _settings._pRandomSource, purchase._randomRoll );
                purchase._pItemCatalog = _settings._pItemCatalog;
                submitStoreCall<EconomyPurchaseReply>( callID, [pCurrencies, pOffers, purchase]( IServiceStoreConnection& connection, EconomyPurchaseReply& outReply )
                { return EconomyStoreLogic::purchase( connection, *pCurrencies, *pOffers, purchase, outReply ); } );
                return;
            }
            case EconomyProtocol::Table::getIDOf<EconomyRedeemReceiptMethod>():
            {
                // 스토어 검증 HTTP 를 부르기 전에 센다. 한도를 넘은 거절은 감사 줄로 남긴다(세지 못한 거절은 캐시 장애라 남기지 않는다).
                const SharedWindowLimit limit = SharedWindowLimit::fromWindow( _settings._policy._receiptRedeemLimit, _settings._policy._receiptRedeemSpan );
                recordCallWindow( callID, ReceiptRedeemWindowKey{ accountID }.view(), limit, [this, callID, accountID, now, redeem = call._redeem]( const SharedWindowDecision& windowReply )
                {
                    if ( windowReply.isAllowed() )
                    {
                        submitRedeem( callID, accountID, now, redeem );
                        return;
                    }
                    if ( windowReply._result == SharedWindowResult::OverLimit )
                    {
                        auditRedeemRejection( accountID, now );
                        failRateLimitedByID( callID, windowReply._retryAfter );
                        return;
                    }
                    failCallByID( callID, windowReply.getError() );
                } );
                return;
            }
            case EconomyProtocol::Table::getIDOf<EconomyWithdrawPurchaseMethod>():
            {
                EconomyStoreLogic::WithdrawInput withdraw;
                withdraw._storeName     = call._withdraw._storeName;
                withdraw._transactionID = call._withdraw._transactionID;
                withdraw._accountID     = accountID;
                withdraw._now           = now;
                withdraw._window        = _settings._policy._withdrawalSpan;
                submitStoreCall<EconomyWithdrawReply>( callID, [pCurrencies, withdraw]( IServiceStoreConnection& connection, EconomyWithdrawReply& outReply )
                { return EconomyStoreLogic::withdrawPurchase( connection, *pCurrencies, withdraw, outReply ); } );
                return;
            }
            case EconomyProtocol::Table::getIDOf<EconomyGetStashMethod>():
            {
                submitStoreCall<EconomyStashReply>( callID, [accountID, policy = _settings._stash]( IServiceStoreConnection& connection, EconomyStashReply& outReply )
                { return EconomyStoreLogic::readStash( connection, policy, accountID, outReply ); } );
                return;
            }
            case EconomyProtocol::Table::getIDOf<EconomyStashDepositMethod>():
            case EconomyProtocol::Table::getIDOf<EconomyStashWithdrawMethod>():
            {
                EconomyStoreLogic::StashMoveInput move;
                move._assetID    = call._stashMove._assetID;
                move._amount     = call._stashMove._amount;
                move._accountID  = accountID;
                move._now        = now;
                move._bDeposit   = call._method == EconomyProtocol::Table::getIDOf<EconomyStashDepositMethod>() ? SW_TRUE : SW_FALSE;
                move._journalKey = EconomyServiceInternal::makeJournalKey( accountID, call._idempotencyKey );
                submitStoreCall<EconomyStashReply>( callID, [pCurrencies, policy = _settings._stash, move]( IServiceStoreConnection& connection, EconomyStashReply& outReply )
                { return EconomyStoreLogic::moveStash( connection, pCurrencies->getLedgerPolicy(), policy, move, outReply ); } );
                return;
            }
            case EconomyProtocol::Table::getIDOf<EconomyStashExpandMethod>():
            {
                EconomyStoreLogic::StashExpandInput expand;
                expand._accountID  = accountID;
                expand._now        = now;
                expand._journalKey = EconomyServiceInternal::makeJournalKey( accountID, call._idempotencyKey );
                submitStoreCall<EconomyStashReply>( callID, [pCurrencies, policy = _settings._stash, expand]( IServiceStoreConnection& connection, EconomyStashReply& outReply )
                { return EconomyStoreLogic::expandStash( connection, *pCurrencies, policy, expand, outReply ); } );
                return;
            }
            case EconomyProtocol::Table::getIDOf<EconomyRefundPurchaseMethod>():
            {
                EconomyStoreLogic::RefundInput refund;
                refund._purchaseKey = call._refund._purchaseKey;
                refund._accountID   = accountID;
                refund._now         = now;
                submitStoreCall<EconomyPurchaseReply>( callID, [pCurrencies, pOffers, refund]( IServiceStoreConnection& connection, EconomyPurchaseReply& outReply )
                { return EconomyStoreLogic::refundPurchase( connection, *pCurrencies, *pOffers, refund, outReply ); } );
                return;
            }
            case EconomyProtocol::Table::getIDOf<EconomyGiftPurchaseMethod>():
            {
                EconomyStoreLogic::GiftInput gift;
                gift._offerID    = call._gift._offerID;
                gift._count      = call._gift._count;
                gift._accountID  = accountID;
                gift._now        = now;
                gift._journalKey = EconomyServiceInternal::makeJournalKey( accountID, call._idempotencyKey );
                gift._pBlockList = _settings._pBlockList;
                submitStoreCall<EconomyPurchaseReply>( callID, [pCurrencies, pOffers, gift, pNames = _settings._pNameIndex, name = call._gift._recipientName]( IServiceStoreConnection& connection, EconomyPurchaseReply& outReply ) -> EconomyServiceResult
                {
                    if ( pNames == nullptr )
                    {
                        outReply._result = EconomyResult::NotGiftable;
                        return EconomyServiceResult{ outReply._result };
                    }
                    // 받는 사람은 접속해 있지 않아도 우편으로 받는다
                    AccountIdentity          recipient;
                    const ServiceStoreResult found = pNames->readIdentityByDisplayName( connection, name, recipient );
                    if ( ServiceStoreResultInfo::isReadAnswered( found ) == false )
                        return EconomyServiceResult::fail( OnlineError::kUnavailable );
                    // 없는 이름도 여기서 답하지 않는다. 막힌 상대와 같은 차례에 같은 답이 나야 상품을 바꿔 가며 물어 막음을 알아내지 못한다
                    EconomyStoreLogic::GiftInput recipientGift = gift;
                    recipientGift._recipientID                 = found == ServiceStoreResult::Ok ? recipient._accountID : kInvalidAccountID;
                    return EconomyStoreLogic::giftPurchase( connection, *pCurrencies, *pOffers, recipientGift, outReply );
                } );
                return;
            }
            case EconomyProtocol::Table::getIDOf<EconomySellOnMarketMethod>():
            case EconomyProtocol::Table::getIDOf<EconomyBuyFromMarketMethod>():
            case EconomyProtocol::Table::getIDOf<EconomyCancelListingMethod>():
            case EconomyProtocol::Table::getIDOf<EconomyBrowseMarketMethod>():
            {
                startMarketCall( call, callID );
                return;
            }
            case EconomyProtocol::Table::getIDOf<EconomyUseWorkshopMethod>():
            {
                EconomyWorkshopJob job;
                job._request        = call._workshop;
                job._idempotencyKey = call._idempotencyKey;
                job._journalKey     = EconomyServiceInternal::makeJournalKey( accountID, call._idempotencyKey );
                job._pItemCatalog   = _settings._pItemCatalog;
                job._accountID      = accountID;
                job._now            = now;
                job._bRandomReady   = EconomyServiceInternal::fillRoll( _settings._pRandomSource, job._randomRoll ); // 굴림도 클라이언트가 고른 키가 아니라 서버 난수다
                submitStoreCall<EconomyWorkshopReply>( callID, [pCurrencies, policy = _settings._workshop, job]( IServiceStoreConnection& connection, EconomyWorkshopReply& outReply )
                { return job.execute( connection, *pCurrencies, policy, outReply ); } );
                return;
            }
            default:
            {
                failCallByID( callID, OnlineError::kInvalidRequest );
                return;
            }
        }
    }

    void EconomyService::startMarketCall( const Call& call, uint64 callID )
    {
        // 목록은 읽기 한 번이라 호스트의 계정 창이 묶고, 닫힌 거래소는 저장소 일이 `MarketClosed` 로 답한다
        const bool bBrowse = call._method == EconomyProtocol::Table::getIDOf<EconomyBrowseMarketMethod>();
        if ( bBrowse || _settings._market.isEnabled() == false )
        {
            submitMarketCall( call, callID );
            return;
        }
        const SharedWindowLimit limit = SharedWindowLimit::fromWindow( _settings._market._requestLimit, _settings._market._requestSpan );
        recordCallWindow( callID, MarketRequestWindowKey{ call._accountID }.view(), limit, [this, callID, call]( const SharedWindowDecision& windowReply )
        {
            if ( windowReply.isAllowed() )
                submitMarketCall( call, callID );
            else if ( windowReply._result == SharedWindowResult::OverLimit )
                failRateLimitedByID( callID, windowReply._retryAfter );
            else
                failCallByID( callID, windowReply.getError() );
        } );
    }

    void EconomyService::submitMarketCall( const Call& call, uint64 callID )
    {
        const CurrencyCatalog*    pCurrencies = _settings._pCurrencyCatalog;
        EconomyMarketLogic::Input input;
        input._accountID = call._accountID;
        input._now       = call._now;
        if ( call._method == EconomyProtocol::Table::getIDOf<EconomyBrowseMarketMethod>() )
        {
            submitStoreCall<EconomyMarketReply>( callID, [policy = _settings._market, input, request = call._market]( IServiceStoreConnection& connection, EconomyMarketReply& outReply )
            { return EconomyMarketLogic::browse( connection, policy, input._accountID, request, input._now, outReply ); } );
            return;
        }
        input._journalKey = EconomyServiceInternal::makeJournalKey( call._accountID, call._idempotencyKey );
        if ( call._method == EconomyProtocol::Table::getIDOf<EconomySellOnMarketMethod>() )
        {
            input._assetID = call._sell._assetID;
            input._amount  = call._sell._amount;
            input._price   = call._sell._price;
            // 멱등 키는 클라이언트가 고른다. 판 사람 id 를 앞에 붙여 남의 맡김과 같은 토큰을 만들지 못하게 한다
            ServiceKeyUtil::appendHex64( input._listingID, call._accountID );
            ServiceKeyUtil::appendHex64( input._listingID, call._idempotencyKey.getHigh() );
            ServiceKeyUtil::appendHex64( input._listingID, call._idempotencyKey.getLow() );
            submitStoreCall<EconomyPurchaseReply>( callID, [pCurrencies, policy = _settings._market, input]( IServiceStoreConnection& connection, EconomyPurchaseReply& outReply )
            { return EconomyMarketLogic::sell( connection, *pCurrencies, policy, input, outReply ); } );
            return;
        }
        input._listingID = call._listing._listingID;
        if ( call._method == EconomyProtocol::Table::getIDOf<EconomyCancelListingMethod>() )
        {
            submitStoreCall<EconomyPurchaseReply>( callID, [pCurrencies, policy = _settings._market, input]( IServiceStoreConnection& connection, EconomyPurchaseReply& outReply )
            { return EconomyMarketLogic::cancel( connection, *pCurrencies, policy, input, outReply ); } );
            return;
        }
        _store.submit( [pCurrencies, policy = _settings._market, input]( IServiceStoreConnection& connection )
        {
            EconomyMarketPurchase done;
            done._serviceResult = EconomyMarketLogic::buy( connection, *pCurrencies, policy, input, done._reply, done._sellerID, done._listSellerBalance );
            return done;
        }, [this, callID]( const EconomyMarketPurchase& done )
        {
            notifyBalancesChanged( done._sellerID, done._listSellerBalance );
            completeCall( callID, done._serviceResult, done._reply );
        } );
    }

    void EconomyService::submitRedeem( uint64 callID, AccountID accountID, UnixMilliseconds now, const EconomyRedeemRequest& redeem )
    {
        uint64                    ticket    = 0;
        const ReceiptSubmitStatus submitted = _settings._pReceiptRegistry != nullptr ? _settings._pReceiptRegistry->submitValidation( redeem._storeName, redeem._payload, accountID, now, ticket )
                                                                                     : ReceiptSubmitStatus::UnknownStore;
        if ( submitted == ReceiptSubmitStatus::Busy )
        {
            failCallByID( callID, OnlineError::kBusy ); // 영수증은 그대로 두고 다시 한다
            return;
        }
        if ( submitted != ReceiptSubmitStatus::Submitted )
        {
            EconomyRedeemReply invalid;
            invalid._result = EconomyResult::ReceiptInvalid;
            completeCall( callID, EconomyServiceResult{ EconomyResult::ReceiptInvalid }, invalid );
            return;
        }
        _mapTicketToCall[ticket] = ReceiptCall{ callID, accountID }; // 지급 작업은 검증 결과가 오면 맡긴다(pollReceipts)
    }

    void EconomyService::auditRedeemRejection( AccountID accountID, UnixMilliseconds now )
    {
        ServiceAuditEntry audit;
        audit._instigator = ServiceAuditLog::makeAccountInstigator( accountID );
        audit._action     = "economy.redeem";
        audit._subject    = audit._instigator;
        audit._after      = "rate-limited"; // 영수증 · 스토어 이름은 클라이언트가 보낸 글이라 싣지 않는다
        audit._time       = now;
        _store.submit( [audit]( IServiceStoreConnection& connection )
        { ServiceAuditLog::commitRejection( connection, audit ); }, [] {} );
    }

    template <typename TReply, typename TRun>
    void EconomyService::submitStoreCall( uint64 callID, TRun&& run )
    {
        _store.submit( [run = std::forward<TRun>( run )]( IServiceStoreConnection& connection )
        {
            ServiceStoreCallResult<EconomyServiceResult, TReply> done;
            done._serviceResult = run( connection, done._reply );
            return done;
        }, [this, callID]( const ServiceStoreCallResult<EconomyServiceResult, TReply>& done )
        { completeCall( callID, done._serviceResult, done._reply ); } );
    }

    int32 EconomyService::pollReceipts()
    {
        if ( _settings._pReceiptRegistry == nullptr )
            return 0;
        vector<ReceiptValidationResult> listResult;
        _settings._pReceiptRegistry->pollCompletions( listResult );
        for ( ReceiptValidationResult& result : listResult )
        {
            const auto callIt = _mapTicketToCall.find( result._ticket );
            if ( callIt == _mapTicketToCall.end() )
                continue;
            const ReceiptCall receiptCall = callIt->second;
            _mapTicketToCall.erase( callIt );
            EconomyStoreLogic::RedeemInput redeem;
            redeem._receipt                                  = std::move( result );
            redeem._pExternalLinks                           = _settings._pExternalLinks;
            redeem._accountID                                = receiptCall._accountID;
            redeem._now                                      = _now;
            redeem._bAcceptSandbox                           = _settings._bAcceptSandboxReceipts ? SW_TRUE : SW_FALSE;
            redeem._pItemCatalog                             = _settings._pItemCatalog;
            redeem._bRandomReady                             = EconomyServiceInternal::fillRoll( _settings._pRandomSource, redeem._randomRoll );
            const CurrencyCatalog*               pCurrencies = _settings._pCurrencyCatalog;
            const shared_ptr<const OfferCatalog> pOffers     = refreshCheckedOffers(); // 저장소 일감이 끝날 때까지 그 판을 쥔다
            ReceiptValidationResult              receipt     = redeem._receipt;        // 지급이 커밋되면 완료가 스토어에 알린다
            _store.submit( [pCurrencies, pOffers, redeem = std::move( redeem )]( IServiceStoreConnection& connection )
            {
                ServiceStoreCallResult<EconomyServiceResult, EconomyRedeemReply> done;
                done._serviceResult = EconomyStoreLogic::redeemReceipt( connection, *pCurrencies, *pOffers, redeem, done._reply );
                return done;
            }, [this, callID = receiptCall._callID, receipt = std::move( receipt )]( const ServiceStoreCallResult<EconomyServiceResult, EconomyRedeemReply>& done )
            {
                if ( done._serviceResult == EconomyResult::Ok )
                    confirmDelivery( receipt ); // 지급이 커밋된 뒤다
                completeCall( callID, done._serviceResult, done._reply );
            } );
        }
        return static_cast<int32>( listResult.size() );
    }

    void EconomyService::onScheduledRun( const ScheduledRun& run )
    {
        _auditJob.holdRun( run );
        requestLedgerAudit();
    }

    void EconomyService::requestLedgerAudit()
    {
        if ( _store.hasStore() == false || _auditJob.isRunning() )
            return; // 도는 중이면 그 검사가 끝나며 차지한 회차를 돌려준다
        _auditJob.request();
        if ( _auditJob.tryStart( _now ) == false )
            return;
        // 한 시점에서 읽는다 — 쪽마다 다른 시점이면 그사이 끼는 이동 때문에 분개와 잔액이 어긋나 보인다(거짓 불균형)
        _store.submitSnapshotRead( []( IServiceStoreConnection& connection )
        {
            ServiceStoreRead<LedgerAuditReport> read;
            read._result = LedgerAuditReport::computeReport( connection, read._value );
            return read;
        }, [this]( const ServiceStoreRead<LedgerAuditReport>& read, ServiceStoreCompletion completion )
        { completeLedgerAudit( read._result, read._value, completion ); } );
    }

    void EconomyService::completeLedgerAudit( ServiceStoreResult result, const LedgerAuditReport& report, ServiceStoreCompletion completion )
    {
        _auditJob.finish();
        const bool bRead    = result == ServiceStoreResult::Ok;
        _bLastAuditBalanced = bRead && report.isBalanced() ? SW_TRUE : SW_FALSE;
        if ( bRead == false )
        {
            if ( completion.isCancelled() == false ) // 종료 때문에 취소된 검사는 오류가 아니다
                SW_LOG_ERROR_ID( "EconomyService.EconomyServiceLedgerAuditCould", "EconomyService: the ledger audit could not read the store" );
        }
        else if ( report.isBalanced() == false )
        {
            SW_LOG_ERROR_ID( "EconomyService.EconomyServiceLedgerNotBalanced", "EconomyService: the ledger is not balanced (negative escrows %#, unreadable records %#)", report._negativeEscrowCount, report._unreadableRecordCount );
        }
        if ( bRead )
        {
            // 장비 개체는 저마다 자산 id 를 가져, id 를 라벨로 쓰면 시리즈가 장비 수만큼 는다. 정의마다 합한다
            struct DefinitionAudit
            {
                LedgerAuditReport::AssetAudit _total{};
                int64                         _imbalance{ 0 };
            };
            map<LedgerAssetID, DefinitionAudit> mapDefinition;
            for ( const LedgerAuditReport::AssetAudit& asset : report._listAsset )
            {
                DefinitionAudit& definition = mapDefinition[asset._assetID.getDefinitionID()];
                definition._total._issued += asset._issued;
                definition._total._burned += asset._burned;
                definition._total._held += asset._held;
                definition._imbalance += MathUtil::abs( asset._held - ( asset._issued - asset._burned ) ); // 한 개체의 남음이 다른 개체의 모자람을 가리지 않게 한다
            }
            for ( const auto& [assetID, definition] : mapDefinition )
            {
                const vector<MetricRegistry::Label> listLabel = {
                    { "asset", assetID.getText() }
                };
                MetricGauge* pIssued    = _metricRegistry.registerGauge( "economy_issued_total", "Amount minted per asset (ledger audit)", listLabel );
                MetricGauge* pBurned    = _metricRegistry.registerGauge( "economy_burned_total", "Amount burned per asset (ledger audit)", listLabel );
                MetricGauge* pHeld      = _metricRegistry.registerGauge( "economy_held_total", "Amount held by accounts and escrows per asset (ledger audit)", listLabel );
                MetricGauge* pImbalance = _metricRegistry.registerGauge( "economy_ledger_imbalance", "|held - (issued - burned)| per asset; must be 0", listLabel );
                if ( pIssued != nullptr )
                    pIssued->set( static_cast<float64>( definition._total._issued ) );
                if ( pBurned != nullptr )
                    pBurned->set( static_cast<float64>( definition._total._burned ) );
                if ( pHeld != nullptr )
                    pHeld->set( static_cast<float64>( definition._total._held ) );
                if ( pImbalance != nullptr )
                    pImbalance->set( static_cast<float64>( definition._imbalance ) );
            }
        }
        ScheduledRun run;
        if ( _auditJob.takeHeldRun( run ) )
            _settings._pScheduler->completeRun( run, bRead );
    }

    void EconomyService::onHostShutdown( OnlineServiceHost& /*host*/ )
    {
        detachHost();
        _presenceFinds.unlink(); // 접속 상태 답은 호스트가 이미 회수했다 — 기다리던 알림은 버린다
    }

    void EconomyService::notifyBalancesChanged( AccountID accountID, const vector<LedgerBalance>& listBalance )
    {
        OnlineServiceHost* const pHost          = getAttachedHost();
        const bool               bNothingToSend = pHost == nullptr || accountID == kInvalidAccountID || listBalance.empty();
        if ( bNothingToSend )
            return;
        EconomyBalanceChanged changed;
        changed._listBalance = listBalance;
        BitWriter body;
        if ( EconomyProtocol::MessageTypes::write( body, changed ) == false )
        {
            SW_LOG_WARNING_ID( "EconomyService.EconomyServiceBalanceNotificationAccount", "EconomyService: a balance notice for account %# is too large to send", accountID );
            return;
        }
        if ( pHost->sendPush( accountID, EconomyProtocol::Table::getPushTypeOf<EconomyBalanceChangedPush>(), body ) )
            return; // 이 서버에 붙어 있다
        // 서버가 하나면 찾지 않는다 — 붙어 있지 않으니 다음 로그인이 지갑을 읽는다.
        // 찾기 실패(접속 여부를 모름)도 보내지 않는다. 잔액 알림은 최대 한 번이고 지갑은 다음 읽기가 맞춘다
        (void)_presenceFinds.submitFindByAccount( accountID, accountID, [this, accountID, changed = std::move( changed )]( const AccountPresenceResult& result )
        {
            if ( result.isOnline() && _presenceFinds.hasPresence() )
                (void)_presenceFinds.getPresence()->sendRemotePush<EconomyProtocol::Table, EconomyBalanceChangedPush>( accountID, changed ); // 붙어 있지 않으면 보내지 않는다
        } );
    }

    void EconomyService::pollRefunds()
    {
        if ( _settings._pReceiptRegistry == nullptr )
            return;
        vector<ReceiptRefundNotification> listNotification;
        _settings._pReceiptRegistry->pollRefunds( listNotification );
        for ( ReceiptRefundNotification& notification : listNotification )
        {
            const CurrencyCatalog*          pCurrencies = _settings._pCurrencyCatalog;
            const UnixMilliseconds          now         = _now;
            const EconomyRefundRecoveryMode recovery    = *_settings._refundRecovery; // `initialize` 가 빈 정책을 거절했다
            _store.submit( [pCurrencies, now, recovery, notification = std::move( notification )]( IServiceStoreConnection& connection )
            {
                EconomyRefundResult done;
                done._notification  = notification;
                done._serviceResult = EconomyStoreLogic::revokeRefund( connection, *pCurrencies, notification, recovery, now, done._listChange );
                return done;
            }, [this]( const EconomyRefundResult& done, ServiceStoreCompletion completion )
            { completeRefund( done._notification, done._serviceResult, done._listChange, completion ); } );
        }
    }

    void EconomyService::completeRefund( const ReceiptRefundNotification& notification, EconomyServiceResult result, const vector<LedgerBalanceChange>& listChange, ServiceStoreCompletion completion )
    {
        _balanceNotification.notifyChanges( listChange );
        const bool bFailed = result != EconomyResult::Ok && result != EconomyResult::AlreadyRefunded;
        if ( bFailed && completion.isCancelled() == false ) // 종료 때문에 취소된 회수는 오류가 아니다(다음 기동의 겹친 조회가 다시 읽는다)
        {
            SW_LOG_ERROR_ID( "EconomyService.EconomyServiceStoreRefundCould", "EconomyService: a store refund could not be revoked (result %#, error %#) - the next overlapping poll reports it again",
                             static_cast<int32>( result._result ), static_cast<int32>( result._errorCode ) );
            // 제공자의 겹침 거름이 이 거래를 기억하면 겹친 조회가 다시 알리지 않아 회수할 기회가 없어진다.
            if ( _settings._pReceiptRegistry != nullptr )
                _settings._pReceiptRegistry->removeRefund( notification );
        }
        const utf8* pResultLabel = "failed";
        if ( result == EconomyResult::Ok )
            pResultLabel = "revoked";
        else if ( result == EconomyResult::AlreadyRefunded )
            pResultLabel = "duplicate";
        const vector<MetricRegistry::Label> listLabel = {
            { "result", pResultLabel }
        };
        MetricCounter* pCounter = _metricRegistry.registerCounter( "economy_refund_total", "Store refunds revoked from accounts", listLabel );
        if ( pCounter != nullptr )
            pCounter->add();
    }

    void EconomyService::failCallByID( uint64 callID, uint16 errorCode )
    {
        SW_ASSERT( errorCode != OnlineError::kRateLimited ); // 기다릴 시간이 필요하다. `failRateLimitedByID` 를 쓴다
        if ( LocalCallTable::isLocal( callID ) )
        {
            OnlineResult<CallReply> local;
            local._errorCode = errorCode;
            (void)_localCalls.finish( callID, local );
        }
        else if ( failCall( callID, errorCode ) == false )
        {
            _calls.warnUnknownCall( callID );
        }
    }

    void EconomyService::failRateLimitedByID( uint64 callID, Duration retryAfter )
    {
        if ( LocalCallTable::isLocal( callID ) )
        {
            BitWriter detail;
            OnlineError::writeRetryAfter( detail, retryAfter );
            OnlineResult<CallReply> local;
            local._errorCode   = OnlineError::kRateLimited;
            local._errorDetail = detail.getBytes();
            (void)_localCalls.finish( callID, local );
        }
        else if ( failRateLimited( callID, retryAfter ) == false )
        {
            _calls.warnUnknownCall( callID );
        }
    }

    shared_ptr<const OfferCatalog> EconomyService::refreshCheckedOffers()
    {
        const OfferCatalog* const pLatest         = _settings._pOfferCatalog.get();
        const bool                bAlreadyChecked = pLatest == _pCheckedOffers.get() || pLatest == _pRefusedOffers.get();
        if ( pLatest == nullptr || bAlreadyChecked )
            return _pCheckedOffers;
        shared_ptr<const OfferCatalog> pSnapshot      = _settings._pOfferCatalog.snapshot();
        const optional<string>         undefinedAsset = pSnapshot->findUndefinedAsset( *_settings._pCurrencyCatalog, _settings._pItemCatalog );
        if ( undefinedAsset.has_value() )
        {
            _pRefusedOffers = std::move( pSnapshot );
            SW_LOG_ERROR_ID( "EconomyService.OfferAssetUndefined", "EconomyService refuses the offer catalog: %# that the currency or item catalog does not define - the previous catalog stays", *undefinedAsset );
            return _pCheckedOffers;
        }
        _pCheckedOffers = std::move( pSnapshot );
        _pRefusedOffers = nullptr;
        return _pCheckedOffers;
    }

    const OnlinePushRelayEntry kEconomyRelay{ "Economy", EconomyProtocol::Table{} };
} // namespace sw
