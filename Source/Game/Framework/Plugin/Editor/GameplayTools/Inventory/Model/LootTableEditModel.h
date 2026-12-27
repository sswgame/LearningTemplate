/**
 * @file LootTableEditModel.h
 * @brief 전리품 테이블(`*.loot.xml`)의 편집 모델 — 테이블마다 줄의 몫(한 번 뽑을 때)과 나올 확률(한 번 굴릴 때), 가중치 · 확률 편집. ImGui 를 모릅니다.
 * @details 값과 확률은 런타임 카탈로그(`LootCatalog`)의 것이다. 아이템의 확률은 안쪽 테이블과 항상 주는 줄까지 치는 `LootCatalog::computeDropChance` 를 그대로 쓴다 — 창이 보이는 수와 도감이 보이는 수가 같다.
 *          통화 · 테이블 줄은 그 줄이 한 번이라도 뽑힐 확률이다(`LootCatalog::computeMissChance`). 범위의 판정은 로더의 것이고 기반(`CatalogDomainEditModel`)이 로더가 거절하는 편집을 넣지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"

namespace sw::editor
{
    /** @brief 테이블의 줄 하나(`<Entry>` · `<Always>`)입니다. */
    struct LootEntryRow
    {
        string  _label;              ///< 주는 것 — 아이템 id, 통화 · 안쪽 테이블은 종류를 앞에 붙인다(`currency: Coins`)
        float32 _value{ 0.0f };      ///< 고치는 값 — `<Entry>` 는 가중치(`weight`), `<Always>` 는 확률(`chance`)
        float32 _share{ 0.0f };      ///< 한 번 뽑을 때의 몫(0..1). `<Always>` 는 확률 그대로다
        float32 _dropChance{ 0.0f }; ///< 테이블을 한 번 굴릴 때 나올 확률(0..1)
        int32   _element{ 0 };       ///< 원소 번호
        bool    _bAlways{ false };   ///< `<Always>` 줄이다
    };

    /** @brief 테이블 하나의 줄입니다. 번호는 런타임 카탈로그(`LootCatalog::getAt`)와 같다. */
    struct LootTableRow
    {
        vector<LootEntryRow> _listEntry;         ///< `<Entry>`(문서 순서) 다음에 `<Always>`(문서 순서)
        float32              _noneShare{ 0.0f }; ///< 한 번 뽑을 때 아무것도 나오지 않을 몫(0..1)
        int32                _element{ 0 };      ///< `<Table>` 원소 번호
    };

    /**
     * @class LootTableEditModel
     * @brief 파일 머리말 참고. 줄 번호는 그 테이블의 `_listEntry` 번호다.
     */
    class LootTableEditModel final : public CatalogDomainEditModel
    {
    public:
        explicit LootTableEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction = {} );

        /** @brief 런타임 로더가 읽은 테이블입니다. `getTableRows` 가 비었으면(읽지 못한 문서) 보지 않는다. */
        const LootCatalog&          getCatalog() const { return _catalog; }
        const vector<LootTableRow>& getTableRows() const { return _listTable; }

        /** @brief 줄의 가중치(`<Entry>`)나 확률(`<Always>`)을 적습니다. 지금 값과 같으면 단계를 남기지 않고 false 입니다. */
        [[nodiscard]] bool setEntryValue( uint32 table, uint32 entry, float32 value );
        /** @brief 아무것도 나오지 않을 가중치(`none`)를 적습니다. 지금 값과 같으면 단계를 남기지 않고 false 입니다. */
        [[nodiscard]] bool setNoneWeight( uint32 table, float32 weight );

    private:
        bool loadRuntime( string_view text ) override;
        void rebuildRows() override;

    private:
        LootCatalog          _catalog;   ///< 지금 원문을 런타임 로더로 읽은 사본
        vector<LootTableRow> _listTable; ///< 테이블(카탈로그 순서 = 문서 순서)
    };
} // namespace sw::editor
