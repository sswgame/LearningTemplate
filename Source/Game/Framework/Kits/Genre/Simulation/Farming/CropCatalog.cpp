#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/CropCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include <algorithm>

namespace sw
{
    /** @brief `<CropCatalog>` 루트의 속성입니다. */
    REFLECT()
    struct CropCatalogRootParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "seasons" )
        vector<hashed_string> _listKnownSeason{}; ///< 작물이 적을 수 있는 계절. 비면 검사하지 않는다
        PROPERTY( Required )
        hashed_string _currency{}; ///< 가격이 매겨진 통화
    };

    CropCatalog::CropCatalog()
        : _catalog{}
        , _mapSeedIndex{}
        , _mapProduceIndex{}
        , _listKnownSeason{}
        , _currency{}
    {
    }

    int32 CropCatalog::findHarvestQuality( int32 dryDays ) const
    {
        int32 quality = 0;
        for ( const CropQualityTier& tier : _listQualityTier )
        {
            if ( dryDays <= tier._maxDryDays )
                quality = MathUtil::max( quality, tier._quality );
        }
        return quality;
    }

    int32 CropCatalog::findSellPercent( int32 quality ) const
    {
        const CropQualityTier* const pTier = VectorUtil::findBy<&CropQualityTier::_quality>( _listQualityTier, quality );
        return pTier != nullptr ? pTier->_sellPercent : CropQualityTier{}._sellPercent;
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
        auto [rootParams, bRootRead] = root.readProperties<CropCatalogRootParams>( context, &XMLFields::isChildReadByCaller );
        if ( bRootRead == false )
            return XMLElementReadResult::makeFailed();
        _listKnownSeason                       = std::move( rootParams._listKnownSeason );
        _currency                              = rootParams._currency;
        using Element                          = XMLCatalogElement<CropCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&CropCatalog::loadCrop>( "Crop" ),
        };
        rebuildItemIndex(); // 작물이 없는 파일도 앞 읽기의 인덱스를 비운다. 읽는 작물은 `addCrop` 이 하나씩 더하며 인덱스를 맞춘다
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows.with( kArrElement ) );
    }

    bool CropCatalog::loadCrop( const XMLNode& node, ValidationContext& context )
    {
        auto [crop, bValid] = XMLFields::readProperties<CropDef>( node, context );
        // 자라는 계절은 반드시 적는다 — 적지 않은 작물을 봄 작물로 읽지 않는다.
        for ( const hashed_string& season : crop._listSeason )
        {
            if ( _listKnownSeason.empty() == false && VectorUtil::contains( _listKnownSeason, season ) == false )
            {
                context.addError( "CropCatalog.CropNamesUnknownSeason", "crop '%#' names an unknown season '%#'", crop._id.c_str(), season.c_str() );
                bValid = false;
            }
        }
        if ( bValid && crop._listSeason.empty() )
        {
            context.addError( "CropCatalog.CropGrowsNoSeason", "crop '%#' grows in no season", crop._id.c_str() );
            bValid = false;
        }
        if ( crop._regrowDays > crop._growthDays )
            context.addWarning( "CropCatalog.CropRegrowsSlowerFirst", "crop '%#' regrows slower (%#) than it first grows (%#)", crop._id.c_str(), crop._regrowDays, crop._growthDays );
        return bValid && GameDataXML::validateAdded( addCrop( crop ), context );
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

    /** @brief `CropCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Crops, CropCatalog, SW_KIT_API, CropCatalog::kAssetType.withLoader( AssetTypeLoader::of<CropCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "CropCatalog.cpp.gen.inl"
