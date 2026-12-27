#include "pch.h"

#include "Game/Framework/Client/Progression/TrainingPanelComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/TrainingComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    TrainingPanelComponent::TrainingPanelComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
    {
        setCanEverTick( false );
    }

    TrainingPanelComponent::~TrainingPanelComponent() = default;

    void TrainingPanelComponent::onEndPlay()
    {
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    bool TrainingPanelComponent::openTraining()
    {
        UISubsystem* const pUI      = game::findSubsystem<UISubsystem>();
        const bool         bCanOpen = pUI != nullptr && getOwner().getComponent<TrainingComponent>() != nullptr;
        if ( bCanOpen == false || isScreenOpen() )
            return false;
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::FillRowsDelegate   source = SW_DELEGATE_METHOD( RowPanelScreen::FillRowsDelegate, &TrainingPanelComponent::populateRows, this );
        const RowPanelScreen::RowClickedDelegate action = SW_DELEGATE_METHOD( RowPanelScreen::RowClickedDelegate, &TrainingPanelComponent::handleRow, this );

        _screen = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action ) );
        return _screen.isHeld();
    }

    void TrainingPanelComponent::populateRows( vector<PanelRow>& outListRow )
    {
        outListRow.clear();
        TrainingComponent* const pTraining = getOwner().getComponent<TrainingComponent>();
        if ( pTraining == nullptr )
            return;

        // 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다. 수련 과정은 데이터의 id 그대로다.
        vector<string> listStatus;
        listStatus.push_back( SW_LOCALIZED_MESSAGE( "Training", "Status" ).addInteger( "rank", pTraining->getRank() ).addInteger( "fatigue", pTraining->getFatigue() ).addInteger( "max", TrainingComponent::kMaxFatigue ).str() );
        if ( pTraining->isTraining() )
        {
            listStatus.push_back( SW_LOCALIZED_MESSAGE( "Training", "Active" )
                                      .addText( "drill", pTraining->getActiveDrill().c_str() )
                                      .addInteger( "seconds", static_cast<int32>( MathUtil::ceil( pTraining->computeRemainingSeconds() ) ) )
                                      .str() );
        }
        if ( pTraining->getOfflineCompletedCount() > 0 )
            listStatus.push_back( SW_LOCALIZED_MESSAGE( "Training", "Offline" ).addInteger( "count", pTraining->getOfflineCompletedCount() ).str() );
        outListRow.push_back( PanelRow{ LocalizedMessage::join( "   ", listStatus ) } );

        const GameObjectManager* const pManager = findManager();
        for ( const TrainingDrillDef& drill : pTraining->getDrills() )
        {
            const TrainingResult result = pTraining->evaluateStart( drill._id );
            LocalizedMessage     label  = result == TrainingResult::Started ? SW_LOCALIZED_MESSAGE( "Training", "Drill" ) : SW_LOCALIZED_MESSAGE( "Training", "DrillRefused" );
            label.addText( "drill", drill._id.c_str() ).addInteger( "cost", drill._cost ).addInteger( "fatigue", drill._fatigue ).addInteger( "seconds", static_cast<int32>( drill._duration.toSecondsFloat32() ) );
            if ( result != TrainingResult::Started )
                label.addKey( "reason", LocalizedText::makeEnumKey( result ) );
            outListRow.push_back( PanelRow{ label.str(), drill._id, hashed_string( "startDrill" ), 0, result == TrainingResult::Started } );

            const GameObject* const             pDummyObject = pManager != nullptr && drill._trialDummy.empty() == false ? pManager->findGameObjectByName( drill._trialDummy ) : nullptr;
            const TrainingDummyComponent* const pDummy       = pDummyObject != nullptr ? pDummyObject->getComponent<TrainingDummyComponent>() : nullptr;
            if ( pDummy == nullptr )
                continue;
            // 콤보 연습 기록(격투 게임 훈련 모드의 표시)
            outListRow.push_back( PanelRow{ SW_LOCALIZED_MESSAGE( "Training", "Record" )
                                                .addInteger( "hits", pDummy->getHitCount() )
                                                .addInteger( "combo", pDummy->getBestCombo() )
                                                .addInteger( "damage", static_cast<int32>( pDummy->getTotalDamage() ) )
                                                .addInteger( "dps", static_cast<int32>( pDummy->computeDamagePerSecond() ) )
                                                .str() } );
        }
        outListRow.push_back( PanelRow{ string( pTraining->isDrillRepeating() ? SW_LOCKEYREF( "Training", "RepeatOn" ) : SW_LOCKEYREF( "Training", "RepeatOff" ) ), hashed_string{}, hashed_string( "toggleRepeat" ) } );
        outListRow.push_back( PanelRow{ string( SW_LOCKEYREF( "Training", "Cancel" ) ), hashed_string{}, hashed_string( "cancelDrill" ), 0, pTraining->isTraining() } );
    }

    bool TrainingPanelComponent::pickTrainingRow( int32 row )
    {
        TrainingComponent* const pTraining = getOwner().getComponent<TrainingComponent>();
        vector<PanelRow>         listRow;
        populateRows( listRow );
        const bool bInRange = 0 <= row && row < static_cast<int32>( listRow.size() );
        if ( pTraining == nullptr || bInRange == false )
            return false;
        const PanelRow& panelRow = listRow[static_cast<size_t>( row )];
        if ( panelRow._bEnabled == false )
            return false;
        return panelRow._command.empty() == false && RowPanelScreen::runCommand( *this, panelRow._command, panelRow._id, panelRow._argument );
    }

    bool TrainingPanelComponent::startDrill( const hashed_string& id, int32 /*argument*/ )
    {
        TrainingComponent* const pTraining = getOwner().getComponent<TrainingComponent>();
        return pTraining != nullptr && pTraining->start( id ) == TrainingResult::Started;
    }

    bool TrainingPanelComponent::toggleRepeat( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        TrainingComponent* const pTraining = getOwner().getComponent<TrainingComponent>();
        if ( pTraining == nullptr )
            return false;
        pTraining->setDrillRepeat( pTraining->isDrillRepeating() == false );
        return true;
    }

    bool TrainingPanelComponent::cancelDrill( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        TrainingComponent* const pTraining = getOwner().getComponent<TrainingComponent>();
        return pTraining != nullptr && pTraining->cancel();
    }

    void TrainingPanelComponent::handleRow( int32 row )
    {
        (void)pickTrainingRow( row ); // 거절된 까닭은 다시 만든 줄이 보여 준다
    }
} // namespace sw
