#include "pch.h"

#include "Engine/UI/Widgets/ChoiceButtonWidget.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Widgets/TextWidget.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    ChoiceButtonWidget::ChoiceButtonWidget( TextAlignment labelAlignment, AccessibleRole role )
        : ButtonWidget{}
        , _onSelectionChanged{}
        , _pLabel{ nullptr }
        , _accessibleRole{ role }
    {
        unique_ptr<TextWidget> label = make_unique<TextWidget>();
        TextLayoutStyle        style = label->getTextStyle();
        style._bWrap                 = false;
        style._overflow              = TextOverflow::Ellipsis;
        style._alignment             = labelAlignment;
        label->setTextStyle( style );
        _pLabel = static_cast<TextWidget*>( addChild( std::move( label ) ) );
    }

    ChoiceButtonWidget::~ChoiceButtonWidget() = default;

    const PropertyName& ChoiceButtonWidget::getSelectedIndexPropertyName()
    {
        return SW_PROPERTY_NAME( ChoiceButtonWidget, _selectedIndex );
    }

    const PropertyName& ChoiceButtonWidget::getChoicesPropertyName()
    {
        return SW_PROPERTY_NAME( ChoiceButtonWidget, _listOption );
    }

    void ChoiceButtonWidget::setChoices( const vector<string>& listOption )
    {
        _listOption = listOption;
        setSelectedIndex( _selectedIndex ); // 목록이 줄었으면 범위 밖 번호를 없음으로 거른다
    }

    void ChoiceButtonWidget::setSelectedIndex( uint32 index )
    {
        _selectedIndex = index < _listOption.size() ? index : constant::invalid_index::kUint32;
        refreshLabel();
    }

    void ChoiceButtonWidget::synchronizeProperties()
    {
        ButtonWidget::synchronizeProperties();
        setSelectedIndex( _selectedIndex );
    }

    bool ChoiceButtonWidget::selectByUser( uint32 index )
    {
        if ( index >= _listOption.size() || index == _selectedIndex )
            return false;
        setSelectedIndex( index );
        _onSelectionChanged.broadcast( index );
        notifyValueEdited( getSelectedIndexPropertyName() );
        return true;
    }

    void ChoiceButtonWidget::refreshLabel()
    {
        _pLabel->setText( _selectedIndex != constant::invalid_index::kUint32 ? string_view{ _listOption[_selectedIndex] } : string_view{} );
        invalidate( WidgetDirty::kPaint );
    }

    void ChoiceButtonWidget::describeAccessible( AccessibleInfo& outInfo )
    {
        ButtonWidget::describeAccessible( outInfo );
        outInfo._role = _accessibleRole;
        outInfo._name = getAccessibleName();
        if ( _selectedIndex < _listOption.size() )
            outInfo._value = LocalizedText::resolveNow( _listOption[_selectedIndex] ); // 선택지는 키이거나 원문이다
    }
} // namespace sw
