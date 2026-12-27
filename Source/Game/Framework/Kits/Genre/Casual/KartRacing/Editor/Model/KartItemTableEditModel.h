/**
 * @file KartItemTableEditModel.h
 * @brief 카트 아이템 표(`*.kartitems.xml`)의 편집 모델 — 순위 구간과 그 구간의 뽑기 줄을 더하고 빼며, 줄마다 상자 하나에서 나올 확률을 줍니다. ImGui 를 모릅니다.
 * @details 확률은 게임이 굴리는 표(`KartItemCatalog::computeTableChance`) 그대로다 — 창이 보이는 수와 경기의 수가 같다. 범위 · 아이템 id · 가중치는 반사 칸 줄
 *          (`CatalogDomainEditModel::collectFieldRows`, 정의 `KartRankRangeDef` · `WeightedItemParams`)로 고친다. 규칙(같은 구간 두 번 · 빈 표 · 음수 가중치)의 판정은 로더의 것이고
 *          기반이 로더가 거절하는 편집을 넣지 않는다. 언리얼 DataTable 편집기에 행의 뜻(확률)을 더한 자리이고, 코스(`*.karttracks.xml`)와는 다른 파일이라 창도 따로다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartItemCatalog.h"

namespace sw::editor
{
    /** @brief 순위 구간 하나(`<RankTable from to>`)의 원소입니다. 번호는 런타임 표(`KartItemCatalog::getRankTables`)와 같다. */
    struct KartRankTableRow
    {
        vector<int32> _listEntry;    ///< `<Entry>` 원소(문서 순서)
        int32         _element{ 0 }; ///< `<RankTable>` 원소 번호
    };

    /**
     * @class KartItemTableEditModel
     * @brief 파일 머리말 참고. 줄 번호는 그 구간의 `_listEntry` 번호다.
     */
    class KartItemTableEditModel final : public CatalogDomainEditModel
    {
    public:
        explicit KartItemTableEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction = {} );

        /** @brief 런타임 로더가 읽은 표입니다. `getRankRows` 가 비었으면(읽지 못한 문서) 보지 않는다. */
        const KartItemCatalog&          getCatalog() const { return _catalog; }
        const vector<KartRankTableRow>& getRankRows() const { return _listRank; }
        /** @brief 구간 @p rank 의 범위입니다(반사 칸 줄이 읽는 값). 없는 번호는 정의의 기본값입니다. */
        KartRankRangeDef makeRange( uint32 rank ) const;
        /** @brief 줄의 `<Entry>` 원소 번호입니다. 없는 구간 · 줄이면 비어 있습니다. */
        [[nodiscard]] optional<int32> findEntryElement( uint32 rank, uint32 entry ) const;
        /** @brief 줄에 적힌 아이템 id 글입니다. 없는 줄이면 빈 글입니다. */
        string_view getEntryItem( uint32 rank, uint32 entry ) const;
        /** @brief 구간의 표를 한 번 굴릴 때(상자 하나) 줄의 아이템이 나올 확률(0..1)입니다. 같은 아이템을 여러 줄에 적었으면 그 합이다. 없는 줄은 0 입니다. */
        float32 computeEntryChance( uint32 rank, uint32 entry ) const;

        /** @brief 구간 @p rank 를 줄째 복사해 바로 뒤에 놓습니다. 새 구간의 범위는 가장 뒤 순위 다음 한 자리다(같은 범위는 로더가 거절한다). */
        [[nodiscard]] bool addRank( uint32 rank );
        /** @brief 구간을 줄째 뺍니다. 마지막 하나는 빼지 않는다(구간 없는 파일은 경기가 아이템을 주지 못한다). */
        [[nodiscard]] bool removeRank( uint32 rank );
        /** @brief 줄 @p entry 를 복사해 바로 뒤에 놓습니다(창이 반사 칸 줄에서 아이템 id · 가중치를 고쳐 적는다). */
        [[nodiscard]] bool addEntry( uint32 rank, uint32 entry );
        /** @brief 줄을 뺍니다. 구간의 마지막 줄은 로더가 빈 표로 거절해 남는다. */
        [[nodiscard]] bool removeEntry( uint32 rank, uint32 entry );

    private:
        bool loadRuntime( string_view text ) override;
        void rebuildRows() override;

    private:
        KartItemCatalog          _catalog;  ///< 지금 원문을 런타임 로더로 읽은 사본
        vector<KartRankTableRow> _listRank; ///< 순위 구간(표 순서 = 문서 순서)
    };
} // namespace sw::editor
