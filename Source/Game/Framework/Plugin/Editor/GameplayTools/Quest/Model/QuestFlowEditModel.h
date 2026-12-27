/**
 * @file QuestFlowEditModel.h
 * @brief 퀘스트 카탈로그(`*.quests.xml`)의 편집 모델 — 퀘스트마다의 단계와 흐름(다음 단계 · 선택지), 단계의 글 · 제한 시간 · 끝 표시. ImGui 를 모릅니다.
 * @details 값은 런타임(`QuestCatalog`)이 읽은 것이다. 끝나지 못하는 단계 · 겹친 선택지 · 재도전 정책의 판정은 로더의 것이고 기반(`CatalogDomainEditModel`)이 그런 편집을 넣지 않는다.
 *          없는 단계를 가리키는 흐름이 남으면 로더(참조 표 `data_catalog_references.xml`)가 거절하므로, 단계를 뺄 때 그것을 가리키던 흐름을 이 모델이 함께 고친다.
 *          단계 id 를 바꾸는 명령은 없다: 세이브의 퀘스트 일지가 id 로 단계를 가리킨다. 목표 · 보상 · 퀘스트의 선행과 재도전 칸은 카탈로그 편집기의 표에서 고친다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h"

#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"

namespace sw::editor
{
    /** @brief 선택지 하나입니다. */
    struct QuestBranchRow
    {
        string           _choice{};
        optional<uint32> _next{}; ///< 고르면 넘어갈 단계 번호. 적지 않았으면 비어 있다
        int32            _element{ 0 };
    };

    /** @brief 단계 하나입니다. */
    struct QuestStageRow
    {
        string                 _id{};
        string                 _text{};
        vector<string>         _listObjective{}; ///< 목표 한 줄 요약(`Deliver herb_wild x1`)
        vector<QuestBranchRow> _listBranch{};
        optional<uint32>       _next{};            ///< 목표를 다 하면 넘어갈 단계 번호. 없으면 비어 있다
        float32                _timeLimit{ 0.0f }; ///< 초. 0 이면 제한이 없다
        int32                  _depth{ 0 };        ///< 첫 단계에서 흐름을 따라 가장 짧게 닿는 걸음 수 — 그래프의 열. 닿지 못하면 0
        int32                  _element{ 0 };
        bool                   _bReachable{ false }; ///< 첫 단계에서 흐름을 따라 닿는다
        bool                   _bComplete{ false };
        bool                   _bFail{ false };
        bool                   _bCheckpoint{ false };
    };

    /** @brief 단계에서 나가는 흐름 하나를 가리킵니다(`QuestFlowEditModel::removeLinks`). */
    struct QuestFlowLink
    {
        uint32           _stage{ 0 };
        optional<uint32> _branch{}; ///< 선택지 번호. 비어 있으면 다음 단계(`next`)
    };

    /** @brief 퀘스트 하나입니다. */
    struct QuestRow
    {
        string                _id{};
        vector<QuestStageRow> _listStage{};
        int32                 _element{ 0 };
        QuestRetryPolicy      _retryPolicy{ QuestRetryPolicy::Immediate };
    };

    /**
     * @class QuestFlowEditModel
     * @brief 파일 머리말 참고.
     */
    class QuestFlowEditModel final : public CatalogDomainEditModel
    {
    public:
        explicit QuestFlowEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction = {} );

        const vector<QuestRow>& getQuestRows() const { return _listQuest; }
        /** @brief 단계 행입니다. 그런 퀘스트 · 단계가 없으면 nullptr 입니다(포인터는 다음 편집 명령까지 유효하다). */
        const QuestStageRow* findStage( uint32 quest, uint32 stage ) const;

        /** @brief 새 완료 단계를 퀘스트 끝에 더하고 그 번호를 돌려줍니다(아직 닿는 흐름이 없다). 넣지 못했으면 비어 있습니다. */
        [[nodiscard]] optional<uint32> addStage( uint32 quest );
        /**
         * @brief 단계들을 빼고 그것을 가리키던 흐름을 뺀 단계 다음의 남는 단계로 잇습니다(되돌리기 한 단계). 남는 단계가 없으면 흐름도 뺀다.
         * @details 재도전 표시(`checkpoint`)가 모두 빠지면 퀘스트의 `retry` 도 함께 뺀다(`setStageCheckpoint` 와 같은 규칙).
         *          흐름이 빠져 끝나지 못하는 단계가 남거나 퀘스트의 마지막 단계면 로더가 거절합니다.
         */
        [[nodiscard]] bool removeStages( uint32 quest, const vector<uint32>& listStage );
        /** @brief 목표를 다 하면 넘어갈 단계를 적습니다. 지금 값과 같으면 false 입니다. */
        [[nodiscard]] bool setNext( uint32 quest, uint32 stage, uint32 next );
        /** @brief 단계 @p next 로 가는 새 선택지를 더합니다. */
        [[nodiscard]] bool addBranch( uint32 quest, uint32 stage, uint32 next );
        /** @brief 흐름 @p listLink 를 뺍니다(되돌리기 한 단계). 선택지는 갈 단계가 있어야 하므로 선택지째 빠진다. 없는 흐름이 섞여 있으면 아무것도 빼지 않고 false 입니다. */
        [[nodiscard]] bool removeLinks( uint32 quest, const vector<QuestFlowLink>& listLink );
        [[nodiscard]] bool setBranchNext( uint32 quest, uint32 stage, uint32 branch, uint32 next );
        /** @brief 선택지의 이름을 적습니다. 비었거나 같은 단계의 다른 선택지와 같으면 로더가 거절합니다. */
        [[nodiscard]] bool setBranchChoice( uint32 quest, uint32 stage, uint32 branch, string_view choice );
        /** @brief 일지에 보일 글을 적습니다. 빈 글이면 칸을 뺀다. */
        [[nodiscard]] bool setStageText( uint32 quest, uint32 stage, string_view text );
        /** @brief 제한 시간(초)을 적습니다. 0 이면 칸을 뺀다(제한이 없다). */
        [[nodiscard]] bool setStageTimeLimit( uint32 quest, uint32 stage, float32 seconds );
        [[nodiscard]] bool setStageComplete( uint32 quest, uint32 stage, bool bComplete );
        [[nodiscard]] bool setStageFail( uint32 quest, uint32 stage, bool bFail );
        /**
         * @brief 재도전이 다시 시작하는 단계 표시입니다. 첫 표시를 켜면 퀘스트의 `retry` 를 `Checkpoint` 로, 마지막 표시를 끄면 `retry` 를 빼는 것까지 되돌리기 한 단계입니다.
         * @details 로더는 둘 중 하나만 있는 퀘스트를 받지 않는다 — 따로 고치면 어느 쪽도 먼저 넣을 수 없다.
         */
        [[nodiscard]] bool setStageCheckpoint( uint32 quest, uint32 stage, bool bCheckpoint );

    private:
        bool loadRuntime( string_view text ) override;
        void rebuildRows() override;
        /** @brief 첫 단계에서 흐름을 따라 걸으며 단계마다의 걸음 수를 채웁니다. */
        static void computeDepth( QuestRow& quest );
        /** @brief 단계의 참 · 거짓 칸을 적습니다. 거짓이면 칸을 뺀다. */
        [[nodiscard]] bool setStageFlag( uint32 quest, uint32 stage, string_view attribute, bool bValue );

    private:
        QuestCatalog     _catalog;   ///< 지금 원문을 런타임 로더로 읽은 사본
        vector<QuestRow> _listQuest; ///< 퀘스트(문서 순서)
    };
} // namespace sw::editor
