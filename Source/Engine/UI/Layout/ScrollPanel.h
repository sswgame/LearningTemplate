/**
 * @file ScrollPanel.h
 * @brief 내용 하나를 스크롤 축으로 원하는 만큼 측정해서 오프셋만큼 밀어 보여 주는 패널입니다(UMG 의 ScrollBox, Godot 의 ScrollContainer, 유니티의 ScrollView 에 해당).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/UI/WidgetTree/PanelWidget.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct UIScrollRange
     * @brief 스크롤 한 축의 길이(내용 · 보이는 길이)입니다. 오프셋 끝 자르기와 보이게 하기 규칙을 스크롤 패널(`ScrollPanel`, 축마다)과 가상화 목록(`ListViewWidget`)이 같이 쓴다.
     */
    struct UIScrollRange
    {
        float32 _contentLength{ 0.0f };
        float32 _viewLength{ 0.0f };

        /** @brief 오프셋의 최댓값 `max( 0, 내용 − 보이는 길이 )` 입니다. */
        float32 getMaxOffset() const { return MathUtil::max( 0.0f, _contentLength - _viewLength ); }
        /** @brief 오프셋을 `[0, getMaxOffset()]` 로 자릅니다. */
        float32 clampOffset( float32 offset ) const { return MathUtil::clamp( offset, 0.0f, getMaxOffset() ); }
        /**
         * @brief 보이는 좌표(지금 오프셋을 뺀 값)의 구간 [@p begin, @p end) 가 [@p margin, 보이는 길이 − @p margin] 에 들어오게 오프셋에 더할 길이입니다. 이미 보이면 0 입니다.
         * @details 구간이 보이는 길이보다 길면 시작을 맞춘다(끝을 맞추면 시작이 잘려 나간다).
         */
        float32 computeRevealDelta( float32 begin, float32 end, float32 margin ) const
        {
            if ( begin < margin )
                return begin - margin;
            if ( end > _viewLength - margin )
                return MathUtil::min( end - ( _viewLength - margin ), begin - margin );
            return 0.0f;
        }
    };

    /**
     * @class ScrollPanel
     * @brief 첫 자식(내용)을 스크롤 축으로는 무한 가용 크기로 측정하고, `-오프셋` 위치에 놓고 자릅니다(`shouldClipChildren`).
     * @details 오프셋은 `[0, 내용 − 보이는 크기]` 로 제한한다. 오프셋이 바뀌면 `kArrange` 만 쓰는데, 크기는 그대로라 위로 번지지 않고 이 패널만 다시 배치하기 때문이다
     *          (measure 0).
     *          입력: 휠(버블, 안쪽 스크롤이 끝에 닿으면 바깥으로 넘어간다), 막대 드래그(터널, 막대 위 누름은 내용보다 먼저 받고 포인터를 잡는다),
     *          패드 오른쪽 스틱(`UI.Scroll` 액션, 포커스 경로), 포커스 탐색 뒤 `scrollIntoView`(`UIFocusManager::navigate`).
     *          막대는 넘치는 스크롤 축의 안쪽 끝(세로는 오른쪽, 가로는 아래)에 겹쳐 그린다. 두 번째 자식부터는 배치하지 않는다.
     */
    REFLECT( Category = "Layout", DisplayName = "Scroll Panel", Tooltip = "Scrolls one content child inside a clipped viewport" )
    class SW_API ScrollPanel : public PanelWidget
    {
    public:
        REFLECT_BODY();

        /** @brief 스크롤 막대 하나의 사각형입니다(패널 로컬, UI 단위). */
        struct ScrollBarLayout
        {
            float2 _trackPosition{};
            float2 _trackSize{};
            float2 _thumbPosition{};
            float2 _thumbSize{};
        };

        ScrollPanel();
        ~ScrollPanel() override;

        const TypeInfo* getTypeInfo() const override;

        /** @brief 스크롤 축을 정합니다(기본은 세로만). kLayout 입니다. */
        void setScrollAxes( bool bHorizontal, bool bVertical );
        bool isScrollHorizontal() const { return _bScrollHorizontal; }
        bool isScrollVertical() const { return _bScrollVertical; }

        const float2& getScrollOffset() const { return _scrollOffset; }
        /** @brief 오프셋을 바꿉니다. 지난 배치의 `[0, 최대]` 로 제한하고, 바뀌면 kArrange 이고 true 입니다. 스크롤 축이 아닌 성분은 0 입니다. */
        bool setScrollOffset( const float2& scrollOffset );
        /** @brief 오프셋에 @p delta 를 더합니다(휠, 스틱). 옮겼으면 true 이며, 옮기지 않은 휠 · 스틱은 바깥 스크롤 패널이 받는다. */
        bool scrollBy( const float2& delta );
        /** @brief 지난 배치의 최대 오프셋(내용 − 보이는 크기, 음수는 0)입니다. */
        float2 getMaxScrollOffset() const;
        /** @brief 지난 배치의 내용 크기(여백 포함)입니다. */
        const float2& getContentSize() const { return _contentSize; }

        /**
         * @brief @p widget(이 패널의 자손)의 사각형이 보이도록 오프셋을 최소한만 옮깁니다(포커스 이동 시 가장자리에서 `_navigationMargin` 만큼 띄웁니다).
         * @details 지난 배치의 기하로 계산한다(회전 없는 축). 옮겼으면 true 이고, 이미 보이거나 자손이 아니면 false 이다.
         */
        bool scrollIntoView( const Widget& widget ) override;
        bool canScrollIntoView() const override { return _bScrollHorizontal || _bScrollVertical; }

        /**
         * @brief @p axis 의 스크롤 막대 사각형을 계산합니다(지난 배치 기준). 그 축으로 스크롤하지 않거나 넘치지 않으면 막대가 없으므로 false 입니다.
         * @details 엄지 길이는 트랙 × 보이는 크기 / 내용 크기(최소 `_minThumbLength`)이고, 위치는 (트랙 − 엄지) × 오프셋 / 최대 오프셋이다.
         */
        [[nodiscard]] bool computeScrollBar( UIOrientation axis, ScrollBarLayout& outLayout ) const;
        /** @brief 막대를 드래그하는 중이면 true 입니다(막대 엄지를 눌러 포인터를 잡았다 — `hasPointerCapture`). */
        bool isDraggingScrollBar() const { return hasPointerCapture(); }

        UIReply onPointerEvent( const UIPointerEvent& event, UIRoutePhase phase ) override;
        UIReply onActionEvent( const UIActionEvent& event, UIRoutePhase phase ) override;

        float32 getNavigationMargin() const { return _navigationMargin; }
        void    setNavigationMargin( float32 navigationMargin ) { _navigationMargin = navigationMargin; }

    protected:
        float2 computeDesiredSize( const UILayoutContext& context, const float2& availableSize ) const override;
        void   arrangeChildren( const UILayoutContext& context, const float2& size ) override;
        /** @brief 스크롤 막대 엄지를 내용 위에 칠합니다(드래그 중이면 더 밝게). */
        void paintOverChildren( CanvasPainter& painter, const UIPaintContext& context ) const override;
        /** @brief 내용 위치는 스크롤 오프셋으로 정해지므로 일반 거울 배치는 하지 않습니다(내용 안의 패널은 자기 방향으로 거울 배치합니다). 가로 스크롤은 `arrangeChildren` 이 직접 오른쪽에서 시작하게 둡니다. */
        bool shouldMirrorChildrenInRightToLeft() const override { return false; }

    private:
        /** @brief 오프셋을 지난 배치의 범위로 제한합니다. */
        float2 clampOffset( const float2& scrollOffset ) const;
        /**
         * @brief 화면에서 오른쪽으로 가는 입력(스틱, 막대 끌기, 화면 좌표 변화)이 가로 오프셋에 주는 부호입니다(왼쪽에서 오른쪽 +1, 오른쪽에서 왼쪽 −1).
         * @details 오프셋은 시작 쪽(왼쪽에서 오른쪽이면 왼쪽, 반대면 오른쪽)에서 측정한 거리라서 화면 좌표 입력만 뒤집습니다. 휠은 "끝 쪽으로"라서 뒤집지 않습니다.
         */
        float32 getHorizontalScrollSign() const;
        /** @brief 막대 위 누름을 처리합니다. 엄지면 드래그를 시작하고(포인터를 잡습니다), 트랙이면 한 화면만큼 옮깁니다. 막대 밖이면 처리하지 않습니다. */
        UIReply beginScrollBarDrag( const float2& local );

    private:
        float2        _scrollOffset;    ///< 지금 오프셋입니다(UI 단위이며, 내용이 위쪽과 왼쪽으로 밀린 길이).
        float2        _contentSize;     ///< 지난 배치의 내용 크기
        float2        _viewportSize;    ///< 지난 배치의 보이는 크기(이 패널 크기)
        float2        _dragStartLocal;  ///< 막대 드래그를 시작한 로컬 점입니다.
        float32       _dragStartOffset; ///< 막대 드래그를 시작할 때 그 축의 오프셋입니다.
        UIOrientation _dragAxis;        ///< 드래그 중인 막대의 축입니다.
        PROPERTY( DisplayName = "Navigation Margin", Tooltip = "Gap kept between a focused child and the viewport edge", Meta = "Units=ui" )
        float32 _navigationMargin{ 8.0f };
        PROPERTY( DisplayName = "Wheel Step", Tooltip = "Scroll distance per mouse wheel notch", Min = 0.0, Meta = "Units=ui" )
        float32 _wheelStep{ 48.0f };
        PROPERTY( DisplayName = "Stick Speed", Tooltip = "Scroll speed at full right stick tilt (UI.Scroll), per second", Min = 0.0, Meta = "Units=ui" )
        float32 _stickSpeed{ 1200.0f };
        PROPERTY( DisplayName = "Scroll Bar Thickness", Min = 0.0, Meta = "Units=ui" )
        float32 _scrollBarThickness{ 6.0f };
        PROPERTY( DisplayName = "Min Thumb Length", Min = 0.0, Meta = "Units=ui" )
        float32 _minThumbLength{ 24.0f };
        PROPERTY( DisplayName = "Scroll Horizontal" )
        uint8 _bScrollHorizontal : 1;
        PROPERTY( DisplayName = "Scroll Vertical" )
        uint8 _bScrollVertical : 1;
    };
} // namespace sw
