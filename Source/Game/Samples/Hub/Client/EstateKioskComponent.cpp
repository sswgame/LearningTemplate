#include "pch.h"

#include "Game/Samples/Hub/Client/EstateKioskComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Text/Localization/LocalizedText.h"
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
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LifeSkillComponent.h"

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

        /** @brief 가방 @p pBag 에서 창고에 맡길 수 있는 @p item 의 수입니다(가방이 없거나 열리기 전이면 0). 줄에 보이는 수와 줄을 눌러 맡기는 수가 이 값 하나다. */
        int32 countPlain( const InventoryComponent* pBag, const hashed_string& item )
        {
            return pBag != nullptr && pBag->isOpen() ? EstateState::countPlain( pBag->requireInventory(), item ) : 0;
        }
    } // namespace

    EstateKioskComponent::EstateKioskComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
        , _openIndex{}
    {
        setCanEverTick( true );
    }

    EstateKioskComponent::~EstateKioskComponent() = default;

    void EstateKioskComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _openButton.empty() == false )
            _openIndex = PawnComponent::findOwnerButton( *this, _openButton );
        setCanEverTick( _openIndex.has_value() );
    }

    void EstateKioskComponent::onEndPlay()
    {
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    void EstateKioskComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->wasButtonTriggered( _openIndex ) == false )
            return;
        // 화면을 여는 일은 병렬 틱 밖(틱 뒤)에서 한다.
        context.deferPostTickOnComponent( *this, []( EstateKioskComponent& component, GameObjectManager& )
        { (void)component.openEstate(); } );
    }

    bool EstateKioskComponent::openEstate()
    {
        UISubsystem* const pUI    = game::findSubsystem<UISubsystem>();
        const bool         bReady = pUI != nullptr && findDirector() != nullptr;
        if ( bReady == false || isScreenOpen() )
            return false;
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::FillRowsDelegate   source = SW_DELEGATE_METHOD( RowPanelScreen::FillRowsDelegate, &EstateKioskComponent::populateRows, this );
        const RowPanelScreen::RowClickedDelegate action = SW_DELEGATE_METHOD( RowPanelScreen::RowClickedDelegate, &EstateKioskComponent::handleRow, this );

        _screen = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action ) );
        return _screen.isHeld();
    }

    void EstateKioskComponent::populateRows( vector<PanelRow>& outListRow )
    {
        outListRow.clear();
        const EstateGameModeComponent* const pDirector = findDirector();
        const EstateCatalog* const           pCatalog  = pDirector != nullptr ? pDirector->findCatalog() : nullptr;
        if ( pCatalog == nullptr )
            return;
        const EstateState&           state    = pDirector->getState();
        const vector<EstateNodeDef>& listNode = pCatalog->getNodes();

        // 글은 현지화 메시지로 넣고 글 위젯이 그릴 때 푼다. 거점 · 일꾼 · 물품은 데이터의 id 그대로다.
        const auto addRow = [&outListRow]( const LocalizedMessage& label, int32 verb, const hashed_string& id, int32 argument )
        {
            PanelRow row{ label.str(), id, verb };
            row._argument = argument;
            outListRow.push_back( std::move( row ) );
        };

        addRow( SW_LOCALIZED_MESSAGE( "Estate", "Header" ).addInteger( "used", state.computeUsedContribution( *pCatalog ) ).addInteger( "total", pCatalog->getRoot()._contribution ), 0, hashed_string{}, 0 );
        for ( int32 index = 0; index < static_cast<int32>( listNode.size() ); ++index )
        {
            const EstateNodeDef& node = listNode[static_cast<size_t>( index )];
            if ( node._town == node._id )
                continue;
            const bool       bConnected = state.isConnected( *pCatalog, node._id );
            LocalizedMessage link       = bConnected ? SW_LOCALIZED_MESSAGE( "Estate", "Disconnect" ) : SW_LOCALIZED_MESSAGE( "Estate", "Connect" );
            addRow( link.addText( "node", node._id.c_str() ).addInteger( "cost", node._cost ), bConnected ? kRowDisconnect : kRowConnect, node._id, 0 );
            if ( bConnected == false || node._product.empty() )
                continue;
            for ( const EstateWorkerDef& worker : pCatalog->getWorkers() )
            {
                if ( VectorUtil::findBy<&EstateHiredWorker::_worker>( state._listHire, worker._id ) != nullptr )
                    continue;
                addRow( SW_LOCALIZED_MESSAGE( "Estate", "Hire" ).addText( "worker", worker._id.c_str() ).addInteger( "price", worker._hire ), kRowHire, worker._id, index );
            }
        }
        for ( const EstateHiredWorker& hired : state._listHire )
        {
            addRow( SW_LOCALIZED_MESSAGE( "Estate", "Worker" ).addText( "worker", hired._worker.c_str() ).addText( "node", hired._node.c_str() ).addInteger( "stamina", hired._stamina ), 0, hired._worker, 0 );
            for ( const EstateFoodDef& food : pCatalog->getFoods() )
            {
                addRow( SW_LOCALIZED_MESSAGE( "Estate", "Feed" ).addText( "food", food._item.c_str() ), kRowFeed, food._item.key(), static_cast<int32>( &hired - state._listHire.data() ) );
            }
            addRow( SW_LOCALIZED_MESSAGE( "Estate", "Dismiss" ).addText( "worker", hired._worker.c_str() ), kRowDismiss, hired._worker, 0 );
        }

        const GameObjectManager* const  pManager    = findManager();
        const GameObject* const         pController = pManager != nullptr ? PawnComponent::findControllerObject( *pManager, getOwner() ) : nullptr;
        const InventoryComponent* const pBag        = InventoryComponent::findForUser( getOwner() );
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
                addRow( SW_LOCALIZED_MESSAGE( "Estate", "Warehouse" ).addText( "town", town._id.c_str() ).addText( "item", stock._item.c_str() ).addInteger( "count", stock._count ), 0, stock._item, 0 );
                const int32 price = state.computePrice( *pCatalog, town._id, stock._item, pLifeSkill );
                if ( price > 0 )
                    addRow( SW_LOCALIZED_MESSAGE( "Estate", "Sell" ).addInteger( "price", price ), kRowSell, stock._item, index );
                addRow( SW_LOCALIZED_MESSAGE( "Estate", "TakeAll" ), kRowWithdraw, stock._item, index );
                for ( int32 other = 0; other < static_cast<int32>( listNode.size() ); ++other )
                {
                    const EstateNodeDef& target = listNode[static_cast<size_t>( other )];
                    if ( other == index || target._town != target._id )
                        continue;
                    addRow( SW_LOCALIZED_MESSAGE( "Estate", "Ship" ).addText( "town", target._id.c_str() ), kRowShip, stock._item, index * kTownStride + other );
                }
            }
        }

        for ( int32 index = 0; index < static_cast<int32>( listNode.size() ); ++index )
        {
            const EstateNodeDef& town = listNode[static_cast<size_t>( index )];
            if ( town._town != town._id )
                continue;
            for ( const EstateGoodDef& good : pCatalog->getGoods() )
            {
                const int32 held = countPlain( pBag, good._item.key() ); // 창고가 받는 보통 묶음만 — 품질 묶음은 줄에 세지 않는다
                if ( held <= 0 )
                    continue;
                addRow( SW_LOCALIZED_MESSAGE( "Estate", "Store" ).addText( "item", good._item.c_str() ).addInteger( "count", held ).addText( "town", town._id.c_str() ), kRowDeposit, good._item.key(), index );
            }
        }

        for ( const EstateJobDef& job : pCatalog->getJobs() )
        {
            addRow( SW_LOCALIZED_MESSAGE( "Estate", "Job" ).addText( "job", job._params._id.c_str() ).addInteger( "energy", job._params._energy ), kRowJob, job._params._id, 0 );
        }
        for ( const EstatePersonDef& person : pCatalog->getPeople() )
        {
            addRow( SW_LOCALIZED_MESSAGE( "Estate", "Talk" ).addText( "person", person._id.c_str() ).addInteger( "affinity", state.getAffinity( person._id ) ), kRowTalk, person._id, 0 );
        }
        if ( state._talkTurns <= 0 )
            return;
        for ( const hashed_string& topic : state._listKnowledge )
        {
            addRow( SW_LOCALIZED_MESSAGE( "Estate", "Topic" ).addText( "topic", topic.c_str() ).addInteger( "turns", state._talkTurns ).addInteger( "interest", state._talkInterest ), kRowTopic, topic, 0 );
        }
    }

    bool EstateKioskComponent::pickEstateRow( int32 row )
    {
        EstateGameModeComponent* const pDirector = findDirector();
        vector<PanelRow>               listRow;
        populateRows( listRow );
        const bool bInRange = 0 <= row && row < static_cast<int32>( listRow.size() );
        if ( pDirector == nullptr || bInRange == false )
            return false;
        const PanelRow&              panelRow = listRow[static_cast<size_t>( row )];
        const EstateCatalog&         catalog  = *pDirector->findCatalog(); // 줄이 있으면 카탈로그가 있다
        const EstateState&           state    = pDirector->getState();
        const vector<EstateNodeDef>& listNode = catalog.getNodes();
        const auto                   nodeAt   = [&listNode]( int32 index ) -> const hashed_string&
        { return listNode[static_cast<size_t>( index )]._id; };

        switch ( panelRow._command )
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
                return pDirector->depositGoods( nodeAt( panelRow._argument ), panelRow._id, countPlain( InventoryComponent::findForUser( getOwner() ), panelRow._id ) );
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

    EstateGameModeComponent* EstateKioskComponent::findDirector() const
    {
        const GameObjectManager* const pManager = findManager();
        const GameObject* const        pObject  = pManager != nullptr ? pManager->resolveGameObject( _gameMode ) : nullptr;
        return pObject != nullptr ? pObject->getComponent<EstateGameModeComponent>() : nullptr;
    }

    void EstateKioskComponent::handleRow( int32 row )
    {
        (void)pickEstateRow( row ); // 거절 까닭은 디렉터가 남긴다
    }
} // namespace sw
