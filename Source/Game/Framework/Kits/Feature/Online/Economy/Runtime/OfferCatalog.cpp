#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/CurrencyCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"

namespace sw
{
    namespace
    {
        constexpr const utf8* kAssetAttribute = "asset";

        /**
         * @brief 가격 · 지급 원소 하나(자산과 양)를 읽습니다. 양은 반사 읽기이고, 자산 속성은 원장 형식(`LedgerAssetID`)이라 손으로 읽어 검증합니다.
         * @details 자산이 빠졌거나 규칙 밖이면 오류다. 빈 id 로 넣어 두면 구매 · 영수증 지급 때에야 원장 거절로 드러난다.
         *          양의 상한(원장 다리 하나, `LedgerConstant::kMaxAmount`)은 float32 로 정확히 적을 수 없어 `PROPERTY( Max )` 대신 여기서 원장 상수로 본다.
         */
        PropertyReadResult<LedgerAssetAmount> readOfferLeg( const XMLNode& node, ValidationContext& context )
        {
            PropertyReadResult<LedgerAssetAmount> read    = XMLFields::readProperties<LedgerAssetAmount>( node, context, []( const utf8* pName )
               { return XMLNode::isSameName( pName, kAssetAttribute ); } );
            const utf8* const                     pText   = node.findAttribute( kAssetAttribute );
            const optional<LedgerAssetID>         assetID = pText != nullptr ? LedgerAssetID::tryParse( pText ) : nullopt;
            if ( assetID.has_value() == false || assetID->isEmpty() )
            {
                context.addError( "OfferCatalog.LegAssetInvalid", "<%# %#=\"%#\"> needs a ledger asset id ([0-9a-z_.-], lowercase)", node.getName(), kAssetAttribute,
                                  pText != nullptr ? pText : "" );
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

    optional<string> OfferCatalog::findUndefinedAsset( const CurrencyCatalog& currencies, const ItemCatalog* pItems ) const
    {
        auto isUndefined = [&currencies, pItems]( const LedgerAssetID& assetID )
        {
            const LedgerAssetKind kind = assetID.getKind();
            if ( kind == LedgerAssetKind::Currency )
                return currencies.findCurrency( assetID.getText() ) == nullptr;
            const bool bItem = kind == LedgerAssetKind::Item || kind == LedgerAssetKind::ItemInstance;
            return bItem && ( pItems == nullptr || pItems->find( hashed_string( assetID.getDefinitionID().getName() ) ) == nullptr );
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
        if ( bValid == false )
            return false;
        if ( addOffer( def ) == false )
        {
            context.addError( "OfferCatalog.OfferMalformedNeedsGrants", "offer '%#' is malformed (needs grants and either prices or products, a lowercase offer id, a unique id, a sale window not before 1970)", def._id );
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
