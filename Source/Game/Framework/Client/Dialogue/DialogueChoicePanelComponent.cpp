#include "pch.h"

#include "Game/Framework/Client/Dialogue/DialogueChoicePanelComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

namespace sw
{
    DialogueChoicePanelComponent::DialogueChoicePanelComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
        , _choices{}
        , _bOpenFailed{ SW_FALSE }
    {
        setCanEverTick( true );
    }

    DialogueChoicePanelComponent::~DialogueChoicePanelComponent() = default;

    void DialogueChoicePanelComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        if ( pRunner == nullptr )
        {
            SW_LOG_ERROR_ID( "DialogueChoicePanel.NoRunner", "'%#' 에 대화 러너가 없어 선택지를 보이지 못합니다", getOwner().getName().c_str() );
            return;
        }
        _choices = pRunner->registerDialogueChoices( SW_DELEGATE_METHOD( OnDialogueChoicesDelegate, &DialogueChoicePanelComponent::handleChoices, this ) );
    }

    void DialogueChoicePanelComponent::onEndPlay()
    {
        _choices = Subscription{};
        _screen  = UIOwnedScreen{};
        Component::onEndPlay();
    }

    void DialogueChoicePanelComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.deferPostTickOnComponent( *this, []( DialogueChoicePanelComponent& self, GameObjectManager& )
        { self.updateScreen(); } );
    }

    bool DialogueChoicePanelComponent::pickChoice( int32 row )
    {
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        return pRunner != nullptr && _screen.find() != nullptr && pRunner->selectChoice( row );
    }

    void DialogueChoicePanelComponent::handleChoices( const vector<string>& /*listChoice*/ )
    {
        updateScreen(); // 줄은 화면이 러너에서 읽는다
    }

    void DialogueChoicePanelComponent::handleRow( int32 row )
    {
        (void)pickChoice( row ); // 거절된 줄은 화면에 그대로 남는다
    }

    void DialogueChoicePanelComponent::populateRows( vector<PanelRow>& outListRow )
    {
        outListRow.clear();
        const DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        if ( pRunner == nullptr || pRunner->getState() != DialogueRunnerState::WaitingForChoice )
            return;
        for ( const string& choice : pRunner->getCurrentChoices() )
        {
            outListRow.push_back( PanelRow{ LocalizedText::resolveNow( choice ), hashed_string{}, 1 } );
        }
    }

    uint64 DialogueChoicePanelComponent::pollRevision()
    {
        const DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        return pRunner != nullptr ? pRunner->getCurrentNodeID() : 0;
    }

    void DialogueChoicePanelComponent::updateScreen()
    {
        const DialogueRunnerComponent* const pRunner  = getOwner().getComponent<DialogueRunnerComponent>();
        const bool                           bWaiting = pRunner != nullptr && pRunner->getState() == DialogueRunnerState::WaitingForChoice;
        if ( bWaiting == false )
        {
            if ( _screen.isHeld() )
                _screen = UIOwnedScreen{};
            return;
        }
        UISubsystem* const pUI      = game::findSubsystem<UISubsystem>();
        const bool         bNoUI    = pUI == nullptr || pUI->isInitialized() == false;
        const bool         bNothing = _bOpenFailed == SW_TRUE || _screen.find() != nullptr;
        if ( bNoUI || bNothing )
            return;
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::FillRowsDelegate    source   = SW_DELEGATE_METHOD( RowPanelScreen::FillRowsDelegate, &DialogueChoicePanelComponent::populateRows, this );
        const RowPanelScreen::RowClickedDelegate  action   = SW_DELEGATE_METHOD( RowPanelScreen::RowClickedDelegate, &DialogueChoicePanelComponent::handleRow, this );
        const RowPanelScreen::RowRevisionDelegate revision = SW_DELEGATE_METHOD( RowPanelScreen::RowRevisionDelegate, &DialogueChoicePanelComponent::pollRevision, this );
        _screen                                            = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action, revision ) );
        _bOpenFailed                                       = _screen.isHeld() ? SW_FALSE : SW_TRUE;
    }
} // namespace sw
