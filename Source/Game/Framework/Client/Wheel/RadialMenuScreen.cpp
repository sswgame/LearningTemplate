#include "pch.h"

#include "Game/Framework/Client/Wheel/RadialMenuScreen.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Platform/Input/Devices/GamepadDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Layout/WidgetLayoutSlot.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widgets/ButtonWidget.h"
#include "Engine/UI/Widgets/TextWidget.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct RadialMenuScreenInternal
        {
            static constexpr float32 kRadius        = 200.0f;
            static constexpr float32 kHalfWidth     = 80.0f;
            static constexpr float32 kHalfHeight    = 24.0f;
            static constexpr float32 kStickDeadZone = 0.5f;
        };
    } // namespace

    RadialMenuScreen::RadialMenuScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _onSelect{}
        , _listButton{}
    {
    }

    RadialMenuScreen::~RadialMenuScreen() = default;

    UIScreenHandle RadialMenuScreen::open( UISubsystem& ui, string_view documentPath, const vector<string>& listLabel, const SelectDelegate& onSelect )
    {
        // 단추는 올리기 전에 짓는다 — 패드로 열면 올리는 순간 기본 포커스(`Wheel0`)가 서야 한다.
        return ui.openScreen<RadialMenuScreen>( documentPath, [&listLabel, &onSelect]( RadialMenuScreen& screen )
        {
            screen._onSelect = onSelect;
            return screen.populateWidgets( listLabel );
        } );
    }

    optional<int32> RadialMenuScreen::findStickSlot( const float2& stick, int32 count, float32 deadZone )
    {
        const float32 lengthSquared = stick.getLengthSquared();
        if ( count <= 0 || lengthSquared <= deadZone * deadZone )
            return nullopt;
        // 위(+y)가 0 라디안이고 시계 방향이다. 칸의 가운데가 그 각이므로 반올림한다.
        float32 angle = MathUtil::atan2( stick._x, stick._y );
        if ( angle < 0.0f )
            angle += MathUtil::kTwoPi;
        const float32 step = MathUtil::kTwoPi / static_cast<float32>( count );
        return MathUtil::roundToInt<int32>( angle / step ) % count;
    }

    void RadialMenuScreen::onTick( float32 deltaSeconds )
    {
        UIScreen::onTick( deltaSeconds );
        const InputSubsystem* const pInput = game::findSubsystem<InputSubsystem>();
        UISubsystem* const          pUI    = getUISubsystem();
        const GamepadDevice* const  pPad   = pInput != nullptr ? pInput->getGamepad() : nullptr;
        if ( pPad == nullptr || pUI == nullptr )
            return;
        // 스틱을 놓으면 마지막 칸의 포커스가 남아 확인 단추로 고른다.
        const optional<int32> slot = findStickSlot( pPad->getRightStick(), static_cast<int32>( _listButton.size() ), RadialMenuScreenInternal::kStickDeadZone );
        if ( slot.has_value() )
            (void)pUI->getInputRouter().getFocusManager().setFocus( getTree(), _listButton[static_cast<size_t>( *slot )]->getID() );
    }

    float2 RadialMenuScreen::computeSlotOffset( int32 index, int32 count, float32 radius )
    {
        const float32 angle = MathUtil::kTwoPi * static_cast<float32>( index ) / static_cast<float32>( MathUtil::max( count, 1 ) );
        return float2{ MathUtil::sin( angle ) * radius, -MathUtil::cos( angle ) * radius };
    }

    bool RadialMenuScreen::populateWidgets( const vector<string>& listLabel )
    {
        using Internal     = RadialMenuScreenInternal;
        PanelWidget* pRing = getTree().findWidget<PanelWidget>( hashed_string( kRingName ) );
        if ( pRing == nullptr )
        {
            SW_LOG_ERROR_ID( "RadialMenu.DocumentNeedsRing", "Radial menu document %# needs a '%#' panel", getDocumentPath().c_str(), kRingName );
            return false;
        }
        pRing->clearChildren();
        _listButton.clear();
        const int32 count = static_cast<int32>( listLabel.size() );
        for ( int32 index = 0; index < count; ++index )
        {
            unique_ptr<ButtonWidget>                button = make_unique<ButtonWidget>();
            StringBuilder<constant::buffer::kMax32> nameBuilder;
            nameBuilder.appendFormat( "Wheel%#", index );
            button->setName( hashed_string( nameBuilder.view() ) );
            button->setCommand( hashed_string( "PickSlot" ) ); // 명령 함수 `pickSlot`
            const float2     center = computeSlotOffset( index, count, Internal::kRadius );
            WidgetLayoutSlot slot   = button->getLayoutSlot();
            slot._anchorMin         = float2{ 0.5f, 0.5f };
            slot._anchorMax         = float2{ 0.5f, 0.5f };
            slot._offsetMin         = float2{ center._x - Internal::kHalfWidth, center._y - Internal::kHalfHeight };
            slot._offsetMax         = float2{ center._x + Internal::kHalfWidth, center._y + Internal::kHalfHeight };
            button->setLayoutSlot( slot );
            unique_ptr<TextWidget> label = make_unique<TextWidget>();
            label->setText( listLabel[static_cast<size_t>( index )] );
            (void)button->addChild( std::move( label ) );
            _listButton.push_back( button.get() );
            (void)pRing->addChild( std::move( button ) );
        }
        return true;
    }

    void RadialMenuScreen::pickSlot()
    {
        const Widget* const pSource = getCommandSource();
        for ( size_t index = 0; index < _listButton.size(); ++index )
        {
            if ( _listButton[index] != pSource )
                continue;
            close(); // 고른 것이 다른 화면을 열 수 있어 먼저 닫는다
            if ( _onSelect.isBound() )
                _onSelect( static_cast<int32>( index ) );
            return;
        }
        refuseCommand(); // 휠 칸이 아닌 단추가 냈다
    }
} // namespace sw
