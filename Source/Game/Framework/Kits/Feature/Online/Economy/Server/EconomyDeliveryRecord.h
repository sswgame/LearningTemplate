/**
 * @file EconomyDeliveryRecord.h
 * @brief 경제 키트의 저장소 레코드 형식입니다(`ServiceRecordTable` — 판은 형식의 `REFLECT( Version )`, 모르는 칸 보존).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/IReceiptValidator.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 거래 하나의 상태입니다(영수증 상태 레코드의 값 — 열거자 이름으로 싣는다). `None` 은 레코드가 없다는 뜻이라 저장하지 않는다. */
    ENUM()
    enum class EconomyReceiptState : uint8
    {
        None = 0,           ///< 레코드가 없다 — 지급도 환불도 오지 않았다
        Redeemed,           ///< 지급했다(받은 계정은 지급 분개의 다리에만 있다)
        RefundedFirst,      ///< 지급 전에 환불이 왔다 — 뒤에 온 지급을 막는다
        Revoked,            ///< 지급 뒤 환불로 모두 회수했다
        Withdrawn,          ///< 청약철회로 돌려받았다
        PartialRefundFirst, ///< 지급 전에 부분 환불이 왔다. 줄에 돌려준 수만 있고, 뒤에 온 지급이 그 수를 빼고 준다
    };

    /** @brief 처리한 부분 환불 하나입니다(`ReceiptRefundNotification::_refundID`). */
    REFLECT()
    struct EconomyReceiptRefundMark
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ReceiptRefundNotification::kMaxRefundIDSize )
        string _refundID{};
    };

    /**
     * @brief 영수증의 줄(상품) 하나입니다. 산 수 · 돌려준 수 · 한 개마다 준 것을 남겨, 부분 환불이 그 수만큼만 거두게 한다.
     * @details 분개는 자산마다 한 다리로 모으므로 분개만으로는 상품별 몫을 가를 수 없다. 그래서 지급할 때의 카탈로그 값을 줄에 적는다(뒤에 카탈로그가 바뀌어도 준 만큼만 거둔다).
     *          PlayFab 이 영수증으로 준 아이템 인스턴스를 하나씩 회수하는 것과 같은 몫 단위다.
     */
    REFLECT()
    struct EconomyReceiptLine
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = EconomyProtocol::kMaxProductIDSize )
        string _productID{}; ///< `PartialRefundFirst` 에서 비면 주문의 유일한 상품이다(구글 취소 목록은 상품을 말하지 않는다)
        PROPERTY( Min = 0 )
        int64 _quantity{ 0 }; ///< 산 수. `PartialRefundFirst` 는 아직 모르므로 0 이다
        PROPERTY( Min = 0 )
        int64 _refundedQuantity{ 0 };
        PROPERTY( MaxCount = LedgerConstant::kMaxPostingCount )
        vector<LedgerAssetAmount> _listGrant{}; ///< 한 개마다 준 자산과 양이다(양은 1 이상, `EconomyStoreLogic` 의 줄 검사가 본다). 규칙 밖 자산 id 는 레코드 읽기가 거절한다(`LedgerAssetID::validateRead`)
    };

    /**
     * @brief 영수증 상태 레코드(`econ_receipt`)입니다. 지우지 않는 레코드라 사람과 이어지는 값(계정 id)은 담지 않는다(감사 P0-7).
     * @details `Redeemed` 는 줄이 있어야 한다. 판 번호가 0 이고 운영 데이터가 없어 줄 없는 옛 레코드를 옮기는 길은 두지 않고, 읽기가 깨진 레코드로 거절한다(`EconomyStoreLogic::readReceipt`).
     */
    REFLECT()
    struct EconomyReceiptRecord
    {
        static constexpr int32 kMaxLineCount   = 32; ///< 영수증 한 장의 줄 상한. 넘는 주문은 지급하지 않는다(`ReceiptGrantTooLarge`)
        static constexpr int32 kMaxRefundCount = 64; ///< 처리한 부분 환불 상한. 넘으면 그 환불은 거절하고 오류 로그를 남긴다

        REFLECT_BODY();
        PROPERTY()
        EconomyReceiptState _state{ EconomyReceiptState::None };
        PROPERTY( MaxCount = kMaxLineCount )
        vector<EconomyReceiptLine> _listLine{};
        PROPERTY( MaxCount = kMaxRefundCount )
        vector<EconomyReceiptRefundMark> _listRefund{};
        PROPERTY()
        uint64 _issueSeed{ 0 }; ///< 장비 개체를 발행한 난수. 같은 영수증이 다시 오면 이 값으로 같은 분개를 짠다. 장비가 없는 지급은 0 이다

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 스토어에 아직 알리지 못한 지급(`econ_delivery`)입니다. 키는 지급 분개 키입니다. */
    REFLECT()
    struct EconomyDeliveryRecord
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = EconomyProtocol::kMaxStoreNameSize )
        string _storeName{};
        PROPERTY( MaxCount = EconomyProtocol::kMaxReceiptPayloadSize )
        string _deliveryKey{};
        PROPERTY( Name = "_deadlineMs" )
        UnixMilliseconds _deadline{};

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /**
     * @brief 계정 공유 창고(`econ_stash`, 키는 계정 16 진)입니다. 담긴 자산은 원장의 맡김 보유자에 있고 이 레코드는 확장 횟수만 듭니다.
     * @details 넣기 · 빼기 · 확장이 모두 이 레코드를 읽은 버전으로 다시 씁니다 — 동시에 온 넣기가 칸 상한을 함께 넘지 않게 줄을 세웁니다.
     */
    REFLECT()
    struct EconomyStashRecord
    {
        REFLECT_BODY();
        PROPERTY( Min = 0 )
        int32 _expansionCount{ 0 };

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 계정이 상품 하나를 산 수(`econ_purchase`)입니다. */
    REFLECT()
    struct EconomyPurchaseCountRecord
    {
        REFLECT_BODY();
        PROPERTY( Min = 0 )
        int64 _count{ 0 };
        PROPERTY()
        int64 _periodIndex{ 0 }; ///< `_count` 를 센 한도 주기(`OfferDef::computeLimitPeriodIndex`). 평생 한도는 0 입니다

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 거래소 등록(`econ_listing`, 키는 `<판매처 키>/<등록 id>`)입니다. 올린 자산은 원장의 맡김 보유자(`esc/market/<등록 id>`)에 있습니다. */
    REFLECT()
    struct EconomyListingRecord
    {
        REFLECT_BODY();
        PROPERTY()
        uint64 _sellerID{ 0 };
        PROPERTY()
        LedgerAssetID _assetID{};
        PROPERTY()
        LedgerAssetID _currencyID{};
        PROPERTY( Min = 1 )
        int64 _amount{ 1 };
        PROPERTY( Min = 1 )
        int64 _price{ 1 };
        PROPERTY( Name = "_expiresMs" )
        UnixMilliseconds _expires{};

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 계정 하나가 올려 둔 등록(`econ_seller`, 키는 계정 16 진)입니다. 등록 상한과 내 목록이 이 레코드를 봅니다. */
    REFLECT()
    struct EconomySellerRecord
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = EconomyListingLimit::kMaxPageCount )
        vector<string> _listKey{}; ///< `econ_listing` 의 키

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 스토어 하나의 환불 조회 기준 시각(`econ_refund_cursor`)입니다. */
    REFLECT()
    struct EconomyRefundCursorRecord
    {
        REFLECT_BODY();
        PROPERTY( Name = "_lastReadMs" )
        UnixMilliseconds _lastRead{}; ///< 저장 이름은 그대로다. 음수는 `EconomyStoreLogic::readRefundCursor` · `writeRefundCursor` 가 거절한다

        ServiceRecordUnknownFields _unknownProperties{};
    };
} // namespace sw
