#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/CalendarDate.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/CurrencyCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"

namespace sw
{
    /** @brief 데이터 원소의 `asset` 속성 글입니다. 원장 자산 id 는 글에서 만드는 검사(`LedgerAssetID::tryParse`)가 있어 카탈로그가 글로 받아 넘깁니다. */
    REFLECT()
    struct LedgerAssetAttribute
    {
        REFLECT_BODY();
        PROPERTY()
        string _asset{};
    };

    namespace
    {
        /** @brief `asset` 을 읽는 둘째 스키마가 넘기는 이름입니다. 모르는 속성은 첫 스키마 읽기가 이미 알린다. */
        bool acceptAnyName( const utf8* )
        {
            return true;
        }

        struct OfferCatalogInternal
        {
            static constexpr int64 kMillisecondsPerDay = 86400000;
            static constexpr int64 kDaysPerWeek        = 7;
            static constexpr int64 kEpochDayOfWeek     = 3; ///< 1970-01-01 은 목요일이다(월요일이 0)
            static constexpr int64 kMonthsPerYear      = 12;
            static constexpr int64 kDecimalBase        = 10;
            static constexpr int64 kPercentScale       = 10000;   ///< 1% 를 소수 넷째 자리까지 센 수
            static constexpr int64 kOddsScale          = 1000000; ///< 100% 를 같은 눈금으로 센 수

            /** @brief 확률 @p weight / @p total 을 백분율 글로 붙입니다. 끝의 0 은 하나만 남기고, 0 이 아닌 확률이 0 으로 보이지 않게 가장 작은 눈금으로 올립니다. */
            static void appendPercent( StringBuilder<constant::buffer::kMax1024>& outText, int64 weight, int64 total )
            {
                const int64 rounded  = ( weight * kOddsScale + total / 2 ) / total;
                const int64 units    = rounded > 0 ? rounded : 1;
                int64       divisor  = kPercentScale;
                int64       fraction = units % kPercentScale;
                outText.append( units / kPercentScale );
                outText.append( "." );
                do
                {
                    divisor /= kDecimalBase;
                    outText.append( fraction / divisor );
                    fraction %= divisor;
                } while ( fraction != 0 );
                outText.append( "%" );
            }
        };

        /** @brief 확률 항목 하나를 읽습니다. 자산 글은 원장 형식으로 검사합니다. */
        PropertyReadResult<OfferDrop> readOfferDrop( const XMLNode& node, ValidationContext& context )
        {
            PropertyReadResult<OfferDrop> read    = XMLFields::readProperties<OfferDrop>( node, context, &XMLFields::isFieldName<LedgerAssetAttribute> );
            const auto                    asset   = XMLFields::readProperties<LedgerAssetAttribute>( node, context, &acceptAnyName );
            const optional<LedgerAssetID> assetID = LedgerAssetID::tryParse( asset._value._asset );
            const bool                    bAsset  = assetID.has_value() && assetID->isEmpty() == false;
            const bool                    bAmount = 1 <= read._value._amount && read._value._amount <= LedgerConstant::kMaxAmount;
            if ( bAsset == false || bAmount == false )
            {
                context.addError( "OfferCatalog.DropInvalid", "<%# asset=\"%#\" amount=\"%#\"> needs a ledger asset id and an amount in 1..%#", node.getName(),
                                  asset._value._asset.c_str(), read._value._amount, LedgerConstant::kMaxAmount );
                read._bValid = false;
                return read;
            }
            read._value._assetID = *assetID;
            return read;
        }

        /**
         * @brief 가격 · 지급 원소 하나(자산과 양)를 읽습니다. 자산 속성은 글로 받아 원장 형식(`LedgerAssetID`)으로 검사합니다.
         * @details 자산이 빠졌거나 규칙 밖이면 오류다. 빈 id 로 넣어 두면 구매 · 영수증 지급 때에야 원장 거절로 드러난다.
         *          양의 상한(원장 다리 하나, `LedgerConstant::kMaxAmount`)은 float32 로 정확히 적을 수 없어 `PROPERTY( Max )` 대신 여기서 원장 상수로 본다.
         */
        PropertyReadResult<LedgerAssetAmount> readOfferLeg( const XMLNode& node, ValidationContext& context )
        {
            PropertyReadResult<LedgerAssetAmount> read    = XMLFields::readProperties<LedgerAssetAmount>( node, context, &XMLFields::isFieldName<LedgerAssetAttribute> );
            const auto                            asset   = XMLFields::readProperties<LedgerAssetAttribute>( node, context, &acceptAnyName );
            const optional<LedgerAssetID>         assetID = LedgerAssetID::tryParse( asset._value._asset );
            if ( assetID.has_value() == false || assetID->isEmpty() )
            {
                context.addError( "OfferCatalog.LegAssetInvalid", "<%# asset=\"%#\"> needs a ledger asset id ([0-9a-z_.-], lowercase)", node.getName(), asset._value._asset.c_str() );
                read._bValid = false;
                return read;
            }
            read._value._assetID = *assetID;
            if ( 1 <= read._value._amount && read._value._amount <= LedgerConstant::kMaxAmount )
                return read;
            context.addError( "OfferCatalog.LegAmountInvalid", "<%# amount=\"%#\"> needs an amount in 1..%#", node.getName(), read._value._amount, LedgerConstant::kMaxAmount );
            read._bValid = false;
            return read;
        }
    } // namespace

