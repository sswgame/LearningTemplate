#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Restaurant/RestaurantCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

namespace sw
{
    /** @brief `<Arrival>` 한 줄의 스키마입니다. 그 시각의 시간당 손님 수입니다. */
    REFLECT()
    struct RestaurantArrivalDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0, Max = 23 )
        int32 _hour{ 0 };
        PROPERTY( Required, Min = 0.0 )
        float32 _rate{ 0.0f };
    };

    /** @brief `<RestaurantCatalog>` 루트 속성의 스키마입니다. 닫는 시각은 여는 시각보다 늦어야 합니다(읽는 쪽이 확인한다). */
    REFLECT()
    struct RestaurantCatalogRootDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "open", Min = 0, Max = 23 )
        int32 _openHour{ 11 };
        PROPERTY( Name = "close", Min = 1, Max = 24 )
        int32 _closeHour{ 21 };
        PROPERTY( Name = "window", Min = 1 )
        int32 _ratingWindow{ 10 }; ///< 별점 이동 평균에 쓰는 손님 수
    };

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
        auto [rootDef, bRootDefRead] = root.readProperties<RestaurantCatalogRootDef>( context, &XMLFields::isChildReadByCaller );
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
            Element::of<&RestaurantCatalog::loadStaffCurve>( "ExperienceCurve" ).uncounted(),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows.with( kArrElement ) );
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
        return bValid && GameDataXML::validateAdded( _dishCatalog.tryAdd( dish ), context );
    }

    bool RestaurantCatalog::loadCustomer( const XMLNode& node, ValidationContext& context )
    {
        auto [customerType, bValid] = XMLFields::readProperties<CustomerTypeDef>( node, context );
        return bValid && GameDataXML::validateAdded( _customerCatalog.tryAdd( customerType ), context );
    }

    SW_STATIC_REGISTRATION( ItemFragmentRegistration, RestaurantIngredient, ItemFragmentRegistration::of<RestaurantIngredientFragment>() );

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<RestaurantCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( RestaurantCatalog, RestaurantCatalog, SW_KIT_API, RestaurantCatalog::kAssetType.withLoader( AssetTypeLoader::of<RestaurantCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "RestaurantCatalog.cpp.gen.inl"
