/**
 * @file CreatureLifeCatalog.h
 * @brief 생물 생활 정의를 담습니다. 서식지 레시피(셀 패턴), 생물 종(좋아하는 서식지, 음식, 선물, 시간대, 날씨, 능력, 부탁), 능력(셀 변환 규칙), 마을 매력도 단계를 정의합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCondition.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    /** @brief 서식지 패턴의 셀 하나입니다. */
    struct HabitatCell
    {
        hashed_string _object{};         ///< 있어야 하는 오브젝트이다(비어 있으면 빈 셀이어야 한다)
        uint8         _bAny{ SW_FALSE }; ///< 무엇이든 된다(`.`). 셀을 차지하지 않는다
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 서식지 레시피 하나입니다. 격자 위 오브젝트의 조합이며, 90° 회전한 모양도 같은 서식지입니다.
     * @details 패턴은 `_topology` 크기의 행 우선 배열이다. 서식지는 "무엇이든 되는 셀" 이 아닌 셀을 차지한다(한 셀은 한 서식지에만 속한다).
     */
    REFLECT()
    struct SW_KIT_API HabitatDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Min = 1 )
        int32 _capacity{ 1 }; ///< 이 서식지 하나에 머무는 생물 수

        vector<HabitatCell> _listCell{}; ///< 행 우선 배열이다(셀 번호는 `_topology`). `<Key>` · `<Row>` 자식에서 읽는다
        GridTopology        _topology{}; ///< 패턴의 너비와 높이

        const HabitatCell& getCell( int32 x, int32 y ) const { return _listCell[static_cast<size_t>( _topology.toIndex( x, y ) )]; }
        /** @brief 차지하는 셀 수를 반환합니다(무엇이든 되는 셀은 제외합니다). 큰 서식지를 먼저 맞춥니다. */
        int32 countClaimedCells() const;
    };
} // namespace sw

namespace sw
{
    /** @brief 능력의 셀 변환 규칙 하나입니다. `_from` 이 놓인 셀을 `_to` 로 바꾸고 `_yieldItem` 을 줍니다. */
    REFLECT()
    struct CreatureTileRule
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _from{}; ///< 비어 있으면 빈 셀이다(데이터는 `empty` 로 적는다)
        PROPERTY( Required )
        hashed_string _to{}; ///< 비어 있으면 비운다(데이터는 `empty` 로 적는다)
        PROPERTY( Name = "yield" )
        hashed_string _yieldItem{}; ///< 바꾸며 얻는 아이템이다(바위에서 돌)
        PROPERTY( Name = "count", Min = 1 )
        int32 _yieldCount{ 1 };
    };
} // namespace sw

namespace sw
{
    /** @brief 생물 능력 하나입니다(나무 심기, 물 만들기, 바위 부수기). 규칙은 위에서부터 처음 맞는 것을 씁니다. */
    REFLECT()
    struct SW_KIT_API CreatureAbilityDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "uses", Min = 1 )
        int32 _usesPerDay{ 1 };

        vector<CreatureTileRule> _listRule{}; ///< `<Rule>` 자식에서 읽는다

        const CreatureTileRule* findRule( const hashed_string& object ) const;
    };
} // namespace sw

namespace sw
{
    /** @brief 생물 한 종입니다. 마을에는 종마다 한 마리가 삽니다. */
    REFLECT()
    struct SW_KIT_API CreatureSpeciesDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _chance{ 0.5f }; ///< 조건이 맞는 시간마다 찾아올 확률

        // 아래 목록과 방문 조건은 손으로 읽는다(`habitats` · `foods` · `gifts` · `abilities` · `requests` · `phases` · `weathers`).
        PROPERTY( Name = "habitats" )
        vector<hashed_string> _listHabitat{}; ///< 좋아하는 서식지이다(이 서식지가 생기면 찾아온다)
        PROPERTY( Name = "foods" )
        vector<hashed_string> _listFood{}; ///< 좋아하는 음식이다(선물 점수 `_foodPoints`)
        PROPERTY( Name = "gifts" )
        vector<hashed_string> _listGift{}; ///< 좋아하는 선물이다(선물 점수 `_likedGiftPoints`)
        PROPERTY( Name = "abilities" )
        vector<hashed_string> _listAbility{};
        PROPERTY( Name = "requests" )
        vector<hashed_string> _listRequest{};    ///< 이 생물이 하는 부탁이다(퀘스트 id)
        ScheduleCondition     _visitCondition{}; ///< 찾아오는 때(`phases`)와 날씨(`weathers`)이며 비어 있으면 언제나 온다. NPC 일정과 같은 조건 판정을 쓴다

