/**
 * @file EstateCatalog.h
 * @brief 거점 경영 데이터(`*.estate.xml`) — 거점과 길, 일꾼과 음식, 무역품, 작업(연금 · 사냥 · 가공), 대화 상대와 화제입니다(검은사막 거점 · 일꾼 · 무역 · 지식 자리).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LifeSkillComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ItemDef;

    /** @brief 거점 하나입니다. 기여도를 들여 이으면 일꾼을 보낼 수 있습니다. `town` 이 자기 id 인 거점이 마을(창고 · 시장)입니다. */
    REFLECT()
    struct EstateNodeDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _town{};
        PROPERTY( Min = 0 )
        int32 _cost{ 0 }; ///< 드는 기여도. 끊으면 돌려받는다
        PROPERTY()
        float32 _x{ 0.0f }; ///< 지도 위치(km)
        PROPERTY()
        float32 _y{ 0.0f };
        PROPERTY()
        CatalogKey<ItemDef> _product{}; ///< 일꾼 산출물. 비면 일꾼을 보내지 않는다
        PROPERTY( Min = 1 )
        int32 _amount{ 1 };
        PROPERTY( Min = 1 )
        int32 _jobHours{ 1 }; ///< 빠르기 1 일꾼의 작업 한 번(게임 시간)
        PROPERTY()
        hashed_string _knowledge{}; ///< 이으면 얻는 화제. 비면 없다
    };

    /** @brief 두 거점 사이 길입니다. 이은 거점과 길로 맞닿은 거점만 새로 이을 수 있습니다. */
    REFLECT()
    struct EstateLinkDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _from{};
        PROPERTY( Required )
        hashed_string _to{};
    };

    /** @brief 부릴 수 있는 일꾼입니다. 작업 한 번마다 기운이 1 줄고 0 이면 음식을 먹을 때까지 쉽니다. */
    REFLECT()
    struct EstateWorkerDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0 )
        int32 _hire{ 0 };
        PROPERTY( Min = 0.1 )
        float32 _speed{ 1.0f };
        PROPERTY( Min = 1 )
        int32 _stamina{ 1 };
        PROPERTY()
        hashed_string _person{}; ///< 이 상대의 친밀도가 `affinity` 이상이어야 고용된다. 비면 조건이 없다
        PROPERTY( Min = 0 )
        int32 _affinity{ 0 };
    };

    /** @brief 일꾼 음식 한 줄입니다(검은사막 맥주). */
    REFLECT()
    struct EstateFoodDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<ItemDef> _item{};
        PROPERTY( Min = 1 )
        int32 _stamina{ 1 };
    };

    /** @brief 무역품 한 줄입니다. 생산지에서 먼 마을에 팔수록 비싸고, 같은 마을에 쏟아 내면 값이 떨어졌다가 게임 시간이 지나면 돌아옵니다. */
    REFLECT()
    struct EstateGoodDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<ItemDef> _item{};
        PROPERTY( Required )
        hashed_string _origin{};
        PROPERTY( Min = 1 )
        int32 _price{ 1 };
        PROPERTY( Min = 0.0 )
        float32 _perKm{ 0.0f }; ///< 1 km 마다 더 받는 비율
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _drop{ 0.0f }; ///< 하나 팔 때마다 떨어지는 비율
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _recovery{ 0.0f }; ///< 게임 시간마다 돌아오는 비율
    };

    /** @brief `<Job>` 의 속성입니다(재료 · 결과는 자식 `<In>` · `<Out>`). */
    REFLECT()
    struct EstateJobParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        LifeSkillType _skill{ LifeSkillType::Processing };
        PROPERTY( Min = 0 )
        int32 _energy{ 0 };
        PROPERTY( Min = 0 )
        int32 _xp{ 0 };
    };

    /** @brief 플레이어가 직접 하는 작업 하나(연금 · 사냥 · 가공)입니다. 생산 기운을 쓰고 생활 경험치를 얻습니다. */
    struct EstateJobDef
    {
        EstateJobParams _params{};
        ItemStackList   _inputs{};
        ItemStackList   _outputs{};
    };

    /** @brief 대화에 꺼내는 화제(지식)입니다. */
    REFLECT()
    struct EstateTopicDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _group{}; ///< 같은 묶음을 이어 꺼내면 연속 보너스
        PROPERTY( Min = 0 )
        int32 _interest{ 0 };
        PROPERTY( Min = 0 )
        int32 _affinity{ 0 };
    };

    /** @brief 대화 상대입니다. 흥미가 `need` 에 닿은 뒤(그 화제 포함)의 호감이 친밀도로 쌓입니다. */
    REFLECT()
    struct EstatePersonDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 1 )
        int32 _turns{ 3 };
        PROPERTY( Min = 0 )
        int32 _need{ 0 };
        PROPERTY( Min = 0 )
        int32 _energy{ 0 };
        PROPERTY( Min = 0 )
        int32 _combo{ 0 };
        PROPERTY()
        hashed_string _knowledge{}; ///< 처음 말을 걸면 얻는 화제. 비면 없다
    };

    /** @brief 루트 속성입니다. */
    REFLECT()
    struct EstateRootDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _currency{}; ///< 품삯을 내고 판 값을 받는 통화
        PROPERTY( Min = 0 )
        int32 _contribution{ 0 }; ///< 거점에 나눠 쓰는 기여도
        PROPERTY( Min = 0.1 )
        float32 _transportSpeed{ 1.0f }; ///< 운송 빠르기(km / 게임 시간)
        PROPERTY()
        hashed_string _trader{}; ///< 무역 상대. 친밀도가 파는 값을 올린다
        PROPERTY( Min = 0.0 )
        float32 _affinityBonus{ 0.0f }; ///< 친밀도 1 마다 파는 값에 더하는 비율
        PROPERTY( Min = 0.0 )
        float32 _tradeBonus{ 0.0f }; ///< 무역 생활 산출 보너스 1 마다 파는 값에 더하는 비율
        PROPERTY( Min = 0 )
        int32 _tradeXP{ 0 }; ///< 하나 팔 때마다 무역 경험치
    };

    /** @brief `*.estate.xml` 입니다. */
    class SW_KIT_API EstateCatalog : public XMLCatalog<EstateCatalog>
    {
        friend class XMLCatalog<EstateCatalog>;

    public:
        EstateCatalog();

        static constexpr const utf8*   kDataType  = "estate";
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makePackData( kDataType, {} );

        const EstateRootDef&           getRoot() const { return _rootDef; }
        const EstateNodeDef*           findNode( const hashed_string& id ) const { return _nodeCatalog.find( id ); }
        const vector<EstateNodeDef>&   getNodes() const { return _nodeCatalog.getAll(); }
        const vector<EstateLinkDef>&   getLinks() const { return _listLink; }
        const EstateWorkerDef*         findWorker( const hashed_string& id ) const { return _workerCatalog.find( id ); }
        const vector<EstateWorkerDef>& getWorkers() const { return _workerCatalog.getAll(); }
        const vector<EstateFoodDef>&   getFoods() const { return _listFood; }
        const vector<EstateGoodDef>&   getGoods() const { return _listGood; }
        const EstateGoodDef*           findGood( const hashed_string& itemID ) const;
        const EstateJobDef*            findJob( const hashed_string& id ) const;
        const vector<EstateJobDef>&    getJobs() const { return _listJob; }
        const EstateTopicDef*          findTopic( const hashed_string& id ) const { return _topicCatalog.find( id ); }
        const EstatePersonDef*         findPerson( const hashed_string& id ) const { return _personCatalog.find( id ); }
        const vector<EstatePersonDef>& getPeople() const { return _personCatalog.getAll(); }
        /** @brief 두 거점 사이 직선거리(km)입니다. 하나라도 모르면 0 입니다. */
        float32 computeDistance( const hashed_string& from, const hashed_string& to ) const;

    private:
        static constexpr const utf8* kXMLRootName = "EstateCatalog";
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadJob( const XMLNode& node, ValidationContext& context );

    private:
        XMLCatalogFieldList<EstateCatalog> _elementRows{};
        GameCatalog<EstateNodeDef>         _nodeCatalog{ _elementRows.add<&EstateCatalog::_nodeCatalog>( "Node" ) };
        GameCatalog<EstateWorkerDef>       _workerCatalog{ _elementRows.add<&EstateCatalog::_workerCatalog>( "Worker" ) };
        GameCatalog<EstateTopicDef>        _topicCatalog{ _elementRows.add<&EstateCatalog::_topicCatalog>( "Topic" ) };
        GameCatalog<EstatePersonDef>       _personCatalog{ _elementRows.add<&EstateCatalog::_personCatalog>( "Person" ) };
        vector<EstateLinkDef>              _listLink{ _elementRows.add<&EstateCatalog::_listLink>( "Link" ) };
        vector<EstateFoodDef>              _listFood{ _elementRows.add<&EstateCatalog::_listFood>( "Food" ) };
        vector<EstateGoodDef>              _listGood{ _elementRows.add<&EstateCatalog::_listGood>( "Good" ) };
        vector<EstateJobDef>               _listJob;
        EstateRootDef                      _rootDef;
    };

    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, EstateCatalog );
} // namespace sw
