/**
 * @file CharacterGrowthComponent.h
 * @brief 캐릭터 성장입니다 — 경험치로 레벨, 레벨로 어트리뷰트 성장 · 스탯 점수 · 스킬 점수, 스킬 랭크와 사용 숙련도로 어빌리티 레벨. 같은 오브젝트의 `AbilitySystemComponent` 에 옮깁니다.
 * @details 성장 값은 어트리뷰트 base 에 쓰지 않고 끝없는 이펙트의 레벨로 겁니다(`<Modifier table=…/>` · `perLevel`). base 에 쓰면 되돌릴 때 얼마를 뺄지 따로 적어야 하고
 *          다른 쪽이 쓴 base 와 섞인다(언리얼 Lyra 도 성장을 GameplayEffect 의 커브로 겁니다). 상태는 이 컴포넌트가, 걸린 이펙트 · 어빌리티 레벨은 어빌리티 컴포넌트가 각자 싣는다.
 *          동작 `growth.addExperience` · `growth.allocateStat` · `growth.rankUpSkill` · `growth.rankDownSkill` · `growth.addAbilityExperience` 로 지역 · 대화 · 아이템이 부릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LevelProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/SkillTreeCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Ability;
    class AbilitySystemComponent;
    class Inventory;
    struct AbilityEffectDef;
    class PlayerStats;

    /** @brief 점수를 쓸 수 있는 스탯 하나입니다. 걸 이펙트의 레벨이 `쓴 점수 + 1` 입니다(레벨 1 의 값은 0 으로 적는다). */
    REFLECT()
    struct SW_GAME_API GrowthStatDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _statID{}; ///< `_stat` 은 Windows CRT 매크로다
        PROPERTY( Required )
        CatalogKey<AbilityEffectDef> _effect{};
    };

    /**
     * @brief 계정의 다른 캐릭터가 키운 레벨에서 받는 연계 기술 하나입니다(메이플스토리의 링크 스킬에서 따온 규칙).
     * @details 연계 레벨은 `min( 기록 / _levelStep, _maxLevel )` 이고 걸 이펙트의 레벨은 연계 레벨 + 1 입니다(레벨 1 의 값은 0).
     */
    REFLECT()
    struct SW_GAME_API GrowthLinkDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _statID{}; ///< 기부 캐릭터가 최고 레벨을 적는 `Max` 통계
        PROPERTY( Required )
        CatalogKey<AbilityEffectDef> _effect{};
        PROPERTY( Min = 1 )
        int32 _levelStep{ 30 }; ///< 연계 레벨 하나에 드는 기부 캐릭터 레벨
        PROPERTY( Min = 1 )
        int32 _maxLevel{ 2 };
    };

    /** @brief 스탯 하나에 쓴 점수입니다. */
    REFLECT()
    struct SW_GAME_API GrowthStatPoints
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _statID{};
        PROPERTY( Min = 1 )
        int32 _points{ 1 };
    };

    /** @brief 어빌리티 하나의 사용 숙련도입니다. */
    REFLECT()
    struct SW_GAME_API GrowthProficiencyProgress
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _ability{};
        PROPERTY()
        LevelProgress _progress{};
    };

    /** @brief 저장해 둔 스킬 배치 하나입니다(WoW · 디아블로의 특성 프리셋). */
    REFLECT()
    struct SW_GAME_API GrowthSkillPreset
    {
        REFLECT_BODY();

        PROPERTY( Min = 0 )
        int32 _slot{ 0 };
        PROPERTY()
        vector<SkillRank> _listRank{};
    };

    /** @brief 캐릭터 하나의 성장 상태입니다(세이브 · 리플레이가 싣는다). */
    REFLECT()
    struct SW_GAME_API CharacterGrowthState
    {
        REFLECT_BODY();

        static constexpr StateFormatDesc kStateFormat{ "GROW" };

        PROPERTY( RuntimeState )
        LevelProgress _level{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _statPoints{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _skillPoints{ 0 };
        PROPERTY( RuntimeState )
        vector<GrowthStatPoints> _listAllocation{};
        PROPERTY( RuntimeState )
        vector<SkillRank> _listSkillRank{};
        PROPERTY( RuntimeState )
        vector<GrowthProficiencyProgress> _listProficiency{};
        PROPERTY( RuntimeState )
        vector<GrowthSkillPreset> _listSkillPreset{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _listGrantedSkill{}; ///< 전수로 익힌 스킬 — 랭크가 0 이 되면 돌려받은 점수를 거둔다(점수 벌이를 막는다)
        PROPERTY( RuntimeState )
        vector<SkillForm> _listSkillForm{}; ///< 진화한 스킬. 랭크를 되돌려도 남는다(치른 값이다)

        void serializeState( StateIO& io );
    };

    /**
     * @class CharacterGrowthComponent
     * @brief 한 캐릭터의 성장 설정(데이터)과 상태입니다. 모듈 설명은 파일 머리를 봅니다.
     * @details 어빌리티 레벨은 `스킬 랭크 + 숙련 레벨 - 1` 입니다. 트리에 없는 어빌리티(세트가 준 것)는 `숙련 레벨` 입니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Character Growth", Tooltip = "Experience, level, stat points, skill ranks and ability proficiency, applied to the ability system on this object" )
    class SW_GAME_API CharacterGrowthComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CharacterGrowthComponent );

        static constexpr const utf8* kEffectSource = "CharacterGrowth"; ///< 성장 이펙트를 건 길(`findActiveEffectFromSource`)

        explicit CharacterGrowthComponent( GameObject& owner );
        ~CharacterGrowthComponent() override;

        void                          onBeginPlay() override;
        void                          onEndPlay() override;
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;

        SW_DECLARE_STATE_IO_IN_PLACE();

        /** @brief 경험치를 더하고 오른 레벨 수를 돌려줍니다. 레벨마다 스탯 · 스킬 점수를 주고 성장 이펙트를 다시 맞춥니다. */
        int32 addExperience( int64 amount );
        /** @brief 남은 스탯 점수 @p points 를 @p stat 에 씁니다. 점수가 모자라거나 모르는 스탯이면 false 입니다. */
        bool allocateStat( const hashed_string& stat, int32 points );
        /** @brief 스킬 랭크를 하나 올립니다. 그 스킬이 주는 어빌리티를 배우거나 레벨을 올립니다. */
        SkillResult rankUpSkill( const hashed_string& skillID );
        /** @brief 스킬 랭크를 하나 내립니다. 랭크가 모두 없어지면 그 어빌리티를 잊습니다. */
        SkillResult rankDownSkill( const hashed_string& skillID );
        /** @brief 트리 @p treeIndex 의 스킬을 모두 되돌리고 점수를 돌려받습니다. 배운 것이 없거나 초기화 비용(`SkillTreeDef::_resetCost`)을 못 내면 false 입니다. */
        [[nodiscard]] bool resetSkills( int32 treeIndex );
        /** @brief 지금 배치를 프리셋 칸 @p slot 에 적습니다(덮어쓴다). 배운 것이 없으면 false 입니다. */
        [[nodiscard]] bool saveSkillPreset( int32 slot );
        /**
         * @brief 프리셋 칸 @p slot 의 배치로 바꿉니다. 점수 · 규칙으로 닿을 수 없거나 초기화 비용을 못 내면 false 이고 그대로입니다.
         * @details 랭크가 하나라도 내려가는 트리는 되돌리기와 같은 비용을 냅니다(프리셋으로 비용을 비켜 가지 못하게).
         */
        [[nodiscard]] bool applySkillPreset( int32 slot );
        /** @brief 트리 수입니다(직업 트리 `_skillTree` 하나와 더 가진 `_listExtraSkillTree`). 스킬 점수는 함께 씁니다. */
        int32 getSkillTreeCount() const { return 1 + static_cast<int32>( _listExtraSkillTree.size() ); }
        /** @brief 점수를 쓰지 않고 스킬 랭크 1 을 전수합니다(비급 · 스승). 선행 · 레벨 조건은 그대로 봅니다. 이미 익혔거나 트리에 없거나 조건이 안 되면 false 입니다. */
        [[nodiscard]] bool grantSkill( const hashed_string& skillID );
        /** @brief 스킬 @p skillID 의 정의입니다. 어느 트리에도 없으면 nullptr 입니다. */
        const SkillDef* acquireSkillDef( const hashed_string& skillID );
        /**
         * @brief 배운 스킬이 지금 진화할 수 있는 어빌리티 id 입니다(분기 선택). 이미 진화했으면 비어 있습니다.
         * @details 분기는 한 단계입니다. shortcut: 진화한 어빌리티가 다시 진화하는 데이터가 생기면 분기에 `from` 을 둔다.
         */
        void collectSkillEvolveTargets( const hashed_string& skillID, vector<hashed_string>& outListTarget );
        /** @brief 스킬이 주는 어빌리티를 @p targetID 로 바꿉니다. 조건이 안 맞거나 가방에 아이템 · 재료가 없으면 false 입니다. */
        [[nodiscard]] bool evolveSkill( const hashed_string& skillID, const hashed_string& targetID );
        /** @brief 되돌릴 수 있는 분기를 지난 스킬인지입니다. */
        bool canDevolveSkill( const hashed_string& skillID ) const;
        /** @brief 진화한 스킬을 앞 어빌리티로 되돌립니다. 재료는 돌려주지 않습니다. */
        [[nodiscard]] bool devolveSkill( const hashed_string& skillID );
        /** @brief 어빌리티 숙련 경험치를 더합니다(사용 · 아이템). 숙련 대상(`_listProficiencyAbility`)이 아니면 false 입니다. */
        bool addAbilityExperience( const hashed_string& abilityID, int64 amount );

        /**
         * @brief 다른 캐릭터의 계정 기록을 읽어 연계 이펙트를 맞춥니다. `onBeginPlay`(캐릭터가 들어올 때)와 명시적인 명령에서만 부릅니다.
         * @details 통계 서브시스템은 시뮬레이션 상태가 아니라(`presentation`) 플레이 중 변화를 따라가지 않는다. 걸린 이펙트는 어빌리티 상태가 싣는다.
         */
        FUNCTION( Category = "Growth", Exec )
        void refreshLinks();

        FUNCTION( Watch = "Growth.Level", Tooltip = "Character level of the target" )
        int32 getLevel() const { return _state._level.getLevel(); }
        FUNCTION( Watch = "Growth.StatPoints", Tooltip = "Unspent stat points of the target" )
        int32 getStatPoints() const { return _state._statPoints; }
        FUNCTION( Watch = "Growth.SkillPoints", Tooltip = "Unspent skill points of the target" )
        int32 getSkillPoints() const { return _state._skillPoints; }
        FUNCTION( Watch = "Growth.SkillRank", Tooltip = "Rank of the skill whose id is key on the target (0 when not learned)" )
        int32 findSkillRank( const hashed_string& skillID ) const;
        FUNCTION( Watch = "Growth.ProficiencyLevel", Tooltip = "Proficiency level of the ability whose id is key on the target (1 before any use)" )
        int32                       findProficiencyLevel( const hashed_string& abilityID ) const;
        const CharacterGrowthState& getState() const { return _state; }
        /** @brief 트리 @p treeIndex 입니다(카탈로그를 처음 읽는다). 없으면 nullptr 입니다. */
        const SkillTreeDef* acquireSkillTreeDef( int32 treeIndex );
        /** @brief 지금 상태의 랭크로 세운 트리 @p treeIndex 의 상태입니다. 트리가 없거나 랭크가 트리에 맞지 않으면 비어 있습니다. 화면은 까닭(`evaluateRankUp`)을 여기서 읽는다. */
        optional<SkillTreeState> makeSkillState( const CharacterGrowthState& state, int32 treeIndex );
        /** @brief 모든 트리의 랭크 × `<Stats>` 합으로 @p outStats 를 채웁니다. 어빌리티가 아닌 수치 특전(근접 피해 …)은 쓰는 쪽이 이것으로 읽습니다. */
        void computeSkillStats( StatBlock& outStats );
        /** @brief 모든 트리의 `<Stats>` 이름이 `computeSkillStats` 를 읽는 쪽이 아는 @p listName 안인지 봅니다. 아닌 것마다 오류 로그를 남기고 false 입니다. */
        [[nodiscard]] bool validateSkillStatNames( vector_reference<const utf8* const> listName );

        /** @brief 스킬 트리 카탈로그를 직접 정합니다(테스트). nullptr 이면 `_skillTreeCatalog` 경로의 공유 캐시를 씁니다. */
        void setSkillTreeCatalog( const SkillTreeCatalog* pCatalog ) { _pCatalogOverride = pCatalog; }
        /** @brief 성장 설정을 코드로 정합니다(테스트 · 코드로 만드는 캐릭터). 데이터는 씬의 속성으로 적습니다. */
        void setRules( const ExperienceCurveParams& levelCurve, int32 statPointsPerLevel, int32 skillPointsPerLevel, const hashed_string& levelEffect,
                       const vector<GrowthStatDef>& listStat );
        void setSkillTreeID( const hashed_string& treeID ) { _skillTree = CatalogKey<SkillTreeDef>( treeID ); }
        void addExtraSkillTreeID( const hashed_string& treeID ) { _listExtraSkillTree.push_back( CatalogKey<SkillTreeDef>( treeID ) ); }
        /** @brief 계정 기록을 직접 정합니다(테스트). nullptr 이면 `PlayerStatsSubsystem` 의 통계를 씁니다. `onBeginPlay` 앞에 부릅니다. */
        void setStats( PlayerStats* pStats ) { _pStatsOverride = pStats; }
        void setLinkRules( const hashed_string& record, const vector<GrowthLinkDef>& listLink )
        {
            _linkRecord = record;
            _listLink   = listLink;
        }
        void setProficiencyRules( const vector<hashed_string>& listAbility, const ExperienceCurveParams& proficiencyCurve, int32 experiencePerUse );

    private:
        AbilitySystemComponent* findAbilitySystem() const;
        /** @brief 성장 이펙트 하나를 @p level 에 맞춥니다. 레벨 1 이면 값이 없으므로 새로 걸지 않습니다. */
        void syncEffect( AbilitySystemComponent& ability, const hashed_string& effectID, int32 level ) const;
        /** @brief 어빌리티 하나를 지금 랭크 · 숙련에 맞춥니다(배우기 · 잊기 · 레벨). */
        void syncAbility( AbilitySystemComponent& ability, const hashed_string& abilityID );
        /** @brief 레벨 · 스탯 이펙트를 맞춥니다. */
        void syncAttributes();
        void handleAbilityEnded( const Ability& ability, bool bWasCancelled );
        /** @brief 계정 통계입니다. 통계를 쓰지 않는 호스트면 nullptr 입니다. */
        PlayerStats* findStats() const;
        /** @brief 내 레벨을 계정 기록(`_linkRecord`)에 올립니다. 최고 기록만 남습니다. */
        void submitLinkRecord();
        /** @brief 스킬 @p skillID 를 가진 트리의 번호입니다. */
        [[nodiscard]] optional<int32> acquireSkillTreeIndex( const hashed_string& skillID );
        /** @brief 스킬 랭크를 하나 올리거나(@p bUp) 내리고, 됐으면 적고 그 어빌리티를 맞춥니다. */
        SkillResult changeSkillRank( const hashed_string& skillID, bool bUp );
        /** @brief 트리 상태의 랭크 · 남은 점수를 상태에 적습니다(다른 트리의 랭크는 그대로). */
        void storeSkillRankList( const SkillTreeState& skills );
        /** @brief @p listRank 에서 빠진 전수 스킬을 @p inoutListGranted 에서 지우고, 거둘 점수를 돌려줍니다. */
        int32 reclaimGrantedPoints( const vector<SkillRank>& listRank, vector<hashed_string>& inoutListGranted );
        /** @brief 모든 트리의 랭크가 주는 어빌리티입니다(같은 어빌리티는 랭크를 더한다). */
        void collectTreeAbilities( vector<SkillRank>& outListAbility );
        /** @brief 저장 상태의 랭크가 모두 어느 트리에 들고 트리 규칙으로 닿는지입니다. */
        [[nodiscard]] bool validateSkillRankList( const CharacterGrowthState& state );
        /** @brief 퀵슬롯 · 매크로에 올린 앞 어빌리티를 새 것으로 바꿉니다. 다른 스킬이 앞 어빌리티를 아직 주면 그대로 둡니다. */
        void replaceSlotAbility( const hashed_string& fromID, const hashed_string& toID );
        /** @brief 진화한 어빌리티의 앞 어빌리티입니다(숙련은 그것으로 센다). 진화한 것이 아니면 그대로입니다. */
        hashed_string acquireBaseAbilityID( const hashed_string& abilityID );
        /** @brief 진화 조건의 계기 아이템 · 재료를 가진 가방입니다. 없으면 nullptr 입니다. */
        Inventory* findBag();
        /** @brief 저장 상태의 진화한 스킬이 모두 트리의 분기에 있는지입니다. */
        [[nodiscard]] bool validateSkillFormList( const vector<SkillForm>& listForm );
        /** @brief 트리 랭크가 남았으면 맞추고 없으면 배운 어빌리티를 잊습니다. */
        void syncOrRemoveAbility( const hashed_string& abilityID );
        /** @brief 초기화 비용을 냅니다. 지갑은 폰을 쥔 조종자 오브젝트(없으면 이 오브젝트)의 것입니다. */
        [[nodiscard]] bool trySpendResetCost( int64 cost );

    private:
        PROPERTY( CustomState )
        CharacterGrowthState _state{};

        PROPERTY()
        ExperienceCurveParams _levelCurve{ 100.0f, 1.5f, 0.0f, 99 };
        PROPERTY( Min = 0 )
        int32 _statPointsPerLevel{ 3 };
        PROPERTY( Min = 0 )
        int32 _skillPointsPerLevel{ 1 };
        PROPERTY()
        CatalogKey<AbilityEffectDef> _levelEffect{}; ///< 캐릭터 레벨을 이펙트 레벨로 받는 끝없는 이펙트(성장 표)
        PROPERTY()
        vector<GrowthStatDef> _listStat{};
        PROPERTY()
        AssetRef<SkillTreeCatalog> _skillTreeCatalog{};
        PROPERTY()
        CatalogKey<SkillTreeDef> _skillTree{};
        PROPERTY()
        vector<CatalogKey<SkillTreeDef>> _listExtraSkillTree{};
        PROPERTY()
        vector<hashed_string> _listProficiencyAbility{};
        PROPERTY()
        ExperienceCurveParams _proficiencyCurve{ 100.0f, 1.0f, 0.0f, 10 };
        PROPERTY( Min = 0 )
        int32 _proficiencyExperiencePerUse{ 1 };
        PROPERTY()
        hashed_string _linkRecord{}; ///< 내 레벨을 적는 통계(비면 기부하지 않는다). 같은 id 의 연계는 받지 않는다
        PROPERTY()
        vector<GrowthLinkDef> _listLink{};

        PROPERTY( Transient )
        SharedAssetRef<SkillTreeCatalog> _pSkillTreeShared{};
        PROPERTY( Transient )
        const SkillTreeCatalog* _pCatalogOverride{ nullptr };
        PROPERTY( Transient )
        Subscription _abilityEndedSubscription{};
        PROPERTY( Transient )
        PlayerStats* _pStatsOverride{ nullptr };
    };

    /** @brief `growth.addExperience` 의 칸입니다. */
    REFLECT()
    struct SW_GAME_API GrowthExperienceParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1, Tooltip = "Experience to add" )
        int32 _amount{ 1 };
    };

    /** @brief `growth.allocateStat` 의 칸입니다. */
    REFLECT()
    struct SW_GAME_API GrowthStatParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Stat id of the growth component" )
        hashed_string _statID{};
        PROPERTY( Min = 1, Tooltip = "Points to spend" )
        int32 _points{ 1 };
    };

    /** @brief `growth.rankUpSkill` · `growth.rankDownSkill` 의 칸입니다. */
    REFLECT()
    struct SW_GAME_API GrowthSkillParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Skill id in the skill tree" )
        hashed_string _skill{};
    };

    /** @brief `growth.addAbilityExperience` 의 칸입니다(숙련 아이템). */
    REFLECT()
    struct SW_GAME_API GrowthProficiencyParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Ability id" )
        hashed_string _ability{};
        PROPERTY( Required, Min = 1, Tooltip = "Proficiency experience to add" )
        int32 _amount{ 1 };
    };
} // namespace sw
