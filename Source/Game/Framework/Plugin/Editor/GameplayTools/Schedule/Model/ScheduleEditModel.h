/**
 * @file ScheduleEditModel.h
 * @brief NPC 일정 카탈로그(`*.schedules.xml`)의 편집 모델 — NPC · 아키타입 · 행사의 루틴과 하루 칸(시각 · 활동 · 장소), 장소의 좌표와 반경. ImGui 를 모릅니다.
 * @details 칸은 원문의 `<Block>` 하나가 한 행이다(런타임은 자정을 넘는 칸을 둘로 나누고 아키타입 루틴을 NPC 에 이어 붙여 원문과 번호가 맞지 않는다).
 *          시각은 런타임의 시계 읽기(`ScheduleCatalog::parseClockMinutes`)로 읽고, 장소 값은 런타임 카탈로그에서 id 로 찾는다. 겹치는 칸 · 모르는 활동 · 장소의 판정은
 *          로더의 것이고 기반(`CatalogDomainEditModel`)이 새 경고 · 오류를 낳는 편집을 넣지 않는다. 언리얼 Smart Object · StateTree 에디터, 스타듀 밸리식 일정 표를 고치는 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Panels/Catalog/Model/CatalogDomainEditModel.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 하루 칸을 가진 주인의 종류입니다. 열거자 이름이 루트 아래 원소 이름이다. */
    ENUM()
    enum class ScheduleOwnerKind : uint8
    {
        NPC,       ///< `<NPC id>` — 자기 루틴
        Archetype, ///< `<Archetype id>` — 여러 NPC 가 함께 쓰는 루틴
        Event,     ///< `<Event id>` — 축제 · 행사. 칸이 루틴 없이 바로 달린다
    };

    /** @brief 하루 칸에서 끄는 자리입니다. */
    ENUM()
    enum class ScheduleBlockEdge : uint8
    {
        Start, ///< 시작 시각
        End,   ///< 끝 시각
        Span,  ///< 칸 통째(길이는 그대로)
    };

    /** @brief 시간축에 놓이는 칸 하나입니다(`<Block start end>`). 시각을 적지 않은 칸(약속 시간을 따르는 `Meet`)은 행이 아니다. */
    struct ScheduleBlockRow
    {
        string _activity{};
        string _place{};
        int32  _element{ 0 };        ///< `<Block>` 원소 번호
        int32  _startMinute{ 0 };    ///< 그날의 분(0..1440)
        int32  _endMinute{ 0 };      ///< 자정을 넘는 칸이면 시작보다 이르다(다음 날 새벽의 분)
        bool   _bOvernight{ false }; ///< `overnight="true"` 이고 끝이 시작보다 이른 칸
    };

    /** @brief 루틴 하나의 칸들입니다. 행사는 루틴이 없어 행사 자신이 한 줄이다. */
    struct ScheduleRoutineRow
    {
        string                   _id{};
        vector<ScheduleBlockRow> _listBlock{};
        int32                    _element{ 0 }; ///< 칸을 담는 원소(`<Routine>` · `<Event>`)
    };

    /** @brief 칸을 가진 주인 하나입니다. */
    struct ScheduleOwnerRow
    {
        string                     _id{};
        vector<ScheduleRoutineRow> _listRoutine{};
        ScheduleOwnerKind          _kind{ ScheduleOwnerKind::NPC };
    };

    /** @brief 장소 하나입니다. 값은 런타임 카탈로그가 읽은 것이다. */
    struct SchedulePlaceRow
    {
        string  _id{};
        float3  _position{};
        float32 _radius{ 0.0f };
        int32   _element{ 0 }; ///< `<Place>` 원소 번호
    };

    /** @brief 칸 하나를 가리키는 번호 셋입니다(`getOwnerRows()` → 루틴 → 칸). */
    struct ScheduleBlockRef
    {
        uint32 _owner{ 0 };
        uint32 _routine{ 0 };
        uint32 _block{ 0 };
    };

    /**
     * @class ScheduleEditModel
     * @brief 파일 머리말 참고.
     */
    class ScheduleEditModel final : public CatalogDomainEditModel
    {
    public:
        /** @brief 칸의 가장 짧은 길이이자 끌기 맞춤 걸음(분)입니다. 시간축 위젯도 이 걸음으로 맞춘다. */
        static constexpr int32 kSnapMinutes = 15;

        explicit ScheduleEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction = {} );

        const vector<ScheduleOwnerRow>& getOwnerRows() const { return _listOwner; }
        const vector<SchedulePlaceRow>& getPlaceRows() const { return _listPlace; }
        /** @brief 칸 @p block 입니다. 번호가 틀리면 nullptr 입니다(포인터는 다음 편집 명령까지 유효하다). */
        const ScheduleBlockRow* findBlock( const ScheduleBlockRef& block ) const;

        /**
         * @brief 칸의 @p edge 를 @p deltaMinutes 만큼 끕니다. 하루(0:00..24:00) 안에서, 가장 짧은 길이를 지키는 데까지만 움직인다.
         * @details 자정을 넘는 칸은 두 끝만 끈다(통째로는 옮기지 않는다). 다른 칸과 겹치게 되면 로더가 경고해 넣지 않는다. 바뀐 것이 없으면 false 입니다.
         */
        [[nodiscard]] bool moveBlockEdge( const ScheduleBlockRef& block, ScheduleBlockEdge edge, int32 deltaMinutes );
        /** @brief 칸의 활동 이름(`ScheduleActivityRegistry` 의 이름)을 적습니다. 모르는 이름은 로더가 거절한다. */
        [[nodiscard]] bool setBlockActivity( const ScheduleBlockRef& block, string_view activity );
        /** @brief 칸의 장소 id 를 적습니다. 빈 글이면 장소 칸을 뺀다. */
        [[nodiscard]] bool setBlockPlace( const ScheduleBlockRef& block, string_view placeID );
        /** @brief 루틴의 첫 빈 시간에 한 시간짜리 집 활동 칸을 더합니다. 빈 시간이 없으면 false 입니다. */
        [[nodiscard]] bool addBlock( uint32 owner, uint32 routine );
        [[nodiscard]] bool removeBlock( const ScheduleBlockRef& block );
        /** @brief 장소의 지면 좌표(월드 X · Z)를 적습니다. 높이(Y)는 그대로다. */
        [[nodiscard]] bool setPlacePosition( uint32 place, float32 x, float32 z );
        /** @brief 장소의 반경(돌아다니기 범위의 기본값)을 적습니다. 0 아래로는 가지 않는다. */
        [[nodiscard]] bool setPlaceRadius( uint32 place, float32 radius );

    private:
        bool loadRuntime( string_view text ) override;
        void rebuildRows() override;
        /** @brief @p parent 의 `<Block>` 자식 가운데 시각을 적은 것을 @p outListBlock 에 담습니다(먼저 비운다). */
        void collectBlocks( int32 parent, vector<ScheduleBlockRow>& outListBlock ) const;
        /** @brief 원소 @p element 에 시각 `start` · `end` 를 `H:MM` 으로 적습니다. */
        [[nodiscard]] bool setBlockTimes( int32 element, int32 startMinute, int32 endMinute );

    private:
        ScheduleCatalog          _catalog;   ///< 지금 원문을 런타임 로더로 읽은 사본
        vector<ScheduleOwnerRow> _listOwner; ///< NPC · 아키타입 · 행사(문서 순서)
        vector<SchedulePlaceRow> _listPlace; ///< 장소(문서 순서)
    };
} // namespace sw::editor
