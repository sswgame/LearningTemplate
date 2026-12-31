/**
 * @file OfferCatalog.h
 * @brief 상품(가격표)입니다. 형식은 `<OfferCatalog><Offer id="starter_pack" limit="1" maxCount="1" startMs="0" endMs="0"><Price asset="cur.gem" amount="100"/>
 *        <Grant asset="item.sword" amount="1"/><Grant asset="cur.gold" amount="500"/></Offer><Offer id="gem_100"><Product store="apple" id="com.x.gem100"/>
 *        <Grant asset="cur.gem_paid" amount="100"/></Offer></OfferCatalog>` 입니다.
 * @details 상품은 가격(`<Price>`, 화폐로 산다)과 스토어 상품(`<Product>`, 결제 영수증으로 받는다) 중 하나만 가진다. 지급(`<Grant>`)이나 확률 항목(`<Drop weight>`)이 하나 이상이다.
 *          확률 항목은 화폐 상품만 가지고 한 번에 하나만 산다(`maxCount` 1). `limit` 는 계정당 구매 수이며 0이면 제한이 없고, `period`(`Day` · `Week` · `Month`)가 있으면 주기마다 다시 센다.
 *          `maxCount` 는 한 번에 살 수 있는 수이다.
 *          `startMs` 와 `endMs` 는 판매 기간이며 유닉스 밀리초이다. 0이면 열려 있고 끝은 열린 구간이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CurrencyCatalog;
    class ItemCatalog;
    class XMLNode;

    /** @brief 스토어 상품 하나입니다. 스토어 이름과 스토어의 상품 id 를 가집니다. */
    REFLECT()
    struct OfferProduct
    {
        REFLECT_BODY();

        PROPERTY( Name = "store", Required, InheritKey )
        string _storeName{};
        PROPERTY( Name = "id", Required )
        string _productID{};
    };

    /** @brief 구매 한도 `limit` 을 다시 세는 주기입니다(UTC). `None` 은 계정 평생입니다. 열거자 이름이 XML 값입니다. */
    ENUM()
    enum class OfferLimitPeriod : uint8
    {
        None = 0,
        Day,
        Week, ///< 월요일 0 시(UTC)에 바뀝니다
        Month,
        Count,
    };

    /** @brief 가격 · 지급 원소 하나의 글입니다(`<Price asset amount/>` · `<Grant asset amount/>`). 읽은 뒤 원장 형식(`LedgerAssetAmount`)으로 검사해 옮깁니다. */
    REFLECT()
    struct OfferLegDef
    {
        REFLECT_BODY();

        PROPERTY()
        string _asset{};
        PROPERTY()
        int64 _amount{ 0 };
    };

    /** @brief 확률 상품의 항목 하나입니다(`<Drop asset amount weight/>`). 구매마다 서버가 항목 하나를 가중치 비율로 뽑아 지급합니다. */
    REFLECT()
    struct OfferDrop
    {
        REFLECT_BODY();

        LedgerAssetID _assetID{}; ///< `_asset` 을 원장 형식으로 검사한 것
        PROPERTY()
        string _asset{};
        PROPERTY( Name = "amount", Required, Min = 1 )
        int64 _amount{ 0 };
        PROPERTY( Name = "weight", Required, Min = 1, Max = 1000000 )
        int32 _weight{ 0 };
    };

    /** @brief 상품 하나입니다. */
    REFLECT()
    struct SW_KIT_API OfferDef
    {
        REFLECT_BODY();

        vector<LedgerAssetAmount> _listPrice{}; ///< `_listPriceDef` 를 원장 형식으로 옮긴 것. 화폐(가상이면 재원 순서로)와 양이다
        vector<LedgerAssetAmount> _listGrant{}; ///< `_listGrantDef` 를 원장 형식으로 옮긴 것
        PROPERTY( XMLForm = Repeated, Name = "Price" )
        vector<OfferLegDef> _listPriceDef{};
        PROPERTY( XMLForm = Repeated, Name = "Grant" )
        vector<OfferLegDef> _listGrantDef{};
        PROPERTY( XMLForm = Repeated, Name = "Product" )
        vector<OfferProduct> _listProduct{};
        PROPERTY( Required )
        string _id{};
        PROPERTY( Name = "startMs" )
        UnixMilliseconds _start{}; ///< 음수는 `OfferCatalog::addOffer` 가 거절한다(`Min` 은 숫자 칸만 본다)
        PROPERTY( Name = "endMs" )
        UnixMilliseconds _end{};
        PROPERTY( Name = "limit", Min = 0 )
        int32 _limitPerAccount{ 0 };
        PROPERTY( Name = "maxCount", Min = 1 )
        int32 _maxCountPerPurchase{ 1 };
        PROPERTY( XMLForm = Repeated, Name = "Drop" )
        vector<OfferDrop> _listDrop{}; ///< 있으면 확률 상품(한 번에 하나)입니다
        PROPERTY( Name = "category" )
        string _category{}; ///< 캐시 상점의 진열 분류 이름. 비면 진열하지 않는다
        PROPERTY( Name = "tryOnSlot" )
        string _tryOnSlot{}; ///< 입어 보기가 끼우는 외형 슬롯. `_tryOnItem` 과 함께 적는다
        PROPERTY( Name = "tryOnItem" )
        string _tryOnItem{}; ///< 입어 보기가 끼우는 외형 아이템 id
        PROPERTY( Name = "refundDays", Min = 0, Max = 365 )
        int32 _refundDays{ 0 }; ///< 산 뒤 환불할 수 있는 날 수. 0 이면 환불하지 않는다
        PROPERTY( Name = "giftable" )
        bool _bGiftable{ false }; ///< 선물할 수 있다. 아이템만 주는 상품이어야 한다(화폐 선물은 현금 거래가 된다)
        PROPERTY( Name = "period" )
        OfferLimitPeriod _limitPeriod{ OfferLimitPeriod::None };
        PROPERTY( Name = "payAmount", Min = 0 )
        int64 _payAmount{ 0 }; ///< 스토어 결제 상품의 결제 금액(원). 월 결제 한도가 이 합으로 센다. 결제 상품에는 필수다

        /** @brief 1970-01 부터 센 UTC 달 번호입니다(월 한도 · 월 결제 합). */
        static int64 computeMonthIndex( UnixMilliseconds now );

        bool isRealMoney() const { return _listProduct.empty() == false; }
        /** @brief 확률 상품이면 true 입니다. */
        bool isRandom() const { return _listDrop.empty() == false; }
        /** @brief 가중치 굴림 @p roll 이 가리키는 항목입니다. 항목이 없으면 nullptr 입니다. 뽑기와 공시가 같은 표를 씁니다. */
        const OfferDrop* pickDrop( uint64 roll ) const;
        /** @brief 항목별 확률의 공시 글입니다(`cur.gem x1 90.0%, …`). 확률 상품이 아니면 비어 있습니다. */
        string makeOddsText() const;
        /** @brief @p now 가 속한 한도 주기의 번호입니다(`None` 이면 0). 번호가 바뀌면 산 수를 0 부터 다시 셉니다. */
        int64 computeLimitPeriodIndex( UnixMilliseconds now ) const;
        bool  isOnSale( UnixMilliseconds now ) const { return now.isWithinPeriod( _start, _end ); } // 시작은 음수가 없어(`addOffer`) 0 이 곧 열린 시작이다

    private:
        /** @brief 추첨 가중치의 합입니다. */
        int64 computeTotalWeight() const;
    };

    /** @class OfferCatalog @brief 상품 모음입니다. 읽은 뒤에는 바꾸지 않습니다. 저장소 스레드가 읽기 때문입니다. */
    class SW_KIT_API OfferCatalog : public XMLCatalog<OfferCatalog>
    {
        friend class XMLCatalog<OfferCatalog>;

    public:
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<OfferCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".offers.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `OfferCatalog.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType{ "OfferCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        const OfferDef*         findOffer( string_view id ) const;
        const OfferDef*         findOfferByProduct( string_view storeName, string_view productID ) const;
        const vector<OfferDef>& getOffers() const { return _listOffer; }
        /**
         * @brief 가격 · 지급 자산 중 정의가 없는 첫 것을 찾습니다. 화폐(`cur.`)는 @p currencies 에서, 아이템(`item.`, 인스턴스는 그 정의)은 @p pItems 에서 찾습니다.
         *        찾으면 상품과 자산을 적은 글이고, 없으면 비어 있습니다.
         * @details 정의 없는 화폐는 원장에서 상한 0 · 양도 가능으로 읽혀(유료 화폐도) 상품이 그런 자산을 발행하면 거래로 빠져나간다. 정의 없는 아이템은 인벤토리에 비출 수 없는 잔액만 남긴다.
         *          @p pItems 가 null 이면(키트 설정에 아이템 카탈로그가 없다) 아이템을 주는 상품은 모두 정의가 없는 것으로 본다. 대조하지 못한 채로 뜨지 않게 하려는 것이다.
         *          `Custom` 자산은 게임 고유라 대조할 카탈로그가 없다. 기동이 카탈로그를 읽은 뒤 부른다.
         */
        [[nodiscard]] optional<string> findUndefinedAsset( const CurrencyCatalog& currencies, const ItemCatalog* pItems ) const;

        /** @brief 구매 한 번이 발행하는 장비 개체의 상한입니다. 원장 한 이동의 다리 수(`LedgerConstant::kMaxPostingCount`)에서 가격 다리 몫을 남긴다. */
        static constexpr int64 kMaxEquipmentPerPurchase = 8;

    private:
        static constexpr const utf8* kXMLRootName = "OfferCatalog";
        /** @brief 틀린 행이 하나라도 있으면 실패입니다(파일째 받지 않는다). */
        XMLElementReadResult loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        /** @brief `<Offer>` 와 그 자식을 스키마로 읽습니다. 오류면 넣지 않고 false 입니다(오류는 이름과 함께 남긴다). */
        [[nodiscard]] bool loadOffer( const XMLNode& node, ValidationContext& context );
        /** @brief 상품을 추가합니다. 규칙을 어기면 false 를 반환합니다. 규칙은 가격과 스토어 상품 중 하나만 있을 것, 지급이 하나 이상일 것, id 에 쓸 수 있는 글자만 쓸 것, 같은 id 가 없을 것입니다. */
        [[nodiscard]] bool addOffer( const OfferDef& def );
        /** @brief 장비 개체(`ItemDef::hasInstanceData`)를 주지 않거나 개체를 발행할 수 있는 꼴의 상품이면 true 입니다. `findUndefinedAsset` 가 기동 · 핫 리로드 검사에서 함께 본다. */
        [[nodiscard]] static bool isEquipmentShapeValid( const OfferDef& def, const CurrencyCatalog& currencies, const ItemCatalog* pItems );

    private:
        vector<OfferDef> _listOffer{};
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<OfferCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, OfferCatalog );
} // namespace sw
