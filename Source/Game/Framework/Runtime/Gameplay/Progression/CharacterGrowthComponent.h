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

#include "Game/Framework/Runtime/Gameplay/Progression/LevelProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/SkillTreeCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Ability;
    class AbilitySystemComponent;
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

    /** @brief 캐릭터 하나의 성장 상태입니다(세이브 · 리플레이가 싣는다). */
    REFLECT()
    struct SW_GAME_API CharacterGrowthState
    {
        REFLECT_BODY();

        static constexpr FormatDesc kStateFormat{ "GROW" };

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
        /** @brief 배운 스킬을 모두 되돌리고 점수를 돌려받습니다. 배운 것이 없으면 false 입니다. */
        [[nodiscard]] bool resetSkills();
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
        /** @brief 이 캐릭터의 스킬 트리입니다(카탈로그를 처음 읽는다). 없으면 nullptr 입니다. */
        const SkillTreeDef* acquireSkillTree();
        /** @brief 지금 상태의 랭크로 세운 스킬 트리 상태입니다. 트리가 없거나 랭크가 트리에 맞지 않으면 비어 있습니다. 화면은 까닭(`evaluateRankUp`)을 여기서 읽는다. */
        optional<SkillTreeState> makeSkillState( const CharacterGrowthState& state );

        /** @brief 스킬 트리 카탈로그를 직접 정합니다(테스트). nullptr 이면 `_skillTreeCatalog` 경로의 공유 캐시를 씁니다. */
        void setSkillTreeCatalog( const SkillTreeCatalog* pCatalog ) { _pCatalogOverride = pCatalog; }
        /** @brief 성장 설정을 코드로 정합니다(테스트 · 코드로 만드는 캐릭터). 데이터는 씬의 속성으로 적습니다. */
        void setRules( const ExperienceCurveParams& levelCurve, int32 statPointsPerLevel, int32 skillPointsPerLevel, const hashed_string& levelEffect,
                       const vector<GrowthStatDef>& listStat );
        void setSkillTreeID( const hashed_string& treeID ) { _skillTree = CatalogKey<SkillTreeDef>( treeID ); }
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
