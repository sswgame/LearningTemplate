/**
 * @file RhythmChartEditModel.h
 * @brief 리듬 채보(`*.chart.xml`)의 편집 모델 — 노트 놓기 · 지우기 · 옮기기, 롱노트의 길이, 시간축이 보이는 박 범위. ImGui 를 모릅니다.
 * @details 노트는 원문의 `<Note>` 하나가 한 행이다(런타임은 노트를 박 · 레인 순으로 정렬해 번호가 문서와 맞지 않는다). 레인 수 · 마디선 · 판정 수는 런타임 채보(`RhythmChart`)가 읽은 것을 쓴다.
 *          레인 범위 · 같은 레인의 겹침 · 빈 채보의 판정은 로더의 것이고 기반(`CatalogDomainEditModel`)이 로더가 거절하는 편집을 넣지 않는다.
 *          StepMania 편집 모드 · ArrowVortex · osu!mania 편집기가 박 격자에 노트를 놓는 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h"

#include "Game/Framework/Kits/Genre/Casual/Rhythm/RhythmChart.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 노트에서 끄는 자리입니다. 탭 노트는 통째로만 옮긴다. */
    ENUM()
    enum class RhythmNoteEdge : uint8
    {
        Start, ///< 롱노트의 시작(끝은 그대로)
        End,   ///< 롱노트의 끝
        Span,  ///< 노트 통째(길이는 그대로)
    };

    /** @brief 채보의 노트 하나입니다(`<Note lane beat [endBeat]>` — 문서 순서). */
    struct RhythmNoteRow
    {
        float32 _beat{ 0.0f };
        float32 _endBeat{ 0.0f }; ///< 롱노트의 끝 박(탭 노트는 `_beat` 와 같다)
        int32   _lane{ 0 };
        int32   _element{ 0 }; ///< `<Note>` 원소 번호
        bool    _bLong{ false };
    };

    /** @brief 채보 시간축이 보이는 박 범위입니다(보기 상태 — 기록하지 않는다). 확대 · 이동은 시간축 위젯의 요청을 받아 여기서 한다. */
    struct RhythmChartViewRange
    {
        static constexpr float64 kDefaultBeats = 16.0; ///< 처음 보이는 폭(4/4 네 마디)
        static constexpr float64 kMinBeats     = 2.0;  ///< 가장 좁게 확대한 폭

        float64 _begin{ 0.0 };
        float64 _end{ kDefaultBeats };

        /** @brief 폭을 @p factor 배로 바꿉니다. 폭의 @p anchor(0..1) 자리에 있는 박은 제자리에 둔다. [0, @p totalBeats] 밖으로 나가지 않는다. */
        void zoom( float32 factor, float32 anchor, float64 totalBeats );
        /** @brief 폭은 그대로 두고 @p deltaBeats 만큼 옮깁니다. [0, @p totalBeats] 밖으로 나가지 않는다. */
        void scroll( float64 deltaBeats, float64 totalBeats );
    };

    /**
     * @class RhythmChartEditModel
     * @brief 파일 머리말 참고. 노트 번호는 `getNoteRows()` 의 번호다(문서 순서 — 새 노트는 끝에 붙는다).
     */
    class RhythmChartEditModel final : public CatalogDomainEditModel
    {
    public:
        /** @brief 탭 노트를 롱노트로 바꿀 때의 길이(박)입니다. */
        static constexpr float32 kNewLongNoteBeats = 1.0f;

        explicit RhythmChartEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction = {} );

        /** @brief 런타임 로더가 읽은 채보입니다(마디선 · 판정 수 · 곡 길이). `getLaneCount` 가 0 이면(읽지 못한 문서) 보지 않는다. */
        const RhythmChart&           getChart() const { return _chart; }
        const vector<RhythmNoteRow>& getNoteRows() const { return _listNote; }
        /** @brief 레인 수입니다. 읽지 못한 문서는 0 입니다. */
        int32  getLaneCount() const { return isRuntimeLoaded() ? _chart.getLaneCount() : 0; }
        uint32 getLongNoteCount() const;
        /** @brief 마지막 노트(롱노트는 끝)의 박입니다. 노트가 없으면 0 입니다. */
        float32 getEndBeat() const;
        /** @brief 레인 @p lane 에서 박 @p beat 를 차지한 노트(탭은 그 박, 롱노트는 시작부터 끝까지)의 번호입니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findNoteAt( int32 lane, float32 beat ) const;

        /**
         * @brief 레인 @p lane 의 박 @p beat 에 탭 노트를 놓습니다. 새 노트의 번호를 돌려줍니다.
         * @details 레인이 범위 밖이거나 박이 음수거나 그 자리를 이미 노트가 차지했으면 로더에 묻지 않고 비어 있습니다(그 자리의 노트는 `findNoteAt`).
         */
        [[nodiscard]] optional<uint32> addNote( int32 lane, float32 beat );
        /** @brief 노트를 뺍니다. 마지막 남은 노트는 빼지 못한다(빈 채보는 로더가 거절한다). */
        [[nodiscard]] bool removeNote( uint32 note );
        /**
         * @brief 노트의 @p edge 를 @p deltaBeat 만큼 끕니다. 박 0 앞으로는 가지 않고, 롱노트는 @p minLengthBeats 보다 짧아지지 않는다.
         * @details 탭 노트는 통째로만 옮긴다(가장자리는 false). 같은 레인의 다른 노트와 겹치면 로더가 거절해 넣지 않는다. 바뀐 것이 없으면 false 입니다.
         */
        [[nodiscard]] bool moveNoteEdge( uint32 note, RhythmNoteEdge edge, float32 deltaBeat, float32 minLengthBeats );
        /** @brief 탭 노트를 `kNewLongNoteBeats` 길이의 롱노트로(@p bLong), 롱노트를 탭 노트로 바꿉니다. 이미 그 꼴이면 false 입니다. */
        [[nodiscard]] bool setLongNote( uint32 note, bool bLong );

    private:
        bool loadRuntime( string_view text ) override;
        void rebuildRows() override;

    private:
        RhythmChart           _chart;    ///< 지금 원문을 런타임 로더로 읽은 사본
        vector<RhythmNoteRow> _listNote; ///< 노트(문서 순서)
    };
} // namespace sw::editor
