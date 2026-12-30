/**
 * @file WidgetLayoutSlot.h
 * @brief 부모 패널이 위젯을 배치하는 규칙(슬롯)과 레이아웃 열거형을 정의합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 슬롯 안의 정렬입니다. Fill 은 슬롯 크기 그대로, 나머지는 원하는 크기로 그 위치에 놓습니다. */
    ENUM()
    enum class UIAlignment : uint8
    {
        Fill,
        Start,
        Center,
        End,
    };

    /** @brief 상자 패널의 주축 크기 규칙입니다(UMG Size Rule · Godot Expand). */
    ENUM()
    enum class UISizeRule : uint8
    {
        Auto, ///< 원하는 크기만큼 차지합니다.
        Fill, ///< 남은 주축을 채우기 비율(_fillWeight)로 나눠 받습니다.
    };

    /** @brief 앵커 크기가 원하는 크기를 따를 때 커지는 쪽입니다(Godot 의 grow_direction). */
    ENUM()
    enum class UIGrowDirection : uint8
    {
        End,   ///< 왼쪽(위) 변을 고정하고 오른쪽(아래)으로 커집니다.
        Begin, ///< 오른쪽(아래) 변을 고정하고 왼쪽(위)으로 커집니다.
        Both,  ///< 가운데를 고정하고 양쪽으로 커집니다.
    };

    /** @brief 상자와 흐름 패널의 주축 방향입니다. */
    ENUM()
    enum class UIOrientation : uint8
    {
        Horizontal,
        Vertical,
    };

    /**
     * @brief 화면 · 뷰포트에 겹치는 HUD 를 붙이는 모서리입니다(Godot `Control.LayoutPreset` 의 모서리 넷).
     * @details 값은 `( bBottom ? 2 : 0 ) + ( bRight ? 1 : 0 )` 이다. 설정 선택지 · 전역 변수(`gv_debugHUDCorner`)가 이 번호를 저장하니 차례를 바꾸지 않는다. 열거자 옆 글(`Text`)이 설정 선택지(`debug.hudCorner`)의 철자다.
     */
    ENUM()
    enum class UICorner : uint8
    {
        TopLeft     ENUMERATOR( Text = "topLeft" ) = 0,
        TopRight    ENUMERATOR( Text = "topRight" ),
        BottomLeft  ENUMERATOR( Text = "bottomLeft" ),
        BottomRight ENUMERATOR( Text = "bottomRight" ),
        Count,
    };

    /**
     * @struct WidgetLayoutSlot
     * @brief 부모가 이 위젯을 배치하는 규칙입니다. 모든 패널의 필드를 하나에 모았고, 부모는 자기 필드만 읽습니다(Godot 컨트롤의 앵커와 크기 플래그 방식).
     * @details 상자(Box), 겹침(Overlay), 격자(Grid), 흐름(Wrap)은 여백과 정렬을 쓴다. 상자는 크기 규칙과 채우기 비율, 캔버스는 앵커, 오프셋, 자동 크기,
     *          커지는 쪽, z 순서를 쓴다. 격자는 행, 열, 넓이를 쓴다. 모든 패널이 크기 덮어쓰기와 최소, 최대를 쓴다(UMG 의 SizeBox 를 위젯 필드로 옮긴 것). 길이는 모두 UI 단위다.
     */
    REFLECT()
    struct SW_API WidgetLayoutSlot
    {
        REFLECT_BODY();

        // 공통
        PROPERTY( DisplayName = "Padding", Tooltip = "Left, top, right, bottom", Meta = "Units=ui" )
        float4 _padding{};
        PROPERTY( DisplayName = "Horizontal Alignment" )
        UIAlignment _horizontalAlignment{ UIAlignment::Fill };
        PROPERTY( DisplayName = "Vertical Alignment" )
        UIAlignment _verticalAlignment{ UIAlignment::Fill };
        PROPERTY( DisplayName = "Size Rule" )
        UISizeRule _sizeRule{ UISizeRule::Auto };
        PROPERTY( DisplayName = "Auto Size", Tooltip = "Use the desired size instead of the max offset" )
        bool _bAutoSize{ false };
        PROPERTY( DisplayName = "Width Override", Tooltip = "<= 0 means none", Meta = "Units=ui" )
        float32 _widthOverride{ 0.0f };
        PROPERTY( DisplayName = "Height Override", Tooltip = "<= 0 means none", Meta = "Units=ui" )
        float32 _heightOverride{ 0.0f };
        PROPERTY( DisplayName = "Min Size", Meta = "Units=ui" )
        float2 _minSize{};
        PROPERTY( DisplayName = "Max Size", Tooltip = "0 means unbounded", Meta = "Units=ui" )
        float2 _maxSize{};
        // 상자
        PROPERTY( DisplayName = "Fill Weight", Min = 0.0 )
        float32 _fillWeight{ 1.0f };
        // 캔버스(Godot 식 — 변 = 앵커 × 부모 크기 + 오프셋)
        PROPERTY( DisplayName = "Anchor Min" )
        float2 _anchorMin{};
        PROPERTY( DisplayName = "Anchor Max" )
        float2 _anchorMax{};
        PROPERTY( DisplayName = "Offset Min", Tooltip = "Left and top edges from the min anchor", Meta = "Units=ui" )
        float2 _offsetMin{};
        PROPERTY( DisplayName = "Offset Max", Tooltip = "Right and bottom edges from the max anchor", Meta = "Units=ui" )
        float2 _offsetMax{ 100.0f, 30.0f };
        PROPERTY( DisplayName = "Grow Horizontal" )
        UIGrowDirection _growHorizontal{ UIGrowDirection::End };
        PROPERTY( DisplayName = "Grow Vertical" )
        UIGrowDirection _growVertical{ UIGrowDirection::End };
        PROPERTY( DisplayName = "Z Order" )
        int16 _zOrder{ 0 };
        // 격자
        PROPERTY( DisplayName = "Row" )
        uint16 _row{ 0 };
        PROPERTY( DisplayName = "Column" )
        uint16 _column{ 0 };
        PROPERTY( DisplayName = "Row Span", Min = 1 )
        uint16 _rowSpan{ 1 };
        PROPERTY( DisplayName = "Column Span", Min = 1 )
        uint16 _columnSpan{ 1 };

        /** @brief 두 축 모두 크기 덮어쓰기가 있으면 true 입니다. 원하는 크기가 자식에 의존하지 않는다는 뜻입니다(레이아웃 경계). */
        bool hasFixedSize() const { return _widthOverride > 0.0f && _heightOverride > 0.0f; }
    };
} // namespace sw
