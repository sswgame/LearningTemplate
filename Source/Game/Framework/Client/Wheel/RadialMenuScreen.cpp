#include "pch.h"

#include "Game/Framework/Client/Wheel/RadialMenuScreen.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/UI/Layout/WidgetLayoutSlot.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widgets/ButtonWidget.h"
#include "Engine/UI/Widgets/TextWidget.h"

#include "Game/Framework/Client/Wheel/RadialWheelComponent.h"

namespace sw
{
    namespace
    {
        struct RadialMenuScreenInternal
        {
            static constexpr float32 kRadius     = 200.0f;
            static constexpr float32 kHalfWidth  = 80.0f;
            static constexpr float32 kHalfHeight = 24.0f;
        };
    } // namespace

    RadialMenuScreen::RadialMenuScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _owner{}
        , _listButton{}
    {
    }

    RadialMenuScreen::~RadialMenuScreen() = default;

    UIScreenHandle RadialMenuScreen::open( UISubsystem& ui, string_view documentPath, RadialWheelComponent& owner, const vector<string>& listLabel )
    {
        // 단추는 올리기 전에 짓는다 — 패드로 열면 올리는 순간 기본 포커스(`Wheel0`)가 서야 한다.
        return ui.openScreen<RadialMenuScreen>( documentPath, [&owner, &listLabel]( RadialMenuScreen& screen )
        {
            screen._owner = WeakRef<RadialWheelComponent>{ owner };
            return screen.buildWidgets( listLabel );
        } );
    }

    float2 RadialMenuScreen::computeSlotOffset( int32 index, int32 count, float32 radius )
    {
        const float32 angle = MathUtil::kTwoPi * static_cast<float32>( index ) / static_cast<float32>( MathUtil::max( count, 1 ) );
        return float2{ MathUtil::sin( angle ) * radius, -MathUtil::cos( angle ) * radius };
    }

    bool RadialMenuScreen::buildWidgets( const vector<string>& listLabel )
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
            button->setCommand( hashed_string( "Wheel" ) );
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

    bool RadialMenuScreen::onCommand( const hashed_string& command, Widget& source )
    {
        for ( size_t index = 0; index < _listButton.size(); ++index )
        {
            if ( _listButton[index] != &source )
                continue;
            RadialWheelComponent* const pOwner = _owner.get();
            close(); // 고른 것이 다른 화면을 열 수 있어 먼저 닫는다
            if ( pOwner != nullptr )
                pOwner->selectWheel( static_cast<int32>( index ) );
            return true;
        }
        return UIScreen::onCommand( command, source );
    }
} // namespace sw
