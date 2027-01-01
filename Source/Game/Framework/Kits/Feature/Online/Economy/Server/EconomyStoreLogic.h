/**
 * @file EconomyStoreLogic.h
 * @brief 경제 서비스의 저장 부분입니다. 저장소 스레드(`ServiceStoreJob::run`)에서 부르는 동기 함수이며 서비스 멤버는 모릅니다. 입력은 값으로 받습니다.
 * @details - 구매는 원장 이동 한 건과 계정당 구매 수 레코드(`econ_purchase`, 한도가 있을 때)를 한 트랜잭션으로 처리한다. 원장 이동은 계정에서 소각으로 가격을 내고, 발행에서 계정으로 지급하는 것이다.
 *            분개 키는 클라이언트의 멱등 키이므로, 응답을 잃고 재시도하면 잔액과 한도 판정보다 먼저 지난 결과를 받는다.
 *          - 가상 화폐의 가격은 재원 자산의 현재 잔액을 적힌 순서대로 나눠서 분개 항목을 만든다. 무상 재화를 먼저 쓰는 것이 관례이다.
 *            커밋 사이에 잔액이 바뀌면 버전 충돌이 나므로 다시 짠다. 재원 중 하나라도 빚(환불 회수로 생긴 음수)이면 그 가상 화폐로는 살 수 없으며(`OnlineError::kInsufficientFunds`) 빚을 먼저 갚아야 한다.
 *          - 영수증 지급의 분개 키는 거래 id(`rcpt.<스토어>/<거래 id 16진>`)이다. 그래서 같은 영수증은 어느 계정으로든 한 번만 지급된다.
 *            "누구에게" 는 구매자 대조가 정한다(`ReceiptBuyerBinding`) — 스토어 답의 구매자가 이 계정이 아니면 `NotPurchaser` 이고 지급 분개를 쓰지 않는다.
 *          - 지급 뒤 스토어에 알려야 하는 영수증(`_deliveryKey`)은 지급 분개와 같은 트랜잭션으로 `econ_delivery` 레코드를 쓴다. 지급이 진 영수증에는 레코드가 없어 알리지 않고(스토어가 환불한다),
 *            지급이 커밋되면 레코드도 있어 서버가 죽어도 다음 기동이 다시 알린다(트랜잭션 아웃박스 — 언리얼 · 유니티는 이 일을 게임 백엔드에 맡긴다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/IReceiptValidator.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionListener.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountExternalLinks.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct EconomyDeliveryRecord;
    struct EconomyPurchaseCountRecord;
    struct EconomyReceiptRecord;
    struct EconomyRefundCursorRecord;
    struct EconomyStashRecord;
    class ServiceCommitAttempt;
    template <typename TRecord>
    class ServiceRecordTable;
    template <typename TItem>
    struct ServiceScanPage;

    class CurrencyCatalog;
    class IAccountBlockList;
    class OfferCatalog;
    class ItemCatalog;

    /**
     * @brief 다른 키트(우편함 · GM · 거래 · 길드)에 내놓는 원장 정책입니다. 화폐 정책에 "장비는 개체로만 발행한다" 를 더합니다.
     * @details 화폐 정책과 아이템 카탈로그는 빌리므로 이것보다 오래 살아야 합니다. 아이템 카탈로그가 없으면(nullptr) 장비가 없는 게임입니다.
     */
    class SW_KIT_SERVER_API EconomyLedgerPolicy final : public ILedgerPolicy
    {
    public:
        EconomyLedgerPolicy( const ILedgerPolicy& currencyPolicy, const ItemCatalog* pItemCatalog )
            : _currencyPolicy{ currencyPolicy }
            , _pItemCatalog{ pItemCatalog }
        {
        }

        int64 getBalanceCap( string_view assetID ) const override { return _currencyPolicy.getBalanceCap( assetID ); }
        bool  isTransferable( string_view assetID ) const override { return _currencyPolicy.isTransferable( assetID ); }
        bool  needsInstance( string_view assetID ) const override;
        /** @brief 개체 id 와 부옵션을 @p seed 에서 내고 정의의 내구도 · 귀속 · 이전 횟수를 적습니다. */
        [[nodiscard]] optional<LedgerItem> issueItem( string_view assetID, uint64 seed ) const override;

    private:
        const ILedgerPolicy& _currencyPolicy;
        const ItemCatalog*   _pItemCatalog;
    };

    /** @brief 경제 저장 함수 모음입니다. 저장소 스레드에서 부릅니다. */
    REFLECT( DevReflect )
    struct SW_KIT_SERVER_API EconomyStoreLogic
    {
        REFLECT_BODY( DevReflect );
        /** @brief 구매 입력입니다. */
        struct PurchaseInput
        {
            string             _offerID{};
            string             _journalKey{}; ///< `LedgerJournalKey::makeFromIdempotency( makeAccountScope( 계정 ), 멱등 키 )`
            uint64             _accountID{ 0 };
            UnixMilliseconds   _now{};
            uint64             _randomRoll{ 0 };         ///< 확률 상품의 추첨과 장비 개체의 id · 부옵션 굴림. 서비스가 보안 난수로 채운다(클라이언트 값이 아니다)
            const ItemCatalog* _pItemCatalog{ nullptr }; ///< 상태가 있는 아이템(`ItemDef::hasInstanceData`)을 장비 개체로 발행한다. 없으면 아이템을 주는 상품은 카탈로그 읽기가 거절한다
            int32              _count{ 1 };
            uint8              _bRandomReady{ SW_FALSE }; ///< 난수를 채웠다. 거짓이면 확률 상품은 `kUnavailable` 이다
        };

        /** @brief 상점 구매 환불 입력입니다. */
        struct RefundInput
        {
            string           _purchaseKey{}; ///< 환불할 구매의 분개 키(내역 항목의 `_purchaseKey`)
            uint64           _accountID{ 0 };
            UnixMilliseconds _now{};
        };

        /** @brief 선물 입력입니다. 받는 계정은 서비스가 이름으로 찾아 넣습니다. */
        struct GiftInput
        {
            string                   _offerID{};
            string                   _journalKey{};
            const IAccountBlockList* _pBlockList{ nullptr }; ///< 친구 키트가 없으면 차단도 없다
            uint64                   _accountID{ 0 };
            uint64                   _recipientID{ 0 }; ///< 0 이면 그 이름의 계정이 없다
            UnixMilliseconds         _now{};
            int32                    _count{ 1 };
        };

        /** @brief 영수증 지급 입력입니다. 검증이 끝난 결과를 담습니다. */
        struct RedeemInput
        {
            ReceiptValidationResult      _receipt{};
            const IAccountExternalLinks* _pExternalLinks{ nullptr }; ///< 구매자를 외부 로그인으로 묶는 제공자가 있으면 필수다(서비스가 기동 때 확인한다)
            uint64                       _accountID{ 0 };
            UnixMilliseconds             _now{};
            uint64                       _randomRoll{ 0 };         ///< 장비 개체의 id · 부옵션 굴림(서버 보안 난수). 이미 지급한 영수증은 레코드의 것을 쓴다
            const ItemCatalog*           _pItemCatalog{ nullptr }; ///< `PurchaseInput::_pItemCatalog` 와 같다
            uint8                        _bRandomReady{ SW_FALSE };
            uint8                        _bAcceptSandbox{ SW_FALSE };
        };

        /** @brief 청약철회 입력입니다. */
        struct WithdrawInput
        {
            string           _storeName{};
            string           _transactionID{};
            uint64           _accountID{ 0 };
            UnixMilliseconds _now{};
            Duration         _window{}; ///< 지급 뒤 이 시간 안이어야 한다(서비스 설정)
        };

        /** @brief 계정 창고 넣기 · 빼기 입력입니다. 창고는 요청한 계정의 것이며 다른 계정을 적을 칸이 없다. */
        struct StashMoveInput
        {
            LedgerAssetID    _assetID{};
            string           _journalKey{};
            int64            _amount{ 0 };
            uint64           _accountID{ 0 };
            UnixMilliseconds _now{};
            uint8            _bDeposit{ SW_FALSE };
        };

        /** @brief 계정 창고 확장 입력입니다. */
        struct StashExpandInput
        {
            string           _journalKey{};
            uint64           _accountID{ 0 };
            UnixMilliseconds _now{};
        };

        /**
         * @brief 영수증을 받는 서버의 원장 분개 보존 하한(일)입니다. 환불 회수는 지급 분개에서 받은 계정을 찾으므로 그보다 먼저 지우면 재화를 거둘 길이 없다.
         * @details 스토어 환불 알림(애플 `REFUND`, 구글 voided purchases)은 구매 뒤 몇 달 늦게도 온다. 넉넉히 1 년으로 두고, 그보다 늦은 환불은 회수 없이 오류 로그로 남는다.
         */
        static constexpr int32 kMinRefundJournalRetentionDays = 365;
        /** @brief 원장 분개 보존 @p retentionDays(0 은 지우지 않음)가 환불 회수에 충분하면 true 입니다. 경제 키트가 영수증을 받을 때 기동에서 봅니다. */
        [[nodiscard]] static constexpr bool isValidRefundRetention( int32 retentionDays ) { return retentionDays == 0 || retentionDays >= kMinRefundJournalRetentionDays; }

        static const ServiceRecordTable<EconomyPurchaseCountRecord>& getPurchaseCountTable(); ///< "econ_purchase" — 키 `<계정 16 진>/<상품 id>`
        static const ServiceRecordTable<EconomyPurchaseCountRecord>& getPaidTable();          ///< "econ_paid" — 키 `<계정 16 진>`. 수는 이번 달 결제 금액, 주기 번호는 UTC 달
        /** @brief 이번 달 결제 금액을 읽습니다. 레코드가 없거나 지난 달이면 0 이고, 읽지 못하면 false 입니다. */
        [[nodiscard]] static bool readMonthPaid( IServiceStoreConnection& connection, uint64 accountID, UnixMilliseconds now, int64& outAmount );
        /** @brief 한도 있는 상품마다 이번 주기에 산 수를 읽습니다(0 인 것은 담지 않는다). 읽지 못하면 false 입니다. */
        [[nodiscard]] static bool readPurchaseUse( IServiceStoreConnection& connection, const OfferCatalog& offers, uint64 accountID, UnixMilliseconds now, vector<EconomyPurchaseUse>& outListUse );
        /**
         * @brief 상점 구매를 환불합니다. 상품의 `refundDays` 안이고 확정 상품일 때만 구매 분개를 거꾸로 냅니다. 받은 것을 이미 써서 모자라면 `kInsufficientFunds`, 산 장비를 손댔거나 갖고 있지 않으면 `ItemUsed` 입니다.
         * @details 분개 키는 구매 키에서 만들어(`shop.refund/<구매 키의 16 진>`) 한 번만 적용된다. 구매 한도의 산 수는 같은 주기 안의 환불만 되돌린다.
         */
        static EconomyServiceResult refundPurchase( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const OfferCatalog& offers, const RefundInput& input,
                                                    EconomyPurchaseReply& outReply );
        /**
         * @brief 값을 치르고 지급 자산을 받는 계정의 우편함에 넣습니다. 값 · 우편 · 구매 한도가 한 트랜잭션이며 사유는 "shop.gift" 입니다.
         * @details 두 계정 가운데 어느 쪽이든 상대를 막았으면 값을 받지 않고 없는 이름과 같은 `RecipientNotFound` 다. 차단을 읽지 못하면 `kUnavailable` 이다. 이미 보낸 선물의 재시도는 그 뒤에 막았어도 Ok 다.
         */
        static EconomyServiceResult giftPurchase( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const OfferCatalog& offers, const GiftInput& input,
                                                  EconomyPurchaseReply& outReply );
        /**
         * @brief 영수증 상태 표입니다(키 = 지급 분개 키 `rcpt.<스토어>/<거래 id>`). 보존 정리가 지우지 않는다.
         * @details 거래 하나의 상태(지급 · 지급 전 환불 · 환불 회수 · 청약철회)가 레코드 하나라서 지급과 환불 · 철회가 서로 이 레코드의 버전을 커밋 조건으로 건다 —
         *          어느 쪽이 먼저 커밋해도 다른 쪽은 Conflict 로 다시 읽으므로 "환불된 구매의 지급" 이 통과하지 않는다(감사 O-1). 분개는 감사 내역이라 지워지고 이 레코드가 멱등 기록이다(감사 P0-7).
         *          지우지 않는 레코드라 받은 계정은 담지 않는다 — 탈퇴한 사람과 이어지지 않는다(받은 계정은 보존 기간이 있는 지급 분개에만 있다).
         */
        static const ServiceRecordTable<EconomyReceiptRecord>&  getReceiptTable();
        static const ServiceRecordTable<EconomyDeliveryRecord>& getDeliveryTable(); ///< "econ_delivery" — 스토어에 아직 알리지 못한 지급. 키는 지급 분개 키

        /** @brief 검증 결과의 지급 알림 하나를 만듭니다. 결과에 알림 키가 없거나 거래 id 로 레코드 키를 만들 수 없으면 false 입니다. */
        [[nodiscard]] static bool tryMakeDeliveryTask( const ReceiptValidationResult& receipt, ReceiptDeliveryTask& outTask );
        /**
         * @brief 키 @p afterKey 뒤의 남은 지급 알림을 @p maxCount 개까지 읽어 @p outPage 에 둡니다. 읽을 수 없는 레코드는 오류 로그를 남기고 건너뜁니다.
         * @details 늘 처음부터 읽으면 남는 레코드(이 서버에 없는 스토어 · 읽을 수 없는 바이트 · 다시 보낼 알림)가 앞의 @p maxCount 자리를 채워 뒤의 알림이 기한을 넘겨 환불된다.
         *          그래서 부르는 쪽이 `_nextCursor` 를 들고 다음 훑기를 그 뒤에서 잇는다(TTL 쓸기의 커서와 같다).
         */
        [[nodiscard]] static ServiceStoreResult listDeliveries( IServiceStoreConnection& connection, string_view afterKey, int32 maxCount,
                                                                ServiceScanPage<ReceiptDeliveryTask>& outPage );
        /** @brief 끝난 지급 알림의 레코드를 지웁니다. */
        [[nodiscard]] static ServiceStoreResult removeDelivery( IServiceStoreConnection& connection, string_view recordKey );

        /** @brief 스토어의 환불 조회 기준 시각을 읽습니다. 레코드가 없으면 `Ok` 와 유닉스 시각 0 입니다. 값을 읽을 수 없으면 오류 로그와 `Invalid` 입니다. */
        [[nodiscard]] static ServiceStoreResult readRefundCursor( IServiceStoreConnection& connection, string_view storeName, UnixMilliseconds& outLastRead );
        /** @brief 스토어의 환불 조회 기준 시각을 씁니다. 서버 여럿이 조건 없이 쓴다 — 뒤처진 값이 이겨도 겹쳐 읽을 뿐이다. */
        [[nodiscard]] static ServiceStoreResult writeRefundCursor( IServiceStoreConnection& connection, string_view storeName, UnixMilliseconds lastRead );

        /** @brief 구매를 처리합니다. @p outReply 의 `_listBalance` 는 이 계정의 바뀐 잔액입니다. */
        static EconomyServiceResult purchase( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const OfferCatalog& offers, const PurchaseInput& input,
                                              EconomyPurchaseReply& outReply );
        /** @brief 검증이 끝난 영수증으로 지급합니다. 구매자가 이 계정이 아니면 `NotPurchaser` 입니다. */
        static EconomyServiceResult redeemReceipt( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const OfferCatalog& offers, const RedeemInput& input,
                                                   EconomyRedeemReply& outReply );
        /**
         * @brief 스토어 환불 알림으로 지급한 재화를 회수합니다. 사유는 "refund.revoke" 입니다.
         * @param outListChange 회수로 잔액이 바뀐 계정과 그 잔액입니다. 회수하지 않았으면(이미 환불했거나 지급 전이다) 비어 있습니다.
         * @details 영수증 상태 레코드(`getReceiptTable`)를 읽은 버전으로 바꾸는 쓰기와 회수 분개를 한 트랜잭션에 넣으므로 두 번 오면 아무것도 하지 않는다(AlreadyRefunded).
         *          지급 전에 환불이 먼저 오면 상태만 "지급 전 환불" 로 남기고, 뒤에 온 지급은 ReceiptRefunded 로 거절된다. 청약철회한 거래면 이미 돌려받았으므로 상태만 본다.
         *          지급 뒤면 지급 분개(`rcpt.<스토어>` 범위, 거래 id 토큰)의 다리를 거꾸로 소각으로 보내며, 양은 @p recovery 가 정한다(`Debt` 는 모두 · 빚 허용, `Unspent` 는 남은 잔액 안에서).
         *          지급 분개가 보존 정리로 지워졌으면 지급 내용을 모르므로 회수하지 않고 상태만 바꾸며 오류 로그를 남긴다. 그래서 기동이 분개 보존을 환불 창 이상으로 묶는다(`isValidRefundRetention`).
         *          장비 개체는 지급 분개의 개체를 따라가(진화했으면 지금 형태) 계정이나 그 창고에 있는 것을 거둔다. 부서져 없는 개체는 빚으로 둘 수 없어 경고 로그만 남긴다.
         *          받은 계정이 탈퇴로 지워졌으면(`LedgerResult::AccountDeleted` — 잔액은 탈퇴 때 소각됐다) 회수하지 않고 상태만 바꾼다.
         */
        static EconomyServiceResult revokeRefund( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const ReceiptRefundNotification& notification,
                                                  EconomyRefundRecoveryMode recovery, UnixMilliseconds now, vector<LedgerBalanceChange>& outListChange );
        /**
         * @brief 유상 구매를 청약철회합니다. 지급한 계정만, 기한 안에, 아직 쓰지 않은 만큼만 회수하며 빚은 만들지 않습니다. 장비는 손대지 않고 가방에 둔 개체만 돌려받습니다. 회수한 양은 `_listWithdrawn` 입니다.
         * @details 사유는 "iap.withdraw" 이고 분개 키는 `withdraw.<스토어>` 범위의 거래 id 토큰이라 다시 와도 한 번만 적용된다. 실제 결제 환불은 스토어나 결제 대행이 회수한 양으로 한다.
         */
        static EconomyServiceResult withdrawPurchase( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const WithdrawInput& input,
                                                      EconomyWithdrawReply& outReply );
        /** @brief 계정의 잔액과 장비 개체 상태를 한 쪽 읽습니다. 다음 쪽이 있으면 `_nextAssetID` 가 차 있습니다. */
        static EconomyServiceResult readWallet( IServiceStoreConnection& connection, uint64 accountID, const EconomyWalletRequest& request, EconomyWalletReply& outReply );

        static const ServiceRecordTable<EconomyStashRecord>& getStashTable(); ///< "econ_stash" — 키 `<계정 16 진>`
        /** @brief 계정 창고의 맡김 보유자(`esc/stash/<계정 16진>`)입니다. */
        static LedgerHolder         makeStashHolder( uint64 accountID );
        static EconomyServiceResult readStash( IServiceStoreConnection& connection, const EconomyStashSettings& policy, uint64 accountID, EconomyStashReply& outReply );
        /**
         * @brief 계정과 자기 창고 사이로 자산을 옮깁니다. 사유는 "stash.deposit" · "stash.withdraw" 입니다.
         * @details 계정 사이로 옮길 수 없는 자산(유료 재화)은 `NotTransferable` 이다 — 환불 회수는 계정 잔액만 보므로 창고에 넣어 회수를 피할 수 있다. 칸은 자산 종류 수다.
         */
        static EconomyServiceResult moveStash( IServiceStoreConnection& connection, const ILedgerPolicy& ledgerPolicy, const EconomyStashSettings& policy,
                                               const StashMoveInput& input, EconomyStashReply& outReply );
        /** @brief 확장 값을 치르고 창고 칸을 늘립니다. 사유는 "stash.expand" 이며 값은 소각합니다. */
        static EconomyServiceResult expandStash( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const EconomyStashSettings& policy,
                                                 const StashExpandInput& input, EconomyStashReply& outReply );
        /**
         * @brief 탈퇴한 계정의 경제 키트 레코드를 지웁니다(`IAccountDeletionListener`). 구매 수(`econ_purchase`) · 창고(`econ_stash`) · 멱등 기록을 지우고 창고에 담긴 자산을 소각한다.
         * @details 잔액은 탈퇴 정리가 원장에서 소각하고(`LedgerStore::burnDeletedAccounts`), 쓴 영수증(`econ_receipt`)은 처음부터 계정을 담지 않는다.
         */
        [[nodiscard]] static ServiceStoreResult deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now );
        static EconomyServiceResult             readHistory( IServiceStoreConnection& connection, uint64 accountID, const EconomyHistoryRequest& request, EconomyHistoryReply& outReply );
        /** @brief 이동 결과에서 @p accountID 의 잔액만 골라냅니다. */
        static void collectAccountBalances( const LedgerTransferResult& serviceResult, uint64 accountID, vector<LedgerBalance>& outListBalance );
        /**
         * @brief 같은 분개 키의 분개가 이미 있으면 그 결과이고 없으면 빈 값입니다. 재생이면 Ok 이고 @p outReply 에 그 이동 뒤의 잔액을 넣습니다. 다른 내용에 쓴 키이면 `kInvalidRequest` 입니다.
         * @details 상점 · 창고 · 거래소가 다른 판정보다 먼저 부른다. 지금 잔액 · 새 난수로는 처음 분개를 다시 짤 수 없다(재원이 비었거나 다른 개체를 뽑는다). 그래서 키 · 사유 · 메모(@p request)로
         *          같은 요청인지 보고 저장된 분개의 답을 그대로 돌려준다. 분개를 읽지 못했으면(장애 · 깨진 레코드) 이미 끝난 요청인지 모르므로 `kUnavailable` 이다.
         */
        template <typename TReply>
        [[nodiscard]] static optional<EconomyServiceResult> findReplay( IServiceStoreConnection& connection, const LedgerTransferRequest& request, uint64 accountID, TReply& outReply )
        {
            LedgerJournalEntry       entry;
            LedgerTransferResult     replay;
            const ServiceStoreResult found = LedgerStore::findJournal( connection, request._journalKey, entry, &replay._listHolderBalance );
            if ( ServiceStoreResultInfo::isReadAnswered( found ) == false )
                return EconomyServiceResult::fail( OnlineError::kUnavailable );
            if ( found == ServiceStoreResult::NotFound )
                return nullopt;
            if ( entry._reason != request._reason || entry._memo != request._memo )
                return EconomyServiceResult::fail( OnlineError::kInvalidRequest );
            collectAccountBalances( replay, accountID, outReply._listBalance );
            outReply._bReplayed = SW_TRUE;
            return EconomyServiceResult{ EconomyResult::Ok };
        }
        /**
         * @brief 이동 @p request 를 레코드 쓰기 @p inoutTransaction 에 붙여 커밋합니다(창고 · 시장이 함께 씁니다).
         * @return 비어 있으면 그사이 바뀌었으니 다시 읽어 다시 합니다. 같은 분개가 먼저 끝났으면 다시 쓰지 않고 Ok 이며 @p outLedger 의 `_bReplayed` 가 선다.
         */
        [[nodiscard]] static optional<EconomyServiceResult> stageAndCommit( ServiceCommitAttempt& attempt, ServiceTransaction& inoutTransaction, const LedgerTransferRequest& request,
                                                                            LedgerTransferResult& outLedger );

    private:
        FUNCTION( TestCallable )
        static const ServiceRecordTable<EconomyRefundCursorRecord>& getRefundCursorTable(); ///< "econ_refund_cursor" — 키는 스토어 이름, 값은 환불 조회의 기준 시각
    };
} // namespace sw
