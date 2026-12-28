/**
 * @file CheckBoxWidget.h
 * @brief 체크 상자입니다(UMG 의 CheckBox, 유니티의 Toggle, Godot 의 CheckBox 에 해당).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/VectorMath.h"

#include "Engine/UI/Widget/ButtonWidget.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class CheckBoxWidget
     * @brief 클릭하면 켜짐과 꺼짐이 바뀌는 버튼입니다. 왼쪽(오른쪽에서 왼쪽이면 오른쪽)에 상자를 그리고, 자식(텍스트)은 그 옆에 놓습니다.
     */
    REFLECT( Category = "UI", DisplayName = "Check Box", Tooltip = "Button that toggles a checked state" )
    class SW_API CheckBoxWidget : public ButtonWidget
    {
    public:
        REFLECT_BODY( Override );

        /** @brief 바뀐 값 알림입니다. */
        using CheckedDelegate = MulticastDelegate<void( bool )>;

        CheckBoxWidget();
        ~CheckBoxWidget() override;

        /** @brief 값을 바꿉니다(알림은 부르지 않으며, 코드가 정한 값입니다). Paint 입니다. */
        void setChecked( bool bChecked );
        bool isChecked() const { return _bChecked; }
        /** @brief 체크 상자로 내보입니다(켜짐 상태 포함). */
        void             describeAccessible( AccessibleInfo& outInfo ) override;
        CheckedDelegate& getOnCheckedChanged() { return _onCheckedChanged; }

        /** @brief 버튼 상태에 켜짐(`:checked`)을 더합니다. */
        UIStyleState computeStyleStates() const override;

    protected:
        /** @brief 바인딩이 쓴 필드에 맞춰 무효화합니다(체크는 스타일과 그리기). */
        void   onBoundPropertyChanged( const PropertyInfo& property ) override;
        float2 computeDesiredSize( const UILayoutContext& context, const float2& availableSize ) const override;
        void   arrangeChildren( const UILayoutContext& context, const float2& size ) override;
        void   paint( CanvasPainter& painter, const UIPaintContext& context ) const override;
        void   handleClick() override;

    private:
        /** @brief 칸마다 할 무효화 표입니다. 비공개 칸 이름을 `SW_PROPERTY_NAME_TEXT` 로 적어야 해 클래스의 멤버이고 `.cpp` 에서 정의합니다. */
        struct BoundProperty;

        CheckedDelegate _onCheckedChanged;
        PROPERTY( DisplayName = "Box Color" )
        float4 _boxColor;
        PROPERTY( DisplayName = "Box Border Color" )
        float4 _boxBorderColor;
        PROPERTY( DisplayName = "Mark Color" )
        float4 _markColor;
        PROPERTY( DisplayName = "Checked" )
        uint8 _bChecked : 1;
    };
} // namespace sw
