#include "pch.h"

#include "GameFramework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "GameFramework/Runtime/Foundation/GameData/GameDataXML.h"
#include "GameFramework/Runtime/Foundation/GameData/XMLCatalogReadResult.h"
#include "GameFramework/Runtime/Online/Ledger/LedgerTypes.h"

namespace sw
{
    namespace
    {
        /** @brief 자산 id 가 있고 양이 1 ~ 원장 다리 하나(`LedgerConstant::kMaxAmount`)이면 true 입니다. */
        bool isValidOfferLeg( const LedgerAssetID& assetID, int64 amount )
        {
            const bool bAmountOk = 1 <= amount && amount <= LedgerConstant::kMaxAmount;
            return bAmountOk && assetID.isEmpty() == false;
        }

        /**
         * @brief 가격 · 지급 원소 하나를 읽습니다. 자산 속성 @p pAssetAttribute 는 원장 형식(`LedgerAssetID`)이라 손으로 읽어 검증합니다.
         * @details 빠졌거나 규칙 밖이면 오류다. 빈 id 로 넣어 두면 구매 · 영수증 지급 때에야 원장 거절로 드러난다.
         */
        template <typename TLeg>
        bool readOfferLeg( const XMLNode& node, const utf8* pAssetAttribute, LedgerAssetID TLeg::* pAssetID, ValidationContext& context, TLeg& outLeg )
        {
            auto [leg, bRead]                     = XMLFields::readProperties<TLeg>( node, context, { string_view( pAssetAttribute ) } );
            outLeg                                = std::move( leg );
            const utf8* const             pText   = node.findAttribute( pAssetAttribute );
            const optional<LedgerAssetID> assetID = pText != nullptr ? LedgerAssetID::tryParse( pText ) : nullopt;
            if ( assetID.has_value() == false )
            {
                context.addError( "OfferCatalog.LegAssetInvalid", "<%# %#=\"%#\"> needs a ledger asset id ([0-9a-z_.-], lowercase)", node.getName(), pAssetAttribute,
                                  pText != nullptr ? pText : "" );
                return false;
            }
            outLeg.*pAssetID = *assetID;
            return bRead;
        }
    } // namespace
} // namespace sw

namespace sw
{
    bool OfferCatalog::addOffer( const OfferDef& def )
    {
        const bool bPriceXorProduct = def._listPrice.empty() != def._listProduct.empty();
        const bool bWindowOk        = def._start >= UnixMilliseconds{} && def._end >= UnixMilliseconds{};
        const bool bShapeOk         = def._listGrant.empty() == false && bPriceXorProduct && def._maxCountPerPurchase >= 1 && def._limitPerAccount >= 0 && bWindowOk;
        const bool bInvalidOffer    = bShapeOk == false || LedgerAssetID::isValid( def._id ) == false || findOffer( def._id ) != nullptr;
        if ( bInvalidOffer )
            return false;
        // 양의 상한(원장 다리 하나)은 float32 로 정확히 적을 수 없어 `PROPERTY( Max )` 대신 여기서 원장 상수로 본다.
        for ( const OfferGrant& grant : def._listGrant )
        {
            if ( isValidOfferLeg( grant._assetID, grant._amount ) == false )
                return false;
        }
        for ( const OfferPrice& price : def._listPrice )
        {
            if ( isValidOfferLeg( price._currencyID, price._amount ) == false )
                return false;
        }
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

    uint32 OfferCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<OfferCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&OfferCatalog::loadOffer>( "Offer" ),
        };
        const XMLCatalogReadResult result = XMLCatalogReadResult::readInDocumentOrder( *this, root, context, kArrElement );
        return result._loadedCount;
    }

    bool OfferCatalog::loadOffer( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<OfferDef>( node, context );
        bValid             = GameDataXML::readChildrenInto( node, "Price", def._listPrice, [&context]( const XMLNode& child, OfferPrice& outPrice )
                    { return readOfferLeg( child, "currency", &OfferPrice::_currencyID, context, outPrice ); } ) &&
                 bValid;
        bValid = GameDataXML::readChildrenInto( node, "Grant", def._listGrant, [&context]( const XMLNode& child, OfferGrant& outGrant )
        { return readOfferLeg( child, "asset", &OfferGrant::_assetID, context, outGrant ); } ) &&
                 bValid;
        bValid = GameDataXML::readChildrenInto( node, "Product", context, def._listProduct ) && bValid;
        if ( bValid == false )
            return false;
        if ( addOffer( def ) == false )
        {
            context.addError( "OfferCatalog.OfferMalformedNeedsGrants", "offer '%#' is malformed (needs grants and either prices or products, amounts 1..1e15, lowercase ids, a unique id, a sale window not before 1970) - skipped", def._id );
            return false;
        }
        return true;
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<OfferCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( OfferCatalog, OfferCatalog, SW_KIT_API, OfferCatalog::kAssetType.withLoader( AssetTypeLoader::of<OfferCatalog>( MemoryTag::Game ) ) );
} // namespace sw
