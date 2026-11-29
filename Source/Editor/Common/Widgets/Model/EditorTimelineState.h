/**
 * @file EditorTimelineState.h
 * @brief 시간축 위젯(`EditorTimeline`) 하나가 프레임 사이에 드는 값입니다(고른 키 끌기 · 눈금자 구간 선택 · 시각 입력 칸). ImGui 를 모르는 값이라 패널 헤더가 값으로 든다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

namespace sw::editor
{
    struct EditorTimelineState
    {
        float64                _selectionBegin;
        float64                _selectionEnd;
        float64                _selectionAnchor;        ///< Shift+끌기를 시작한 시각
        float64                _dragDelta;              ///< 끄는 중인 키의 시각 차(놓을 때 적용한다)
        uint32                 _dragItemID;             ///< 키를 끄는 행 칸의 ImGui id(0 이면 끌지 않는다)
        uint32                 _inputFrames;            ///< 시각 입력 칸을 연 뒤 지난 프레임
        uint8                  _bHasSelection      : 1; ///< 눈금자에서 고른 구간이 있다
        uint8                  _bDraggingSelection : 1; ///< 눈금자를 Shift 로 끄는 중
        uint8                  _bTypingTime        : 1; ///< 눈금자 자리에 시각 입력 칸을 그린다
        [[maybe_unused]] uint8 _reserved           : 5;

        EditorTimelineState()
            : _selectionBegin{ 0.0 }
            , _selectionEnd{ 0.0 }
            , _selectionAnchor{ 0.0 }
            , _dragDelta{ 0.0 }
            , _dragItemID{ 0 }
            , _inputFrames{ 0 }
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
        [[nodiscard]] bool isDraggingKeys() const { return _dragItemID != 0; }
    };
} // namespace sw::editor
