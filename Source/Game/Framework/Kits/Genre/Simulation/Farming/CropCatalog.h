/**
 * @file CropCatalog.h
 * @brief 작물 정의를 담습니다. 씨앗, 수확물, 자라는 날 수, 다시 자람, 계절, 가격을 가지며 `*.crops.xml` 에서 읽습니다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <algorithm>

namespace sw
{
    class ItemCatalog;
    class XMLNode;

    /**
     * @brief 작물 한 종입니다.
     * @details 물을 준 날에만 하루씩 자란다. `_growthDays` 번 자라면 거둘 수 있고, `_regrowDays` 가 0 이 아니면 거둔 뒤에도 남아 그만큼 다시 자란다
     *          (토마토, 옥수수). 자라는 계절(`_listSeason`, 시계의 계절 이름) 밖으로 계절이 바뀌면 시든다.
     */
    REFLECT()
    struct CropDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Name = "seed", Required )
        hashed_string _seedItem{}; ///< 심을 때 쓰는 아이템
        PROPERTY( Name = "produce", Required )
        hashed_string _produceItem{}; ///< 거두면 받는 아이템
        PROPERTY( Name = "days", Min = 1 )
        int32 _growthDays{ 4 };
        PROPERTY( Name = "regrow", Min = 0 )
        int32 _regrowDays{ 0 }; ///< 0 이면 한 번 거두고 끝난다
        PROPERTY( Min = 0 )
        int32 _seedPrice{ 20 };
        PROPERTY( Min = 0 )
        int32 _sellPrice{ 60 };
        PROPERTY( Name = "harvest", Min = 1 )
        int32 _harvestCount{ 1 }; ///< 한 번에 받는 수
        PROPERTY()
        SRGBColor _color{ 0.3f, 0.7f, 0.3f, 1.0f }; ///< 다 자란 작물의 색(`color="r,g,b,a"`). 적지 않으면 초록이다

        PROPERTY( Name = "seasons", Required )
        vector<hashed_string> _listSeason{}; ///< 자라는 계절이다(`seasons`). 시계의 계절 이름이며 `WorldClockRules::_listSeason` 과 같다

        /** @brief @p season 에 자라면 true 를 반환합니다. */
        bool canGrowIn( const hashed_string& season ) const { return VectorUtil::contains( _listSeason, season ); }
    };

    /**
     * @brief 수확 품질 한 단계입니다(`<HarvestQuality quality="2" maxDryDays="0" sellPercent="150"/>`). 자라는 동안 물을 거른 날이 `_maxDryDays` 이하면 이 품질로 거둡니다.
     * @details 줄이 없으면 규칙이 꺼져 모두 보통(0)으로 거둔다. 스타듀 밸리는 비료와 농사 레벨로 굴리고 목장 이야기는 돌본 정도로 정한다.
     *          굴림은 시나리오가 단언할 수 없어 거른 날 수로 정했다.
     *          `sellPercent` 는 이 품질 묶음의 출하 값(판매가의 백분율)이다. 스타듀 밸리가 은 · 금 · 이리듐을 1.25 · 1.5 · 2 배로 사는 자리이고, 적지 않으면 100(품질이 값을 바꾸지 않는다)이다.
     */
    REFLECT()
    struct CropQualityTier
    {
        REFLECT_BODY();

        PROPERTY( Min = 1 )
        int32 _quality{ 1 };
        PROPERTY( Min = 0 )
        int32 _maxDryDays{ 0 };
        PROPERTY( Min = 100 )
        int32 _sellPercent{ 100 };
    };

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

    /**
     * @class CropCatalog
     * @brief `<CropCatalog currency="Gold" seasons="Spring,Summer,Fall,Winter"><Crop id="turnip" name="Turnip" seed="turnip_seed" produce="turnip" days="4" regrow="0" seasons="Spring,Fall"
     *        seedPrice="20" sellPrice="60" harvest="1" color="0.92,0.88,0.95,1"/></CropCatalog>` 를 읽습니다. 씨앗이나 수확물 아이템으로도 찾을 수 있습니다.
     * @details 루트의 `seasons` 는 작물이 적을 수 있는 계절 이름이다(적지 않으면 검사하지 않는다). 예전에는 읽기 전에 게임 코드가 알려 줬지만, 공유 캐시가 읽는 카탈로그는
     *          읽기 전에 손댈 쪽이 없으므로 그 목록도 데이터가 가진다.
     */
    class SW_KIT_API CropCatalog : public XMLCatalog<CropCatalog>
    {
        friend class XMLCatalog<CropCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다(`SW_ASSET_TYPE` 등록 줄과 팩 경로 `GamePackDataUtil::tryMakeTypePath` 가 이것을 쓴다). */
        static constexpr const utf8* kDataType = "crops";
        /** @brief 이 데이터 종류입니다(등록은 `CropCatalog.cpp` 의 공유 캐시 줄이 로더를 더한다). 접미사가 없어 타입 있는 참조 `AssetRef<CropCatalog>` 는 경로 규칙으로 가른다. */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makePackData( kDataType, {} );

        CropCatalog();

        const CropDef* findCrop( const hashed_string& cropID ) const { return _catalog.find( cropID ); }
        /** @brief 씨앗 아이템으로 작물을 찾습니다(해시 조회 한 번). */
        const CropDef* findCropBySeed( const hashed_string& seedItem ) const;
        /**
         * @brief 아이템 하나의 판매가를 반환합니다. 수확물은 `_sellPrice`, 씨앗은 `_seedPrice` 의 절반이며, 모르는 아이템은 0 입니다.
         */
        int32                  findSellPrice( const hashed_string& itemID ) const;
        const vector<CropDef>& getCrops() const { return _catalog.getAll(); }
        /** @brief 물을 @p dryDays 번 거른 작물의 수확 품질입니다. 맞는 단계 가운데 가장 높은 것이고, 단계가 없으면 0 입니다. */
        int32 findHarvestQuality( int32 dryDays ) const;
        /** @brief 품질 @p quality 묶음의 출하 값 백분율입니다(`<HarvestQuality sellPercent>`). 그 품질의 줄이 없으면 100 입니다. 정수라 정산이 정확하다. */
        int32 findSellPercent( int32 quality ) const;
        /** @brief 가격이 매겨진 통화입니다(루트 `currency`). 출하 정산 · 씨앗 값 · 시작 돈이 같은 통화를 쓴다. */
        const hashed_string& getCurrency() const { return _currency; }

        /** @brief 작물마다 씨앗과 수확물 아이템을 @p inoutItems 에 더합니다(이미 있으면 그대로 둡니다). 플레이어 가방(`Inventory`)이 겹침 수를 물을 때 씁니다. */
        void fillItemCatalog( ItemCatalog& inoutItems, int32 maxStack ) const;

    private:
        /** @brief 작물을 더하고 인덱스를 돌려줍니다. 빈 id · 겹친 id 는 더하지 않고 오류입니다(앞 작물을 지킨다). */
        [[nodiscard]] expected<int32> addCrop( const CropDef& crop );

    private:
        static constexpr const utf8* kXMLRootName = "CropCatalog"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        /** @brief `<Crop>` 하나를 스키마로 읽습니다. 오류면 넣지 않고 false 입니다(오류는 이름과 함께 남긴다). */
        [[nodiscard]] bool loadCrop( const XMLNode& node, ValidationContext& context );
        /** @brief 작물 @p cropIndex 의 씨앗과 수확물을 작물 index 로 가는 맵에 넣습니다(작물이 추가될 때 호출합니다). */
        void indexCrop( uint32 cropIndex );
        /** @brief 두 맵을 비우고 지금 작물 전부로 다시 만듭니다(읽기 시작 때 한 번). */
        void rebuildItemIndex();

    private:
        XMLCatalogFieldList<CropCatalog>     _elementRows{};
        GameCatalog<CropDef>                 _catalog;                                                                                 ///< 읽은 순서이며 가게 진열 순서이다
        unordered_map<hashed_string, uint32> _mapSeedIndex;                                                                            ///< 씨앗 아이템에서 index 로 가는 맵
        unordered_map<hashed_string, uint32> _mapProduceIndex;                                                                         ///< 수확물 아이템에서 index 로 가는 맵
        vector<hashed_string>                _listKnownSeason;                                                                         ///< 읽을 때 검사하는 계절 이름이다(루트 `seasons`, 비어 있으면 검사하지 않는다)
        hashed_string                        _currency;                                                                                ///< 루트 `currency`(`getCurrency`)
        vector<CropQualityTier>              _listQualityTier{ _elementRows.add<&CropCatalog::_listQualityTier>( "HarvestQuality" ) }; ///< `<HarvestQuality>` 줄. 비면 수확 품질 규칙이 꺼진다
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<CropCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, CropCatalog );
} // namespace sw
