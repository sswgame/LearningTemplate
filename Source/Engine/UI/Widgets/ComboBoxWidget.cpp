#include "pch.h"

#include "Engine/UI/Widgets/ComboBoxWidget.h"

#include "Core/Base/Constants.h"
#include "Core/Container/string.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Engine/Graphics/Canvas/CanvasPainter.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/UI/Accessibility/AccessibleInfo.h"
#include "Engine/UI/Layout/BoxPanel.h"
#include "Engine/UI/Layout/CanvasPanel.h"
#include "Engine/UI/Layout/ScrollPanel.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Style/UIWidgetSkin.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widgets/TextWidget.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <utility>

namespace sw
{
    namespace
    {
        /** @brief 팝업 화면의 루트입니다. 뷰포트 전체를 덮어 항목 밖 클릭을 받으면 팝업을 닫습니다. */
        class ComboBoxPopupRoot final : public CanvasPanel
        {
        public:
            UIReply onPointerEvent( const UIPointerEvent& event, UIRoutePhase phase ) override
            {
                const bool bIgnorePointerEvent = phase != UIRoutePhase::Bubble || event._kind != UIPointerEventKind::Down || getTree() == nullptr || getTree()->getScreen() == nullptr;
                if ( bIgnorePointerEvent )
                    return UIReply::makeUnhandled();
                getTree()->getScreen()->close();
                return UIReply::makeHandled();
            }
        };

        /** @brief 콤보 상자의 팝업 화면입니다. 상자를 화면 핸들과 위젯 번호로 다시 찾아 고른 값을 넘깁니다. */
        class ComboBoxPopupScreen final : public UIScreen
        {
        public:
            ComboBoxPopupScreen( const UIScreenDef& desc, unique_ptr<Widget> root, UIScreenHandle ownerScreen, WidgetID combo )
                : UIScreen{ desc, std::move( root ) }
                , _ownerScreen{ ownerScreen }
                , _combo{ std::move( combo ) }
                , _listOptionSubscription{}
            {
            }

            /** @brief 항목 버튼의 클릭 구독을 듭니다. 버튼은 이 화면의 트리가 가지므로 구독도 화면과 함께 풀린다(멤버라 트리보다 먼저). */
            void addOptionSubscription( Subscription subscription ) { _listOptionSubscription.push_back( std::move( subscription ) ); }

            void choose( uint32 index )
            {
                UISubsystem* const pUI    = getUISystem();
                UIScreen* const    pOwner = pUI != nullptr ? pUI->findScreen( _ownerScreen ) : nullptr;
                Widget* const      pFound = pOwner != nullptr ? pOwner->getTree().findWidgetByID( _combo ) : nullptr;
                ComboBoxWidget*    pCombo = pFound != nullptr ? castTo<ComboBoxWidget>( pFound ) : nullptr;
                if ( pCombo != nullptr )
                    pCombo->choosePopupOption( index );
                close();
            }

        private:
            UIScreenHandle       _ownerScreen;
            WidgetID             _combo;
            vector<Subscription> _listOptionSubscription;
        };

        struct ComboBoxWidgetInternal
        {
            /** @brief 목록과 상자 사이 틈(UI 단위)입니다. */
            static constexpr float32 kPopupGap = 2.0f;
            /** @brief 화살표 삼각형 — 쌓는 가로 막대의 너비(위에서 아래)와 두께(UI 단위)입니다. */
            static constexpr float32 kArrArrowWidth[] = { 10.0f, 6.0f, 2.0f };
            static constexpr float32 kArrowStepHeight = 2.0f;
            static constexpr float32 kArrowHalfHeight = kArrowStepHeight * static_cast<float32>( SW_COUNT_OF( kArrArrowWidth ) ) * 0.5f;

