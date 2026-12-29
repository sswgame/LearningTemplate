/**
 * @file FarmLifeCatalog.h
 * @brief 밭 밖의 일(채집 · 낚시 · 광산 · 목축 · 마을 복구 · 가판대 · 가족 · 과수 · 편지 · 축제) 데이터 `*.farmlife.xml` 입니다.
 * @details 아이템은 `ItemCatalog`(`*.items.xml`), 가공 장치의 조리법은 `RecipeCatalog`, 호감도는 `ReputationCatalog` 가 갖는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ItemDef;
    class XMLNode;

    /** @brief 채집 지점에 나는 것 한 줄입니다. 계절이 비면 어느 계절이든 납니다. */
    REFLECT()
    struct FarmForageDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _season{};
        PROPERTY( Required )
        CatalogKey<ItemDef> _item{};
        PROPERTY( Min = 0.0 )
        float32 _weight{ 1.0f };
    };

    /** @brief 낚이는 물고기 한 줄입니다. 시각은 [`_fromHour`, `_toHour`) 입니다. */
    REFLECT()
    struct FarmFishDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<ItemDef> _item{};
        PROPERTY()
        hashed_string _season{};
        PROPERTY( Min = 0, Max = 24 )
        int32 _fromHour{ 0 };
        PROPERTY( Min = 0, Max = 24 )
        int32 _toHour{ 24 };
        PROPERTY( Name = "rainOnly" )
        bool _bRainOnly{ false };
        PROPERTY( Min = 0.0 )
        float32 _weight{ 1.0f };
    };

    /** @brief 광석 한 줄입니다. `_minFloor` 층부터 나옵니다. */
    REFLECT()
    struct FarmOreDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<ItemDef> _item{};
        PROPERTY( Min = 1 )
        int32 _minFloor{ 1 };
        PROPERTY( Min = 0.0 )
        float32 _weight{ 1.0f };
    };

    /** @brief 층 광산의 규칙입니다. */
    REFLECT()
    struct FarmMineDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 1 )
        int32 _floors{ 20 };
        PROPERTY( Min = 1 )
        int32 _elevatorEvery{ 5 }; ///< 이 층수마다 승강기가 서서, 다시 들어갈 때 그 층에서 시작한다
        PROPERTY( Min = 1 )
        int32 _rocksPerFloor{ 6 }; ///< 이 가운데 하나 밑에 내려가는 사다리가 있다
        PROPERTY( Min = 0 )
        int32 _stamina{ 3 }; ///< 바위 하나를 깨는 스태미나
    };

    /** @brief 가축 한 종류입니다. id 는 호감도 세력 id 이기도 하다(쓰다듬기 · 먹이가 그 세력의 행동). */
    REFLECT()
    struct FarmAnimalDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        CatalogKey<ItemDef> _feed{};
        PROPERTY( Required )
        CatalogKey<ItemDef> _product{};
        PROPERTY( Required )
        CatalogKey<ItemDef> _largeProduct{};
        PROPERTY( Min = 1 )
        int32 _produceDays{ 1 }; ///< 먹인 날이 이만큼 쌓이면 산물이 나온다
        PROPERTY( Min = 0 )
        int32 _largeAffinity{ 100 }; ///< 호감도가 이 값 이상이면 큰 산물
    };

    /** @brief 재료를 모아 지역을 여는 마을 복구 사업입니다. 다 모이면 `_flag` 를 켭니다. */
    REFLECT()
    struct FarmProjectDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        FlagName      _flag{};
        ItemStackList _needs{}; ///< `<Need item="wood" count="3"/>`
    };

    /** @brief 가판대에서 파는 것 한 줄입니다. */
    REFLECT()
    struct FarmStockDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<ItemDef> _item{};
        PROPERTY( Min = 0 )
        int32 _price{ 0 };
    };

    /** @brief 먹으면 기력이 차는 음식 한 줄입니다. */
    REFLECT()
    struct FarmFoodDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<ItemDef> _item{};
        PROPERTY( Min = 1 )
        int32 _stamina{ 1 };
    };

    /** @brief 연애 · 결혼 · 가족 규칙입니다. 호감도 값은 `ReputationCatalog` 의 그 주민 값입니다. */
    REFLECT()
    struct FarmFamilyDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<ItemDef> _bouquet{};
        PROPERTY( Required )
        CatalogKey<ItemDef> _ring{};
        PROPERTY( Min = 0 )
        int32 _datingAffinity{ 10 };
        PROPERTY( Min = 0 )
        int32 _marriageAffinity{ 20 };
        PROPERTY( Min = 1 )
        int32 _childDays{ 14 }; ///< 결혼하고 이만큼 지나면 아이가 태어난다
        PROPERTY( Min = 0 )
        int32 _spouseWaterCount{ 6 }; ///< 배우자가 아침마다 물을 주는 칸 수
    };

    /**
     * @brief 과수 한 종입니다(`<OrchardTree>`). 묘목(`_seed`)을 과수 자리에 심으면 `_growthDays` 뒤부터 제철마다 열매(`_produce`)가 하루 하나씩 열리고 `_maxProduce` 개까지 달려 있습니다.
     * @details 다 자란 뒤 `_qualityDays` 가 지날 때마다 열매 품질이 1 씩 `_maxQuality` 까지 오른다(스타듀 밸리의 과수는 해마다 한 등급 오른다). 0 이면 오르지 않는다.
     */
    REFLECT()
    struct FarmOrchardTreeDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        CatalogKey<ItemDef> _seed{};
        PROPERTY( Required )
        CatalogKey<ItemDef> _produce{};
        PROPERTY()
        hashed_string _season{}; ///< 비면 어느 계절이든 열린다
        PROPERTY( Min = 1 )
        int32 _growthDays{ 7 };
        PROPERTY( Min = 1 )
        int32 _maxProduce{ 3 };
        PROPERTY( Min = 0 )
        int32 _qualityDays{ 0 };
        PROPERTY( Min = 0 )
        int32 _maxQuality{ 0 };
    };

    /** @brief 편지 한 통입니다. `_flag` 가 서면 편지함에 와 있고(며칠 뒤에 세우는 것은 씬의 `DelayedResultComponent`), 읽으면 동봉한 것을 받습니다. */
    REFLECT()
    struct FarmLetterDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        FlagName _flag{};
        PROPERTY( Required )
        CatalogKey<ItemDef> _item{};
        PROPERTY( Min = 1 )
        int32 _count{ 1 };
        PROPERTY( Min = 0 )
        int32 _quality{ 0 };
    };

    /** @brief 축제 품평회입니다(`<Fair>`). id 는 품평회 단의 지점 id 다. 그 계절 그 날(1 부터) [`_fromHour`, `_toHour`) 에 손에 든 것을 내고, 품질이 `_minQuality` 이상이면 `_flag` 가 서고 상품(`_reward`)을 받습니다. */
    REFLECT()
    struct FarmFairDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _season{};
        PROPERTY( Min = 1 )
        int32 _dayOfSeason{ 1 };
        PROPERTY( Min = 0, Max = 24 )
        int32 _fromHour{ 0 };
        PROPERTY( Min = 0, Max = 24 )
        int32 _toHour{ 24 };
        PROPERTY( Min = 0 )
        int32 _minQuality{ 1 };
        PROPERTY( Required )
        FlagName _flag{};
        PROPERTY( Required )
        CatalogKey<ItemDef> _reward{};
        PROPERTY( Min = 1 )
        int32 _rewardCount{ 1 };

        bool isOpen( const hashed_string& season, int32 dayOfSeason, int32 hour ) const
        {
            const bool bDay = _season == season && _dayOfSeason == dayOfSeason;
            return bDay && _fromHour <= hour && hour < _toHour;
        }
    };

    /** @brief `*.farmlife.xml` 입니다. */
    class SW_KIT_API FarmLifeCatalog : public XMLCatalog<FarmLifeCatalog>
    {
        friend class XMLCatalog<FarmLifeCatalog>;

    public:
        FarmLifeCatalog();

        static constexpr const utf8*   kDataType  = "farmlife";
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makePackData( kDataType, {} );

        const vector<FarmForageDef>&      getForages() const { return _listForage; }
        const vector<FarmFishDef>&        getFishes() const { return _listFish; }
        const vector<FarmOreDef>&         getOres() const { return _listOre; }
        const vector<FarmStockDef>&       getStocks() const { return _listStock; }
        const vector<FarmFoodDef>&        getFoods() const { return _listFood; }
        const vector<FarmAnimalDef>&      getAnimals() const { return _animalCatalog.getAll(); }
        const FarmAnimalDef*              findAnimal( const hashed_string& animalID ) const { return _animalCatalog.find( animalID ); }
        const FarmProjectDef*             findProject( const hashed_string& projectID ) const { return _projectCatalog.find( projectID ); }
        const vector<FarmProjectDef>&     getProjects() const { return _projectCatalog.getAll(); }
        const FarmMineDef&                getMine() const { return _mine; }
        const FarmFamilyDef&              getFamily() const { return _family; }
        const vector<FarmOrchardTreeDef>& getOrchardTrees() const { return _orchardTreeCatalog.getAll(); }
        const FarmOrchardTreeDef*         findOrchardTree( const hashed_string& treeID ) const { return _orchardTreeCatalog.find( treeID ); }
        const vector<FarmLetterDef>&      getLetters() const { return _letterCatalog.getAll(); }
        const FarmFairDef*                findFair( const hashed_string& fairID ) const { return _fairCatalog.find( fairID ); }

    private:
        static constexpr const utf8* kXMLRootName = "FarmLifeCatalog";
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadMine( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadFamily( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadProject( const XMLNode& node, ValidationContext& context );

    private:
        XMLCatalogFieldList<FarmLifeCatalog> _elementRows{};
        vector<FarmForageDef>                _listForage{ _elementRows.add<&FarmLifeCatalog::_listForage>( "Forage" ) };
        vector<FarmFishDef>                  _listFish{ _elementRows.add<&FarmLifeCatalog::_listFish>( "Fish" ) };
        vector<FarmOreDef>                   _listOre{ _elementRows.add<&FarmLifeCatalog::_listOre>( "Ore" ) };
        vector<FarmStockDef>                 _listStock{ _elementRows.add<&FarmLifeCatalog::_listStock>( "Stock" ) };
        vector<FarmFoodDef>                  _listFood{ _elementRows.add<&FarmLifeCatalog::_listFood>( "Food" ) };
        GameCatalog<FarmAnimalDef>           _animalCatalog{ _elementRows.add<&FarmLifeCatalog::_animalCatalog>( "Animal" ) };
        GameCatalog<FarmProjectDef>          _projectCatalog;
        FarmMineDef                          _mine;
        FarmFamilyDef                        _family;
        GameCatalog<FarmOrchardTreeDef>      _orchardTreeCatalog{ _elementRows.add<&FarmLifeCatalog::_orchardTreeCatalog>( "OrchardTree" ) };
        GameCatalog<FarmLetterDef>           _letterCatalog{ _elementRows.add<&FarmLifeCatalog::_letterCatalog>( "Letter" ) }; ///< 적은 순서가 읽는 순서다
        GameCatalog<FarmFairDef>             _fairCatalog{ _elementRows.add<&FarmLifeCatalog::_fairCatalog>( "Fair" ) };
    };

    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, FarmLifeCatalog );
} // namespace sw
