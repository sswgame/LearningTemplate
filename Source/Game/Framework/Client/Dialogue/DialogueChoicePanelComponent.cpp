#include "pch.h"

#include "Game/Framework/Client/Dialogue/DialogueChoicePanelComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

namespace sw
{
    DialogueChoicePanelComponent::DialogueChoicePanelComponent( GameObject& owner )
        : RowPanelComponent{ owner }
    {
        setCanEverTick( true );
    }

    DialogueChoicePanelComponent::~DialogueChoicePanelComponent() = default;

    void DialogueChoicePanelComponent::onBeginPlay()
    {
        RowPanelComponent::onBeginPlay();
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        if ( pRunner == nullptr )
        {
            SW_LOG_ERROR_ID( "DialogueChoicePanel.NoRunner", "'%#' 에 대화 러너가 없어 선택지를 보이지 못합니다", getOwner().getName().c_str() );
            return;
        }
        pRunner->registerDialogueChoices( SW_DELEGATE_METHOD( OnDialogueChoicesDelegate, &DialogueChoicePanelComponent::handleChoices, this ) );
    }

    void DialogueChoicePanelComponent::onEndPlay()
    {
        if ( DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>() )
            pRunner->unregisterDialogueChoices();
        RowPanelComponent::onEndPlay();
    }

    void DialogueChoicePanelComponent::onTick( TickContext& context )
    {
        RowPanelComponent::onTick( context );
        context.deferPostTickOnComponent( *this, []( DialogueChoicePanelComponent& self, GameObjectManager& )
        { self.updateScreen(); } );
    }

    bool DialogueChoicePanelComponent::pickChoice( int32 row )
    {
        if ( hasOpenScreen() == false )
            return false;
        BitWriter command;
        command.writeVarInt( row );
        bool       bPicked   = false;
        const bool bAccepted = ControlSystem::acceptCommand( getOwner(), command, [this, row, &bPicked]( const AcceptedGameCommand& /*accepted*/ )
        { bPicked = applyChoice( row ); } );
        return bAccepted && bPicked;
    }

    void DialogueChoicePanelComponent::receiveCommand( BitReader& reader, const AcceptedGameCommand& /*accepted*/ )
    {
        const int32 row = reader.readVarInt<int32>();
        if ( reader.hasFailed() )
        {
            SW_LOG_ERROR_ID( "DialogueChoicePanel.RecordedCommandBroken", "'%#' 의 기록된 선택을 읽지 못해 건너뜁니다", getOwner().getName().c_str() );
            return;
        }
        (void)applyChoice( row ); // 라이브에서 거절된 줄은 재생에서도 거절된다
    }

    bool DialogueChoicePanelComponent::applyChoice( int32 row )
    {
        DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        return pRunner != nullptr && pRunner->selectChoice( row );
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
            outListRow.push_back( PanelRow{ LocalizedText::resolveNow( choice ), hashed_string{}, hashed_string( PanelRow::kIndexed ) } );
        }
    }

    uint64 DialogueChoicePanelComponent::pollRevision()
    {
        const DialogueRunnerComponent* const pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        return pRunner != nullptr ? pRunner->getCurrentNodeID() : 0;
    }

    void DialogueChoicePanelComponent::updateScreen()
    {
        DialogueRunnerComponent* const pRunner  = getOwner().getComponent<DialogueRunnerComponent>();
        const bool                     bWaiting = pRunner != nullptr && pRunner->getState() == DialogueRunnerState::WaitingForChoice;
        if ( bWaiting == false )
        {
            closePanelScreen();
            return;
        }
        UISubsystem* const pUI      = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        const bool         bNoUI    = pUI == nullptr || pUI->isInitialized() == false;
        const bool         bNothing = pRunner->hasChoiceView() == false || hasOpenScreen();
        if ( bNoUI || bNothing )
            return;
        const RowPanelScreen::RowRevisionDelegate revision = SW_DELEGATE_METHOD( RowPanelScreen::RowRevisionDelegate, &DialogueChoicePanelComponent::pollRevision, this );
        if ( openPanelScreen<&DialogueChoicePanelComponent::populateRows, &DialogueChoicePanelComponent::handleRow>( *pUI, *this, revision ) == false )
            pRunner->unregisterDialogueChoices(); // 고를 화면이 없다고 알린다. 걸어 두면 판이 열리지 않을 화면을 기다려 주인공이 멈춘다(오류는 연 쪽이 남겼다)
    }
} // namespace sw
