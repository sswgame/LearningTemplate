/**
 * @file ComboBoxWidget.h
 * @brief 펼쳐서 하나를 고르는 목록 상자입니다(UMG 의 ComboBox, 유니티의 DropdownField, Godot 의 OptionButton 에 해당).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/UI/Screen/UIScreenDef.h"
#include "Engine/UI/Widgets/ChoiceButtonWidget.h"
#include "Engine/UI/Widgets/UIBrush.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ComboBoxWidget
     * @brief 고른 항목의 텍스트를 보여 주는 버튼입니다. 클릭하거나(또는 포커스 상태에서 `UI.Accept`) 팝업 화면(Modal 레이어이며 입력을 막지 않는 화면 스택의 화면 하나)을 열어
     *        항목 버튼을 상자 바로 아래(모자라면 넓은 쪽 · 넘치면 스크롤)에 세로로 놓습니다. 항목을 고르면 값을 바꾸고 `getOnSelectionChanged()` 를 부른 뒤 닫습니다. 팝업 밖 클릭과 `UI.Back` 은 그냥 닫습니다.
     * @details 팝업은 이 위젯이 속한 화면의 `UISubsystem` 에 올린다(화면 밖의 트리면 열지 않는다). 팝업은 상자를 화면 핸들과 위젯 번호로 다시 찾는다. 그사이 상자가
     *          지워졌으면 고른 값을 버린다. 탐색 방식이면 고른 항목에 포커스가 간다.
     */
    REFLECT( Category = "UI", DisplayName = "Combo Box", Tooltip = "Button that opens a popup list to pick one option" )
    class SW_API ComboBoxWidget : public ChoiceButtonWidget
    {
    public:
        REFLECT_BODY();

        /** @brief 접근성 역할은 콤보 상자이고 라벨은 앞쪽 정렬입니다. */
        ComboBoxWidget();
        ~ComboBoxWidget() override;

        const TypeInfo* getTypeInfo() const override;
        /**
         * @brief 팝업이 열려 있으면 그 화면 핸들입니다(없거나 닫는 중이면 무효).
         * @details 팝업은 밖 클릭 · `UI.Back` 으로 스스로 닫혀 이 위젯이 모르므로 화면 스택에서 그때그때 판정한다.
         */
        UIScreenHandle getPopupScreen() const;
        /** @brief 팝업이 고른 항목을 받습니다(값 반영, 알림). 팝업 화면이 부릅니다. */
        void choosePopupOption( uint32 index );

    protected:
        void handleClick() override;
        void paintOverChildren( CanvasPainter& painter, const UIPaintContext& context ) const override;

    private:
        /** @brief 이 위젯이 속한 화면의 UI 시스템에 팝업을 올립니다. */
        void openPopup();

    private:
        UIScreenHandle _popupScreen; ///< 마지막으로 연 팝업입니다(화면 핸들은 다시 쓰이지 않는다). 열려 있는지는 `getPopupScreen` 이 본다.
        PROPERTY( DisplayName = "Popup Background" )
        UIBrush _popupBackground;
        PROPERTY( DisplayName = "Popup Padding", Tooltip = "Left, top, right, bottom", Meta = "Units=ui" )
        float4 _popupPadding;
        PROPERTY( DisplayName = "Popup Shadow Color" )
        float4 _popupShadowColor;
        PROPERTY( DisplayName = "Popup Shadow Offset", Meta = "Units=ui" )
        float2 _popupShadowOffset;
        PROPERTY( DisplayName = "Popup Shadow Blur", Min = 0.0, Meta = "Units=ui" )
        float32 _popupShadowBlur;
        PROPERTY( DisplayName = "Option Height", Min = 1.0, Meta = "Units=ui" )
        float32 _optionHeight;
        PROPERTY( DisplayName = "Option Padding", Tooltip = "Left, top, right, bottom", Meta = "Units=ui" )
        float4 _optionPadding;
        PROPERTY( DisplayName = "Option Corner Radius", Min = 0.0, Meta = "Units=ui" )
        float32 _optionCornerRadius;
        PROPERTY( DisplayName = "Arrow Color" )
        float4 _arrowColor;
    };
} // namespace sw
