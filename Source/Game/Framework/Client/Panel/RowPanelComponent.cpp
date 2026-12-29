#include "pch.h"

#include "Game/Framework/Client/Panel/RowPanelComponent.h"

#include "Engine/UI/Widget/TextInputWidget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    RowPanelComponent::RowPanelComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
    {
        setCanEverTick( false );
    }

    RowPanelComponent::~RowPanelComponent() = default;

    void RowPanelComponent::onEndPlay()
    {
        _screen.reset();
        Component::onEndPlay();
    }

    RowPanelScreen* RowPanelComponent::findPanelScreen() const
    {
        return static_cast<RowPanelScreen*>( _screen.find() ); // `openPanelScreen` 은 `RowPanelScreen` 만 연다
    }

    string RowPanelComponent::getInputText() const
    {
        const TextInputWidget* const pInput = findInput();
        return pInput != nullptr ? pInput->getText() : string{};
    }

    bool RowPanelComponent::setInputText( string_view text )
    {
        TextInputWidget* const pInput = findInput();
        if ( pInput == nullptr )
            return false;
        pInput->setText( text );
        return true;
    }

    TextInputWidget* RowPanelComponent::findInput() const
    {
        RowPanelScreen* const pScreen = findPanelScreen();
        return pScreen != nullptr ? pScreen->getTree().findWidget<TextInputWidget>( hashed_string( RowPanelScreen::kInputName ) ) : nullptr;
    }

    ButtonRowPanelComponent::ButtonRowPanelComponent( GameObject& owner )
        : RowPanelComponent{ owner }
    {
    }

    ButtonRowPanelComponent::~ButtonRowPanelComponent() = default;

    void ButtonRowPanelComponent::onBeginPlay()
    {
        RowPanelComponent::onBeginPlay();
        setCanEverTick( PawnComponent::findOwnerButton( *this, _openButton ).has_value() );
    }

    void ButtonRowPanelComponent::onTick( TickContext& context )
    {
        RowPanelComponent::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->wasNamedButtonTriggered( _openButton ) == false )
            return;
        // 화면을 여는 일은 병렬 틱 밖(틱 뒤)에서 한다.
        context.deferPostTickOnComponent( *this, []( ButtonRowPanelComponent& self, GameObjectManager& )
        { self.openFromButton(); } );
    }
} // namespace sw
