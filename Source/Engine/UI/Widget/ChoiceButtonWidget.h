/**
 * @file ChoiceButtonWidget.h
 * @brief 항목 목록에서 하나를 고르는 버튼의 공통 몫입니다(콤보 상자 `ComboBoxWidget` · 로테이터 `RotatorWidget`).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"

#include "Engine/Text/TextLayoutEngine.h"
#include "Engine/UI/Accessibility/AccessibleInfo.h"
#include "Engine/UI/Widget/ButtonWidget.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class TextWidget;

    /**
     * @class ChoiceButtonWidget
     * @brief 항목 · 고른 인덱스 · 고른 항목을 보이는 라벨 · 고른 알림 · 접근성 값을 가진 버튼입니다. 고르는 방법(팝업 · 좌우 넘기기)과 접근성 역할은 파생이 정한다.
     * @details 두 파생은 설정 바인딩 규약(`_listChoice` · `_selectedIndex`)이 같아 옵션 메뉴의 열거형 행 견본에서 서로 바꿔 끼운다 — 칸을 한 곳에 두어 규약이 갈라지지 않게 한다.
     *          언리얼 CommonUI 의 `UCommonRotator` 와 UMG `UComboBoxString` 은 따로지만 여기는 칸 · 범위 검사 · 알림이 글자까지 같았다.
     */
    REFLECT( Abstract, Category = "UI", DisplayName = "Choice Button", Tooltip = "Common part of buttons that pick one option" )
    class SW_API ChoiceButtonWidget : public ButtonWidget
    {
    public:
        REFLECT_BODY( Override );

        /** @brief 고른 항목 알림입니다(항목 인덱스). */
        using SelectionDelegate = MulticastDelegate<void( uint32 )>;

        ~ChoiceButtonWidget() override;

        /** @brief 고른 인덱스를 항목 범위로 제한하고 보이는 글을 맞춥니다. */
        void synchronizeProperties() override;

        /** @brief 항목들을 바꿉니다(고른 인덱스가 범위 밖이면 없음). */
        void setChoices( const vector<string>& listChoice );
        /** @brief 고른 인덱스를 바꿉니다(알림은 부르지 않으며, 코드가 정한 값입니다). 범위 밖이면 없음(`constant::invalid_index::kUint32`). */
        void setSelectedIndex( uint32 index );
        /** @brief 설정 바인딩이 고른 인덱스 칸과 선택지 칸을 찾는 이름입니다. */
        static const PropertyName& getSelectedIndexPropertyName();
        static const PropertyName& getChoicesPropertyName();
        /** @brief 파생이 정한 역할로 내보입니다. 고른 항목이 값이고, 이름은 `accessibleName` 만 쓴다(안의 글은 고른 항목이라 이름이 아니라 값이다). */
        void               describeAccessible( AccessibleInfo& outInfo ) override;
        SelectionDelegate& getOnSelectionChanged() { return _onSelectionChanged; }

    protected:
        /** @brief 고른 항목을 보일 라벨(가로 정렬 @p labelAlignment)을 자식으로 만듭니다. @p role 은 접근성 역할입니다. */
        ChoiceButtonWidget( TextAlignment labelAlignment, AccessibleRole role );
        /**
         * @brief 사용자가 항목 @p index 를 골랐습니다. 범위 밖이면 무시하고, 값이 바뀌었으면 알림과 편집 알림(`notifyValueEdited`)을 부릅니다.
         * @return 바뀌었으면 true 입니다.
         */
        bool                  selectByUser( uint32 index );
        const vector<string>& getChoices() const { return _listChoice; }
        uint32                getSelectedIndex() const { return _selectedIndex; }

    private:
        friend struct ChoiceButtonWidgetTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 보이는 텍스트를 고른 항목으로 바꿉니다. 로테이터의 화살표 켜짐이 항목 수에 따르므로 다시 그린다. */
        void refreshLabel();

    private:
        SelectionDelegate _onSelectionChanged;
        TextWidget*       _pLabel; ///< 고른 항목을 그리는 자식입니다(이 위젯이 만들고 소유합니다).
        AccessibleRole    _accessibleRole;
        PROPERTY( DisplayName = "Options" )
        vector<string> _listChoice{};
        PROPERTY( DisplayName = "Selected Index" )
        uint32 _selectedIndex{ constant::invalid_index::kUint32 };
    };
} // namespace sw