    int64 OfferDef::computeTotalWeight() const
    {
        int64 total = 0;
        for ( const OfferDrop& drop : _listDrop )
        {
            total += drop._weight;
        }
        return total;
    }

    const OfferDrop* OfferDef::pickDrop( uint64 roll ) const
    {
        const int64 total = computeTotalWeight();
        if ( total <= 0 )
            return nullptr;
        // shortcut: 나머지 연산의 치우침은 가중치 합(최대 수억) / 2^64 라 무시한다
        int64 remaining = static_cast<int64>( roll % static_cast<uint64>( total ) );
        for ( const OfferDrop& drop : _listDrop )
        {
            remaining -= drop._weight;
            if ( remaining < 0 )
                return &drop;
        }
        return nullptr;
    }

    string OfferDef::makeOddsText() const
    {
        const int64 total = computeTotalWeight();
        if ( total <= 0 )
            return string{};
        StringBuilder<constant::buffer::kMax1024> text;
        bool                                      bFirst = true;
        for ( const OfferDrop& drop : _listDrop )
        {
            if ( bFirst == false )
                text.append( ", " );
            bFirst = false;
            text.appendFormat( "%# x%# ", drop._assetID.getText(), drop._amount );
            OfferCatalogInternal::appendPercent( text, drop._weight, total );
        }
        return text.toString();
    }

    int64 OfferDef::computeLimitPeriodIndex( UnixMilliseconds now ) const
    {
        const int64 day = MathUtil::floorDivide( now.count(), OfferCatalogInternal::kMillisecondsPerDay );
        switch ( _limitPeriod )
        {
            case OfferLimitPeriod::Day:
            {
                return day;
            }
            case OfferLimitPeriod::Week:
            {
                return MathUtil::floorDivide( day + OfferCatalogInternal::kEpochDayOfWeek, OfferCatalogInternal::kDaysPerWeek );
            }
            case OfferLimitPeriod::Month:
            {
                return computeMonthIndex( now );
            }
            case OfferLimitPeriod::None:
            case OfferLimitPeriod::Count:
            {
                return 0;
            }
        }
        return 0;
    }

    int64 OfferDef::computeMonthIndex( UnixMilliseconds now )
    {
        const CalendarDate date = CalendarDate::fromUnixDays( MathUtil::floorDivide( now.count(), OfferCatalogInternal::kMillisecondsPerDay ) );
        return date._year * OfferCatalogInternal::kMonthsPerYear + date._month - 1;
    }