            static hashed_string makeOptionName( uint32 index )
            {
                fixed_string<constant::buffer::kMax32> name;
                name.assignFormat( "option%#", index );
                return hashed_string( name.c_str() );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    ComboBoxWidget::ComboBoxWidget()
        : ButtonWidget{}
        , _onSelectionChanged{}
        , _pLabel{ nullptr }
        , _popupScreen{ kInvalidUIScreenHandle }
        , _popupBackground{ UIWidgetSkin::get()._comboBox._popup }
        , _popupPadding{ UIWidgetSkin::get()._comboBox._popupPadding }
        , _popupShadowColor{ UIWidgetSkin::get()._comboBox._popupShadowColor }
        , _popupShadowOffset{ UIWidgetSkin::get()._comboBox._popupShadowOffset }
        , _popupShadowBlur{ UIWidgetSkin::get()._comboBox._popupShadowBlur }
        , _optionHeight{ UIWidgetSkin::get()._comboBox._optionHeight }
        , _optionPadding{ UIWidgetSkin::get()._comboBox._optionPadding }
        , _optionCornerRadius{ UIWidgetSkin::get()._comboBox._optionCornerRadius }
        , _arrowColor{ UIWidgetSkin::get()._comboBox._arrow._color }
    {
        setContentPadding( UIWidgetSkin::get()._comboBox._padding );
        unique_ptr<TextWidget> label = make_unique<TextWidget>();
        TextLayoutStyle        style = label->getTextStyle();
        style._bWrap                 = false;
        style._overflow              = TextOverflow::Ellipsis;
        label->setTextStyle( style );
        _pLabel = static_cast<TextWidget*>( addChild( std::move( label ) ) );
    }

    ComboBoxWidget::~ComboBoxWidget() = default;

    const TypeInfo* ComboBoxWidget::getTypeInfo() const
    {
        return StaticType();
    }

    void ComboBoxWidget::setChoices( const vector<string>& listOption )
    {
        _listOption = listOption;
        if ( _selectedIndex != constant::invalid_index::kUint32 && _selectedIndex >= _listOption.size() )
            _selectedIndex = constant::invalid_index::kUint32;
        refreshLabel();
    }

    void ComboBoxWidget::setSelectedIndex( uint32 index )
    {
        _selectedIndex = index < _listOption.size() ? index : constant::invalid_index::kUint32;
        refreshLabel();
    }

    void ComboBoxWidget::synchronizeProperties()
    {
        ButtonWidget::synchronizeProperties();
        if ( _selectedIndex != constant::invalid_index::kUint32 && _selectedIndex >= _listOption.size() )
            _selectedIndex = constant::invalid_index::kUint32;
        refreshLabel();
    }

    void ComboBoxWidget::refreshLabel()
    {
        _pLabel->setText( _selectedIndex != constant::invalid_index::kUint32 ? string_view{ _listOption[_selectedIndex] } : string_view{} );
    }

    UIScreenHandle ComboBoxWidget::getPopupScreen() const
    {
        const WidgetTree* const  pTree   = getTree();
        const UIScreen* const    pScreen = pTree != nullptr ? pTree->getScreen() : nullptr;
        const UISubsystem* const pUI     = pScreen != nullptr ? pScreen->getUISystem() : nullptr;
        const UIScreen* const    pPopup  = pUI != nullptr ? pUI->findScreen( _popupScreen ) : nullptr;
        return pPopup != nullptr && pPopup->isClosing() == false ? _popupScreen : kInvalidUIScreenHandle;
    }

    void ComboBoxWidget::choosePopupOption( uint32 index )
    {
        if ( index >= _listOption.size() )
            return;
        const bool bChanged = index != _selectedIndex;
        setSelectedIndex( index );
        if ( bChanged )
        {
            _onSelectionChanged.broadcast( index );
            notifyValueEdited( "_selectedIndex" );
        }
    }

    void ComboBoxWidget::handleClick()
    {
        ButtonWidget::handleClick();
        openPopup();
    }

    void ComboBoxWidget::openPopup()
    {
        WidgetTree* const  pTree   = getTree();
        UIScreen* const    pScreen = pTree != nullptr ? pTree->getScreen() : nullptr;
        UISubsystem* const pUI     = pScreen != nullptr ? pScreen->getUISystem() : nullptr;
        if ( pUI == nullptr || _listOption.empty() )
            return;
        if ( getPopupScreen() != kInvalidUIScreenHandle )
            return;

        using Internal                     = ComboBoxWidgetInternal;
        const UIRect                  rect = getGeometry().computeScreenBounds();
        unique_ptr<ComboBoxPopupRoot> root = make_unique<ComboBoxPopupRoot>(); // 화면 루트이며 뷰포트 전체를 덮는다

        // 목록이 아래 공간을 넘으면 넓은 쪽(위 · 아래)에 놓고 그 높이로 잘라 스크롤한다(UMG ComboBox 의 MaxListHeight, Godot OptionButton 팝업과 같다).
        // 뷰포트 높이가 0 이면(아직 크기를 모름) 자르지 않는다.
        const float32 viewportHeight = pUI->getViewport()._size._y;
        const float32 paddingHeight  = _popupPadding._y + _popupPadding._w;
        const float32 contentHeight  = _optionHeight * static_cast<float32>( _listOption.size() );
        const float32 spaceBelow     = viewportHeight - rect.getBottom() - Internal::kPopupGap - paddingHeight;
        const float32 spaceAbove     = rect.getTop() - Internal::kPopupGap - paddingHeight;
        const bool    bOverflow      = viewportHeight > 0.0f && contentHeight > spaceBelow;
        const bool    bOpenAbove     = bOverflow && spaceAbove > spaceBelow;
        const float32 listHeight     = bOverflow ? MathUtil::max( _optionHeight, MathUtil::min( contentHeight, bOpenAbove ? spaceAbove : spaceBelow ) ) : contentHeight;

        unique_ptr<BorderPanel> list = make_unique<BorderPanel>();
        list->setBackground( _popupBackground );
        list->setContentPadding( _popupPadding );
        list->setShadow( _popupShadowColor, _popupShadowBlur, _popupShadowOffset );
        WidgetLayoutSlot listSlot = list->getLayoutSlot();
        listSlot._offsetMin       = float2{ rect.getLeft(), bOpenAbove ? rect.getTop() - Internal::kPopupGap - paddingHeight - listHeight : rect.getBottom() + Internal::kPopupGap };
        listSlot._bAutoSize       = true;
        listSlot._widthOverride   = rect.getRight() - rect.getLeft();
        list->setLayoutSlot( listSlot );

        unique_ptr<BoxPanel> column = make_unique<BoxPanel>();
        column->setOrientation( UIOrientation::Vertical );
        vector<ButtonWidget*> listButton;
        for ( uint32 index = 0; index < static_cast<uint32>( _listOption.size() ); ++index )
        {
            unique_ptr<ButtonWidget> option = make_unique<ButtonWidget>();
            option->setName( Internal::makeOptionName( index ) );
            option->setBackground( UIBrush::makeSolid( float4{}, _optionCornerRadius ) );
            option->setContentPadding( _optionPadding );
            WidgetLayoutSlot optionSlot = option->getLayoutSlot();
            optionSlot._heightOverride  = _optionHeight;
            option->setLayoutSlot( optionSlot );
            unique_ptr<TextWidget> text = make_unique<TextWidget>();
            text->setText( _listOption[index] );
            (void)option->addChild( std::move( text ) );
            listButton.push_back( static_cast<ButtonWidget*>( column->addChild( std::move( option ) ) ) );
        }
        if ( bOverflow )
        {
            unique_ptr<ScrollPanel> scroll     = make_unique<ScrollPanel>();
            WidgetLayoutSlot        scrollSlot = scroll->getLayoutSlot();
            scrollSlot._heightOverride         = listHeight;
            scroll->setLayoutSlot( scrollSlot );
            (void)scroll->addChild( std::move( column ) );
            (void)list->addChild( std::move( scroll ) );
        }
        else
        {
            (void)list->addChild( std::move( column ) );
        }
        (void)root->addChild( std::move( list ) );

        UIScreenDef desc{};
        desc._layer                            = UILayer::Modal; // 메뉴 위에 놓되 입력은 막지 않는다(밖 클릭은 루트가 받아 닫는다)
        desc._bModal                           = false;
        desc._defaultFocus                     = Internal::makeOptionName( _selectedIndex != constant::invalid_index::kUint32 ? _selectedIndex : 0 );
        unique_ptr<ComboBoxPopupScreen> popup  = sw::make_unique<ComboBoxPopupScreen>( desc, std::move( root ), pScreen->getHandle(), getID() );
        ComboBoxPopupScreen* const      pPopup = popup.get();
        for ( uint32 index = 0; index < static_cast<uint32>( listButton.size() ); ++index )
        {
            pPopup->addOptionSubscription( listButton[index]->getOnClicked().add( [pPopup, index]( const WidgetID& )
            { pPopup->choose( index ); } ) );
        }
        _popupScreen = pUI->pushScreen( std::move( popup ) );
    }

    void ComboBoxWidget::paintOverChildren( CanvasPainter& painter, const UIPaintContext& context ) const
    {
        (void)context;
        using Internal = ComboBoxWidgetInternal;
        // 아래 화살표: 가로 막대 셋을 줄여 쌓은 삼각형이다(오른쪽 끝에 놓으며, 오른쪽에서 왼쪽이면 왼쪽 끝).
        const float2&              size    = getGeometry()._size;
        const UIWidgetSkin::Arrow& skin    = UIWidgetSkin::get()._comboBox._arrow;
        const float32              centerX = isRightToLeft() ? skin._areaWidth * 0.5f : size._x - skin._areaWidth * 0.5f;
        const float32              top     = size._y * 0.5f - Internal::kArrowHalfHeight;
        CanvasBrush                arrow{};
        arrow._color = _arrowColor;
        if ( isEnabledInHierarchy() == false )
            arrow._color._w = MathUtil::min( _arrowColor._w, skin._disabledAlpha );
        for ( size_t step = 0; step < SW_COUNT_OF( Internal::kArrArrowWidth ); ++step )
        {
            const float32 width = Internal::kArrArrowWidth[step];
            painter.fillRect( float2{ centerX - width * 0.5f, top + Internal::kArrowStepHeight * static_cast<float32>( step ) }, float2{ width, Internal::kArrowStepHeight }, arrow );
        }
    }
} // namespace sw

namespace sw
{
    void ComboBoxWidget::describeAccessible( AccessibleInfo& outInfo )
    {
        ButtonWidget::describeAccessible( outInfo );
        outInfo._role = AccessibleRole::ComboBox;
        outInfo._name = getAccessibleName(); // 안의 글은 고른 항목이라 이름이 아니라 값이다
        if ( _selectedIndex < _listOption.size() )
            outInfo._value = LocalizedText::resolveNow( _listOption[_selectedIndex] ); // 선택지는 키이거나 원문이다
    }
} // namespace sw
