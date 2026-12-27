/**
 * @file SpawnTableEditModel.h
 * @brief 스폰 표(`*.spawns.xml`)의 편집 모델 — 항목이 나오기 시작하는 시각과 예산 곡선의 키를 시간축에서 옮깁니다. ImGui 를 모릅니다.
 * @details 값은 런타임 표(`SpawnTable`)가 읽은 것을 쓴다(`<Entry>` 는 문서 순서로 들어가 번호가 맞는다). 예산이 쌓이는 빠르기는 감독과 같은 `분당 예산 × 곡선 배율` 이다.
 *          무엇이 언제 나오는지는 흉내 내지 않는다 — 감독(`SpawnDirector`)의 난수 · 살아 있는 수 · 태그 거르기에 매여 표만 보고는 정해지지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h"

#include "Game/Framework/Runtime/Character/AI/SpawnDirector.h"

namespace sw::editor
{
    /**
     * @class SpawnTableEditModel
     * @brief 파일 머리말 참고. 항목 번호는 `SpawnTable::getEntries`, 키 번호는 `SpawnTable::getCurve` 의 번호다. 시각은 초다.
     */
    class SpawnTableEditModel final : public CatalogDomainEditModel
    {
    public:
        explicit SpawnTableEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction = {} );

        /** @brief 런타임 로더가 읽은 표입니다. 읽지 못한 문서면(`isRuntimeLoaded` 가 false) 보지 않는다. */
        const SpawnTable& getTable() const { return _table; }
        /** @brief 항목의 `<Entry>` 원소 번호입니다. 읽지 못한 문서면 비어 있다. */
        const vector<int32>& getEntryElements() const { return _listEntryElement; }
        /** @brief 예산 곡선 키의 `<Key>` 원소 번호(시각 순)입니다. 곡선이 없으면 비어 있다. */
        const vector<int32>& getKeyElements() const { return _listKeyElement; }
        /** @brief 표 루트의 칸 값입니다(창이 반사 칸으로 그린다). */
        SpawnTableRootParams makeRootParams() const;
        /** @brief 시각 @p time 에 1 분 동안 쌓이는 예산입니다. */
        float32 computeBudgetRate( float32 time ) const { return _table.getBudgetPerMinute() * _table.computeScale( time ); }
        /** @brief 시간축이 보일 끝(초)입니다 — 가장 늦은 시작 시각 · 키 뒤에 끌어 옮길 여유를 둔다. */
        float32 computeViewEnd() const;

        /** @brief 항목이 나오기 시작하는 시각(`minTime`)을 @p delta 초 옮깁니다(0 에서 멈춘다). 바뀐 것이 없으면 false 입니다. */
        [[nodiscard]] bool moveEntryStart( uint32 entry, float32 delta );
        /** @brief 예산 곡선의 키를 @p delta 초 옮깁니다(0 에서 멈춘다). 다른 키를 넘어가면 번호가 바뀐다. 바뀐 것이 없으면 false 입니다. */
        [[nodiscard]] bool moveCurveKey( uint32 key, float32 delta );

    private:
        bool loadRuntime( string_view text ) override;
        void rebuildRows() override;

    private:
        SpawnTable    _table;            ///< 지금 원문을 런타임 로더로 읽은 사본
        vector<int32> _listEntryElement; ///< `<Entry>` 원소(문서 순서)
        vector<int32> _listKeyElement;   ///< `<Curve>` 의 `<Key>` 원소(시각 순)
    };
} // namespace sw::editor
