/**
 * @file UIPointerState.h
 * @brief 포인터 하나의 UI 상태입니다. 호버 경로와 포인터를 잡은 위젯을 가지며, 포인터 이벤트를 트리로 보내고 그 결과를 적용합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/UI/WidgetTree/UIWidgetPath.h"
#include "Engine/UI/WidgetTree/WidgetGeometry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct UIPointerEvent;
    class Widget;
    class WidgetTree;

    /** @brief 포인터 이벤트 하나를 보낸 결과입니다. */
    struct UIPointerResult
    {
        WidgetID _handler{ kInvalidWidgetID };      ///< 처리한 위젯입니다(없으면 무효).
        WidgetID _focusRequest{ kInvalidWidgetID }; ///< 처리한 위젯이 포커스를 옮겨 달라고 요청했습니다.
        uint8    _bHandled{ SW_FALSE };             ///< 위젯이 처리했는지 나타냅니다. 처리했으면 그 마우스 버튼은 이번 프레임 UI 가 소비한 입력입니다.
        uint8    _bHitWidget{ SW_FALSE };           ///< 점 아래에 위젯이 있었는지 나타냅니다(처리하지 않았어도 true).
    };

    /**
     * @class UIPointerState
     * @brief 포인터 하나(마우스는 0)의 호버 경로와 포인터 잡기 상태를 가집니다(언리얼 FSlateUser 의 포인터 상태에 해당).
     * @details `process` 의 순서는 다음과 같다. (1) 잡은 위젯이 있으면 경로를 그 위젯까지의 조상 경로로 정하고(히트 테스트 안 함), 없으면 히트 테스트를 한다.
     *          (2) 기존 호버 경로와 비교해 빠진 쪽에 Leave(잎부터), 새로 들어온 쪽에 Enter(루트부터)를 알린다(경로를 타지 않는 알림 `Widget::onHoverChanged`).
     *          (3) 이벤트를 경로로 보내고 잡기와 놓기를 적용한다.
     *          호버 · 잡기 트리에는 이 상태의 자리를 적어 두고, 트리 소멸자가 `removeTree` 로 끊는다(포커스 관리자와 같은 길). 상태가 먼저 지워지면 제 자리를 뺀다.
     */
    REFLECT( DevReflect )
    class SW_API UIPointerState
    {
    public:
        REFLECT_BODY( DevReflect );
        UIPointerState();
        ~UIPointerState();
        /** @brief 복사본은 빈 상태로 시작합니다. 트리에 적힌 자리는 원본의 것이라 함께 옮기지 않는다(월드 위젯 컴포넌트 복제). */
        UIPointerState( const UIPointerState& );
        UIPointerState& operator=( const UIPointerState& );

        /**
         * @brief 포인터 이벤트 하나를 @p tree 로 보냅니다(호버와 잡기 갱신 포함).
         * @param pHitPath 같은 점을 같은 트리에서 `UIWidgetPath::hitTest` 한 결과(화면을 고르며 이미 찾은 경로)입니다. 비어 있지 않고 잡은 위젯이 없고 터치 확장(`_touchTargetSize`)이 없으면
         *                 다시 찾지 않고 가져가며 내용이 비워집니다. 없으면 여기서 찾습니다.
         */
        UIPointerResult process( WidgetTree& tree, const UIPointerEvent& event, UIWidgetPath* pHitPath = nullptr );
        /** @brief 호버를 모두 해제합니다(포인터가 창을 떠났거나 이 트리가 입력을 받지 못하게 됐을 때. 예를 들어 모달이 덮은 경우). */
        void clearHover();
        /** @brief 잡은 위젯이 있으면 잡기를 끝내고 그 위젯에 알립니다(`Widget::onPointerCaptureLost`). 뗌을 전할 수 없게 됐을 때 부릅니다(게임이 마우스를 잠갔을 때). */
        void cancelCapture();
        /** @brief @p tree 를 더 쓰지 않습니다. 그 트리의 호버와 잡기를 알림 없이 버립니다(트리 소멸자와, 트리를 다시 지은 미리보기가 부릅니다). */
        void removeTree( const WidgetTree& tree );

        const WidgetTree*   getCaptureTree() const { return _pCaptureTree; }
        WidgetID            getHoveredWidget() const { return _hoverPath.getLeaf(); }
        const UIWidgetPath& getHoverPath() const { return _hoverPath; }
        /** @brief 호버 경로가 속한 트리입니다(없으면 nullptr). */
        const WidgetTree* findHoverTree() const { return _pHoverTree; }

    private:
        /** @brief 호버 경로를 @p newPath(@p pTree 안)로 바꾸며 Leave 와 Enter 를 알립니다. */
        void updateHover( WidgetTree* pTree, const UIWidgetPath& newPath );
        /**
         * @brief 잡은 위젯을 @p widget(@p pTree 안, 무효면 잡기 없음)으로 바꿉니다. 잡기는 이 함수로만 바뀐다 — 놓인 위젯과 잡은 위젯의 `Widget::hasPointerCapture` 를 함께 적고
         *        스타일 · 그리기를 무효화한다(누름 · 끌기 모양이 잡기를 따른다).
         * @return 잡기를 놓친 위젯(놓쳤으면, 아직 트리에 있으면)입니다.
         */
        Widget* setCapture( WidgetTree* pTree, const WidgetID& widget );
        /** @brief 호버 · 잡기 트리가 바뀐 뒤 부릅니다. 더 가리키지 않는 @p pPrevious 에서 자리를 빼고, 지금 트리들에 자리를 적습니다. */
        void relinkTree( WidgetTree* pPrevious );

    private:
        UIWidgetPath _hoverPath;
        UIWidgetPath _scratchPath;
        WidgetTree*  _pHoverTree;
        WidgetTree*  _pCaptureTree;
        PROPERTY( NoSave )
        WidgetID _captured;
    };
} // namespace sw
