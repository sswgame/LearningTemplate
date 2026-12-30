/**
 * @file UIStylePass.h
 * @brief 스타일 순회를 정의합니다. 스타일이 더티한 위젯만 계산된 스타일을 다시 정하고, 바뀐 필드 종류에 따라 레이아웃이나 그리기 더티로 표시합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/UI/WidgetTree/WidgetGeometry.h"

namespace sw
{
    class UIStyleResolver;
    class Widget;
    class WidgetTree;

    /**
     * @class UIStylePass
     * @brief 프레임 순서(애니메이션, 바인딩, 스타일, 레이아웃, 그리기) 중 스타일 단계입니다(유니티 UI Toolkit 의 스타일 갱신에 해당하며 Slate 에는 없습니다).
     * @details `Style` 인 위젯(상태, 클래스, 이름이 바뀌었거나 트리에 붙은 경우)을 다시 맞춘다. 자손은 그 위젯의 계산된 스타일이 바뀌었거나(상속) 그 위젯이 맞는
     *          조상 쪽 선택자 조각이 바뀌었을 때만(`ButtonWidget:hover TextWidget`) 내려가 다시 맞춘다. 호버 하나에 트리 전체를 돌지 않기 위해서다.
     *          바뀐 필드가 레이아웃 필드이면 `Layout`, 불투명도이면 `Transform`(자손 그리기까지), 그 밖은 `Paint` 로 표시한다. 자기 `Style` 로 다시 맞춘 위젯은 그리기도
     *          다시 한다(스타일이 정하지 않은 상태 겉모습이 있기 때문이며, 예로 버튼의 상태 브러시가 있다).
     */
    class SW_API UIStylePass
    {
    public:
        /** @brief 트리의 스타일 더러운 위젯을 다시 맞춥니다. 다시 계산한 위젯 수입니다. */
        static uint32 update( WidgetTree& tree, UIStyleResolver& styleResolver, bool bNavigationMode );
        /** @brief 스타일 시트가 없는 트리의 스타일 무효화를 처리합니다. 계산할 스타일이 없으므로 상태 겉모습(호버 · 포커스)만 다시 칠하게 `Paint` 로 바꿉니다. */
        static void discardDirty( WidgetTree& tree );
        /** @brief 바뀐 필드 비트 @p changedProperties 의 무효화 이유를 반환합니다(레이아웃 필드는 Layout, 불투명도는 Transform, 그 밖은 Paint). 없으면 None 입니다. */
        static WidgetDirty makeDirtyReason( uint32 changedProperties );

    private:
        /** @brief @p widget 을 다시 맞추고 필요한 자손으로 내려갑니다. */
        static uint32 restyle( Widget& widget, UIStyleResolver& styleResolver, bool bNavigationMode );
    };
} // namespace sw