    bool OfferCatalog::addOffer( const OfferDef& def )
    {
        // 환불 · 선물은 가상 화폐로 산 확정 상품에만 연다 — 확률 상품은 뽑은 뒤 되돌릴 수 없고, 결제 상품은 스토어가 환불한다
        const bool bShopOnlyOk      = ( def._refundDays == 0 && def._bGiftable == false ) || ( def.isRandom() == false && def.isRealMoney() == false );
        const bool bGiftGrantsOk    = def._bGiftable == false || ContainerUtil::containsIf( def._listGrant, []( const LedgerAssetAmount& grant )
        { return grant._assetID.getType() == LedgerAssetType::Currency; } ) == false;
        const bool bTryOnOk         = def._tryOnSlot.empty() == def._tryOnItem.empty();
        const bool bPayOk           = def.isRealMoney() == ( def._payAmount > 0 );
        const bool bPriceXorProduct = def._listPrice.empty() != def._listProduct.empty();
        const bool bWindowOk        = def._start >= UnixMilliseconds{} && def._end >= UnixMilliseconds{};
        const bool bHasReward       = def._listGrant.empty() == false || def.isRandom();
        const bool bDropShapeOk     = def.isRandom() == false || ( def.isRealMoney() == false && def._maxCountPerPurchase == 1 );
        const bool bPeriodOk        = def._limitPeriod < OfferLimitPeriod::Count && ( def._limitPeriod == OfferLimitPeriod::None || def._limitPerAccount > 0 );
        const bool bCountsOk        = def._maxCountPerPurchase >= 1 && def._limitPerAccount >= 0;
        const bool bCashShopOk      = bShopOnlyOk && bGiftGrantsOk && bTryOnOk && bPayOk;
        // 장비 개체는 상태를 실은 발행으로만 생긴다(`LedgerStore::stageTransfer`) — 상품에 적으면 결제 뒤에야 거절되므로 읽을 때 막는다
        const auto isInstance = []( const auto& leg )
        { return leg._assetID.getType() == LedgerAssetType::ItemInstance; };
        const bool bNoInstance   = ContainerUtil::containsIf( def._listPrice, isInstance ) == false && ContainerUtil::containsIf( def._listGrant, isInstance ) == false &&
                                   ContainerUtil::containsIf( def._listDrop, isInstance ) == false;
        const bool bShapeOk      = bNoInstance && bHasReward && bPriceXorProduct && bCountsOk && bWindowOk && bDropShapeOk && bPeriodOk && bCashShopOk;
        const bool bInvalidOffer = bShapeOk == false || LedgerAssetID::isValid( def._id ) == false || findOffer( def._id ) != nullptr;
        if ( bInvalidOffer )
            return false;
        _listOffer.push_back( def );
        return true;
    }

    const OfferDef* OfferCatalog::findOffer( string_view id ) const
    {
        return VectorUtil::findBy<&OfferDef::_id>( _listOffer, id );
    }

    const OfferDef* OfferCatalog::findOfferByProduct( string_view storeName, string_view productID ) const
    {
        for ( const OfferDef& def : _listOffer )
        {
            for ( const OfferProduct& product : def._listProduct )
            {
                if ( product._storeName == storeName && product._productID == productID )
                    return &def;
            }
        }
        return nullptr;
    }

    bool OfferCatalog::isEquipmentShapeValid( const OfferDef& def, const CurrencyCatalog& currencies, const ItemCatalog* pItems )
    {
        const auto findEquipment = [pItems]( const LedgerAssetID& assetID ) -> const ItemDef*
        {
            const ItemDef* pDef = assetID.getType() == LedgerAssetType::Item && pItems != nullptr ? pItems->find( hashed_string( assetID.getName() ) ) : nullptr;
            return pDef != nullptr && pDef->hasInstanceData() ? pDef : nullptr;
        };
        // 원장이 거절하는 개체(`LedgerItemState::isValid`)를 파는 상품은 구매마다 진다 — 기동 때 거른다
        const auto isGrantAllowed = []( const ItemDef& item, const LedgerAssetID& assetID )
        {
            bool bShape = item._optionCount <= LedgerItemState::kMaxOptionLines && item._maxDurability <= LedgerItemState::kMaxDurability;
            for ( const ItemOptionDef& option : item._listChoice )
            {
                bShape = bShape && string_view( option._id.c_str() ).size() <= static_cast<size_t>( LedgerItemOption::kMaxIDSize );
            }
            return bShape && LedgerAssetID::makeItemInstance( assetID.getName(), 1 ).has_value();
        };
        int64 grantedCount = 0;
        int64 dropCount    = 0;
        int64 otherCount   = 0; ///< 장비가 아닌 다리(값 · 화폐 · 수량 아이템). 가상 화폐 값은 재원마다 한 다리다
        bool  bEncodable   = true;
        for ( const LedgerAssetAmount& price : def._listPrice )
        {
            const CurrencyDef* const pCurrency = currencies.findCurrency( price._assetID.getText() );
            otherCount += pCurrency != nullptr && pCurrency->isVirtual() ? static_cast<int64>( pCurrency->_listFundingAsset.size() ) : 1;
        }
        for ( const LedgerAssetAmount& grant : def._listGrant )
        {
            const ItemDef* const pItem = findEquipment( grant._assetID );
            if ( pItem == nullptr )
            {
                ++otherCount;
                continue;
            }
            bEncodable = bEncodable && isGrantAllowed( *pItem, grant._assetID );
            grantedCount += MathUtil::min( grant._amount, kMaxEquipmentPerPurchase + 1 );
        }
        for ( const OfferDrop& drop : def._listDrop )
        {
            const ItemDef* const pItem = findEquipment( drop._assetID );
            if ( pItem == nullptr )
                continue;
            bEncodable = bEncodable && isGrantAllowed( *pItem, drop._assetID );
            dropCount  = MathUtil::max( dropCount, MathUtil::min( drop._amount, kMaxEquipmentPerPurchase + 1 ) );
        }
        if ( grantedCount == 0 && dropCount == 0 )
            return true;
        const int64 perPurchase = ( grantedCount + dropCount ) * def._maxCountPerPurchase;
        // 선물은 우편을 받을 때 같은 다리로 발행한다 — 여기서 넘치면 받을 수 없는 우편이 남는다
        const bool bFits = perPurchase <= kMaxEquipmentPerPurchase && perPurchase + otherCount <= LedgerConstant::kMaxPostingCount;
        return bEncodable && bFits;
    }

