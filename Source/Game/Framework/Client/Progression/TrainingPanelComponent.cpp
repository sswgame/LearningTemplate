#include "pch.h"

#include "Game/Framework/Client/Progression/TrainingPanelComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/TrainingComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeFqn.h"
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

        StringBuilder<constant::buffer::kMax256> builder;
        builder.appendFormat( "rank %#   fatigue %#/%#", pTraining->getRank(), pTraining->getFatigue(), TrainingComponent::kMaxFatigue );
        if ( pTraining->isTraining() )
            builder.appendFormat( "   training %# (%#s left)", pTraining->getActiveDrill().c_str(), static_cast<int32>( MathUtil::ceil( pTraining->computeRemainingSeconds() ) ) );
        if ( pTraining->getOfflineCompletedCount() > 0 )
            builder.appendFormat( "   %# drills done while away", pTraining->getOfflineCompletedCount() );
        outListRow.push_back( PanelRow{ string( builder.view() ) } );

        const GameObjectManager* const pManager = findManager();
        for ( const TrainingDrillDef& drill : pTraining->getDrills() )
        {
            const TrainingResult result = pTraining->evaluateStart( drill._id );
            builder.clear();
            builder.appendFormat( "%#   cost %#   fatigue %#   %#s", drill._id.c_str(), drill._cost, drill._fatigue, static_cast<int32>( drill._duration.toSecondsFloat32() ) );
            if ( result != TrainingResult::Started )
                builder.appendFormat( "   [%#]", getEnumName( result ) );
            outListRow.push_back( PanelRow{ string( builder.view() ), drill._id, hashed_string( "startDrill" ), 0, result == TrainingResult::Started } );

            const GameObject* const             pDummyObject = pManager != nullptr && drill._trialDummy.empty() == false ? pManager->findGameObjectByName( drill._trialDummy ) : nullptr;
            const TrainingDummyComponent* const pDummy       = pDummyObject != nullptr ? pDummyObject->getComponent<TrainingDummyComponent>() : nullptr;
            if ( pDummy == nullptr )
                continue;
            // 콤보 연습 기록(격투 게임 훈련 모드의 표시)
            builder.clear();
            builder.appendFormat( "    hits %#   best combo %#   damage %#   dps %#", pDummy->getHitCount(), pDummy->getBestCombo(), static_cast<int32>( pDummy->getTotalDamage() ),
                                  static_cast<int32>( pDummy->computeDamagePerSecond() ) );
            outListRow.push_back( PanelRow{ string( builder.view() ) } );
        }
        builder.clear();
        builder.appendFormat( "Repeat (idle training): %#", pTraining->isDrillRepeating() ? "on" : "off" );
        outListRow.push_back( PanelRow{ string( builder.view() ), hashed_string{}, hashed_string( "toggleRepeat" ) } );
        outListRow.push_back( PanelRow{ string( "Cancel drill" ), hashed_string{}, hashed_string( "cancelDrill" ), 0, pTraining->isTraining() } );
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
