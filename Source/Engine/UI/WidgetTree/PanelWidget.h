/**
 * @file PanelWidget.h
 * @brief 자식을 소유하고 배치하는 위젯입니다(언리얼 SPanel, UMG UPanelWidget, Godot Container 에 해당).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/UI/WidgetTree/Widget.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class WidgetTree;

    /**
     * @class PanelWidget
     * @brief 자식을 가지는 위젯입니다. 자식 순서가 그리기 순서이고(뒤가 위이며, z 순서를 두는 패널은 `collectPaintOrder`), 히트 테스트는 그 역순입니다.
     * @details 자식을 붙이거나 떼면 자기 Layout 으로 무효화한다. 트리에 붙어 있으면 자식도 함께 붙고 떨어진다(번호와 이름).
     */
    REFLECT( Abstract )
    class SW_API PanelWidget : public Widget
    {
    public:
        /**
         * @class DetachedWidget
         * @brief 패널에서 떼어 낸 위젯의 소유권입니다. 버리면(소멸) 떼어 낸 트리가 이벤트를 전달하는 중일 때는 전달이 끝난 뒤 지웁니다.
         * @details `removeChild` 가 `unique_ptr` 를 돌려주면 핸들러 안에서 버린 반환값이 곧바로 그 위젯을 지워 돌아온 `this` 가 지워진 메모리가 됐다.
         *          반환형으로 즉시 파괴 길을 막는다(Godot `queue_free` · 유니티 UI Toolkit 의 디스패치 중 제거 미루기와 같은 뜻).
         *          다시 붙이거나 오래 맡길 때는 `release` 로 꺼낸다 — 이 값은 떼어 낸 트리보다 오래 살면 안 된다(트리 포인터를 든다).
         */
        class SW_API DetachedWidget
        {
        public:
            DetachedWidget();
            DetachedWidget( unique_ptr<Widget> widget, WidgetTree* pRetireTree );
            ~DetachedWidget();
            DetachedWidget( DetachedWidget&& other ) noexcept;
            DetachedWidget& operator=( DetachedWidget&& other ) noexcept;
            DetachedWidget( const DetachedWidget& )            = delete;
            DetachedWidget& operator=( const DetachedWidget& ) = delete;

            /** @brief 소유권을 꺼냅니다(다시 붙이거나 되돌리기 기록에 맡길 때). 꺼낸 뒤 바로 버리면 즉시 지워지므로 이벤트 핸들러 안에서는 붙일 때만 꺼냅니다. */
            [[nodiscard]] unique_ptr<Widget> release();

        private:
            friend struct DetachedWidgetTestAccess; ///< 테스트만 비공개 멤버를 본다

            unique_ptr<Widget> _widget;
            WidgetTree*        _pRetireTree; ///< 뗄 때 이벤트를 전달하던 트리입니다(아니면 nullptr 이며 버리면 바로 지웁니다).
        };

        REFLECT_BODY( Override );

        PanelWidget();
        ~PanelWidget() override;

        /** @brief 자식을 끝에 붙이고 그 포인터를 반환합니다(소유는 패널). Layout 으로 무효화합니다. */
        Widget* addChild( unique_ptr<Widget> child );
        /** @brief 자식을 @p index 위치에 끼웁니다(끝을 넘으면 끝에 붙입니다). */
        Widget* insertChild( uint32 index, unique_ptr<Widget> child );
        /** @brief 자식을 떼어 소유권을 돌려줍니다(트리에서 떨어지며, 포커스가 그 아래에 있으면 트리가 해제합니다). 자식이 아니면 비어 있습니다. */
        DetachedWidget removeChild( Widget* pChild );
        /** @brief 자식을 모두 떼어 지웁니다(트리가 이벤트를 전달하는 중이면 전달이 끝난 뒤 지웁니다). */
        void   clearChildren();
        uint32 getChildCount() const { return static_cast<uint32>( _listChild.size() ); }
        /** @brief @p index 번째 자식입니다(범위는 호출하는 쪽이 지킵니다). */
        Widget* getChild( uint32 index ) const { return _listChild[index].get(); }
        /** @brief @p pChild 의 자식 인덱스입니다. 자식이 아니면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findChildIndex( const Widget* pChild ) const;
        /**
         * @brief 그리기 순서가 자식 순서와 다를 수 있는 패널이면 true 입니다(z 순서를 쓰는 `CanvasPanel`). false 면 그리기 순서와 자식 순서가 같아 목록을 만들지 않습니다.
         */
        virtual bool                   hasCustomPaintOrder() const { return false; }
        PanelWidget*                   asPanel() override { return this; }
        span<const unique_ptr<Widget>> getChildren() const override { return _listChild; }
        /** @brief 그리는 순서(뒤가 위)의 자식 인덱스를 담습니다. 히트 테스트는 그 역순입니다. 기본은 자식 순서입니다. */
        virtual void collectPaintOrder( vector<uint32>& outListIndex ) const;
        /** @brief 자식을 자르는 패널(스크롤 패널)이면 true 입니다. 히트 테스트와 그리기가 함께 따릅니다. */
        bool shouldClipChildren() const { return _bClipChildren; }
        /** @brief 자른 자손이 내용을 옮겨 보이게 할 수 있는 패널(스크롤 패널)이면 true 입니다. 포커스 탐색은 이 패널이 자른 자손도 후보로 봅니다. */
        virtual bool canScrollIntoView() const { return false; }
        /** @brief 자손 @p widget 이 보이도록 내용을 옮깁니다(포커스 탐색 뒤 `UIFocusManager::navigate` 가 부릅니다). 옮겼으면 true 입니다. 기본은 아무것도 하지 않습니다. */
        virtual bool scrollIntoView( const Widget& widget );
        /**
         * @brief 자식 슬롯의 위 변이 자식 순서대로 내려가는(같거나 커지는) 패널이면 true 입니다(세로 상자, 가로 흐름).
         * @details 그리기가 자르기 안에 들어오는 자식 범위를 이분 탐색으로 찾는다(`UIPaintContext`). 자식의 렌더 변환은 보지 않으므로,
         *          렌더 변환으로 슬롯에서 멀리 옮긴 자식은 슬롯이 자르기 밖이면 그려지지 않는다.
         */
        virtual bool isChildOrderTopToBottom() const { return false; }
        /** @brief 배치된 자식 슬롯 높이의 최댓값입니다(줄어들지 않으며, 보이는 범위를 찾을 때 위쪽 여유로 씁니다). */
        float32 getMaxChildSlotHeight() const { return _maxChildSlotHeight; }

    protected:
        /**
         * @brief 자식을 배치합니다(레이아웃이며 패널마다 다릅니다). 각 자식에 `arrangeChild( context, child, 위치, 크기 )` 를 부릅니다. 기본은 아무것도 하지 않습니다.
         * @details 자식의 원하는 크기(`getDesiredSize`)는 같은 순회의 `computeDesiredSize` 가 이미 측정했다. @p size 는 이 패널 자기 크기다.
         */
        virtual void arrangeChildren( const UILayoutContext& context, const float2& size );
        /**
         * @brief 자식 하나를 이 패널의 로컬 슬롯 사각형에 배치합니다. 자식 슬롯의 여백과 정렬을 적용하고 자식의 자식까지 배치합니다(`UILayoutPass::arrange`).
         * @details 패널은 항상 왼쪽에서 오른쪽으로 계산해 넘긴다. 이 패널이 오른쪽에서 왼쪽이면 여기서 사각형을 패널 너비로 거울 처리한다
         *          (x → 너비 − x − 폭). 그래서 상자의 가로 순서, 캔버스의 앵커와 오프셋, 격자 열, 흐름 줄이 한 번에 뒤집힌다(Slate 패널의 FlowDirection 과 같은 결과).
         */
        void arrangeChild( const UILayoutContext& context, Widget& child, const float2& localPosition, const float2& size );
        /** @brief 오른쪽에서 왼쪽일 때 자식 사각형을 거울로 배치할지 반환합니다. 기본은 true 이며, 스크롤 패널은 내용 위치가 스크롤 오프셋이라 false 입니다. */
        virtual bool shouldMirrorChildrenInRightToLeft() const { return true; }
        void         setClipChildren( bool bClip );

    private:
        friend struct PanelWidgetTestAccess; ///< 테스트만 비공개 멤버를 본다
        friend class Widget;
        friend class WidgetTree;
        friend class UILayoutPass;
        friend struct UIPaintContext;

        vector<unique_ptr<Widget>> _listChild;
        PROPERTY( DisplayName = "Clip Children" )
        uint8   _bClipChildren : 1;
        float32 _maxChildSlotHeight;
    };
} // namespace sw
