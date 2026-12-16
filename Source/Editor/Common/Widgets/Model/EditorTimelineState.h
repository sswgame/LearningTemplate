/**
 * @file EditorTimelineState.h
 * @brief 시간축 위젯(`EditorTimeline`) 하나가 프레임 사이에 드는 값입니다(고른 키 끌기 · 눈금자 구간 선택 · 시각 입력 칸). ImGui 를 모르는 값이라 패널 헤더가 값으로 든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw::editor
{
    /** @brief 행에서 끄는 것입니다. 구간은 가장자리를 끌면 길이가, 안쪽을 끌면 자리가 바뀐다(언리얼 Sequencer 섹션 · 유니티 Timeline 클립). */
    enum class EditorTimelineDragTarget : uint8
    {
        Keys,         ///< 고른 키(모든 행에서 함께)
        Section,      ///< 구간 하나를 통째로
        SectionBegin, ///< 구간의 시작 가장자리
        SectionEnd,   ///< 구간의 끝 가장자리
    };

    struct EditorTimelineState
    {
        float64                  _selectionBegin;
        float64                  _selectionEnd;
        float64                  _selectionAnchor;        ///< Shift+끌기를 시작한 시각
        float64                  _dragDelta;              ///< 끄는 중인 키 · 구간의 시각 차(놓을 때 적용한다)
        uint32                   _dragItemID;             ///< 키 · 구간을 끄는 행 칸의 ImGui id(0 이면 끌지 않는다)
        uint32                   _dragSectionIndex;       ///< 끄는 구간(`collectRow` 순서, `_dragTarget` 이 구간일 때)
        uint32                   _inputFrames;            ///< 시각 입력 칸을 연 뒤 지난 프레임
        EditorTimelineDragTarget _dragTarget;             ///< 끄는 것(`_dragItemID` 가 0 이 아닐 때)
        uint8                    _bHasSelection      : 1; ///< 눈금자에서 고른 구간이 있다
        uint8                    _bDraggingSelection : 1; ///< 눈금자를 Shift 로 끄는 중
        uint8                    _bTypingTime        : 1; ///< 눈금자 자리에 시각 입력 칸을 그린다
        [[maybe_unused]] uint8   _reserved           : 5;

        EditorTimelineState()
            : _selectionBegin{ 0.0 }
            , _selectionEnd{ 0.0 }
            , _selectionAnchor{ 0.0 }
            , _dragDelta{ 0.0 }
            , _dragItemID{ 0 }
            , _dragSectionIndex{ 0 }
            , _inputFrames{ 0 }
            , _dragTarget{ EditorTimelineDragTarget::Keys }
            , _bHasSelection{ SW_FALSE }
            , _bDraggingSelection{ SW_FALSE }
            , _bTypingTime{ SW_FALSE }
            , _reserved{ 0 }
        {
        }

        /** @brief 눈금자에서 고른 구간입니다. 없으면 false 입니다. */
        [[nodiscard]] bool findSelection( float64& outBegin, float64& outEnd ) const
        {
            if ( _bHasSelection == SW_FALSE )
                return false;
            outBegin = _selectionBegin;
            outEnd   = _selectionEnd;
            return true;
        }

        /** @brief 고른 키를 끄는 중이면 true 입니다. */
        [[nodiscard]] bool isDraggingKeys() const { return _dragItemID != 0 && _dragTarget == EditorTimelineDragTarget::Keys; }

        /**
         * @brief 행을 다 그린 뒤 부릅니다. 끌기가 남았는데 왼쪽 단추가 떼어져 있으면(@p bLeftDown 이 false) 옮기지 않고 끌기를 끝냅니다.
         * @details 끌던 행이 사라지면(트랙 지우기 · 접기 · 되돌리기) 그 행 칸의 놓기가 오지 않아 끌기가 끝나지 않았다. 남은 끌기는 다른 행의 키를 놓을 자리에 계속 그렸다.
         */
        void finishOrphanedDrag( bool bLeftDown )
        {
            if ( _dragItemID == 0 || bLeftDown )
                return;
            _dragItemID = 0;
            _dragDelta  = 0.0;
        }
    };
} // namespace sw::editor
