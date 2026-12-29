/**
 * @file BossRaidBuild.h
 * @brief 출정 전 고르기 — 직업 · 스킬 갈래(트라이포드) · 각인 · 보석입니다.
 * @details 갈래는 스킬 트리(`SkillTreeState`)가 판정합니다(그룹당 하나 · 단 잠금 · 점수 상한). 여기서는 고른 마디 id 만 들고 있습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BossRaidCatalog;
    class SkillTreeCatalog;
    struct BossRaidClassDef;
    struct BossRaidRules;
    struct BossRaidSkillDef;
    struct SkillTreeDef;

    /** @brief 스킬 칸에 끼운 보석입니다. 적힌 차례로 넘어가며, 보석마다의 글 · 효과는 `BossRaidGemRow` 하나입니다. */
    ENUM()
    enum class BossRaidGemType : uint8
    {
        None = 0,
        Damage,
        Cooldown,
        Count,
    };

    /** @brief 보석 하나의 글 · 효과 줄입니다. 효과 칸이 nullptr 이면 그 값은 바뀌지 않습니다. */
    struct SW_KIT_API BossRaidGemRow
    {
        const utf8* _pLabelKey;
        float32 BossRaidRules::* _pDamageBonus;
        float32 BossRaidRules::* _pCooldownCut;

        static const BossRaidGemRow& get( BossRaidGemType type );
    };

    /** @brief 출정 구성 하나입니다. */
    REFLECT()
    class SW_KIT_API BossRaidBuild
    {
    public:
        REFLECT_BODY();

        /** @brief 첫 직업, 갈래 · 각인 · 보석 없음으로 맞춥니다. */
        void reset( const BossRaidCatalog& catalog );

        /** @brief 직업을 @p step 만큼 넘기고 갈래 · 보석을 비웁니다. */
        void cycleClass( const BossRaidCatalog& catalog, int32 step );
        /** @brief 스킬 @p skillIndex 의 갈래 묶음 @p group 에서 다음으로 배울 수 있는 마디를 고릅니다(없음 포함). */
        [[nodiscard]] bool cycleSkillModifier( const BossRaidCatalog& catalog, const SkillTreeDef& tree, int32 skillIndex, const hashed_string& group );
        /** @brief 각인 단계를 0..최대에서 넘깁니다. 점수 상한을 넘는 단계는 건너뜁니다. */
        void cycleEngraving( const BossRaidCatalog& catalog, int32 engravingIndex );
        /** @brief 스킬의 보석을 넘깁니다. 보석 수 상한을 넘으면 비웁니다. */
        void cycleGem( const BossRaidCatalog& catalog, int32 skillIndex );

        /** @brief 이 스킬의 갈래 묶음 이름(트리 순서, 겹침 없음)입니다. */
        static void collectTripodGroups( const BossRaidSkillDef& skill, const SkillTreeDef& tree, vector<hashed_string>& outListGroup );
        /** @brief 고른 갈래 가운데 @p group 의 마디입니다. 없으면 빈 이름입니다. */
        hashed_string findSelectedSkillModifier( const BossRaidSkillDef& skill, const SkillTreeDef& tree, const hashed_string& group ) const;

        int32                        getClassIndex() const { return _classIndex; }
        const vector<hashed_string>& getSkillModifiers() const { return _listTripod; }
        int32                        getEngravingLevel( int32 index ) const;
        BossRaidGemType              getGem( int32 skillIndex ) const;

    private:
        PROPERTY( RuntimeState )
        int32 _classIndex{ 0 };
        PROPERTY( RuntimeState )
        vector<hashed_string> _listTripod{};
        PROPERTY( RuntimeState )
        vector<int32> _listEngravingLevel{};
        PROPERTY( RuntimeState )
        vector<BossRaidGemType> _listGem{};
    };
} // namespace sw
