#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/RestaurantSim/RestaurantCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"

namespace sw
{
    int32 DishDef::computeQuality( int32 cookLevel ) const
    {
        int32 quality = 0;
        for ( const int32 threshold : _listQualityLevel )
        {
            if ( cookLevel >= threshold )
                ++quality;
        }
        return MathUtil::max( 1, quality );
    }

    RestaurantCatalog::RestaurantCatalog()
        : _dishCatalog{}
        , _customerCatalog{}
        , _weatherCatalog{}
        , _staffCurve{}
        , _arrArrivalRate{}
        , _openHour{ RestaurantCatalogRootDef{}._openHour }
        , _closeHour{ RestaurantCatalogRootDef{}._closeHour }
        , _ratingWindow{ RestaurantCatalogRootDef{}._ratingWindow }
    {
    }

    float32 RestaurantCatalog::getArrivalRate( int32 hour ) const
    {
        if ( hour < 0 || hour >= kHoursPerDay )
            return 0.0f;
        return _arrArrivalRate[hour];
    }

    float32 RestaurantCatalog::findWeatherScale( const hashed_string& weatherID ) const
    {
        const RestaurantWeatherDef* pWeather = _weatherCatalog.find( weatherID );
        return pWeather != nullptr ? pWeather->_arrivalScale : 1.0f;
    }

    XMLElementReadResult RestaurantCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        auto [rootDef, bRootDefRead] = root.readProperties<RestaurantCatalogRootDef>( context );
        if ( bRootDefRead == false )
            return XMLElementReadResult::makeFailed();
        if ( rootDef._closeHour <= rootDef._openHour )
        {
            context.addError( "RestaurantCatalog.CloseMustLaterOpen", "close=\"%#\" must be later than open=\"%#\"", rootDef._closeHour, rootDef._openHour );
            return XMLElementReadResult::makeFailed();
        }
        _openHour     = rootDef._openHour;
        _closeHour    = rootDef._closeHour;
        _ratingWindow = rootDef._ratingWindow;

        using Element                          = XMLCatalogElement<RestaurantCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&RestaurantCatalog::loadDish>( "Dish" ),
            Element::of<&RestaurantCatalog::loadCustomer>( "Customer" ),
            Element::of<&RestaurantCatalog::loadArrival>( "Arrival" ).uncounted(),
            Element::of<&RestaurantCatalog::_weatherCatalog>( "Weather" ).uncounted(),
            Element::of<&RestaurantCatalog::loadStaffCurve>( "ExperienceCurve" ).uncounted(),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool RestaurantCatalog::loadArrival( const XMLNode& node, ValidationContext& context )
    {
        auto [arrival, bArrivalRead] = XMLFields::readProperties<RestaurantArrivalDef>( node, context );
        if ( bArrivalRead == false )
            return false;
        _arrArrivalRate[arrival._hour] = arrival._rate;
        return true;
    }

    bool RestaurantCatalog::loadStaffCurve( const XMLNode& node, ValidationContext& context )
    {
        ExperienceCurve curve;
        if ( curve.load( node, context ) == false )
            return false;
        _staffCurve = curve;
        return true;
    }

    bool RestaurantCatalog::loadDish( const XMLNode& node, ValidationContext& context )
    {
        auto [dish, bValid] = XMLFields::readProperties<DishDef>( node, context );
        VectorUtil::sort( dish._listQualityLevel );
        return bValid && GameDataXML::isAdded( _dishCatalog.tryAdd( dish ), context );
    }

    bool RestaurantCatalog::loadCustomer( const XMLNode& node, ValidationContext& context )
    {
        auto [customerType, bValid] = XMLFields::readProperties<CustomerTypeDef>( node, context );
        return bValid && GameDataXML::isAdded( _customerCatalog.tryAdd( customerType ), context );
    }
} // namespace sw

namespace sw
{
    SW_ITEM_FRAGMENT( RestaurantIngredient, RestaurantIngredientFragment );

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<RestaurantCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( RestaurantCatalog, RestaurantCatalog, SW_KIT_API, RestaurantCatalog::kAssetType.withLoader( AssetTypeLoader::of<RestaurantCatalog>( MemoryTag::Game ) ) );
} // namespace sw
