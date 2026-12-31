/**
 * @file RunUpgradeCatalog.h
 * @brief 한 판의 선택지(축복 · 합동 축복 · 저주 · 무기 · 패시브 · 무기 진화 · 난이도 조건 · 영구 강화)와 고른 상태(`RunBuild`)입니다. 갈림길은 `RunMap` 이 맡는다.
 * @details 선택지는 모두 "선행(`<Require>`), 최대 단계, 가중치, 랭크 1 의 값(`<Stats>`)과 랭크당 더하는 값(`<PerRank>`)" 한 형식이다(Hades 의 Boon · Duo Boon · Pact of Punishment,
 *          Vampire Survivors 의 무기 · 패시브 · 진화를 데이터 한 벌로 쓴다). 저주는 값에 음수 대가를 함께 적은 축복이고, 합동 축복은 두 계열을 `<Require>` 에 적은 축복이다.
 *          죽음 뒤에 이어지는 대사(`<Line>`)는 적은 순서대로 죽을 때마다 한 줄씩 나오고 마지막 줄이 남는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/CountTierUtil.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/SkillTreeCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DeterministicRandom32;
    class XMLNode;

    /** @brief 선택지의 종류입니다. */
    ENUM()
    enum class RunUpgradeType : uint8
    {
        Boon = 0,  ///< 판 안의 축복(합동 · 저주 포함)
        Weapon,    ///< 자동 공격 무기
        Passive,   ///< 능력치 패시브
        Evolution, ///< 선행을 채우면 `replaces` 의 무기를 갈아 끼운다
        Condition, ///< 판을 시작하기 전에 고르는 난이도 조건(`heat` 만큼 보상이 는다)
        Permanent, ///< 판을 넘는 영구 강화(`price` 를 낸다)
        Keepsake,  ///< 판 앞에 하나 거는 인연 장신구(지니고 끝낸 판마다 랭크가 오른다)
    };

    /** @brief 선택지 하나입니다. 랭크마다의 값(`<Stats>` · `<PerRank>`)은 기반이 든다. */
    REFLECT()
    struct SW_GAME_API RunUpgradeDef : public RankStatBlock
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{}; ///< 적지 않으면 id
        PROPERTY()
        RunUpgradeType _type{ RunUpgradeType::Boon };
        PROPERTY()
        hashed_string _family{}; ///< 축복 계열(합동 축복이 두 계열을 요구한다)
        PROPERTY()
        hashed_string _behavior{}; ///< 무기의 행동 이름(서바이버 시뮬레이션이 읽는다)
        PROPERTY()
        hashed_string _replaces{}; ///< 진화가 대신하는 선택지
        PROPERTY( Min = 0.0 )
        float32 _weight{ 1.0f };
        PROPERTY( XMLForm = Repeated, Name = "Require" )
        vector<SkillRank> _listRequirement{}; ///< 자식 `<Require id="whip" rank="8"/>`(랭크를 빼면 1). 영구 강화의 id 를 적으면 산 랭크를 본다(`RunBuild::isAvailable` 의 영구 강화 벌)
        PROPERTY( Name = "excludes" )
        vector<hashed_string> _listExclude{}; ///< 하나라도 가졌으면 나오지 않는다
        PROPERTY( Name = "tags" )
        vector<hashed_string> _listTag{}; ///< `<TagSet>` 이 세는 태그. 판 안에서 고르는 종류만 적는다
        PROPERTY( XMLForm = Repeated, Name = "TagBonus" )
        vector<SkillRank> _listTagBonus{}; ///< 자식 `<TagBonus id="iron" rank="2"/>` — 고르면 그 태그의 개수에 더하는 덧수(수를 빼면 1). `tags` 에 적지 않은 태그도 된다
        PROPERTY( Name = "maxRank", Min = 1 )
        int32 _maxRank{ 1 };
        PROPERTY( Min = 0 )
        int32 _price{ 0 }; ///< 영구 강화 랭크마다의 값
        PROPERTY( Min = 0 )
        int32 _heat{ 0 }; ///< 난이도 조건 랭크마다의 열기
        PROPERTY( Name = "curseRooms", Min = 0 )
        int32 _curseRooms{ 0 }; ///< 0 보다 크면 그 방 수만큼 `<Curse>` 값만 걸리고, 지나면 `<Stats>` 값이 된다(Hades 의 Chaos 축복)
        PROPERTY( Name = "Curse" )
        StatBlock _curseStats{};

        /** @brief 태그 @p tag 의 개수에 이 선택지가 보태는 수입니다(`tags` 에 있으면 1, 거기에 `<TagBonus>` 의 덧수). */
        int32 countTag( const hashed_string& tag ) const;
    };

    /** @brief 태그 개수 효과 한 단계(`<Bonus count="2"><Stats melee="1"/></Bonus>`)입니다. 그 태그의 선택지를 `count` 개 고르면 걸린다. */
    REFLECT()
    struct SW_GAME_API RunTagBonusDef : public CountTierDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "Stats" )
        StatBlock _stats{}; ///< `<Stats>`
    };

    /** @brief 태그 하나의 개수 효과(`<TagSet tag="bargain">`)입니다. 채운 단계가 모두 걸립니다(`CountTierUtil` — 장비 세트의 조각 수 효과와 같은 규칙). */
    REFLECT()
    struct SW_GAME_API RunTagSetDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _tag{};
        PROPERTY( Name = "heldWeight", Min = 0.0 )
        float32 _heldWeight{ 1.0f }; ///< 이 태그를 하나라도 가졌으면 그 태그의 선택지 가중치에 곱한다(1 보다 크면 모으던 태그가 더 자주 나온다)
        PROPERTY( XMLForm = Repeated, Name = "Bonus" )
        vector<RunTagBonusDef> _listBonus{};
    };

    /** @brief 죽음 뒤 대사 한 줄(`<Line text="..."/>`)입니다. */
    REFLECT()
    struct SW_GAME_API RunDialogueLine
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _text{};
    };

    /**
     * @class RunUpgradeCatalog
     * @brief `<RunUpgradeCatalog><Upgrade id="whip" type="Weapon" behavior="nearest" maxRank="8"><Stats damage="10"/><PerRank damage="3"/></Upgrade><Line text="..."/>
     *        <TagSet tag="iron"><Bonus count="2"><Stats armor="1"/></Bonus></TagSet></RunUpgradeCatalog>` 를 읽습니다.
     * @details 선택지의 태그 · 덧수 태그에 `<TagSet>` 이 없거나, 단계의 개수가 `CountTierUtil::forEachProblem` 에 걸리면(다 모은 수보다 많다 · 같은 개수 둘) 읽기 오류다.
     */
    class SW_GAME_API RunUpgradeCatalog : public GameCatalog<RunUpgradeDef, XMLCatalog<RunUpgradeCatalog>>
    {
        friend class XMLCatalog<RunUpgradeCatalog>;

    public:
        SW_PACK_CATALOG_TYPE( runupgrades );

        RunUpgradeCatalog();

        /** @brief @p deathCount 번째 죽음(1 부터)의 대사입니다. 대사가 없거나 죽은 적이 없으면 nullptr 입니다. */
        const RunDialogueLine* findDeathDialogue( int32 deathCount ) const;
        /** @brief 태그 개수 효과입니다(적은 순서). */
        const vector<RunTagSetDef>& getTagSets() const { return _listTagSet; }
        /** @brief 선택지의 능력치 이름이 모두 판이 읽는 @p listName 안인지 봅니다. 아닌 것마다 오류 로그를 남기고 false 입니다(판을 열지 않는다). */
        [[nodiscard]] bool validateStatNames( vector_reference<const utf8* const> listName ) const;

    private:
        static constexpr const utf8* kXMLRootName = "RunUpgradeCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadUpgrade( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadLine( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadTagSet( const XMLNode& node, ValidationContext& context );
        /** @brief 선택지의 태그와 `<TagSet>` 이 서로 맞는지 봅니다(파일 순서와 상관없이 다 읽은 뒤에). */
        [[nodiscard]] bool validateTags( ValidationContext& context ) const;

    private:
        vector<RunDialogueLine> _listDeathLine;
        vector<RunTagSetDef>    _listTagSet;
    };

    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, RunUpgradeCatalog );

    /**
     * @struct RunBuild
     * @brief 지금까지 고른 선택지와 제외한 선택지입니다. 카탈로그는 소유하지 않고 부르는 쪽이 넘긴다(상태는 id 만 든다).
     */
    REFLECT()
    struct SW_GAME_API RunBuild
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        vector<SkillRank> _listRank{}; ///< 고른 순서
        PROPERTY( RuntimeState )
        vector<hashed_string> _listBanished{};
        PROPERTY( RuntimeState )
        vector<SkillRank> _listCurse{}; ///< 아직 저주인 선택지와 남은 방 수(`_rank`)

        int32 getRank( const hashed_string& id ) const;
        /** @brief 방 하나를 지났습니다. 남은 방이 0 이 된 저주는 축복이 됩니다. */
        void clearRoom();
        /**
         * @brief 가능한 선택지 중 @p typeMask(`1 << RunUpgradeType`)에 든 것을 가중치로 겹치지 않게 @p count 개까지 뽑아 @p outListID 에 담습니다(다시 뽑기는 다시 부른다).
         * @details 이미 가진 태그의 선택지는 가중치에 그 `<TagSet heldWeight>` 를 곱한다(태그가 여럿이면 모두 곱한다). @p pPermanent 는 `isAvailable` 의 것이다.
         */
        void roll( const RunUpgradeCatalog& catalog, uint32 typeMask, int32 count, DeterministicRandom32& random, vector<hashed_string>& outListID, const RunBuild* pPermanent = nullptr ) const;
        /** @brief 랭크를 하나 올립니다. 진화면 `replaces` 의 선택지를 빼고 다시 나오지 않게 한다. 고를 수 없으면(@p pPermanent 는 `isAvailable` 의 것) false 이고 바뀌지 않습니다. */
        [[nodiscard]] bool take( const RunUpgradeCatalog& catalog, const hashed_string& id, const RunBuild* pPermanent = nullptr );
        /** @brief 랭크를 하나 올리고, 이미 최대면 뺍니다(켜고 끄는 난이도 조건). 고를 수 없으면 false 이고 바뀌지 않습니다. */
        [[nodiscard]] bool cycle( const RunUpgradeCatalog& catalog, const hashed_string& id );
        /** @brief 값(`price`)을 내고 랭크를 하나 올립니다(영구 강화). 돈이 모자라거나 고를 수 없으면 false 이고 바뀌지 않습니다. */
        [[nodiscard]] bool buy( const RunUpgradeCatalog& catalog, const hashed_string& id, int32& inoutGold );
        /** @brief 산 것을 모두 물리고 낸 값을 돌려받습니다(영구 강화). 산 것이 없으면 false 입니다. */
        [[nodiscard]] bool refund( const RunUpgradeCatalog& catalog, int32& inoutGold );
        /** @brief 이 판에서 다시 나오지 않게 합니다. */
        void banish( const hashed_string& id );
        /** @brief 고른 모든 선택지의 값과 채운 태그 개수 효과를 더합니다. */
        void computeStats( const RunUpgradeCatalog& catalog, StatBlock& outStats ) const;
        /** @brief `computeStats` 의 @p name 값만 @p inoutValue 에 더합니다. 블록을 새로 짓지 않아 프레임마다 읽는 값에 씁니다. */
        void addStat( const RunUpgradeCatalog& catalog, const hashed_string& name, float32& inoutValue ) const;
        /** @brief 채운 태그 개수 단계 수입니다(모든 태그의 합). */
        int32 countTagBonuses( const RunUpgradeCatalog& catalog ) const;
        /** @brief 고른 난이도 조건의 열기 합입니다. */
        int32 computeHeat( const RunUpgradeCatalog& catalog ) const;
        void  clear();

        /** @brief `roll` 의 종류 비트입니다. */
        static constexpr uint32 makeMask( RunUpgradeType type ) { return 1u << static_cast<uint32>( type ); }

    private:
        /**
         * @brief 최대 랭크 아래이고, 선행을 채웠고, 배타 선택지가 없고, 제외하지 않았으면 true 입니다.
         * @param pPermanent 판을 넘는 영구 강화의 벌입니다. 선행의 랭크는 이 벌과 @p pPermanent 의 합으로 본다(영구 강화를 선행으로 건 축복). 없으면 그런 선택지는 나오지 않는다.
         */
        bool isAvailable( const RunUpgradeDef& def, const RunBuild* pPermanent = nullptr ) const;
        /** @brief 고른 선택지와 채운 태그 효과의 블록을 더하는 차례대로 배율과 함께 @p visit( 블록, 배율 ) 로 넘깁니다. */
        template <typename Visitor>
        void forEachStats( const RunUpgradeCatalog& catalog, Visitor&& visit ) const;
        /** @brief 저주가 남은 방 수입니다(저주가 아니면 0). */
        FUNCTION( TestCallable )
        int32 getCurseRooms( const hashed_string& id ) const;
        /** @brief 태그 @p tag 를 단 고른 선택지 수에 고른 선택지의 덧수(`tagBonus`)를 더한 수입니다. 랭크는 세지 않고, 아직 저주인 선택지도 센다(고르는 순간 단계가 보인다). */
        FUNCTION( TestCallable )
        int32 countTag( const RunUpgradeCatalog& catalog, const hashed_string& tag ) const;
    };
} // namespace sw
