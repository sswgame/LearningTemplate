/**
 * @file SkillTreeCatalog.h
 * @brief 스킬 트리입니다. 스킬(최대 랭크, 비용, 필요 레벨, 선행 스킬 랭크, 트리에 쓴 점수, 배타 그룹, 랭크당 능력치, 주는 어빌리티)과 캐릭터마다의 랭크를 다룹니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/EvolutionDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    /** @brief 선행 조건 하나입니다. 그 스킬이 이 랭크 이상이어야 합니다. */
    REFLECT()
    struct SkillRequirement
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _skillID{};
        PROPERTY( Min = 1 )
        int32 _rank{ 1 };
    };

    /** @brief 스킬(또는 스킬이 주는 어빌리티) 하나와 그 랭크입니다. */
    REFLECT()
    struct SW_GAME_API SkillRank
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY( Min = 1 )
        int32 _rank{ 1 };
    };

    /** @brief 스킬 하나입니다. */
    REFLECT()
    struct SW_GAME_API SkillDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        hashed_string _group{}; ///< 같은 그룹에서는 하나만 배운다(갈림길, 전문화)
        PROPERTY()
        hashed_string _ability{}; ///< 랭크 1 부터 주는 어빌리티 id. 게임이 `AbilitySystemComponent` 에 부여한다
        PROPERTY()
        string _name{}; ///< 적지 않으면 id
        PROPERTY( XMLForm = Repeated, Name = "Require" )
        vector<SkillRequirement> _listRequirement{}; ///< 자식 `<Require skillID="basic" rank="2"/>`(랭크를 빼면 1)
        PROPERTY( Name = "Stats" )
        StatBlock _statsPerRank{}; ///< 자식 `<Stats …/>`
        /** @brief `<Evolve to="어빌리티 id" …/>` 분기입니다. 배운 스킬이 `_ability` 대신 그 어빌리티를 줍니다. 조건의 레벨은 `_ability` 의 숙련 레벨이다. */
        PROPERTY( XMLForm = Repeated, Name = "Evolve" )
        vector<EvolutionDef> _listEvolution{};
        PROPERTY( Min = 1 )
        int32 _maxRank{ 1 };
        PROPERTY( Min = 0 )
        int32 _cost{ 1 }; ///< 랭크마다 드는 점수
        PROPERTY( Name = "level" )
        int32 _requiredLevel{ 0 };
        PROPERTY( Name = "spent", Min = 0 )
        int32 _requiredSpent{ 0 }; ///< 이 트리에 이만큼 써야 열린다. 단이나 층 개념이다
    };

    /** @brief 진화한 스킬 하나입니다. 지금 주는 어빌리티와 되돌리기 기록을 듭니다(진화하지 않은 스킬은 없다). */
    REFLECT()
    struct SW_GAME_API SkillForm
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _skillID{};
        PROPERTY()
        hashed_string _ability{};
        PROPERTY()
        EvolutionRecord _evolution{};

        /** @brief @p skill 이 지금 주는 어빌리티입니다. @p listForm 에 없으면 정의의 `_ability` 입니다. */
        static hashed_string findAbility( const vector<SkillForm>& listForm, const SkillDef& skill );
    };

    /** @brief 스킬 트리 머리(`<Tree id>`)의 칸입니다. */
    REFLECT()
    struct SW_GAME_API SkillTreeHeaderParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "resetCost", Min = 0 )
        int64 _resetCost{ 0 }; ///< 랭크를 되돌릴 때 내는 돈. 지갑의 통화로 낸다(디아블로 · WoW 의 특성 초기화 비용)
    };

    /** @brief 트리 하나입니다. */
    struct SW_GAME_API SkillTreeDef
    {
        hashed_string    _id{};
        vector<SkillDef> _listSkill{};
        int64            _resetCost{ 0 };

        const SkillDef* findSkill( const hashed_string& skillID ) const;
        /** @brief 선행 사슬의 가장 긴 깊이입니다(선행이 없으면 0). 화면이 연결선 들여쓰기에 씁니다. 선행이 순환하는 트리는 카탈로그가 거절합니다. */
        int32 computeDepth( const hashed_string& skillID ) const;
        /** @brief 영원히 배울 수 없는 스킬의 id 입니다. 선행이 없거나, 선행의 최대 랭크보다 높은 랭크를 요구하거나, 순환이거나, 그런 스킬에 기대는 경우입니다. */
        vector<hashed_string> collectUnlearnableSkills() const;
        /** @brief 스킬의 능력치 이름이 모두 @p listName 안인지 봅니다. 아닌 것마다 @p context 에 오류를 적고 false 입니다. */
        [[nodiscard]] bool validateStatNames( vector_reference<const utf8* const> listName, ValidationContext& context ) const;
    };

    /**
     * @class SkillTreeCatalog
     * @brief `<SkillTreeCatalog><Tree id="combat"><Skill id="power" maxRank="3" cost="1" level="2" spent="0"
     *        group="" ability="PowerStrike"><Require skillID="stance"/><Stats attack="5"/></Skill></Tree></SkillTreeCatalog>` 를 읽습니다(`<Stats>` 는 랭크 하나에 해당하는 양).
     */
    class SW_GAME_API SkillTreeCatalog : public GameCatalog<SkillTreeDef, XMLCatalog<SkillTreeCatalog>>
    {
        friend class XMLCatalog<SkillTreeCatalog>;

    public:
        // 원소 이름이다(`loadRoot` 가 읽고 편집 모델이 찾아 더한다).
        static constexpr const utf8* kTreeElement  = "Tree";
        static constexpr const utf8* kSkillElement = "Skill";

        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<SkillTreeCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".skilltrees.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `SkillTreeCatalog.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType{ "SkillTreeCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        /** @brief 모든 트리의 능력치 이름이 읽는 쪽이 아는 @p listName 안인지 봅니다. 아닌 것마다 오류 로그를 남기고 false 입니다(판을 열지 않는다). */
        [[nodiscard]] bool validateStatNames( vector_reference<const utf8* const> listName ) const;

    private:
        static constexpr const utf8* kXMLRootName = "SkillTreeCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadTree( const XMLNode& node, ValidationContext& context );
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<SkillTreeCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, SkillTreeCatalog );

    /** @brief 랭크 올리기의 결과입니다. */
    ENUM()
    enum class SkillResult : uint8
    {
        Ok                 ENUMERATOR( DisplayName = "Available" ) = 0,
        UnknownSkill       ENUMERATOR( DisplayName = "Unknown skill" ),
        MaxRank            ENUMERATOR( DisplayName = "Max rank" ),
        NotEnoughPoints    ENUMERATOR( DisplayName = "Not enough points" ),
        LevelTooLow        ENUMERATOR( DisplayName = "Level too low" ),
        RequirementMissing ENUMERATOR( DisplayName = "Requires" ),
        TierLocked         ENUMERATOR( DisplayName = "Tier locked" ),               ///< 트리에 쓴 점수가 모자란다
        GroupTaken         ENUMERATOR( DisplayName = "Group already taken" ),       ///< 같은 그룹의 다른 스킬을 배웠다
        RequiredByOther    ENUMERATOR( DisplayName = "Required by another skill" ), ///< 내리기에서 쓴다. 다른 스킬이 이 랭크를 요구한다
    };

    /**
     * @class SkillTreeState
     * @brief 캐릭터 하나가 트리 하나에서 가진 랭크와 남은 점수입니다. 트리 정의는 소유하지 않고 참조만 합니다.
     */
    class SW_GAME_API SkillTreeState
    {
    public:
        SkillTreeState();

        void initialize( const SkillTreeDef* pTree );
        void addPoints( int32 points ) { _points += points; }

        SkillResult evaluateRankUp( const hashed_string& skillID, int32 characterLevel ) const;
        SkillResult rankUp( const hashed_string& skillID, int32 characterLevel );
        /** @brief 랭크를 하나 내리고 점수를 돌려받습니다. 다른 스킬이 그 랭크를 요구하면 내릴 수 없습니다. */
        SkillResult rankDown( const hashed_string& skillID );
        /** @brief 모두 되돌리고 돌려받은 점수입니다. 초기화 물약에 씁니다. */
        int32 refundAll();

        int32 getRank( const hashed_string& skillID ) const;
        int32 getPoints() const { return _points; }
        int32 getSpentPoints() const;
        /** @brief @p outStats 를 비우고 배운 스킬의 능력치에 랭크를 곱한 값으로 채웁니다. */
        void computeStats( StatBlock& outStats ) const;
        /** @brief 랭크 1 이상인 스킬이 주는 어빌리티와 그 랭크입니다. 두 스킬이 같은 어빌리티를 주면 랭크를 더합니다. 진화한 스킬은 @p listForm 의 어빌리티입니다. */
        void collectAbilities( vector<SkillRank>& outListAbility, const vector<SkillForm>& listForm = {} ) const;
        /** @brief 랭크 1 이상인 스킬과 랭크입니다(저장 칸, 트리 정의 순서). */
        void captureRankList( vector<SkillRank>& outListRank ) const;
        /**
         * @brief 저장한 랭크와 남은 점수로 되돌립니다. 배우는 규칙(선행 · 층 · 레벨 · 배타 그룹)을 다시 거쳐 닿을 수 있는 배치만 받습니다.
         * @return 트리에 없는 스킬이 있거나 규칙으로 닿을 수 없으면 false 이고 상태는 바뀌지 않습니다.
         */
        [[nodiscard]] bool  restoreRankList( const vector<SkillRank>& listRank, int32 points, int32 characterLevel );
        const SkillTreeDef* getTree() const { return _pTree; }

    private:
        [[nodiscard]] optional<int32> findIndex( const hashed_string& skillID ) const;
        /** @brief @p listRank 를 트리의 층(`_requiredSpent`)을 지키며 배워 닿을 수 있는지 판정합니다. */
        bool isSpendOrderReachable( const vector<int32>& listRank ) const;

    private:
        vector<int32>       _listRank; ///< 트리의 스킬마다
        const SkillTreeDef* _pTree;
        int32               _points;
    };
} // namespace sw
