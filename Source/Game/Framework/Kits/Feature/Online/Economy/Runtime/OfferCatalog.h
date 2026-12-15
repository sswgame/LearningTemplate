/**
 * @file OfferCatalog.h
 * @brief 상품(가격표)입니다. 형식은 `<OfferCatalog><Offer id="starter_pack" limit="1" maxCount="1" startMs="0" endMs="0"><Price currency="cur.gem" amount="100"/>
 *        <Grant asset="item.sword" amount="1"/><Grant asset="cur.gold" amount="500"/></Offer><Offer id="gem_100"><Product store="apple" id="com.x.gem100"/>
 *        <Grant asset="cur.gem_paid" amount="100"/></Offer></OfferCatalog>` 입니다.
 * @details 상품은 가격(`<Price>`, 화폐로 산다)과 스토어 상품(`<Product>`, 결제 영수증으로 받는다) 중 하나만 가진다. 지급은 하나 이상이다.
 *          `limit` 는 계정당 평생 구매 수이며 0이면 제한이 없다. `maxCount` 는 한 번에 살 수 있는 수이다.
 *          `startMs` 와 `endMs` 는 판매 기간이며 유닉스 밀리초이다. 0이면 열려 있고 끝은 열린 구간이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTypes.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CurrencyCatalog;
    class ItemCatalog;
    class XMLNode;

    /** @brief 가격 항목 하나입니다. 화폐(가상이면 재원 순서로)와 양을 가집니다. 양의 상한은 원장 다리 하나(`LedgerConstant::kMaxAmount`, 읽는 쪽이 확인한다)입니다. */
    REFLECT()
    struct OfferPrice
    {
        REFLECT_BODY();

        PROPERTY( HandRead, Name = "currency" )
        LedgerAssetID _currencyID{}; ///< `currency` 속성. 원장 형식 검증과 함께 카탈로그 읽기(`OfferCatalog::loadOffer`)가 손으로 넣는다
        PROPERTY( Required, Min = 1 )
        int64 _amount{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 지급 항목 하나입니다. 자산과 양을 가집니다. 양의 상한은 원장 다리 하나(`LedgerConstant::kMaxAmount`, 읽는 쪽이 확인한다)입니다. */
    REFLECT()
    struct OfferGrant
    {
        REFLECT_BODY();

        PROPERTY( HandRead, Name = "asset" )
        LedgerAssetID _assetID{}; ///< `asset` 속성. 원장 형식 검증과 함께 카탈로그 읽기(`OfferCatalog::loadOffer`)가 손으로 넣는다
        PROPERTY( Required, Min = 1 )
        int64 _amount{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 스토어 상품 하나입니다. 스토어 이름과 스토어의 상품 id 를 가집니다. */
    REFLECT()
    struct OfferProduct
    {
        REFLECT_BODY();

        PROPERTY( Name = "store", Required )
        string _storeName{};
        PROPERTY( Name = "id", Required )
        string _productID{};
    };
} // namespace sw

namespace sw
{
    /** @brief 상품 하나입니다. */
    REFLECT()
    struct OfferDef
    {
        REFLECT_BODY();

        vector<OfferPrice>   _listPrice{};   ///< `<Price>` 자식에서 읽는다
        vector<OfferGrant>   _listGrant{};   ///< `<Grant>` 자식에서 읽는다
        vector<OfferProduct> _listProduct{}; ///< `<Product>` 자식에서 읽는다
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

        bool isRealMoney() const { return _listProduct.empty() == false; }
        bool isOnSale( UnixMilliseconds now ) const { return ( _start == UnixMilliseconds{} || _start <= now ) && ( _end == UnixMilliseconds{} || now < _end ); }
    };
} // namespace sw

namespace sw
{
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
        static constexpr AssetTypeDef kAssetType{ "OfferCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        /** @brief 상품을 추가합니다. 테스트에서 씁니다. 규칙을 어기면 false 를 반환합니다. 규칙은 가격과 스토어 상품 중 하나만 있을 것, 지급이 하나 이상일 것, id 에 쓸 수 있는 글자만 쓸 것, 같은 id 가 없을 것입니다. */
        [[nodiscard]] bool addOffer( const OfferDef& def );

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

    private:
        static constexpr const utf8* kXMLRootName = "OfferCatalog";
        /** @brief 틀린 행이 하나라도 있으면 실패입니다(파일째 받지 않는다). */
        XMLElementReadResult loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        /** @brief `<Offer>` 와 그 자식을 스키마로 읽습니다. 오류면 넣지 않고 false 입니다(오류는 이름과 함께 남긴다). */
        [[nodiscard]] bool loadOffer( const XMLNode& node, ValidationContext& context );

    private:
        vector<OfferDef> _listOffer{};
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<OfferCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, OfferCatalog );
} // namespace sw
