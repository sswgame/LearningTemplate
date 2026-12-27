/**
 * @file SkillTreeEditModel.h
 * @brief 스킬 트리 카탈로그(`*.skilltrees.xml`)의 편집 모델 — 트리마다의 스킬과 선행 조건(스킬 · 랭크), 비용 · 레벨 · 층 칸. ImGui 를 모릅니다.
 * @details 값은 런타임(`SkillTreeCatalog`)이 읽은 것이다. 선행 글(`requires="basic:2,stance"`)도 런타임이 푼 목록에서 다시 지어 랭크를 지킨다.
 *          순환 · 닿을 수 없는 랭크 · 없는 선행의 판정은 로더(`SkillTreeDef::collectUnlearnableSkills`)의 것이고 기반(`CatalogDomainEditModel`)이 그런 편집을 넣지 않는다.
 *          스킬 id 를 바꾸는 명령은 없다: 세이브(`SkillRank::_id`)와 게임 코드 · 다른 카탈로그가 id 로 스킬을 가리켜 이 파일만 고치면 끊긴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/SkillTreeCatalog.h"

namespace sw::editor
{
    /** @brief 선행 조건 하나입니다. */
    struct SkillRequirementRow
    {
        uint32 _skill{ 0 }; ///< 같은 트리의 `_listSkill` 번호
        int32  _rank{ 1 };
    };

    /** @brief 스킬 하나가 요구하는 선행 하나를 가리킵니다(`SkillTreeEditModel::removeRequirements`). */
    struct SkillRequirementLink
    {
        uint32 _skill{ 0 };
        uint32 _required{ 0 };
    };

    /** @brief 스킬 하나입니다. */
    struct SkillRow
    {
        string                      _id{};
        string                      _name{}; ///< 원문의 `name`. 적지 않았으면 빈 글이다(런타임은 id 를 쓴다)
        string                      _group{};
        string                      _ability{};
        vector<SkillRequirementRow> _listRequirement{};
        int32                       _maxRank{ 1 };
        int32                       _cost{ 1 };
        int32                       _requiredLevel{ 0 };
        int32                       _requiredSpent{ 0 };
        int32                       _depth{ 0 }; ///< 선행 사슬의 가장 긴 깊이(`SkillTreeDef::computeDepth`) — 그래프의 열
        int32                       _element{ 0 };

        /** @brief 선행 스킬이 @p required 인 조건의 번호입니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findRequirement( uint32 required ) const;
    };

    /** @brief 트리 하나입니다. */
    struct SkillTreeRow
    {
        string           _id{};
        vector<SkillRow> _listSkill{};
        int32            _element{ 0 };
    };

    /**
     * @class SkillTreeEditModel
     * @brief 파일 머리말 참고.
     */
    class SkillTreeEditModel final : public CatalogDomainEditModel
    {
    public:
        // `setSkillText` · `setSkillInteger` 가 받는 속성 이름 — 런타임 `SkillDef` 의 PROPERTY 이름이다
        static constexpr const utf8* kNameAttribute    = "name";
        static constexpr const utf8* kGroupAttribute   = "group";
        static constexpr const utf8* kAbilityAttribute = "ability";
        static constexpr const utf8* kMaxRankAttribute = "maxRank";
        static constexpr const utf8* kCostAttribute    = "cost";
        static constexpr const utf8* kLevelAttribute   = "level";
        static constexpr const utf8* kSpentAttribute   = "spent";

        explicit SkillTreeEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction = {} );

        const vector<SkillTreeRow>& getTreeRows() const { return _listTree; }
        /** @brief 스킬 행입니다. 그런 트리 · 스킬이 없으면 nullptr 입니다(포인터는 다음 편집 명령까지 유효하다). */
        const SkillRow* findSkill( uint32 tree, uint32 skill ) const;

        /** @brief 선행이 없는 새 스킬을 트리 끝에 더하고 그 번호를 돌려줍니다. 넣지 못했으면 비어 있습니다. */
        [[nodiscard]] optional<uint32> addSkill( uint32 tree );
        /** @brief 스킬들을 빼고 그것을 요구하던 선행 조건도 함께 뺍니다(되돌리기 한 단계). 조건을 남기면 영원히 배울 수 없는 스킬이 되어 로더가 거절한다. */
        [[nodiscard]] bool removeSkills( uint32 tree, const vector<uint32>& listSkill );
        /** @brief 스킬이 @p required 의 랭크 1 을 요구하게 합니다. 자기 자신 · 이미 있는 선행이면 false 이고, 순환이면 로더가 거절합니다. */
        [[nodiscard]] bool addRequirement( uint32 tree, uint32 skill, uint32 required );
        /** @brief 선행 @p listLink 를 뺍니다(되돌리기 한 단계). 없는 선행이 섞여 있으면 아무것도 빼지 않고 false 입니다. */
        [[nodiscard]] bool removeRequirements( uint32 tree, const vector<SkillRequirementLink>& listLink );
        /** @brief 선행 @p required 에 요구하는 랭크를 적습니다. 그 스킬의 최대 랭크보다 높으면 로더가 거절합니다. */
        [[nodiscard]] bool setRequirementRank( uint32 tree, uint32 skill, uint32 required, int32 rank );
        /** @brief 스킬의 글 칸(`name` · `group` · `ability`)을 적습니다. 빈 글이면 칸을 뺀다. */
        [[nodiscard]] bool setSkillText( uint32 tree, uint32 skill, string_view attribute, string_view value );
        /** @brief 스킬의 수 칸(`maxRank` · `cost` · `level` · `spent`)을 적습니다. 범위는 로더가 가린다. */
        [[nodiscard]] bool setSkillInteger( uint32 tree, uint32 skill, string_view attribute, int32 value );

    private:
        bool loadRuntime( string_view text ) override;
        void rebuildRows() override;
        /** @brief 선행 목록을 원문의 글(`basic:2,stance`)로 짓습니다. 랭크 1 은 적지 않는다. */
        static string makeRequirementText( const SkillTreeRow& tree, const vector<SkillRequirementRow>& listRequirement );
        /** @brief 스킬의 선행 목록을 통째로 적습니다. 비면 칸을 뺀다. */
        [[nodiscard]] bool setRequirements( uint32 tree, uint32 skill, const vector<SkillRequirementRow>& listRequirement );
        /** @brief 선행 @p listLink 와 원소 @p listRemovedElement 를 한 단계로 뺍니다. */
        [[nodiscard]] bool removeLinksAndElements( uint32 tree, const vector<SkillRequirementLink>& listLink, vector<int32> listRemovedElement );

    private:
        SkillTreeCatalog     _catalog;  ///< 지금 원문을 런타임 로더로 읽은 사본
        vector<SkillTreeRow> _listTree; ///< 트리(문서 순서)
    };
} // namespace sw::editor