    optional<string> OfferCatalog::findUndefinedAsset( const CurrencyCatalog& currencies, const ItemCatalog* pItems ) const
    {
        auto isUndefined = [&currencies, pItems]( const LedgerAssetID& assetID )
        {
            const LedgerAssetType type = assetID.getType();
            if ( type == LedgerAssetType::Currency )
                return currencies.findCurrency( assetID.getText() ) == nullptr;
            return type == LedgerAssetType::Item && ( pItems == nullptr || pItems->find( hashed_string( assetID.getDefinitionID().getName() ) ) == nullptr );
        };
        for ( const OfferDef& def : _listOffer )
        {
            const LedgerAssetID* pUndefined = nullptr;
            for ( const vector<LedgerAssetAmount>* pListLeg : { &def._listPrice, &def._listGrant } )
            {
                for ( const LedgerAssetAmount& leg : *pListLeg )
                {
                    if ( pUndefined == nullptr && isUndefined( leg._assetID ) )
                        pUndefined = &leg._assetID;
                }
            }
            for ( const OfferDrop& drop : def._listDrop )
            {
                if ( pUndefined == nullptr && isUndefined( drop._assetID ) )
                    pUndefined = &drop._assetID;
            }
            if ( pUndefined == nullptr && isEquipmentShapeValid( def, currencies, pItems ) == false )
            {
                StringBuilder<constant::buffer::kMax256> refusal;
                refusal.appendFormat( "offer '%#' grants equipment it cannot issue (at most %# per purchase and %# ledger postings with the price and the other grants, id up to %# characters, options and durability within the ledger limits)", def._id,
                                      kMaxEquipmentPerPurchase, LedgerConstant::kMaxPostingCount, LedgerAssetID::kMaxItemDefIDSize );
                return refusal.toString();
            }
            if ( pUndefined == nullptr )
                continue;
            StringBuilder<constant::buffer::kMax256> description;
            description.appendFormat( "offer '%#' uses '%#'", def._id, pUndefined->getText() );
            return description.toString();
        }
        return nullopt;
    }

    XMLElementReadResult OfferCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 오류다(readProperties 가 남긴다).
        // 행 하나라도 틀리면 파일째 받지 않는다. 가격표가 반쯤 뜨면 팔던 상품 · 영수증 지급이 소리 없이 사라진다(화폐 카탈로그와 같은 규칙).
        using Element                          = XMLCatalogElement<OfferCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&OfferCatalog::loadOffer>( "Offer" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool OfferCatalog::loadOffer( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<OfferDef>( node, context );
        const auto readLeg = [&context]( const XMLNode& child )
        { return readOfferLeg( child, context ); };
        bValid = GameDataXML::readChildrenInto( node, "Price", def._listPrice, readLeg ) && bValid;
        bValid = GameDataXML::readChildrenInto( node, "Grant", def._listGrant, readLeg ) && bValid;
        bValid = GameDataXML::readChildrenInto( node, "Product", context, def._listProduct ) && bValid;
        bValid = GameDataXML::readChildrenInto( node, "Drop", def._listDrop, [&context]( const XMLNode& child )
        { return readOfferDrop( child, context ); } ) &&
                 bValid;
        if ( bValid == false )
            return false;
        if ( addOffer( def ) == false )
        {
            context.addError( "OfferCatalog.OfferMalformedNeedsGrants", "offer '%#' is malformed (needs grants or drops and either prices or products, a lowercase offer id, a unique id, a sale window not before 1970; drops need a virtual price and maxCount 1; period needs limit; refundDays and giftable need a fixed virtual-price offer, giftable grants items only; tryOnSlot and tryOnItem come together; products need payAmount; no item instance assets)", def._id );
            return false;
        }
        return true;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<OfferCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( OfferCatalog, OfferCatalog, SW_KIT_API, OfferCatalog::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<OfferCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "OfferCatalog.cpp.gen.inl"
