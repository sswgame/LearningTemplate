#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/CropCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief "Spring, Summer" 를 이름 목록으로 읽습니다. 알려 둔 계절이 있으면 모르는 이름은 오류이고 false 를 반환합니다. */
        [[nodiscard]] bool parseSeasons( string_view text, const vector<hashed_string>& listKnown, ValidationContext& context, const utf8* pCropID,
                                         vector<hashed_string>& outListSeason )
        {
            outListSeason.clear();
            bool bValid = true;
            StringUtil::forEachToken( text, XMLReadUtil::kListSeparators, [&]( string_view token )
            {
                const hashed_string season( token );
                const bool          bKnown = listKnown.empty() || VectorUtil::contains( listKnown, season );
                if ( bKnown )
                {
                    outListSeason.push_back( season );
                }
                else
                {
                    context.addError( "CropCatalog.CropNamesUnknownSeason", "crop '%#' names an unknown season '%#'", pCropID, season.c_str() );
                    bValid = false;
                }
            } );
            return bValid;
        }
    } // namespace
} // namespace sw

namespace sw
{
    CropCatalog::CropCatalog()
        : _catalog{}
        , _mapSeedIndex{}
        , _mapProduceIndex{}
        , _listKnownSeason{}
        , _currency{ Wallet::getDefaultCurrency() }
    {
    }

    expected<int32> CropCatalog::addCrop( const CropDef& crop )
    {
        const expected<int32> added = _catalog.tryAdd( crop );
        if ( added.has_value() )
            indexCrop( static_cast<uint32>( *added ) ); // 더한 작물 하나만 맵에 넣는다(작물마다 전체를 다시 지으면 읽기가 작물 수의 제곱이다)
        return added;
    }

    const CropDef* CropCatalog::findCropBySeed( const hashed_string& seedItem ) const
    {
        const auto mapIter = _mapSeedIndex.find( seedItem );
        return mapIter != _mapSeedIndex.end() ? &_catalog.getAt( mapIter->second ) : nullptr;
    }

    int32 CropCatalog::findSellPrice( const hashed_string& itemID ) const
    {
        const auto produceIter = _mapProduceIndex.find( itemID );
        if ( produceIter != _mapProduceIndex.end() )
            return _catalog.getAt( produceIter->second )._sellPrice;
        const auto seedIter = _mapSeedIndex.find( itemID );
        if ( seedIter != _mapSeedIndex.end() )
            return _catalog.getAt( seedIter->second )._seedPrice / 2;
        return 0;
    }

    void CropCatalog::indexCrop( uint32 cropIndex )
    {
        // 같은 아이템을 두 작물이 쓰면 앞 작물이 이긴다(읽은 순서).
        const CropDef& crop = _catalog.getAt( cropIndex );
        _mapSeedIndex.try_emplace( crop._seedItem, cropIndex );
        _mapProduceIndex.try_emplace( crop._produceItem, cropIndex );
    }

    void CropCatalog::rebuildItemIndex()
    {
        _mapSeedIndex.clear();
        _mapProduceIndex.clear();
        for ( uint32 cropIndex = 0; cropIndex < static_cast<uint32>( _catalog.getCount() ); ++cropIndex )
        {
            indexCrop( cropIndex );
        }
    }

    XMLElementReadResult CropCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        _listKnownSeason.clear();
        const utf8* pKnownSeasons = root.findAttribute( "seasons" );
        if ( pKnownSeasons != nullptr )
        {
            StringUtil::forEachToken( string_view( pKnownSeasons ), XMLReadUtil::kListSeparators, [this]( string_view token )
            { _listKnownSeason.push_back( hashed_string( token ) ); } );
        }
        const utf8* pCurrency                  = root.findAttribute( "currency" );
        _currency                              = pCurrency != nullptr ? hashed_string( pCurrency ) : Wallet::getDefaultCurrency();
        using Element                          = XMLCatalogElement<CropCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&CropCatalog::loadCrop>( "Crop" ),
        };
        rebuildItemIndex(); // 작물이 없는 파일도 앞 읽기의 인덱스를 비운다. 읽는 작물은 `addCrop` 이 하나씩 더하며 인덱스를 맞춘다
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool CropCatalog::loadCrop( const XMLNode& node, ValidationContext& context )
    {
        auto [crop, bValid] = XMLFields::readProperties<CropDef>( node, context );
        // 자라는 계절은 반드시 적는다 — 적지 않은 작물을 봄 작물로 읽지 않는다.
        const utf8* pSeasons = node.findAttribute( "seasons" );
        if ( pSeasons == nullptr )
        {
            context.addError( "CropCatalog.CropNeedsSeasons", "crop '%#' needs seasons=\"...\"", crop._id.c_str() );
            bValid = false;
        }
        else if ( parseSeasons( string_view( pSeasons ), _listKnownSeason, context, crop._id.c_str(), crop._listSeason ) == false )
        {
            bValid = false;
        }
        else if ( crop._listSeason.empty() )
        {
            context.addError( "CropCatalog.CropGrowsNoSeason", "crop '%#' grows in no season", crop._id.c_str() );
            bValid = false;
        }
        if ( crop._regrowDays > crop._growthDays )
            context.addWarning( "CropCatalog.CropRegrowsSlowerFirst", "crop '%#' regrows slower (%#) than it first grows (%#)", crop._id.c_str(), crop._regrowDays, crop._growthDays );
        return bValid && GameDataXML::isAdded( addCrop( crop ), context );
    }

    void CropCatalog::fillItemCatalog( ItemCatalog& inoutItems, int32 maxStack ) const
    {
        for ( const CropDef& crop : getCrops() )
        {
            for ( const hashed_string& itemID : { crop._seedItem, crop._produceItem } )
            {
                if ( itemID.empty() || inoutItems.find( itemID ) != nullptr )
                    continue;
                ItemDef item;
                item._id       = itemID;
                item._maxStack = maxStack;
                (void)inoutItems.tryAdd( item ); // 빈 id · 있는 id 는 위에서 걸렀다
            }
        }
    }
} // namespace sw

namespace sw
{
    /** @brief `CropCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Crops, CropCatalog, SW_KIT_API, CropCatalog::kAssetType.withLoader( AssetTypeLoader::of<CropCatalog>( MemoryTag::Game ) ) );
} // namespace sw
