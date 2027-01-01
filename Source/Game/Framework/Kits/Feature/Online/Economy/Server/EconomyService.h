/**
 * @file EconomyService.h
 * @brief 경제 서비스(서버)입니다. 지갑, 내역, 구매, 영수증 지급 요청을 저장소 작업으로 맡기고 완료에서 응답합니다. 서비스 스레드 하나에서 씁니다.
 * @details - 프로토콜 표(`OnlineProtocolService`)로 선다. 요청이 들어오는 경로는 둘이다. 호스트(`handleCall`)는 호스트가 인증, 도배 제한, 스키마 해시 비교를 이미 마친 요청을 넘긴다. `submitCall` 은 같은 프로세스의 서버 코드와 테스트가 쓴다. 둘 다 같은 작업으로 이어진다.
 *          - 저장소 완료는 호스트(`OnlineServiceHost::update`)가 서비스 틱 전에 회수한다. 호스트 없이 쓰면 호출하는 쪽이 `ServiceStore::pollCompletions` 를 부른 뒤 `tick` 을 부른다.
 *          - 구매에는 멱등 키가 필수이다. 분개 키는 `acct.<계정>/<키>` 이다. 영수증은 레지스트리에 맡기고, `tick` 이 결과를 회수해 지급 작업을 맡긴다.
 *          - 영수증 지급 요청은 레지스트리에 맡기기 전에 계정마다 서버 전체 창(`econ/rcpt/<계정>`, `_receiptRedeemLimit` / `_receiptRedeemSpan`)으로 센다. 넘으면 `kRateLimited` 와 거절 감사 줄(`economy.redeem.denied`),
 *            캐시가 세지 못하면 `kUnavailable` 이다. 요청마다 스토어 검증 HTTP 가 나가므로 한 계정의 연타가 스토어 쿼터를 비우지 못하게 한다.
 *          - 원격 설정 `feature.shop_enabled`(기본값은 켬)가 꺼지면 구매와 지급은 `kFeatureDisabled` 로 끝나고 조회는 된다. Shipping 빌드는 개발 전용 영수증 제공자를 거절한다.
 *          - 환불 알림은 `update` 가 레지스트리에서 거두어 회수 작업(`EconomyStoreLogic::revokeRefund`)을 맡긴다. 응답이 없고 결과는 지표 `economy_refund_total{result}` 이다.
 *          - 환불 조회의 기준 시각은 저장소(`econ_refund_cursor`)에 남는다. 기동 때 읽어 제공자에 넘기고(`restoreRefundCursor`, 그 전에 제공자는 조회하지 않는다), 끝까지 읽은 조회마다 쓴다. 못 읽으면 조회를 시작하지 않고 다시 읽는다.
 *          - 지급 뒤 스토어에 알려야 하는 영수증(구글의 구매 확인)은 지급 분개와 한 트랜잭션으로 `econ_delivery` 레코드를 쓰고, 커밋된 뒤에 제공자에 맡긴다. 끝나면 레코드를 지우고,
 *            닿지 못했거나 서버가 죽었으면 `_deliveryScanInterval` 마다(기동 직후 포함) 남은 레코드를 읽어 다시 보낸다. 기한이 `_deliveryAlarmMargin` 안으로 오면 오류 로그를 한 번 남긴다.
 *          - 영수증 구매자를 외부 로그인으로 묶는 제공자가 있는데 계정 연동 포트(`IAccountExternalLinks`)가 없으면 `initialize` 가 실패한다 — 묶지 않은 채로 뜨지 않는다.
 *          - 거래소를 열었으면 `_market._expirySweepInterval` 마다 기간이 끝난 등록을 판 사람에게 돌려주고(`EconomyMarketLogic::sweepExpired`) 잔액 변경을 알린다. 서버마다 돌지만 등록마다 한 트랜잭션이라 한 번만 돌아간다.
 *          - 청약철회(`WithdrawPurchase`)는 설정의 기한(`_withdrawalSpan`, 기본 7일) 안에 쓰지 않은 만큼 회수한다.
 *          - 원장 보존 검사(`LedgerAuditReport`)는 예약 작업 `ledger.audit`(매일 `_auditMinuteOfDay`)으로 서버 하나가 돌린다. 자산마다 발행, 소각, 보유 총량을
 *            지표 `economy_issued_total{asset}` · `economy_burned_total{asset}` · `economy_held_total{asset}` 로 내고, 맞지 않으면 오류 로그와 `economy_ledger_imbalance{asset}` 이다.
 *            라벨은 자산의 정의 id 이다 — 장비 개체는 정의마다 합해 시리즈가 개체 수만큼 늘지 않는다.
 *          - 거래소 쓰기(등록 · 구매 · 거두기)는 계정마다 서버 전체 창(`econ/market/<계정>`, `_market._requestLimit` / `_requestSpan`)으로 센다. 시세를 흔드는 자동 등록 · 취소 연타를 묶는다.
 *          - `shutdown` 은 영수증 레지스트리를 먼저 내려 날아가던 검증을 Retry 로 끝내고, 맡긴 작업이 모두 끝날 때까지 저장소를 회수한다(상한 5초). 저장소를 종료하기 전에 부른다.
 *
 *          PlayFab Economy v2 의 `PurchaseInventoryItems` 와 `Redeem*` 에 해당한다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresenceTracker.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IBalanceChangedListener.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProtocolService.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServicePeriodicJob.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"

#include "Foundation/Network/Request/NetRequestClient.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct EconomyMarketSweepStats;
    struct EconomyRefundCursor;
    struct LedgerAuditReport;
    struct LedgerBalanceChange;
    struct OnlineCallContext;
    class OnlineServiceHost;
    struct ReceiptDeliveryTask;
    template <typename TItem>
    struct ServiceScanPage;
    struct ReceiptRefundNotification;
    struct ReceiptValidationResult;
    struct ScheduledRun;

    class CurrencyCatalog;
    class IAccountBlockList;
    class IAccountExternalLinks;
    class IAccountNameIndex;
    class ItemCatalog;
    class INetSecurityProvider;
    class AccountPresence;
    class ServiceStore;
    class MetricRegistry;
    class OfferCatalog;
    class ReceiptValidatorRegistry;
    class ServiceScheduler;

    /** @class EconomyService @brief 경제 요청 처리기입니다. */
    REFLECT( DevReflect )
    class SW_KIT_SERVER_API EconomyService final : public OnlineProtocolService<EconomyService, EconomyProtocol>
    {
    public:
        /** @brief 서비스 설정입니다. 키트 설정 그대로에 서버 조립이 잇는 포인터를 더합니다. 포인터는 모두 빌려 쓰며 서비스보다 오래 살아야 합니다. */
        struct Desc : EconomyKitConfig
        {
            const CurrencyCatalog*       _pCurrencyCatalog{ nullptr };
            SharedAssetRef<OfferCatalog> _pOfferCatalog;               ///< 키트가 받은 참조(다시 읽힌 판을 따라간다). 저장소 일감은 그때의 판을 스냅숏으로 잡는다
            const ItemCatalog*           _pItemCatalog{ nullptr };     ///< 상품이 주는 아이템을 대조한다(키트 설정 `_itemCatalog`). 없으면 아이템을 주는 상품 카탈로그를 받지 않는다
            ReceiptValidatorRegistry*    _pReceiptRegistry{ nullptr }; ///< 없으면 RedeemReceipt 는 ReceiptInvalid 로 끝난다
            ServiceScheduler*            _pScheduler{ nullptr };       ///< 필수. 원장 보존 검사를 예약한다. 없으면 기동 실패다
            INetSecurityProvider*        _pRandomSource{ nullptr };    ///< 확률 상품 추첨 · 장비 발행 · 강화의 보안 난수. 없으면 그 요청은 `kUnavailable` 이다
            AccountPresence*             _pPresence{ nullptr };        ///< 다른 서버에 붙은 계정에 잔액 변경 알림을 중계한다. 서버 한 대 구성(`OnlineServerTopology`)에서만 null 이다
            const IAccountExternalLinks* _pExternalLinks{ nullptr };   ///< 영수증 구매자를 외부 로그인으로 묶는 제공자(`ReceiptBuyerBinding::LinkedLogin`)가 있으면 필수다. 없으면 기동 실패다
            const IAccountNameIndex*     _pNameIndex{ nullptr };       ///< 선물 받는 사람을 이름으로 찾는다(접속하지 않아도). 없으면 선물은 `NotGiftable`
            const IAccountBlockList*     _pBlockList{ nullptr };       ///< 선물의 차단 확인. 친구 키트가 이 키트보다 뒤에 서므로 `setBlockList` 로 건다. 친구 키트가 없으면 null 이고 차단도 없다
        };

        /** @brief 전송과 무관한 요청 하나입니다. 메서드에 맞는 필드만 채웁니다. */
        struct Call
        {
            EconomyWalletRequest    _wallet{};
            EconomyPurchaseRequest  _purchase{};
            EconomyRedeemRequest    _redeem{};
            EconomyWithdrawRequest  _withdraw{};
            EconomyHistoryRequest   _history{};
            EconomyStashMoveRequest _stashMove{};
            EconomyRefundRequest    _refund{};
            EconomyGiftRequest      _gift{};
            EconomySellRequest      _sell{};
            EconomyListingRequest   _listing{}; ///< 구매 · 거두기
            EconomyMarketRequest    _market{};
            EconomyWorkshopRequest  _workshop{};
            NetIdempotencyKey       _idempotencyKey{};
            AccountID               _accountID{ kInvalidAccountID };
            UnixMilliseconds        _now;
            uint16                  _method{ 0 };
            /** @param now 요청의 시각(서버 루프의 유닉스 밀리초)입니다. 필수입니다 — 서비스가 다른 시각으로 메우지 않습니다. */
            explicit Call( UnixMilliseconds now )
                : _now{ now }
            {
            }
        };

        /**
         * @brief 같은 프로세스의 호출(`EconomyService::submitCall` — 서버 코드 · 테스트)이 받는 답입니다. 와이어 형식이 아니다.
         * @details 원격은 메서드마다 응답 형식이 따로이다(`EconomyProtocol::Table`). 같은 프로세스 호출은 델리게이트 하나로 받으므로 그 응답의 칸을 여기 옮겨 담는다(`assign`).
         */
        struct CallReply
        {
            vector<LedgerBalance>       _listBalance{};
            vector<EconomyHistoryEntry> _listHistory{};
            vector<LedgerBalance>       _listWithdrawn{};
            vector<LedgerBalance>       _listStash{};
            string                      _productID{};
            string                      _nextCursor{};
            int32                       _slotCount{ 0 };
            int32                       _expansionCount{ 0 };
            EconomyResult               _result{ EconomyResult::Ok };
            uint8                       _bReplayed{ SW_FALSE };
            EnhanceResult               _enhance{ EnhanceResult::None };
            vector<EconomyListingView>  _listListing{};
            int64                       _monthPaid{ 0 };
            vector<EconomyPurchaseUse>  _listPurchaseUse{};
            LedgerItem                  _item{};

            void assign( const EconomyWalletReply& reply )
            {
                _listBalance     = reply._listBalance;
                _monthPaid       = reply._monthPaid;
                _listPurchaseUse = reply._listPurchaseUse;
                _nextCursor      = reply._nextAssetID.getText();
            }
            void assign( const EconomyMarketReply& reply )
            {
                _listListing = reply._listListing;
                _nextCursor  = reply._nextCursor;
                _result      = reply._result;
            }
            void assign( const EconomyWorkshopReply& reply )
            {
                _listBalance = reply._listBalance;
                _item        = reply._item;
                _enhance     = reply._enhance;
                _result      = reply._result;
                _bReplayed   = reply._bReplayed;
            }
            void assign( const EconomyHistoryReply& reply )
            {
                _listHistory = reply._listHistory;
                _nextCursor  = reply._nextCursor;
            }
            void assign( const EconomyPurchaseReply& reply )
            {
                _listBalance = reply._listBalance;
                _result      = reply._result;
                _bReplayed   = reply._bReplayed;
            }
            void assign( const EconomyRedeemReply& reply )
            {
                _listBalance = reply._listBalance;
                _productID   = reply._productID;
                _result      = reply._result;
                _bReplayed   = reply._bReplayed;
            }
            void assign( const EconomyWithdrawReply& reply )
            {
                _listBalance   = reply._listBalance;
                _listWithdrawn = reply._listWithdrawn;
                _result        = reply._result;
                _bReplayed     = reply._bReplayed;
            }
            void assign( const EconomyStashReply& reply )
            {
                _listBalance    = reply._listBalance;
                _listStash      = reply._listStash;
                _slotCount      = reply._slotCount;
                _expansionCount = reply._expansionCount;
                _result         = reply._result;
                _bReplayed      = reply._bReplayed;
            }
        };

        REFLECT_BODY( DevReflect );

        using LocalCallTable = OnlineLocalCallTable<OnlineResult<CallReply>>; ///< 같은 프로세스의 호출도 원격과 같은 모양(공통 범주는 `_errorCode`)으로 받는다
        using ReplyDelegate  = LocalCallTable::ReplyDelegate;

        static constexpr const utf8* kFeatureFlag = "feature.shop_enabled";
        static constexpr const utf8* kAuditJobID  = "ledger.audit";

        /** @brief @p metricRegistry 는 빌려 씁니다(이 객체보다 오래 산다). 지표는 만들 때부터 있어 `initialize` 전 상태를 따로 가리지 않는다. */
        explicit EconomyService( MetricRegistry& metricRegistry );
        ~EconomyService() override;

        EconomyService( const EconomyService& )            = delete;
        EconomyService& operator=( const EconomyService& ) = delete;

        /** @brief 카탈로그나 저장소가 없거나 Shipping 에 개발 전용 영수증 제공자가 있으면 false 를 반환합니다. 호스트에 등록하는 일은 호출하는 쪽이 합니다(`host.registerServerService( &service )`). */
        [[nodiscard]] bool initialize( ServiceStore& store, const Desc& settings );
        void               shutdown();
        /**
         * @brief 영수증 지급 요청 창(`_receiptRedeemLimit` / `_receiptRedeemSpan`)을 세는 캐시를 붙입니다. 호스트가 선 뒤(키트 `start`)에 부른다. @p router 는 빌려 쓴다.
         * @details 붙이지 않으면 창을 세지 못해 모든 지급 요청이 `kUnavailable` 이다(fail-closed).
         */
        void attachCache( CacheStoreRouter& router ) { attachCallWindow( router ); }
        /** @brief 선물이 볼 차단 목록(친구 키트)을 겁니다. 빌려 쓰며 저장소 스레드에서 읽는다. 친구 키트가 없는 조립은 null 이고 차단이 없다. */
        void setBlockList( const IAccountBlockList* pBlockList ) { _settings._pBlockList = pBlockList; }

        /** @brief 요청 하나를 맡깁니다. 서비스 스레드에서 부릅니다. @p onReply 는 정확히 한 번 불리며, 규칙 위반 거절은 바로, 나머지는 저장소 완료에서 불립니다. */
        void submitCall( const Call& call, const ReplyDelegate& onReply );

        // 프로토콜 표의 메서드 - 저장소 작업을 맡기고 완료에서 응답한다. 로그인 · 본문 · 멱등 키는 기반이 먼저 걸렀다.
        void handleCall( OnlineServerCall<EconomyGetWalletMethod> call, const OnlineCallContext& context, const EconomyWalletRequest& request );
        void handleCall( OnlineServerCall<EconomyGetHistoryMethod> call, const OnlineCallContext& context, const EconomyHistoryRequest& request );
        void handleCall( OnlineServerCall<EconomyPurchaseMethod> call, const OnlineCallContext& context, const EconomyPurchaseRequest& request );
        void handleCall( OnlineServerCall<EconomyRedeemReceiptMethod> call, const OnlineCallContext& context, const EconomyRedeemRequest& request );
        void handleCall( OnlineServerCall<EconomyWithdrawPurchaseMethod> call, const OnlineCallContext& context, const EconomyWithdrawRequest& request );
        void handleCall( OnlineServerCall<EconomyGetStashMethod> call, const OnlineCallContext& context, const OnlineNoBody& request );
        void handleCall( OnlineServerCall<EconomyStashDepositMethod> call, const OnlineCallContext& context, const EconomyStashMoveRequest& request );
        void handleCall( OnlineServerCall<EconomyStashWithdrawMethod> call, const OnlineCallContext& context, const EconomyStashMoveRequest& request );
        void handleCall( OnlineServerCall<EconomyStashExpandMethod> call, const OnlineCallContext& context, const OnlineNoBody& request );
        void handleCall( OnlineServerCall<EconomyRefundPurchaseMethod> call, const OnlineCallContext& context, const EconomyRefundRequest& request );
        void handleCall( OnlineServerCall<EconomyGiftPurchaseMethod> call, const OnlineCallContext& context, const EconomyGiftRequest& request );
        void handleCall( OnlineServerCall<EconomySellOnMarketMethod> call, const OnlineCallContext& context, const EconomySellRequest& request );
        void handleCall( OnlineServerCall<EconomyBuyFromMarketMethod> call, const OnlineCallContext& context, const EconomyListingRequest& request );
        void handleCall( OnlineServerCall<EconomyCancelListingMethod> call, const OnlineCallContext& context, const EconomyListingRequest& request );
        void handleCall( OnlineServerCall<EconomyBrowseMarketMethod> call, const OnlineCallContext& context, const EconomyMarketRequest& request );
        void handleCall( OnlineServerCall<EconomyUseWorkshopMethod> call, const OnlineCallContext& context, const EconomyWorkshopRequest& request );

        // IOnlineServerService
        void onServiceTick( OnlineServiceHost& host, UnixMilliseconds now ) override;
        void onHostShutdown( OnlineServiceHost& host ) override;
        /** @brief 다른 키트(GM · 우편함)에 거는 잔액 변경 알림 창구입니다. 이 서비스와 수명이 같습니다. */
        IBalanceChangedListener& getBalanceListener() { return _balanceNotification; }

        /** @brief 종료 드레인이 기다리는 일 수입니다 — 원격 · 같은 프로세스 호출(영수증 창 셈을 기다리는 호출도 열려 있다)과 저장소에 맡긴 일. */
        int32 getOpenJobCount() const { return getPendingCallCount() + _store.getOpenCount(); }

    protected:
        /** @brief 구매 · 지급 · 철회는 원격 설정의 기능 플래그가 꺼져 있으면 본문을 읽기 전에 `kFeatureDisabled` 로 끝냅니다. 조회는 된다. */
        uint16 validateRequest( OnlineServiceHost& host, const OnlineCallContext& context ) override;

    private:
        /** @brief 영수증 검증을 기다리는 호출입니다. */
        struct ReceiptCall
        {
            uint64    _callID{ 0 };
            AccountID _accountID{ kInvalidAccountID };
        };

        /** @brief 보존 검사 한 번을 맡깁니다. 예약 회차가 부릅니다. 이미 도는 중이면 무시합니다. 테스트는 개발 메서드로 예약 회차를 기다리지 않고 부른다. */
        FUNCTION( TestCallable )
        void requestLedgerAudit();

        /** @brief 잔액 변경 알림 창구입니다. 서비스의 `notifyBalancesChanged` 로 넘깁니다. 서비스가 멤버로 들어 수명이 같다. */
        class BalanceChangedListener final : public IBalanceChangedListener
        {
        public:
            explicit BalanceChangedListener( EconomyService& service )
                : _service{ service }
            {
            }

            void notifyBalancesChanged( AccountID accountID, const vector<LedgerBalance>& listBalance ) override { _service.notifyBalancesChanged( accountID, listBalance ); }

        private:
            EconomyService& _service;
        };

        void startCall( const Call& call, uint64 callID );
        /** @brief 거래소 요청을 시작합니다. 쓰기(등록 · 구매 · 거두기)는 계정마다 서버 전체 창으로 세고, 넘으면 `kRateLimited` 입니다. */
        void startMarketCall( const Call& call, uint64 callID );
        /** @brief 창을 지난 거래소 요청(등록 · 구매 · 거두기 · 목록)을 저장소에 맡깁니다. 구매는 판 사람에게도 잔액 알림을 보냅니다. */
        void submitMarketCall( const Call& call, uint64 callID );
        /** @brief 창을 지난 영수증 지급 요청을 레지스트리에 맡깁니다. 검증 결과는 `pollReceipts` 가 거둔다. */
        void submitRedeem( uint64 callID, AccountID accountID, UnixMilliseconds now, const EconomyRedeemRequest& redeem );
        /** @brief 창 한도를 넘은 지급 요청의 거절 감사 줄(`economy.redeem.denied`, 대상은 계정)을 맡깁니다. 서버 요청 한도가 이 쓰기의 빈도를 묶는다. */
        void auditRedeemRejection( AccountID accountID, UnixMilliseconds now );
        /** @brief 요청 하나의 저장 함수 @p run( 연결, 응답& ) -> EconomyServiceResult 을 맡기고 완료에서 `completeCall` 로 끝냅니다. */
        template <typename TReply, typename TRun>
        void submitStoreCall( uint64 callID, TRun&& run );
        /** @brief 보존 검사의 완료입니다. 지표와 로그를 남기고 예약 회차를 마칩니다. */
        void completeLedgerAudit( ServiceStoreResult result, const LedgerAuditReport& report, ServiceStoreCompletion completion );
        /** @brief 환불 회수의 완료입니다. 지표와 로그를 남기고 회수로 바뀐 잔액을 계정에 알립니다. 회수를 끝내지 못했으면 제공자가 그 환불을 잊어 겹친 조회가 다시 알립니다. */
        void completeRefund( const ReceiptRefundNotification& notification, EconomyServiceResult result, const vector<LedgerBalanceChange>& listChange, ServiceStoreCompletion completion );
        /** @brief 기준 시각 읽기의 완료입니다. 읽었으면 제공자에 넘기고, 못 읽었으면 다시 읽게 합니다. */
        void completeRefundCursorRead( const vector<EconomyRefundCursor>& listCursor, ServiceStoreResult result, ServiceStoreCompletion completion );
        /** @brief 기준 시각 쓰기의 완료입니다. */
        void completeRefundCursorWrite( const EconomyRefundCursor& cursor, ServiceStoreResult result, ServiceStoreCompletion completion );
        /** @brief 지급 분개가 커밋된 영수증을 스토어에 알립니다. 지급의 완료가 부릅니다. 알릴 것이 없는 영수증이면 아무것도 하지 않습니다. */
        void confirmDelivery( const ReceiptValidationResult& receipt );
        /** @brief 남은 지급 알림 읽기의 완료입니다. 날아가는 중이 아닌 것을 다시 보내고 기한이 가까우면 오류 로그를 남깁니다. */
        void completeDeliveryList( const ServiceScanPage<ReceiptDeliveryTask>& page, ServiceStoreResult result, ServiceStoreCompletion completion );
        /** @brief 지급 알림 레코드 지우기의 완료입니다. */
        void completeDeliveryRemoval( const string& recordKey, ServiceStoreResult result, ServiceStoreCompletion completion );
        /** @brief 끝난 영수증 검증을 거두어 지급 작업을 맡기고, 거둔 수를 반환합니다. */
        int32 pollReceipts();
        /** @brief 환불 알림을 거두어 회수 작업을 맡깁니다. */
        void pollRefunds();
        /** @brief 기동 때 환불 조회 기준 시각을 읽어 넘기고, 그 뒤로는 옮겨진 기준을 저장소에 씁니다. */
        void updateRefundCursors( UnixMilliseconds now );
        /** @brief 끝난 지급 알림의 레코드를 지우고, 때가 되면 남은 레코드를 읽어 다시 보냅니다. */
        void updateDeliveries( UnixMilliseconds now );
        void startDelivery( const ReceiptDeliveryTask& task );
        /** @brief 때가 되면 기간이 끝난 거래소 등록의 정리를 맡깁니다. 거래소를 열지 않은 서버는 하지 않습니다. */
        void updateListingExpiry( UnixMilliseconds now );
        /** @brief 만료 등록 정리의 완료입니다. 돌려받은 계정에 잔액을 알리고, 더 남았으면 다음 틱에 다시 합니다. */
        void completeListingExpiry( const EconomyMarketSweepStats& stats, ServiceStoreCompletion completion );
        /**
         * @brief 자산 검사를 지난 최신 상품 카탈로그 판입니다. 다시 읽힌 판이 화폐 · 아이템 카탈로그에 없는 자산을 쓰면 오류를 한 번 남기고 앞서 검사를 지난 판을 계속 씁니다.
         * @details 기동 검사(`OfferCatalog::findUndefinedAsset`)만 두면 핫 리로드한 판이 그 검사를 건너뛰고 저장소 일감에 들어간다.
         */
        [[nodiscard]] shared_ptr<const OfferCatalog> refreshCheckedOffers();
        /** @brief 잔액 변경을 계정에 알립니다. 이 서버에 붙은 계정이면 바로, 다른 서버에 붙었으면 접속 상태를 찾아 중계한다. `getBalanceListener` 가 이 함수로 넘깁니다. */
        void notifyBalancesChanged( AccountID accountID, const vector<LedgerBalance>& listBalance );
        // 예약 작업 — 보존 검사 회차를 차지했다
        void onScheduledRun( const ScheduledRun& run );

        /** @brief 요청 하나를 결과 @p outcome 과 응답 @p reply 로 끝냅니다. 저장 일의 완료와 영수증 거절이 부릅니다. 응답과 지표를 처리합니다. */
        template <typename TReply>
        void completeCall( uint64 callID, const EconomyServiceResult& serviceResult, const TReply& reply )
        {
            if ( serviceResult.isFailed() )
            {
                failCallByID( callID, serviceResult._errorCode );
                return;
            }
            if ( LocalCallTable::isLocal( callID ) )
            {
                OnlineResult<CallReply> local; // 원격 클라이언트가 받는 것과 같은 모양이다
                local._reply.assign( reply );
                (void)_localCalls.finish( callID, local );
            }
            else if ( finishCall( callID, serviceResult, reply ) == false ) // 스토어 대기는 `OnlineResultRetry<EconomyResult>` 가 정한다
            {
                _calls.warnUnknownCall( callID );
            }
        }

        /** @brief 호출을 공통 범주 @p errorCode 로 끝냅니다. 원격이면 공통 오류, 같은 프로세스면 `OnlineResult::_errorCode` 입니다. 공통 범주는 기억하지 않는다. */
        void failCallByID( uint64 callID, uint16 errorCode );
        /** @brief 호출을 `kRateLimited` 로 끝내며 기다릴 시간 @p retryAfter 를 싣습니다. 같은 프로세스 호출도 원격과 같은 몸(`OnlineResult::_errorDetail`, `OnlineError::readRetryAfter` 로 읽는다)을 받습니다. */
        void  failRateLimitedByID( uint64 callID, Duration retryAfter );
        int32 getPendingCallCount() const { return _calls.getCount() + _localCalls.getCount(); }
        /** @brief 영수증 결과를 회수해 지급 작업을 맡기고 지표를 갱신합니다. 호스트가 있으면 `onServiceTick` 이 부릅니다. */
        FUNCTION( TestCallable )
        void update( UnixMilliseconds now );

    private:
        LocalCallTable                     _localCalls;
        unordered_map<uint64, ReceiptCall> _mapTicketToCall; ///< 영수증 검증을 기다리는 호출(검증 표지 → 호출)
        Desc                               _settings;
        AccountPresenceTracker             _presenceFinds;             ///< 다른 서버에 붙은 계정을 찾는 잔액 변경 알림(`initialize` 가 묶고 `shutdown` 이 푼다)
        unordered_set<string>              _uniqueSetDeliveryInFlight; ///< 제공자에 맡겨 결과를 기다리는 지급 알림의 레코드 키
        unordered_set<string>              _uniqueSetDeliveryAlarmed;  ///< 기한 오류 로그를 이미 남긴 레코드 키
        string                             _deliveryScanCursor;        ///< 다음 지급 알림 훑기가 이 키 뒤에서 잇는다. 비면 처음부터 읽는다
        BalanceChangedListener             _balanceNotification;       ///< 잔액 변경 알림 창구(`getBalanceListener`)
        MetricRegistry&                    _metricRegistry;            ///< 호출 표 · 원장 검사 · 환불 결과 지표를 센다(만들 때 받는다)
        ServicePeriodicJob                 _auditJob;                  ///< 원장 보존 검사이다. 주기 없이 예약 회차와 `requestLedgerAudit` 로 돈다
        ServicePeriodicJob                 _refundCursorJob;           ///< 환불 조회 기준 시각 읽기이다. 못 읽으면 `_refundCursorRetry` 뒤에 다시 읽는다
        ServicePeriodicJob                 _deliveryJob;               ///< 남은 지급 알림 훑기이다. 기동 직후 한 번, 그 뒤 `_deliveryScanInterval` 마다
        ServiceTTLDuePass                  _listingExpiryPass;         ///< 만료 등록 정리가 돌고 있는 바퀴다. 묶음 사이에 이어 준다
        ServicePeriodicJob                 _listingExpiryJob;          ///< 만료 등록 정리이다. 기동 직후 한 번, 그 뒤 `_market._expirySweepInterval` 마다
        PROPERTY( NoSave )
        uint8                          _bLastAuditBalanced;
        uint8                          _bRefundCursorsRestored; ///< 기준 시각을 제공자에 넘겼다(넘길 제공자가 없어도 선다)
        UnixMilliseconds               _now;
        shared_ptr<const OfferCatalog> _pCheckedOffers; ///< 자산 검사를 지난 마지막 상품 카탈로그 판(`refreshCheckedOffers`)
        shared_ptr<const OfferCatalog> _pRefusedOffers; ///< 검사에 진 마지막 판. 같은 판의 오류를 되풀이하지 않으려고 든다(쥐고 있어야 그 주소에 새 판이 오지 않는다)
    };
} // namespace sw
