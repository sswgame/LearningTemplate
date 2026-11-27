/**
 * @file CanvasPanel.h
 * @brief 앵커와 오프셋으로 자식을 놓는 패널입니다(UMG 의 Canvas Panel, Godot 의 앵커/오프셋, 유니티의 position: absolute 에 해당).
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"

namespace sw
{
    /**
     * @class CanvasPanel
     * @brief 자식 슬롯의 앵커와 오프셋으로 변을 정합니다. 변 = 앵커 × 패널 크기 + 오프셋입니다(Godot 방식).
     * @details 앵커가 같으면 점에 붙고(크기는 오프셋의 차), 다르면 늘어난다. 자동 크기(`_bAutoSize`)면 원하는 크기를 커지는 쪽(`_grow*`)으로 쓴다.
     *          원하는 크기는 앵커가 모두 (0,0) 인 자식들의 오른쪽 아래 끝 최댓값이다(나머지는 패널 크기에 의존하므로 넣지 않으며, UMG 와 같다).
     *          z 순서(`_zOrder`)가 같으면 자식 순서를 따른다(`collectPaintOrder`).
     */
    REFLECT( Category = "Layout", DisplayName = "Canvas Panel", Tooltip = "Places children by anchors and offsets" )
    class SW_API CanvasPanel : public PanelWidget
    {
    public:
        REFLECT_BODY();

        CanvasPanel();
        ~CanvasPanel() override;

        const TypeInfo* getTypeInfo() const override;

        bool hasCustomPaintOrder() const override { return true; }
        /** @brief 그리는 순서의 자식 인덱스를 담습니다. z 순서 오름차순이고, 같으면 자식 순서(안정)입니다. 히트 테스트는 그 역순입니다. */
        void collectPaintOrder( vector<uint32>& outListIndex ) const override;

    protected:
        float2 computeDesiredSize( const UILayoutContext& context, const float2& availableSize ) const override;
        void   arrangeChildren( const UILayoutContext& context, const float2& size ) override;
    };
} // namespace sw
