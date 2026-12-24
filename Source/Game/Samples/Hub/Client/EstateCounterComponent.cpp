#include "pch.h"

#include "Game/Samples/Hub/Client/EstateCounterComponent.h"

#include "Core/String/StringBuilder.h"

#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Feature/World/Estate/Component/EstateGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/LifeSkillComponent.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        /** @brief 줄을 누르면 하는 일입니다. 0 은 머리 줄입니다. */
        enum EstateRowVerb : int32
        {
            kRowConnect = 1,
            kRowDisconnect,
            kRowHire,
            kRowFeed,
            kRowDismiss,
            kRowSell,
            kRowWithdraw,
            kRowShip,
            kRowDeposit,
            kRowJob,
            kRowTalk,
            kRowTopic
        };

        /** @brief 출발 마을과 도착 마을 번호를 줄 인자 하나에 싣는 자리수입니다. */
        constexpr int32 kTownStride = 1000;
    } // namespace

    EstateCounterComponent::EstateCounterComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
        , _openIndex{}
    {
        setCanEverTick( true );
    }

    EstateCounterComponent::~EstateCounterComponent() = default;

    void EstateCounterComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _openButton.empty() == false )
            _openIndex = PawnComponent::findOwnerButton( *this, _openButton );
        setCanEverTick( _openIndex.has_value() );
    }

    void EstateCounterComponent::onEndPlay()
    {
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    void EstateCounterComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->wasButtonTriggered( _openIndex ) == false )
            return;
        // 화면을 여는 일은 병렬 틱 밖(틱 뒤)에서 한다.
        context.deferPostTickOnComponent( *this, []( EstateCounterComponent& component, GameObjectManager& )
        { (void)component.openEstate(); } );
    }

    bool EstateCounterComponent::openEstate()
    {
        UISubsystem* const pUI    = game::findSubsystem<UISubsystem>();
        const bool         bReady = pUI != nullptr && findDirector() != nullptr;
        if ( bReady == false || isScreenOpen() )
            return false;
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::RowSource source = SW_DELEGATE_METHOD( RowPanelScreen::RowSource, &EstateCounterComponent::buildRows, this );
        const RowPanelScreen::RowAction action = SW_DELEGATE_METHOD( RowPanelScreen::RowAction, &EstateCounterComponent::handleRow, this );

        _screen = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action ) );
        return _screen.isHeld();
    }

    void EstateCounterComponent::buildRows( vector<PanelRow>& outListRow )
    {
        outListRow.clear();
        const EstateGameModeComponent* const pDirector = findDirector();
        const EstateCatalog* const           pCatalog  = pDirector != nullptr ? pDirector->findCatalog() : nullptr;
        if ( pCatalog == nullptr )
            return;
        const EstateState&           state    = pDirector->getState();
        const vector<EstateNodeDef>& listNode = pCatalog->getNodes();

        StringBuilder<constant::buffer::kMax512> builder;
        const auto                               addRow = [&]( int32 verb, const hashed_string& id, int32 argument )
        {
            PanelRow row{ string( builder.view() ), id, verb };
            row._argument = argument;
            outListRow.push_back( std::move( row ) );
            builder.clear();
        };

        builder.appendFormat( "Estate   contribution %#/%#", state.computeUsedContribution( *pCatalog ), pCatalog->getRoot()._contribution );
        addRow( 0, hashed_string{}, 0 );
        for ( int32 index = 0; index < static_cast<int32>( listNode.size() ); ++index )
        {
            const EstateNodeDef& node = listNode[static_cast<size_t>( index )];
            if ( node._town == node._id )
                continue;
            const bool bConnected = state.isConnected( *pCatalog, node._id );
            builder.appendFormat( "%# %#   (cost %#)", bConnected ? "Disconnect" : "Connect", node._id.c_str(), node._cost );
            addRow( bConnected ? kRowDisconnect : kRowConnect, node._id, 0 );
            if ( bConnected == false || node._product.empty() )
                continue;
            for ( const EstateWorkerDef& worker : pCatalog->getWorkers() )
            {
                bool bHired = false;
                for ( const EstateHire& hired : state._listHire )
                {
                    bHired = bHired || hired._worker == worker._id;
                }
                if ( bHired )
                    continue;
                builder.appendFormat( "    Hire %# for %#G", worker._id.c_str(), worker._hire );
                addRow( kRowHire, worker._id, index );
            }
        }
        for ( const EstateHire& hired : state._listHire )
        {
            builder.appendFormat( "%# at %#   stamina %#", hired._worker.c_str(), hired._node.c_str(), hired._stamina );
            addRow( 0, hired._worker, 0 );
            for ( const EstateFoodDef& food : pCatalog->getFoods() )
            {
                builder.appendFormat( "    Feed %#", food._item.c_str() );
                addRow( kRowFeed, food._item.key(), static_cast<int32>( &hired - state._listHire.data() ) );
            }
            builder.appendFormat( "    Dismiss %#", hired._worker.c_str() );
            addRow( kRowDismiss, hired._worker, 0 );
        }

        const GameObjectManager* const  pManager    = findManager();
        const GameObject* const         pController = pManager != nullptr ? PawnComponent::findControllerObject( *pManager, getOwner() ) : nullptr;
        const InventoryComponent* const pBag        = pController != nullptr ? pController->getComponent<InventoryComponent>() : nullptr;
        const LifeSkillComponent* const pLifeSkill  = pController != nullptr ? pController->getComponent<LifeSkillComponent>() : nullptr;
        for ( int32 index = 0; index < static_cast<int32>( listNode.size() ); ++index )
        {
            const EstateNodeDef& town = listNode[static_cast<size_t>( index )];
            if ( town._town != town._id )
                continue;
            for ( const EstateStock& stock : state._listStock )
            {
                if ( stock._town != town._id || stock._count <= 0 )
                    continue;
                builder.appendFormat( "Warehouse %#   %# x%#", town._id.c_str(), stock._item.c_str(), stock._count );
                addRow( 0, stock._item, 0 );
                const int32 price = state.computePrice( *pCatalog, town._id, stock._item, pLifeSkill );
                if ( price > 0 )
                {
                    builder.appendFormat( "    Sell one for %#G", price );
                    addRow( kRowSell, stock._item, index );
                }
                builder.appendFormat( "    Take all" );
                addRow( kRowWithdraw, stock._item, index );
                for ( int32 other = 0; other < static_cast<int32>( listNode.size() ); ++other )
                {
                    const EstateNodeDef& target = listNode[static_cast<size_t>( other )];
                    if ( other == index || target._town != target._id )
                        continue;
                    builder.appendFormat( "    Ship all to %#", target._id.c_str() );
                    addRow( kRowShip, stock._item, index * kTownStride + other );
                }
            }
        }

        for ( int32 index = 0; index < static_cast<int32>( listNode.size() ); ++index )
        {
            const EstateNodeDef& town = listNode[static_cast<size_t>( index )];
            if ( town._town != town._id || pBag == nullptr )
                continue;
            for ( const EstateGoodDef& good : pCatalog->getGoods() )
            {
                const int32 held = pBag->countItem( good._item.key() );
                if ( held <= 0 )
                    continue;
                builder.appendFormat( "Store %# x%# in %#", good._item.c_str(), held, town._id.c_str() );
                addRow( kRowDeposit, good._item.key(), index );
            }
        }

        for ( const EstateJobDef& job : pCatalog->getJobs() )
        {
            builder.appendFormat( "Job %#   (energy %#)", job._params._id.c_str(), job._params._energy );
            addRow( kRowJob, job._params._id, 0 );
        }
        for ( const EstatePersonDef& person : pCatalog->getPeople() )
        {
            builder.appendFormat( "Talk to %#   affinity %#", person._id.c_str(), state.getAffinity( person._id ) );
            addRow( kRowTalk, person._id, 0 );
        }
        if ( state._talkTurns <= 0 )
            return;
        for ( const hashed_string& topic : state._listKnowledge )
        {
            builder.appendFormat( "    Topic %#   (%# left, interest %#)", topic.c_str(), state._talkTurns, state._talkInterest );
            addRow( kRowTopic, topic, 0 );
        }
    }

    bool EstateCounterComponent::pickEstateRow( int32 row )
    {
        EstateGameModeComponent* const pDirector = findDirector();
        vector<PanelRow>               listRow;
        buildRows( listRow );
        const bool bInRange = 0 <= row && row < static_cast<int32>( listRow.size() );
        if ( pDirector == nullptr || bInRange == false )
            return false;
        const PanelRow&              panelRow = listRow[static_cast<size_t>( row )];
        const EstateCatalog&         catalog  = *pDirector->findCatalog(); // 줄이 있으면 카탈로그가 있다
        const EstateState&           state    = pDirector->getState();
        const vector<EstateNodeDef>& listNode = catalog.getNodes();
        const auto                   nodeAt   = [&listNode]( int32 index ) -> const hashed_string&
        { return listNode[static_cast<size_t>( index )]._id; };

        switch ( panelRow._verb )
        {
            case kRowConnect:
            {
                return pDirector->connectNode( panelRow._id );
            }
            case kRowDisconnect:
            {
                return pDirector->disconnectNode( panelRow._id );
            }
            case kRowHire:
            {
                return pDirector->hireWorker( panelRow._id, nodeAt( panelRow._argument ) );
            }
            case kRowFeed:
            {
                return pDirector->feedWorker( state._listHire[static_cast<size_t>( panelRow._argument )]._worker, panelRow._id );
            }
            case kRowDismiss:
            {
                return pDirector->dismissWorker( panelRow._id );
            }
            case kRowSell:
            {
                return pDirector->sellGoods( nodeAt( panelRow._argument ), panelRow._id, 1 );
            }
            case kRowWithdraw:
            {
                return pDirector->withdrawGoods( nodeAt( panelRow._argument ), panelRow._id, state.getStock( nodeAt( panelRow._argument ), panelRow._id ) );
            }
            case kRowShip:
            {
                const hashed_string& from = nodeAt( panelRow._argument / kTownStride );
                return pDirector->shipGoods( from, nodeAt( panelRow._argument % kTownStride ), panelRow._id, state.getStock( from, panelRow._id ) );
            }
            case kRowDeposit:
            {
                const GameObjectManager* const  pManager    = findManager();
                const GameObject* const         pController = pManager != nullptr ? PawnComponent::findControllerObject( *pManager, getOwner() ) : nullptr;
                const InventoryComponent* const pBag        = pController != nullptr ? pController->getComponent<InventoryComponent>() : nullptr;
                return pBag != nullptr && pDirector->depositGoods( nodeAt( panelRow._argument ), panelRow._id, pBag->countItem( panelRow._id ) );
            }
            case kRowJob:
            {
                return pDirector->runJob( panelRow._id );
            }
            case kRowTalk:
            {
                return pDirector->startTalk( panelRow._id );
            }
            case kRowTopic:
            {
                return pDirector->pickTopic( panelRow._id );
            }
            default:
            {
                return false;
            }
        }
    }

    EstateGameModeComponent* EstateCounterComponent::findDirector() const
    {
        const GameObjectManager* const pManager = findManager();
        const GameObject* const        pObject  = pManager != nullptr ? pManager->resolveGameObject( _gameMode ) : nullptr;
        return pObject != nullptr ? pObject->getComponent<EstateGameModeComponent>() : nullptr;
    }

    void EstateCounterComponent::handleRow( int32 row )
    {
        (void)pickEstateRow( row ); // 거절 까닭은 디렉터가 남긴다
    }
} // namespace sw
