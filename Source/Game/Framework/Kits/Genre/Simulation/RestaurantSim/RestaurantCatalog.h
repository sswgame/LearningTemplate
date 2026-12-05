/**
 * @file RestaurantCatalog.h
 * @brief 식당 정의를 담습니다. 메뉴(기반 `RecipeDef` 를 가리키는 요리, 분류, 기본 가격, 숙련도별 품질), 재료 유통 기한, 손님 성향, 시간대별 도착, 날씨 배율, 영업 시간을 정의합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/Reference/CatalogKey.h"
#include "Engine/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/LevelProgress.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;
    struct RecipeDef;

    /**
     * @brief 메뉴의 요리 하나입니다. 재료, 조리 시간, 조리 스테이션, 필요한 레벨은 기반 레시피(`RecipeCatalog`)에서 봅니다.
     * @details 품질은 만든 요리사 레벨이 `_listQualityLevel` 의 임계값을 몇 개 넘었는지로 정한다(최소 1이며, "1,3,5" 이면 레벨 1 은 별 1개, 3 은 별 2개, 5 는 별 3개).
     */
    REFLECT()
    struct SW_KIT_API DishDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Name = "recipe", Required )
        CatalogKey<RecipeDef> _recipeID{};
        PROPERTY()
        hashed_string _category{}; ///< "Noodle", "Grill", "Dessert" 같은 분류이다(손님 선호와 맞춘다)
        PROPERTY( Name = "price", Min = 1 )
        int32 _basePrice{ 10 };

        PROPERTY( Name = "quality", Min = 1 )
        vector<int32> _listQualityLevel{}; ///< 품질 단계의 요리사 레벨 임계값이다(낮은 것부터, `quality` 를 손으로 읽는다)

        /** @brief 레벨 @p cookLevel 의 요리사가 만든 품질(1..최대)을 반환합니다. */
        int32 computeQuality( int32 cookLevel ) const;
        int32 getMaxQuality() const { return _listQualityLevel.empty() ? 1 : static_cast<int32>( _listQualityLevel.size() ); }
    };
} // namespace sw

namespace sw
{
    /** @brief 식당 재료의 아이템 조각입니다(`<Item id="harbor_fish"><RestaurantIngredient shelfLife="1"/></Item>`, 공통 `ItemCatalog`). 조각이 없는 아이템은 상하지 않습니다. */
    REFLECT()
    struct RestaurantIngredientFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "RestaurantIngredient";

        PROPERTY( Min = 0 )
        int32 _shelfLife{ 0 }; ///< 날 수이다(0 이면 상하지 않는다)
    };
} // namespace sw

namespace sw
{
    /** @brief 손님 성향 하나입니다. */
    REFLECT()
    struct CustomerTypeDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0.0 )
        float32 _weight{ 1.0f }; ///< 손님이 올 때 이 성향일 가중치
        PROPERTY( Min = 1.0 )
        float32 _patience{ 30.0f }; ///< 자리나 요리를 기다리는 시간(분)
        PROPERTY( Min = 0.0 )
        float32 _budget{ 1.2f }; ///< 지불 의사이다. 가격 / 기본 가격이 이 값보다 크면 시키지 않는다
        PROPERTY( Min = 0.0 )
        float32 _tipRate{ 0.1f }; ///< 품질이 최고이고 기다림이 0 일 때 가격에 대한 팁 비율
        PROPERTY( Name = "eat", Min = 0.0 )
        float32 _eatMinutes{ 15.0f };

        PROPERTY( Name = "categories" )
        vector<hashed_string> _listCategory{}; ///< 좋아하는 분류이다(고를 때 `_preferredWeight` 배로 반영한다)
    };
} // namespace sw

namespace sw
{
    /** @brief 날씨 하나의 손님 배율입니다. */
    REFLECT()
    struct RestaurantWeatherDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "arrival", Required, Min = 0.0 )
        float32 _arrivalScale{ 1.0f };
    };
} // namespace sw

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
} // namespace sw

namespace sw
{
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
} // namespace sw

