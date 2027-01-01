/**
 * @file EconomyProtocol.h
 * @brief 경제 서비스의 와이어 형식입니다. 메서드 번호(영역 `EconomyProtocol::kMethodRange`), 결과, 요청과 응답 형식을 정의하며 클라이언트와 서버가 함께 씁니다.
 * @details 요청과 응답은 `REFLECT` 구조체 하나씩이고 본문은 스키마 결합형이다. 바이트 배치는 아래 `PROPERTY` 선언 순서와 키가 정하며 손 코덱과 손 버전 상수는 없다.
 *          응답은 메서드마다 따로이다(`EconomyWalletReply` · `EconomyHistoryReply` · `EconomyPurchaseReply` · `EconomyRedeemReply` · `EconomyWithdrawReply`). 업무 결과는 응답의 `_result` 이다.
 *          공통 범주(`OnlineError`)는 오류 코드로만 오며 로그인 없음, 손상된 본문, 충돌, 일시 장애, 시한 초과가 해당한다. 업무 결과(`EconomyResult`)는 도메인 값만이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/StructRows.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemWorkshop.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 경제 요청의 결과입니다. 와이어 값이므로 순서를 바꾸지 않고 새 값은 끝에만 추가합니다. */
    ENUM()
    enum class EconomyResult : uint8
    {
        Ok = 0,
        UnknownOffer,
        NotOnSale,         ///< 판매 기간이 아니다
        NotPurchasable,    ///< 결제 상품이라 화폐로 살 수 없다
        LimitReached,      ///< 계정당 구매 한도에 도달했다
        UnknownProduct,    ///< 영수증의 상품이 카탈로그에 없다
        ReceiptInvalid,    ///< 서명, 형식, 상품이 맞지 않거나 모르는 스토어이거나 허락하지 않은 샌드박스이다
        ReceiptRefunded,   ///< 환불되었거나 취소된 거래이다
        ReceiptPending,    ///< 스토어에 닿지 못했다. 같은 영수증으로 다시 시도한다
        AlreadyRedeemed,   ///< 이미 지급한 영수증이다(다른 계정이 받았거나, 분개가 보존 정리로 지워졌거나, 지급한 뒤 상품 카탈로그가 바뀌었거나, 지급 전 부분 환불로 내용이 달라진 재전송). 다시 내도 더 받지 못한다
        AlreadyRefunded,   ///< 이미 환불되었거나 청약철회한 거래이다
        WithdrawalExpired, ///< 청약철회 기한(구매 뒤 7일)이 지났다
        NotPurchaser,      ///< 다른 계정이 받은 거래이거나 받은 적이 없는 거래이다. 영수증의 구매자가 이 계정이 아닐 때도 쓴다
        NothingToWithdraw, ///< 지급한 재화를 모두 써서 돌려받을 것이 없다
        BuyerTokenMissing, ///< 스토어 답에 구매 때 찍은 계정 토큰이 없다 — 클라이언트의 구매 요청이 `ReceiptBuyerToken` 을 싣지 않았다(`StorePurchaseFlow`)
        StashFull,         ///< 계정 창고의 칸(자산 종류)이 가득 찼다
        ExpansionLimit,    ///< 창고를 더 늘릴 수 없다
        NotTransferable,   ///< 계정 사이로 옮길 수 없는 자산(유료 재화)이라 창고에 넣을 수 없다
        NotRefundable,     ///< 환불할 수 없는 구매이다(확률 상품 · 환불 기한이 없는 상품 · 상점 구매가 아닌 기록)
        RefundExpired,     ///< 상품의 환불 기한이 지났다
        RecipientNotFound, ///< 그 이름으로 선물을 보낼 수 없다(없는 이름이거나 두 계정 가운데 하나가 상대를 막았다. 어느 쪽인지는 드러내지 않는다)
        NotGiftable,       ///< 선물할 수 없는 상품이거나 자기 자신에게 선물했다
        ListingGone,       ///< 거래소 등록이 팔렸거나 거뒀거나 다른 판매처의 것이다
        ListingExpired,    ///< 판매 기간이 끝난 등록이다. 판 사람만 거둘 수 있다
        ListingLimit,      ///< 한 계정의 등록 상한에 닿았다
        PriceOutOfRange,   ///< 등록 가격이 거래소 상 · 하한 밖이다
        OwnListing,        ///< 자기 등록은 살 수 없다
        NotListable,       ///< 거래소에 올릴 수 없는 자산(화폐 · 양도 불가)이다
        MarketClosed,      ///< 이 서버는 거래소를 열지 않았다(설정 `_market`)
        WorkshopClosed,    ///< 이 서버는 작업장을 열지 않았다(설정 `_workshop`)
        ItemNotOwned,      ///< 이 계정이 가진 장비 개체가 아니다. 없는 id 와 남의 것을 가르지 않는다
        ActionNotAllowed,  ///< 그 장비에 할 수 없는 일이다(마지막 강화 단계 · 조건이 안 맞는 진화 · 되돌릴 형태 없음 · 닳지 않는 장비 · 이미 온전함)
        ItemUsed,          ///< 환불할 장비를 이미 썼거나(강화 · 마모 · 진화 · 양도) 지금 가방에 없다
        Count,
    };

    /**
     * @brief 경제 결과입니다. 업무 결과(`EconomyResult`) 또는 공통 범주(`OnlineError`)입니다.
     * @details 잔액 부족(재원에 빚이 있을 때 포함)은 `kInsufficientFunds`, 받으면 잔액 상한을 넘으면 `kCapExceeded`,
     *          규칙 밖 값 · 다른 구매에 쓴 멱등 키는 `kInvalidRequest`, 버전 충돌이 상한을 넘으면 `kBusy`, 저장소 · 전송 장애는 `kUnavailable`(적용됐는지 모르므로 같은 키로 다시 한다),
     *          로그인 없음은 `kUnauthenticated` 이다. 서버 로직과 같은 프로세스의 호출(`EconomyService::submitCall`)이 이 형식을 쓴다.
     */
    using EconomyServiceResult = OnlineServiceResult<EconomyResult>;

    /**
     * @brief 같은 멱등 키로 다시 시도할 경제 업무 결과(스토어 대기)의 규칙입니다. 서버는 이 답을 기억하지 않고(`OnlineServiceHost::respondReply`) 클라이언트 흐름은 거래를 마치지 않는다(`OnlineResult::isRetryable`).
     * @details 충돌 · 일시 장애는 공통 범주(`kBusy` · `kUnavailable`)로 오고 보존은 그 범주가 정한다 — 이 판정은 공통 범주가 아닌 재시도 결과만 본다. 스토어 대기는 영수증 지급(`EconomyStoreLogic`)에서만 난다.
     */
    template <>
    struct OnlineResultRetry<EconomyResult>
    {
        [[nodiscard]] static constexpr bool isRetryable( EconomyResult result ) { return result == EconomyResult::ReceiptPending; }
    };

    /** @brief 구매 요청입니다. */
    REFLECT()
    struct EconomyPurchaseRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = EconomyProtocol::kMaxOfferIDSize )
        string _offerID{};
        PROPERTY( Min = 1, Max = EconomyProtocol::kMaxCountPerPurchase )
        int32 _count{ 1 };
    };

    /** @brief 영수증 지급 요청입니다. */
    REFLECT()
    struct EconomyRedeemRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = EconomyProtocol::kMaxStoreNameSize )
        string _storeName{};
        PROPERTY( MaxCount = EconomyProtocol::kMaxReceiptPayloadSize )
        string _payload{}; ///< 스토어가 준 영수증이다. 서명된 JWS, 구매 토큰, 주문 id 가 해당하며 그 뜻은 제공자가 안다. Apple JWS 는 수 KB 이다
    };

    /** @brief 청약철회 요청입니다. 지급 응답의 스토어와 거래 id 를 그대로 보냅니다. */
    REFLECT()
    struct EconomyWithdrawRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = EconomyProtocol::kMaxStoreNameSize )
        string _storeName{};
        PROPERTY( MaxCount = LedgerConstant::kMaxTokenBytes )
        string _transactionID{}; ///< 상한은 `LedgerConstant::kMaxTokenBytes` 와 같다
    };

    /** @brief 내역 요청입니다. */
    REFLECT()
    struct EconomyHistoryRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = EconomyProtocol::kMaxCursorSize )
        string _cursor{}; ///< 앞 응답의 `_nextCursor` 이다. 처음에는 빈 문자열이다
        PROPERTY( Min = 1, Max = EconomyProtocol::kMaxHistoryCount )
        int32 _maxCount{ 20 };
    };

    /** @brief 상점 구매 환불 요청입니다. 내역 항목의 `_purchaseKey` 를 그대로 보냅니다. */
    REFLECT()
    struct EconomyRefundRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LedgerConstant::kMaxJournalKeySize )
        string _purchaseKey{};
    };

    /** @brief 선물 요청입니다. 값은 보내는 계정이 치르고 지급 자산은 받는 계정의 우편함에 갑니다. */
    REFLECT()
    struct EconomyGiftRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = EconomyProtocol::kMaxOfferIDSize )
        string _offerID{};
        PROPERTY( MaxCount = OnlineLimit::kMaxDisplayNameSize )
        string _recipientName{};
        PROPERTY( Min = 1, Max = EconomyProtocol::kMaxCountPerPurchase )
        int32 _count{ 1 };
    };

    /** @brief 거래소 등록(위탁 판매) 요청입니다. 올린 자산은 팔리거나 거둘 때까지 맡겨 둡니다. 가격 화폐는 서버 설정이 정합니다. */
    REFLECT()
    struct EconomySellRequest
    {
        REFLECT_BODY();
        PROPERTY()
        LedgerAssetID _assetID{};
        PROPERTY( Min = 1 )
        int64 _amount{ 1 };
        PROPERTY( Min = 1 )
        int64 _price{ 1 }; ///< 묶음 전체의 값
    };

    /** @brief 거래소 등록 하나를 사거나 거두는 요청입니다. */
    REFLECT()
    struct EconomyListingRequest
    {
        REFLECT_BODY();

        static constexpr int32 kMaxListingIDSize = 48; ///< 등록 id 는 판 사람 id 와 멱등 키 128 비트의 16 진이다

        PROPERTY( MaxCount = EconomyListingRequest::kMaxListingIDSize )
        string _listingID{};
    };

    /** @brief 거래소 목록 요청입니다. 이 서버의 판매처 범위 안의 것만 옵니다. */
    REFLECT()
    struct EconomyMarketRequest
    {
        REFLECT_BODY();

        static constexpr int32 kMaxPageCount = 100;

        PROPERTY( MaxCount = EconomyProtocol::kMaxCursorSize )
        string _cursor{};
        PROPERTY( Min = 1, Max = EconomyMarketRequest::kMaxPageCount )
        int32 _maxCount{ 20 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bMineOnly{ SW_FALSE }; ///< 내 등록만(기간이 끝난 것 포함)
    };

    /** @brief 거래소 등록 한 줄입니다. */
    REFLECT()
    struct EconomyListingView
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = EconomyListingRequest::kMaxListingIDSize )
        string _listingID{};
        PROPERTY()
        LedgerAssetID _assetID{};
        PROPERTY()
        LedgerAssetID _currencyID{};
        PROPERTY()
        int64 _amount{ 0 };
        PROPERTY()
        int64 _price{ 0 };
        PROPERTY( Name = "expiresMs" )
        UnixMilliseconds _expires{};
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bMine{ SW_FALSE };
    };

    /** @brief 계정 창고에 넣기 · 빼기 요청입니다. 옮길 상대 계정은 없고 요청한 계정의 창고만 만집니다. */
    REFLECT()
    struct EconomyStashMoveRequest
    {
        REFLECT_BODY();
        PROPERTY()
        LedgerAssetID _assetID{};
        // 상한은 서버의 `LedgerAssetID::isValidAmount` 가 본다 — 10^15 는 레이아웃 범위(float32)에 정확히 담기지 않는다.
        PROPERTY( Min = 1 )
        int64 _amount{ 1 };
    };

    /**
     * @brief 작업장이 장비 개체에 하는 일입니다. 와이어 값이라 순서를 바꾸지 않고 새 값은 `Count` 앞에만 더합니다.
     * @details 열거자 옆 글(`Text`)은 그 일의 분개 사유다. 모두 `LedgerStore::kWorkshopReasonPrefix` 로 시작해 운영 롤백이 값만 되돌리지 못한다(마모는 값이 없어 분개를 쓰지 않는다).
     */
    ENUM()
    enum class EconomyWorkshopAction : uint8
    {
        Enhance ENUMERATOR( Text = "item.enhance" ) = 0, ///< 강화. 재료 · 값은 아이템 카탈로그의 강화 표가, 성패는 서버 난수가 정한다
        Evolve  ENUMERATOR( Text = "item.evolve" ),      ///< `_targetID` 로 진화. 조건은 서버의 강화 단계로 본다
        Devolve ENUMERATOR( Text = "item.devolve" ),     ///< 앞 형태로 되돌리기. 재료는 돌려주지 않는다
        Wear    ENUMERATOR( Text = "item.wear" ),        ///< `_wear` 만큼 닳았다는 보고. 내구도를 줄이기만 한다
        Repair  ENUMERATOR( Text = "item.repair" ),      ///< 값을 치르고 내구도를 끝까지 채운다
        Count,
    };

    /** @brief 작업장 요청입니다. 클라이언트는 개체와 할 일만 고르고 결과 상태 · 값 · 확률은 서버가 정합니다. */
    REFLECT()
    struct EconomyWorkshopRequest
    {
        REFLECT_BODY();
        PROPERTY()
        LedgerAssetID _assetID{}; ///< 장비 개체 `item.<정의>-<16 진 16>`
        PROPERTY()
        LedgerAssetID _targetID{}; ///< Evolve 만. 고른 분기의 아이템 정의 `item.<정의>`
        PROPERTY( Min = 0.0 )
        float32 _wear{ 0.0f }; ///< Wear 만. 한 번의 상한은 서버 설정(`_maxWearPerReport`)이다
        PROPERTY()
        EconomyWorkshopAction _action{ EconomyWorkshopAction::Enhance };
    };

    /** @brief 내역 한 줄입니다. 이 계정 쪽의 자산별 순변화이며 `_amount` 가 음수이면 나간 것입니다. */
    REFLECT()
    struct EconomyHistoryEntry
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<LedgerBalance> _listChange{};
        PROPERTY( MaxCount = LedgerConstant::kMaxReasonSize )
        string _reason{}; ///< 상한은 `LedgerConstant::kMaxReasonSize` 와 같다
        PROPERTY( MaxCount = LedgerConstant::kMaxMemoSize )
        string _memo{}; ///< 상한은 `LedgerConstant::kMaxMemoSize` 와 같다
        PROPERTY( Name = "timeMs" )
        UnixMilliseconds _time{};
        PROPERTY( MaxCount = LedgerConstant::kMaxJournalKeySize )
        string _purchaseKey{}; ///< 환불 요청에 보낼 키. 상점 구매(`shop.buy`) 줄만 채운다
    };

    /** @brief 한도 있는 상품 하나를 이번 주기에 산 수입니다. */
    REFLECT()
    struct EconomyPurchaseUse
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = EconomyProtocol::kMaxOfferIDSize )
        string _offerID{};
        PROPERTY( Min = 0 )
        int64 _count{ 0 };
    };

    /** @brief 지갑(`GetWallet`) 한 쪽의 요청입니다. 가진 장비가 늘어도 응답이 스트림 프레임 상한에 닿지 않게 쪽으로 나눕니다. 이어 받기는 `EconomyClient` 가 합니다. */
    REFLECT()
    struct EconomyWalletRequest
    {
        REFLECT_BODY();

        static constexpr int32 kMaxPageCount = 512; ///< 응답 한 쪽의 잔액 수. 계정이 가질 수 있는 수를 정하지 않는다

        PROPERTY()
        LedgerAssetID _afterAssetID{}; ///< 앞 응답의 `_nextAssetID` 이다. 처음에는 빈 id 다
    };

    /** @brief 지갑(`GetWallet`)의 응답입니다. 끝 쪽(`_nextAssetID` 가 빈 것)까지 모으면 이 계정의 잔액 전부(스냅샷)입니다. */
    REFLECT()
    struct EconomyWalletReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = EconomyWalletRequest::kMaxPageCount )
        vector<LedgerBalance> _listBalance{};
        PROPERTY()
        LedgerAssetID _nextAssetID{}; ///< 다음 쪽의 `_afterAssetID`. 비면 마지막 쪽이다
        PROPERTY()
        int64 _monthPaid{ 0 }; ///< 첫 쪽만. 이번 달(UTC)에 결제한 금액(상품 `payAmount` 의 합). 미성년 월 한도는 클라이언트가 이 값으로 판정한다
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<EconomyPurchaseUse> _listPurchaseUse{}; ///< 첫 쪽만. 한도 있는 상품 가운데 이번 주기에 산 것만. 남은 수는 화면이 상품 표의 `limit` 에서 뺀다
        PROPERTY( MaxCount = EconomyWalletRequest::kMaxPageCount )
        vector<LedgerItem> _listItem{}; ///< 이 쪽의 장비 개체(`ItemInstance` 잔액)의 상태
        PROPERTY( Min = 0.0 )
        float32 _maxWearPerReport{ 0.0f }; ///< 마모 보고(`EconomyWorkshopAction::Wear`) 한 번의 상한. 0 이면 작업장이 닫혀 보고하지 않는다

        /** @brief 다음 쪽 커서입니다(`OnlinePagedReply`). */
        const LedgerAssetID& getPageCursor() const { return _nextAssetID; }
        /** @brief 이어지는 쪽 @p page 의 목록을 붙이고 커서를 옮깁니다. 나머지 칸은 첫 쪽의 것입니다. */
        void appendPage( const EconomyWalletReply& page )
        {
            _listBalance.insert( _listBalance.end(), page._listBalance.begin(), page._listBalance.end() );
            _listItem.insert( _listItem.end(), page._listItem.begin(), page._listItem.end() );
            _nextAssetID = page._nextAssetID;
        }
    };

    /** @brief 내역(`GetHistory`)의 응답입니다. */
    REFLECT()
    struct EconomyHistoryReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = EconomyProtocol::kMaxHistoryCount )
        vector<EconomyHistoryEntry> _listHistory{};
        PROPERTY( MaxCount = EconomyProtocol::kMaxCursorSize )
        string _nextCursor{};
    };

    /** @brief 구매(`Purchase`)의 응답입니다. */
    REFLECT()
    struct EconomyPurchaseReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<LedgerBalance> _listBalance{}; ///< 바뀐 잔액만 담는다
        PROPERTY()
        EconomyResult _result{ EconomyResult::Ok };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bReplayed{ SW_FALSE }; ///< 같은 멱등 키의 지난 결과이다
    };

    /** @brief 영수증 지급(`RedeemReceipt`)의 응답입니다. */
    REFLECT()
    struct EconomyRedeemReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<LedgerBalance> _listBalance{}; ///< 바뀐 잔액만 담는다
        PROPERTY( MaxCount = EconomyProtocol::kMaxProductIDSize )
        string _productID{}; ///< 영수증에 포함된 스토어 상품이다. 여럿이면 첫 상품이며 지급한 것은 `_listBalance` 로 안다
        PROPERTY()
        EconomyResult _result{ EconomyResult::Ok };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bReplayed{ SW_FALSE }; ///< 같은 영수증의 지난 결과이다. 이번 달 결제 금액은 지갑(`GetWallet`)을 다시 읽어 안다
    };

    /** @brief 거래소 목록(`BrowseMarket`)의 응답입니다. */
    REFLECT()
    struct EconomyMarketReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = EconomyMarketRequest::kMaxPageCount )
        vector<EconomyListingView> _listListing{};
        PROPERTY( MaxCount = EconomyProtocol::kMaxCursorSize )
        string _nextCursor{};
        PROPERTY()
        EconomyResult _result{ EconomyResult::Ok };
    };

    /** @brief 청약철회(`WithdrawPurchase`)의 응답입니다. */
    REFLECT()
    struct EconomyWithdrawReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<LedgerBalance> _listBalance{}; ///< 회수 뒤 바뀐 잔액이다
        PROPERTY( MaxCount = LedgerConstant::kMaxPostingCount )
        vector<LedgerBalance> _listWithdrawn{}; ///< 회수한 자산과 양이다. 스토어 환불 금액은 이것으로 정한다
        PROPERTY()
        EconomyResult _result{ EconomyResult::Ok };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bReplayed{ SW_FALSE }; ///< 같은 거래의 지난 결과이다
    };

    /** @brief 계정 창고 메서드(`GetStash` · `StashDeposit` · `StashWithdraw` · `StashExpand`)의 응답입니다. 창고 전체와 계정의 바뀐 잔액을 담습니다. */
    REFLECT()
    struct EconomyStashReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<LedgerBalance> _listStash{}; ///< 창고의 전부(스냅샷)이다
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<LedgerBalance> _listBalance{}; ///< 계정의 바뀐 잔액만 담는다
        PROPERTY()
        int32 _slotCount{ 0 }; ///< 담을 수 있는 자산 종류 수(기본 + 확장)
        PROPERTY()
        int32 _expansionCount{ 0 };
        PROPERTY()
        EconomyResult _result{ EconomyResult::Ok };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bReplayed{ SW_FALSE }; ///< 같은 멱등 키의 지난 결과이다
    };

    /** @brief 작업장(`UseWorkshop`)의 응답입니다. */
    REFLECT()
    struct EconomyWorkshopReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<LedgerBalance> _listBalance{}; ///< 바뀐 잔액만 담는다(값 · 재료 · 사라지거나 새로 생긴 개체)
        PROPERTY()
        LedgerItem _item{}; ///< 일이 끝난 뒤의 개체. 진화 · 되돌리기는 새 id 이고, 강화가 장비를 파괴했으면 빈 id 다
        PROPERTY()
        EconomyResult _result{ EconomyResult::Ok };
        PROPERTY()
        EnhanceResult _enhance{ EnhanceResult::None }; ///< 강화의 결과
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bReplayed{ SW_FALSE }; ///< 같은 멱등 키의 지난 결과이다
    };

    /** @brief 잔액 변경 알림의 본문입니다. 바뀐 자산의 잔액 절댓값을 싣습니다. 서버 간 push 중계에도 실립니다. */
    REFLECT()
    struct SW_KIT_API EconomyBalanceChanged
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< push 중계(`OnlinePushRelay`)의 의미 버전
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<LedgerBalance> _listBalance{};
    };

    /** @brief 경제 분개 키 범위(`<접두><스토어 이름>`)의 종류 하나입니다. 글을 값으로 들어 접두 길이를 컴파일 때 셉니다. */
    struct EconomyJournalScope
    {
        static constexpr int32 kPrefixCapacity = 16; ///< 끝 0 을 넣은 접두 글자 수의 상한이다

        utf8 _arrPrefix[kPrefixCapacity];

        [[nodiscard]] constexpr int32 getPrefixSize() const
        {
            int32 size = 0;
            while ( _arrPrefix[size] != '\0' )
            {
                ++size;
            }
            return size;
        }

        /** @brief @p scopes 의 접두 가운데 가장 긴 것의 길이입니다. */
        template <typename TScopes>
        [[nodiscard]] static constexpr int32 computeLongestPrefixSize( const TScopes& scopes )
        {
            int32 longest = 0;
            for ( const EconomyJournalScope& scope : StructRows<TScopes, EconomyJournalScope>::copy( scopes )._arrRow )
            {
                longest = MathUtil::max( longest, scope.getPrefixSize() );
            }
            return longest;
        }
    };

    /** @brief 경제 분개 키 범위의 종류들입니다. 저장된 분개 키의 글 꼴이라 접두는 바꾸지 않는다. 종류를 더할 때 고치는 곳은 그 멤버 한 줄이다(스토어 이름 상한도 여기서 나온다). */
    struct EconomyJournalScopes
    {
        EconomyJournalScope _receipt{ "rcpt." };      ///< 영수증 지급
        EconomyJournalScope _refund{ "refund." };     ///< 스토어 환불 회수
        EconomyJournalScope _withdraw{ "withdraw." }; ///< 청약철회
    };
    inline constexpr EconomyJournalScopes kEconomyJournalScopes{};

    /** @brief 메서드를 다르게 다루는 묶음입니다. 메서드 줄에 적습니다(`EconomyMethodRule`). */
    ENUM()
    enum class EconomyMethodGroup : uint8
    {
        None = 0,
        ShopTrade, ///< 상점 · 거래소 · 작업장에서 값이 오간다. 기능 플래그가 끄면 막힌다
        Receipt,   ///< 영수증 지급 · 청약철회. 기능 플래그가 끄면 막히고, 분개 키를 요청의 멱등 키가 아니라 거래 id 로 만든다
        Count,
    };

    /** @brief 경제 메서드의 규칙입니다(`OnlineMethodDesc` 의 `TRule`). */
    template <EconomyMethodGroup Group>
    struct EconomyMethodRule
    {
        static constexpr EconomyMethodGroup kValue = Group;
    };

    /**
     * @struct EconomyProtocol
     * @brief 경제 키트의 메시지 타입 목록과 등록 항목입니다. 본문은 스키마 결합형이며 `MessageTypes::write` · `read` 로만 쓰고 읽습니다.
     * @details 범위 · 길이 상한은 메시지 타입의 `PROPERTY` 키가 원본입니다. 범위 밖 값은 쓰기가 실패하고, 읽을 때는 `OutOfRange` 로 거절됩니다.
     */
    struct SW_KIT_API EconomyProtocol
    {
        static constexpr uint16 kMethodRange = 0x0400; ///< 메서드 · 알림 번호의 영역(와이어 값, 키트마다 다르다)

        using Table        = OnlineProtocolTable<EconomyProtocol, kMethodRange,
                                                 OnlineMethodList<
                                                     OnlineMethodDesc<struct EconomyGetWalletMethod, EconomyWalletRequest, EconomyWalletReply, OnlineMethodFlag::ReadOnly>,
                                                     OnlineMethodDesc<struct EconomyGetHistoryMethod, EconomyHistoryRequest, EconomyHistoryReply, OnlineMethodFlag::ReadOnly>,
                                                     OnlineMethodDesc<struct EconomyPurchaseMethod, EconomyPurchaseRequest, EconomyPurchaseReply, OnlineMethodFlag::RequiresIdempotencyKey, EconomyMethodRule<EconomyMethodGroup::ShopTrade>>,
                                                     OnlineMethodDesc<struct EconomyRedeemReceiptMethod, EconomyRedeemRequest, EconomyRedeemReply, OnlineMethodFlag::RequiresIdempotencyKey, EconomyMethodRule<EconomyMethodGroup::Receipt>>,
                                                     // 유상 구매 청약철회이다. 기한 안에 쓰지 않은 만큼 회수한다. 분개 키가 거래 id 라 다시 보내도 한 번만 적용된다
                                                     OnlineMethodDesc<struct EconomyWithdrawPurchaseMethod, EconomyWithdrawRequest, EconomyWithdrawReply, OnlineMethodFlag::RequiresIdempotencyKey, EconomyMethodRule<EconomyMethodGroup::Receipt>>,
                                                     // 계정 공유 창고 — 저장 단위는 서버 원장의 맡김 보유자라 캐릭터 세이브를 되돌려도 늘지 않는다
                                                     OnlineMethodDesc<struct EconomyGetStashMethod, OnlineNoBody, EconomyStashReply, OnlineMethodFlag::ReadOnly>,
                                                     OnlineMethodDesc<struct EconomyStashDepositMethod, EconomyStashMoveRequest, EconomyStashReply, OnlineMethodFlag::RequiresIdempotencyKey>,
                                                     OnlineMethodDesc<struct EconomyStashWithdrawMethod, EconomyStashMoveRequest, EconomyStashReply, OnlineMethodFlag::RequiresIdempotencyKey>,
                                                     // 값은 서버 설정이 정한다
                                                     OnlineMethodDesc<struct EconomyStashExpandMethod, OnlineNoBody, EconomyStashReply, OnlineMethodFlag::RequiresIdempotencyKey>,
                                                     // 상점 환불 · 선물, 거래소(위탁 판매) — 결과와 바뀐 잔액은 구매와 같은 응답이다
                                                     OnlineMethodDesc<struct EconomyRefundPurchaseMethod, EconomyRefundRequest, EconomyPurchaseReply, OnlineMethodFlag::RequiresIdempotencyKey, EconomyMethodRule<EconomyMethodGroup::ShopTrade>>,
                                                     OnlineMethodDesc<struct EconomyGiftPurchaseMethod, EconomyGiftRequest, EconomyPurchaseReply, OnlineMethodFlag::RequiresIdempotencyKey, EconomyMethodRule<EconomyMethodGroup::ShopTrade>>,
                                                     OnlineMethodDesc<struct EconomySellOnMarketMethod, EconomySellRequest, EconomyPurchaseReply, OnlineMethodFlag::RequiresIdempotencyKey, EconomyMethodRule<EconomyMethodGroup::ShopTrade>>,
                                                     OnlineMethodDesc<struct EconomyBuyFromMarketMethod, EconomyListingRequest, EconomyPurchaseReply, OnlineMethodFlag::RequiresIdempotencyKey, EconomyMethodRule<EconomyMethodGroup::ShopTrade>>,
                                                     OnlineMethodDesc<struct EconomyCancelListingMethod, EconomyListingRequest, EconomyPurchaseReply, OnlineMethodFlag::RequiresIdempotencyKey, EconomyMethodRule<EconomyMethodGroup::ShopTrade>>,
                                                     OnlineMethodDesc<struct EconomyBrowseMarketMethod, EconomyMarketRequest, EconomyMarketReply, OnlineMethodFlag::ReadOnly>,
                                                     // 장비 강화 · 진화 · 내구도. 재시도는 저장된 응답을 받아 다시 굴리지 않는다
                                                     OnlineMethodDesc<struct EconomyUseWorkshopMethod, EconomyWorkshopRequest, EconomyWorkshopReply, OnlineMethodFlag::RequiresIdempotencyKey, EconomyMethodRule<EconomyMethodGroup::ShopTrade>>>,
                                                 OnlinePushList<
                                                     // 이 키트의 요청 밖에서 잔액이 바뀌었다(우편 수령, 거래 정산, GM 지급 · 회수, 환불 회수). 클라이언트는 캐시를 그 값으로 덮는다
                                                     OnlineRelayedPushDesc<struct EconomyBalanceChangedPush, EconomyBalanceChanged>>>;
        using MessageTypes = Table::MessageTypes;
        using ResultName   = EconomyResult;

        static const OnlineProtocolEntry kOnlineEntry; ///< 온라인 스키마 해시에 섞이는 이 키트의 등록 항목. 정의가 `.cpp` 에 있어 모듈이 오를 때 등록된다
        static constexpr int32           kMaxOfferIDSize = 64;
        /**
         * @brief 스토어 이름의 와이어 상한입니다. 원장 범위 상한에서 가장 긴 접두를 뺀 값이다 — 와이어가 받은 이름은 늘 원장이 받는 분개 키가 된다.
         * @details 예전에는 64 로 따로 정해 범위 상한(32)과 어긋났다 — 24 자 넘는 이름은 와이어를 지나고 원장 앞에서 거절됐다(쓰는 쪽과 읽는 쪽이 상한을 따로 정한 모양).
         */
        static constexpr int32 kMaxStoreNameSize      = LedgerConstant::kMaxJournalScopeSize - EconomyJournalScope::computeLongestPrefixSize( kEconomyJournalScopes );
        static constexpr int32 kMaxProductIDSize      = 64;
        static constexpr int32 kMaxReceiptPayloadSize = OnlineLimit::kMaxReceiptSize; ///< 영수증 한 장의 와이어 상한이다. 운영 상한은 `OnlineLimitSettings::_maxReceiptBytes`
        static constexpr int32 kMaxCursorSize         = 512;
        static constexpr int32 kMaxHistoryCount       = 100;  ///< 내역 응답 한 번의 항목 수이며 요청의 `_maxCount` 상한(`Max`)이기도 하다
        static constexpr int32 kMaxCountPerPurchase   = 1000; ///< 구매 · 선물 한 번에 보낼 수 있는 수량. 상품마다의 상한(`_maxCountPerPurchase`)은 서버가 더 본다

        /** @brief 번호가 @p method 인 줄에 적은 묶음입니다. 모르는 메서드는 `None` 입니다. */
        static constexpr EconomyMethodGroup getMethodGroup( uint16 method ) { return Table::getRuleOf( method, EconomyMethodGroup::None ); }
        /** @brief 분개 범위 `<@p scope 의 접두><스토어 이름>` 입니다. 이름에 '.' 이 있거나 범위가 `LedgerJournalKey::isValidScope` 밖이면 비어 있습니다. */
        [[nodiscard]] static optional<string> makeJournalScope( const EconomyJournalScope& scope, string_view storeName );
        /** @brief @p storeName 으로 모든 종류의 분개 범위를 만들 수 있으면 true 입니다. 영수증 제공자 등록이 지급 · 환불 · 청약철회 키와 같은 규칙으로 이름을 거른다. */
        [[nodiscard]] static bool isValidStoreName( string_view storeName );
    };
} // namespace sw