        bool isFavoriteHabitat( const hashed_string& habitatID ) const;
        bool isFavoriteFood( const hashed_string& itemID ) const;
        bool isFavoriteGift( const hashed_string& itemID ) const;
        bool hasAbility( const hashed_string& abilityID ) const;
        bool canOfferRequest( const hashed_string& questID ) const;
        bool canAppearIn( DayPhase phase, const hashed_string& weatherID ) const;
    };
} // namespace sw

namespace sw
{
    /** @brief 매력도 단계 하나입니다. 점수가 `_minScore` 이상이면 이 단계입니다. */
    REFLECT()
    struct TownAppealTier
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY( Name = "min", Required )
        float32 _minScore{ 0.0f };
    };
} // namespace sw

namespace sw
{
    /** @brief 마을 매력도 점수는 서식지 종류 수 x `_diversityWeight` + 생물 수 x `_creatureWeight` + 호감도 평균 x `_friendshipWeight` 입니다. */
    REFLECT()
    struct TownAppealDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "diversity", Min = 0.0 )
        float32 _diversityWeight{ 10.0f };
        PROPERTY( Name = "creature", Min = 0.0 )
        float32 _creatureWeight{ 5.0f };
        PROPERTY( Name = "friendship", Min = 0.0 )
        float32 _friendshipWeight{ 0.1f };

        vector<TownAppealTier> _listTier{}; ///< 낮은 점수부터 나열한다(`<Tier>` 자식에서 읽는다)
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 마을 규칙의 수치입니다. 호감도 점수는 생물마다의 평판(`ReputationState` 의 세력이며 종 id 와 같습니다)에 더합니다.
     * @details 규칙 자산이다 — 생물 카탈로그의 `<Rules …/>` 한 줄이 모든 칸을 적는다(`Required`, 없으면 카탈로그 로드가 실패한다). 마을은 카탈로그에서만 받으므로
     *          게임이 C++ 기본값으로 마을을 열 길이 없다(감사 K-4, Lyra `ULyraExperienceDefinition` · 유니티 `ScriptableObject` 와 같은 자리).
     */
    REFLECT()
    struct SW_KIT_API CreatureTownRules
    {
        REFLECT_BODY();
        PROPERTY( Required )
        hashed_string _houseObject{}; ///< 집을 지으면 그 셀에 놓이는 오브젝트
        PROPERTY( Required, Min = 0 )
        int32 _talkPoints{}; ///< 하루 한 번 대화할 때의 점수
        PROPERTY( Required, Min = 0 )
        int32 _giftPoints{}; ///< 좋아하지 않는 선물의 점수
        PROPERTY( Required, Min = 0 )
        int32 _likedGiftPoints{}; ///< 좋아하는 선물의 점수
        PROPERTY( Required, Min = 0 )
        int32 _foodPoints{}; ///< 좋아하는 음식의 점수
        PROPERTY( Required, Min = 0 )
        int32 _requestPoints{}; ///< 부탁을 끝냈을 때의 점수
        PROPERTY( Required )
        uint32 _randomSeed{}; ///< 방문 확률에 쓰는 시드
        /** @brief 공유 땅에서 막힘으로 얻는 오브젝트입니다(다른 키트의 길찾기가 피합니다). 나머지(풀, 꽃)는 막힘 없이 얻습니다. */
        PROPERTY( Name = "blockingObjects", Required )
        vector<hashed_string> _listBlockingObject{};
    };
} // namespace sw

namespace sw
{
    /**
     * @class CreatureLifeCatalog
     * @brief 카탈로그의 XML 형식입니다.
     * @code
     *     <CreatureLifeCatalog>
     *       <Habitat id="tall_grass" name="Tall Grass" capacity="1">
     *         <Key symbol="G" object="grass"/><Key symbol="T" object="tree"/><Key symbol="_" object="empty"/>
     *         <Row cells="GGT"/><Row cells="GG."/>
     *       </Habitat>
     *       <Species id="sprout" name="Sprout" habitats="tall_grass" foods="berry" gifts="flower" phases="Dawn,Day" weathers="sunny" chance="0.6"
     *                abilities="plant_tree" requests="sprout_berries"/>
     *       <Ability id="plant_tree" uses="2"><Rule from="empty" to="tree"/></Ability>
     *       <Ability id="rock_smash" uses="1"><Rule from="rock" to="empty" yield="stone" count="1"/></Ability>
     *       <Rules houseObject="house" talkPoints="5" giftPoints="10" likedGiftPoints="30" foodPoints="20" requestPoints="50" randomSeed="7100" blockingObjects="house,tree,rock"/>
     *       <Appeal diversity="10" creature="5" friendship="0.1"><Tier name="Camp" min="0"/><Tier name="Village" min="40"/></Appeal>
     *     </CreatureLifeCatalog>
     * @endcode
     * @details `.` 은 무엇이든 되는 셀이고, `empty` 오브젝트는 빈 셀이다. 행 길이가 다르거나 모르는 기호가 있는 서식지, 이름 없는 서식지 · 종, 서식지 없는 종, 아무것도 바꾸지 않는 규칙이 든 능력은 그 원소를 넣지 않는 오류다.
     */
    class SW_KIT_API CreatureLifeCatalog : public XMLCatalog<CreatureLifeCatalog>
    {
        friend class XMLCatalog<CreatureLifeCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다(`SW_ASSET_TYPE` 등록 줄과 팩 경로 `GamePackDataUtil::tryMakeKindPath` 가 이것을 쓴다). */
        static constexpr const utf8* kDataKind = "creatures";
        /** @brief 이 데이터 종류입니다(등록은 `CreatureLifeCatalog.cpp` 의 공유 캐시 줄이 로더를 더한다). 접미사가 없어 타입 있는 참조 `AssetRef<CreatureLifeCatalog>` 는 경로 규칙으로 가른다. */
        static constexpr AssetTypeDef kAssetType = AssetTypeDef::makeDataFile( kDataKind, AssetPathRule::game( "/data/creatures.xml" ), {} );

