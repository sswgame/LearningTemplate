#include "pch.h"

#include "Game/Framework/Client/Progression/RaisingScreenComponent.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/RaisingComponent.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    RaisingScreenComponent::RaisingScreenComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
        , _usedSubscription{}
    {
        setCanEverTick( false );
    }

    RaisingScreenComponent::~RaisingScreenComponent() = default;

    void RaisingScreenComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _usedSubscription = InteractableComponent::registerCompleted<&RaisingScreenComponent::handleUsed>( *this );
    }

    void RaisingScreenComponent::onEndPlay()
    {
        _usedSubscription.reset();
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    bool RaisingScreenComponent::openScreen()
    {
        UISubsystem* const pUI    = game::findSubsystem<UISubsystem>();
        const bool         bReady = pUI != nullptr && findSubject() != nullptr;
        if ( bReady == false || _screen.find() != nullptr )
            return false;
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::FillRowsDelegate   source = SW_DELEGATE_METHOD( RowPanelScreen::FillRowsDelegate, &RaisingScreenComponent::populateRows, this );
        const RowPanelScreen::RowClickedDelegate action = SW_DELEGATE_METHOD( RowPanelScreen::RowClickedDelegate, &RaisingScreenComponent::handleRow, this );
        _screen                                         = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action ) );
        return _screen.isHeld();
    }

    bool RaisingScreenComponent::pickRow( int32 row )
    {
        vector<PanelRow> rows;
        populateRows( rows );
        return RowPanelScreen::pressRow( *this, rows, row );
    }

    void RaisingScreenComponent::populateRows( vector<PanelRow>& outRows )
    {
        outRows.clear();
        const RaisingComponent* const pSubject = findSubject();
        if ( pSubject == nullptr )
            return;
        // 활동 · 능력치 · 형태 이름은 데이터의 id 그대로 보인다.
        outRows.push_back( PanelRow{ SW_LOCALIZED_MESSAGE( "RaisingScreen", "Status" )
                                         .addInteger( "fatigue", pSubject->getFatigue() )
                                         .addInteger( "mood", pSubject->getMood() )
                                         .addInteger( "slots", pSubject->getSlotsLeft() )
                                         .str() } );
        if ( pSubject->getRestDays() > 0 )
            outRows.push_back( PanelRow{ SW_LOCALIZED_MESSAGE( "RaisingScreen", "Resting" ).addInteger( "days", pSubject->getRestDays() ).str() } );
        if ( pSubject->getForm().empty() == false )
            outRows.push_back( PanelRow{ SW_LOCALIZED_MESSAGE( "RaisingScreen", "Form" ).addText( "form", pSubject->getForm().c_str() ).str() } );
        for ( const RaisingStatValue& stat : pSubject->getStats() )
        {
            outRows.push_back( PanelRow{ SW_LOCALIZED_MESSAGE( "RaisingScreen", "Stat" ).addText( "stat", stat._statID.c_str() ).addInteger( "value", stat._value ).str() } );
        }
        for ( const RaisingActivityDef& activity : pSubject->getActivities() )
        {
            const string label = SW_LOCALIZED_MESSAGE( "RaisingScreen", "Activity" ).addText( "activity", activity._id.c_str() ).addInteger( "fatigue", activity._fatigue ).str();
            const bool   bOpen = pSubject->findScheduleResult( activity ) == RaisingResult::Done;
            outRows.push_back( PanelRow{ label, activity._id, hashed_string( SW_FUNCTION_NAME_TEXT( RaisingScreenComponent, performActivity ) ), 0, bOpen } );
        }
    }

    bool RaisingScreenComponent::performActivity( const hashed_string& id, int32 /*argument*/ )
    {
        RaisingComponent* const pSubject = findSubject();
        return pSubject != nullptr && pSubject->perform( id ) == RaisingResult::Done; // 거절은 다시 만든 줄(칸 · 휴식)로 보인다
    }

    RaisingComponent* RaisingScreenComponent::findSubject() const
    {
        if ( _subject.empty() )
            return getOwner().getComponent<RaisingComponent>();
        const GameObjectManager* const pManager = findManager();
        const GameObject* const        pObject  = pManager != nullptr ? pManager->findGameObjectByName( _subject ) : nullptr;
        return pObject != nullptr ? pObject->getComponent<RaisingComponent>() : nullptr;
    }

    void RaisingScreenComponent::handleRow( int32 row )
    {
        (void)pickRow( row );
    }

    void RaisingScreenComponent::handleUsed( const GameObject& /*user*/ )
    {
        (void)openScreen(); // 이미 열렸으면 그대로다
    }
} // namespace sw