namespace sw
{
    /**
     * @class RestaurantCatalog
     * @brief 식당 카탈로그의 XML 형식입니다.
     * @code
     *     <RestaurantCatalog open="11" close="21" window="10">
     *       <Dish id="ramen" name="Ramen" recipe="ramen" category="Noodle" price="40" quality="1,3,5"/>
     *       <Customer id="student" weight="3" categories="Noodle" patience="30" budget="1.2" tipRate="0.1" eat="15"/>
     *       <Arrival hour="11" rate="6"/>
     *       <Weather id="rain" arrival="0.5"/>
     *       <ExperienceCurve base="60" exponent="1.2" maxLevel="10"/>
     *     </RestaurantCatalog>
     * @endcode
     * @details 재료의 유통 기한은 공통 아이템 카탈로그의 `RestaurantIngredient` 조각이다. `Arrival` 은 그 시각의 시간당 손님 수이다(적지 않은 시각은 0). `ExperienceCurve` 는 직원의 경험치 곡선이다(적지 않으면 직원이 자라지 않는다). `window` 는 별점 이동 평균에 쓰는 손님 수이다.
     */
    class SW_KIT_API RestaurantCatalog : public XMLCatalog<RestaurantCatalog>
    {
        friend class XMLCatalog<RestaurantCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `data/restaurant.xml` 을 게임 범위에 건다(`GameFeatureScope::registerCatalog`). */
        static constexpr const utf8* kDataKind = "RestaurantCatalog";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<RestaurantCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".restaurant.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `RestaurantCatalog.cpp` 의 줄이 로더를 더한다). 팩의 `data/restaurant.xml` 은 경로 규칙으로 가른다. */
        static constexpr AssetTypeDef kAssetType =
            AssetTypeDef{ kDataKind, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPathRule( AssetPathRule::game( "/data/restaurant.xml" ) );

        static constexpr int32 kHoursPerDay = 24;

        RestaurantCatalog();

        [[nodiscard]] expected<int32> addDish( const DishDef& dish ) { return _dishCatalog.tryAdd( dish ); }
        [[nodiscard]] expected<int32> addCustomerType( const CustomerTypeDef& customerType ) { return _customerCatalog.tryAdd( customerType ); }

        const DishDef*                 findDish( const hashed_string& id ) const { return _dishCatalog.find( id ); }
        const CustomerTypeDef*         findCustomerType( const hashed_string& id ) const { return _customerCatalog.find( id ); }
        const vector<DishDef>&         getDishes() const { return _dishCatalog.getAll(); }
        const vector<CustomerTypeDef>& getCustomerTypes() const { return _customerCatalog.getAll(); }
        /** @brief 그 시각의 시간당 손님 수를 반환합니다. */
        float32 getArrivalRate( int32 hour ) const;
        /** @brief 그 날씨의 손님 배율을 반환합니다(모르는 날씨는 1). */
        float32 findWeatherScale( const hashed_string& weatherID ) const;
        int32   getOpenHour() const { return _openHour; }
        int32   getCloseHour() const { return _closeHour; }
        int32   getRatingWindow() const { return _ratingWindow; }
        /** @brief 직원의 경험치 곡선입니다. 적지 않은 식당이면 nullptr 입니다. */
        const ExperienceCurve* findStaffCurve() const { return _staffCurve.has_value() ? &*_staffCurve : nullptr; }

    private:
        static constexpr const utf8* kXMLRootName = "RestaurantCatalog"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadArrival( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadStaffCurve( const XMLNode& node, ValidationContext& context );
        /** @brief `<Dish>` 하나를 스키마로 읽습니다. 오류면 넣지 않고 false 입니다(오류는 이름과 함께 남긴다). */
        [[nodiscard]] bool loadDish( const XMLNode& node, ValidationContext& context );
        /** @brief `<Customer>` 하나를 스키마로 읽습니다. 오류면 넣지 않고 false 입니다. */
        [[nodiscard]] bool loadCustomer( const XMLNode& node, ValidationContext& context );

    private:
        GameCatalog<DishDef>              _dishCatalog;
        GameCatalog<CustomerTypeDef>      _customerCatalog;
        GameCatalog<RestaurantWeatherDef> _weatherCatalog;
        optional<ExperienceCurve>         _staffCurve;
        float32                           _arrArrivalRate[kHoursPerDay];
        int32                             _openHour;
        int32                             _closeHour;
        int32                             _ratingWindow;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<RestaurantCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, RestaurantCatalog );
} // namespace sw