        CreatureLifeCatalog();

        [[nodiscard]] expected<int32> addHabitat( const HabitatDef& habitat );
        [[nodiscard]] expected<int32> addSpecies( const CreatureSpeciesDef& species ) { return _speciesCatalog.tryAdd( species ); }
        [[nodiscard]] expected<int32> addAbility( const CreatureAbilityDef& ability ) { return _abilityCatalog.tryAdd( ability ); }
        void                          setAppeal( const TownAppealDef& appeal ) { _appeal = appeal; }

        const HabitatDef*                 findHabitat( const hashed_string& id ) const { return _habitatCatalog.find( id ); }
        const CreatureSpeciesDef*         findSpecies( const hashed_string& id ) const { return _speciesCatalog.find( id ); }
        const CreatureAbilityDef*         findAbility( const hashed_string& id ) const { return _abilityCatalog.find( id ); }
        const vector<HabitatDef>&         getHabitats() const { return _habitatCatalog.getAll(); }
        const vector<CreatureSpeciesDef>& getSpecies() const { return _speciesCatalog.getAll(); }
        const TownAppealDef&              getAppeal() const { return _appeal; }
        /** @brief 규칙(`<Rules>`)입니다. 로드에 성공한 카탈로그는 반드시 한 줄을 가진다. */
        const CreatureTownRules& getRules() const { return _rules; }
        /** @brief 서식지를 맞춰 볼 순서(차지하는 셀이 많은 것 먼저, 같으면 읽은 순서)의 index 를 반환합니다. */
        const vector<int32>& getHabitatMatchOrder() const { return _listHabitatOrder; }

    private:
        static constexpr const utf8* kXMLRootName = "CreatureLifeCatalog"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        /** @brief `<Habitat>` 하나를 스키마와 패턴으로 읽습니다. 오류면 넣지 않고 false 입니다(오류는 이름과 함께 남긴다). */
        [[nodiscard]] bool loadHabitat( const XMLNode& node, ValidationContext& context );
        /** @brief `<Ability>` 와 그 `<Rule>` 을 읽습니다. 규칙 하나라도 틀리면 능력 전체를 넣지 않고 false 입니다. */
        [[nodiscard]] bool loadAbility( const XMLNode& node, ValidationContext& context );
        /** @brief `<Species>` 하나를 읽습니다. 오류면 넣지 않고 false 입니다. */
        [[nodiscard]] bool loadSpecies( const XMLNode& node, ValidationContext& context );
        /** @brief `<Appeal>` 과 `<Tier>` 를 읽습니다. 오류면 지금 매력도를 바꾸지 않고 false 입니다. */
        [[nodiscard]] bool loadAppeal( const XMLNode& node, ValidationContext& context );
        /** @brief `<Rules>` 한 줄을 읽습니다. 칸이 빠졌거나 범위 밖이면 false 입니다. */
        [[nodiscard]] bool loadRules( const XMLNode& node, ValidationContext& context );
        void               rebuildHabitatOrder();

    private:
        GameCatalog<HabitatDef>         _habitatCatalog;
        GameCatalog<CreatureSpeciesDef> _speciesCatalog;
        GameCatalog<CreatureAbilityDef> _abilityCatalog;
        vector<int32>                   _listHabitatOrder;
        TownAppealDef                   _appeal;
        CreatureTownRules               _rules;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<CreatureLifeCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, CreatureLifeCatalog );
} // namespace sw
