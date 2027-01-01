/**
 * @file EconomyKitConfig.h
 * @brief 경제 키트의 서버 설정입니다(`_mapKit` 의 키트 설정 객체).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/CurrencyCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 지급한 뒤 스토어 환불이 온 거래를 얼마나 회수하는지입니다(설정 `_refundRecovery`, 열거자 이름).
     * @details 애플 · 구글 플레이는 환불한 구매의 콘텐츠 회수를 개발자에게 맡기고 PlayFab 도 회수 규칙을 타이틀이 정한다 — 그래서 코드 기본값 없이 설정이 고른다.
     */
    ENUM()
    enum class EconomyRefundRecoveryMode : uint8
    {
        Debt = 0, ///< 지급한 만큼 모두 회수한다. 이미 쓴 몫은 빚(음수 잔액)이 되고 빚이 있는 재화로는 살 수 없다
        Unspent,  ///< 남은 잔액 안에서만 회수한다. 빚을 만들지 않는다(이미 쓴 몫은 운영이 따로 처리한다)
        Count,
    };

    /** @brief 환불 · 지급 알림 · 보존 검사 · 영수증 요청 창의 운영 값입니다. 코드 기본값이 없다. */
    REFLECT()
    struct SW_KIT_SERVER_API EconomySettings
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 0, Units = ms )
        Duration _withdrawalSpan{}; ///< 청약철회 기한이다(전자상거래법의 7일)
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _refundCursorRetry{}; ///< 환불 조회 기준 시각을 읽지 못했을 때 다시 읽는 간격이다
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _deliveryScanInterval{}; ///< 남은 지급 알림을 읽어 다시 보내는 간격이다(재시도 · 재시작 복구)
        PROPERTY( Required, Min = 0, Units = ms )
        Duration _deliveryAlarmMargin{}; ///< 지급 알림의 기한이 이만큼 안으로 오면 오류 로그를 남긴다(사람이 볼 시간)
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _receiptRedeemSpan{}; ///< 계정 하나의 영수증 지급 요청을 세는 서버 전체 창의 길이이다(`_receiptRedeemLimit`)
        PROPERTY( Required, Min = 1, Max = OnlineLimit::kMaxListPage )
        int32 _deliveryScanMaxCount{ 0 }; ///< 한 번에 읽는 지급 알림 수이다. 다음 훑기는 앞 쪽의 마지막 키 뒤에서 이어 읽는다
        PROPERTY( Required, Min = 0, Max = 1439 )
        int32 _auditMinuteOfDay{ 0 }; ///< 보존 검사 시각(UTC 분)이다. 테이블 전체를 읽으므로 한가한 시간에 둔다
        /// 계정 하나가 `_receiptRedeemSpan` 안에 낼 수 있는 영수증 지급 요청 수이다. 요청마다 스토어 검증 HTTP 를 부르므로 한 계정의 연타가 스토어 쿼터를 비우지 못하게 한다
        PROPERTY( Required, Min = 1 )
        int32 _receiptRedeemLimit{ 0 };
        PROPERTY( Required, Min = 1, Max = 64 )
        int32 _maxPendingReceiptPerAccount{ 0 }; ///< 계정 하나가 동시에 기다리게 둘 스토어 검증 수이다. 넘은 지급 요청은 `kBusy` 다
        PROPERTY( Required, Min = 1, Max = 4096 )
        int32 _maxPendingReceiptCount{ 0 }; ///< 서버 하나가 동시에 기다리게 둘 스토어 검증 수이다. 맡길 때마다 목록을 훑으므로 위 끝을 둔다
    };

    /** @brief 계정 공유 창고의 칸(담는 자산 종류)과 확장 값입니다. 코드 기본값이 없다. */
    REFLECT()
    struct SW_KIT_SERVER_API EconomyStashSettings
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 1, Max = OnlineLimit::kMaxBalanceCount )
        int32 _baseSlotCount{ 0 };
        PROPERTY( Required, Min = 1, Max = OnlineLimit::kMaxBalanceCount )
        int32 _slotsPerExpansion{ 0 };
        PROPERTY( Required, Min = 0, Max = 100 )
        int32 _maxExpansionCount{ 0 };
        PROPERTY( Required )
        string _expansionCurrency{}; ///< 화폐 카탈로그의 화폐 id 다
        PROPERTY( Required, Min = 1 )
        int64 _expansionPrice{ 0 };

        /** @brief 확장을 @p expansionCount 번 한 창고의 칸 수입니다. */
        int32 computeSlotCount( int32 expansionCount ) const { return _baseSlotCount + _slotsPerExpansion * expansionCount; }
        /** @brief 끝까지 확장한 칸 수가 응답 목록 상한 안이면 true 입니다. */
        [[nodiscard]] bool isValidTotalSlotCount() const { return static_cast<int64>( _slotsPerExpansion ) * _maxExpansionCount + _baseSlotCount <= OnlineLimit::kMaxBalanceCount; }
    };

    class ServiceKeySegment;

    /** @brief 거래소 판매처의 범위입니다. 같은 저장소를 쓰는 서버들 가운데 누구까지 같은 목록을 보는지 정합니다. */
    ENUM()
    enum class EconomyMarketScope : uint8
    {
        Channel = 0, ///< 같은 월드의 같은 채널
        Server,      ///< 같은 월드(서버)의 모든 채널
        Global,      ///< 모든 월드(통합 거래소)
    };

    /** @brief 거래소(위탁 판매)의 운영 값입니다. `_priceCurrency` 가 비면(설정에 `_market` 이 없으면) 거래소를 열지 않습니다. */
    REFLECT()
    struct SW_KIT_SERVER_API EconomyMarketSettings
    {
        REFLECT_BODY();

        PROPERTY()
        EconomyMarketScope _scope{ EconomyMarketScope::Server };
        PROPERTY( Min = 0, Max = 50 )
        int32 _feePercent{ 0 }; ///< 판 값에서 소각하는 수수료
        PROPERTY()
        string _worldName{}; ///< 이 서버의 월드 이름(`[0-9a-z_]`). `Channel` · `Server` 범위에 필요합니다
        PROPERTY()
        string _channelName{}; ///< 이 서버의 채널 이름. `Channel` 범위에 필요합니다
        PROPERTY()
        string _priceCurrency{}; ///< 값을 치르는 화폐(가상 화폐가 아닌 것)
        PROPERTY( Min = 0 )
        int64 _minPrice{ 0 };
        PROPERTY( Min = 0 )
        int64 _maxPrice{ 0 };
        PROPERTY( Min = 0, Max = 100 )
        int32 _maxListingCount{ 0 }; ///< 계정 하나가 동시에 올릴 수 있는 수
        PROPERTY( Min = 0, Max = OnlineLimit::kMaxListPage )
        int32 _expirySweepMaxCount{ 0 }; ///< 정리 한 번에 돌려주는 등록 수. 더 남았으면 다음 틱에 잇습니다
        PROPERTY( Min = 0, Units = ms )
        Duration _listingDuration{}; ///< 판매 기간. 끝난 등록은 살 수 없고, 다음 정리가 맡긴 자산을 판 사람에게 돌려줍니다
        PROPERTY( Min = 0, Units = ms )
        Duration _expirySweepInterval{}; ///< 끝난 등록을 돌려주는 정리의 간격
        PROPERTY( Min = 0, Units = ms )
        Duration _requestSpan{}; ///< 계정 하나의 거래소 쓰기 요청을 세는 서버 전체 창의 길이(`_requestLimit`)
        PROPERTY( Min = 0, Max = 10000 )
        int32 _requestLimit{ 0 }; ///< 계정 하나가 `_requestSpan` 안에 낼 수 있는 등록 · 구매 · 거두기 수

        bool isEnabled() const { return _priceCurrency.empty() == false; }
        /** @brief 이 서버의 판매처 키입니다(`g` · `s-<월드>` · `c-<월드>-<채널>`). 설정이 틀리면(이름 · 값 · 기간 · 정리 · 요청 창) 비어 있습니다. */
        [[nodiscard]] optional<ServiceKeySegment> makeScopeKey() const;
        /** @brief 수수료입니다(내림). */
        int64 computeFee( int64 price ) const { return price * _feePercent / constant::ratio::kPercent<int64>; }
    };

    /** @brief 장비 작업장(강화 · 진화 · 내구도)의 운영 값입니다. `_currency` 가 비면(설정에 `_workshop` 이 없으면) 작업장을 열지 않습니다. 강화 · 진화의 재료와 확률은 아이템 카탈로그가 정합니다. */
    REFLECT()
    struct SW_KIT_SERVER_API EconomyWorkshopSettings
    {
        REFLECT_BODY();
        PROPERTY()
        string _currency{}; ///< 강화 · 수리 값을 치르는 화폐(유료도 가상도 아닌 것 — 강화 표의 `gold` 는 게임 안 통화다)
        PROPERTY( Min = 0, Max = 1000000 )
        int64 _repairPrice{ 0 }; ///< 내구도 1 을 채우는 값. 0 이면 공짜다
        PROPERTY( Min = 0.0 )
        float32 _maxWearPerReport{ 0.0f }; ///< 마모 보고 한 번이 깎는 상한. 변조한 요청 하나가 장비를 못 쓰게 만들지 못하게 한다

        bool isEnabled() const { return _currency.empty() == false; }
        /** @brief 모자란 내구도 @p missingDurability 를 채우는 값입니다(내구도를 올림한다). */
        int64 computeRepairPrice( float32 missingDurability ) const { return static_cast<int64>( MathUtil::ceil( missingDurability ) ) * _repairPrice; }
    };

    /** @brief 경제 키트의 서버 설정입니다. 파일 경로는 프로젝트 루트 기준이고, 기동 때 절대 경로로 풀며 못 풀면 기동 실패입니다. */
    REFLECT()
    struct EconomyKitConfig
    {
        REFLECT_BODY();
        /** @brief 화폐 카탈로그입니다(`<CurrencyCatalog>`). */
        PROPERTY( Required )
        AssetRef<CurrencyCatalog> _currencyCatalog;
        /** @brief 상품 카탈로그입니다(`<OfferCatalog>`). */
        PROPERTY( Required )
        AssetRef<OfferCatalog> _offerCatalog;
        /**
         * @brief 아이템 카탈로그입니다(팩의 `*.items.xml`). 상품이 주는 아이템(`item.`)을 여기서 대조합니다.
         * @details 비워 두면 아이템을 주는 상품이 하나라도 있을 때 기동 실패다(`OfferCatalog::findUndefinedAsset`). 화폐만 파는 게임은 비워 둔다.
         */
        PROPERTY()
        AssetRef<ItemCatalog> _itemCatalog;
        /** @brief 스토어의 샌드박스 영수증을 받습니다(스테이징 서버). */
        PROPERTY()
        bool _bAcceptSandboxReceipts{ false };
        /** @brief 지급 뒤 온 스토어 환불의 회수 정책입니다(`Debt` · `Unspent`). 코드 기본값이 없어 비어 있고, 빈 채로는 서비스가 기동을 거절한다. */
        PROPERTY( Required )
        optional<EconomyRefundRecoveryMode> _refundRecovery{};
        /** @brief 실제 영수증 제공자 설정 JSON 입니다(항목 형식은 `ReceiptProviderConfig::readEntry`). 비우면 실제 제공자가 없습니다. 있으면 자격(키 · 서비스 계정)을 환경 변수에서 읽고, 읽지 못하면 기동 실패입니다. 개발 구성은 이 파일에 가짜 종류(`EconomyDevExtension`)를 적어 가짜 스토어를 고른다. */
        PROPERTY()
        string _receiptProvidersFile{};
        /** @brief 제공자 `https://` 서버를 검증할 CA 번들 PEM 입니다. `_receiptProvidersFile` 이 https 주소를 쓰면 필수입니다. */
        PROPERTY()
        string _receiptTrustFile{};
        /** @brief 환불 · 지급 알림 · 보존 검사의 운영 값입니다. */
        PROPERTY( Required )
        EconomySettings _policy{};
        /** @brief 계정 공유 창고의 칸과 확장 값입니다. */
        PROPERTY( Required )
        EconomyStashSettings _stash{};
        /** @brief 거래소(위탁 판매)입니다. 없으면 거래소를 열지 않습니다. */
        PROPERTY()
        EconomyMarketSettings _market{};
        /** @brief 장비 작업장입니다. 없으면 강화 · 진화 · 내구도 명령을 받지 않습니다. 있으면 `_itemCatalog` 가 필요합니다. */
        PROPERTY()
        EconomyWorkshopSettings _workshop{};
    };
} // namespace sw
