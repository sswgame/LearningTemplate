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

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        struct EstateKioskComponentInternal
        {
            /** @brief 출발 마을과 도착 마을 번호를 줄 인자 하나에 싣는 자리수입니다. */
            static constexpr int32 kTownStride = 1000;

            /** @brief 가방 @p pBag 에서 창고에 맡길 수 있는 @p item 의 수입니다(가방이 없거나 열리기 전이면 0). 줄에 보이는 수와 줄을 눌러 맡기는 수가 이 값 하나다. */
            static int32 countPlain( const InventoryComponent* pBag, const hashed_string& item )
            {
                return pBag != nullptr && pBag->isOpen() ? EstateState::countPlain( pBag->requireInventory(), item ) : 0;
            }

            /** @brief 카탈로그의 @p index 번째 거점 id 입니다. 없는 자리면 빈 이름입니다(디렉터가 모르는 거점으로 거절한다). */
            static hashed_string findNode( const EstateGameModeComponent& director, int32 index )
            {
                const EstateCatalog* const pCatalog = director.findCatalog();
                const bool                 bNode    = pCatalog != nullptr && VectorUtil::isValidIndex( pCatalog->getNodes(), index );
                return bNode ? pCatalog->getNodes()[static_cast<size_t>( index )]._id : hashed_string{};
            }
        };
    } // namespace

    EstateKioskComponent::EstateKioskComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
    {
        setCanEverTick( true );
    }

    EstateKioskComponent::~EstateKioskComponent() = default;

    void EstateKioskComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        setCanEverTick( PawnComponent::findOwnerButton( *this, _openButton ).has_value() );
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
        if ( pPawn == nullptr || pPawn->wasNamedButtonTriggered( _openButton ) == false )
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

    void EstateKioskComponent::populateRows( vector<PanelRow>& outRows )
    {
        outRows.clear();
        const EstateGameModeComponent* const pDirector = findDirector();
        const EstateCatalog* const           pCatalog  = pDirector != nullptr ? pDirector->findCatalog() : nullptr;
        if ( pCatalog == nullptr )
            return;
        const EstateState&           state = pDirector->getState();
        const vector<EstateNodeDef>& nodes = pCatalog->getNodes();

        // 글은 현지화 메시지로 넣고 글 위젯이 그릴 때 푼다. 거점 · 일꾼 · 물품은 데이터의 id 그대로다.
        // `pCommand` 는 누르면 부를 줄 명령 함수 이름이고, 없으면 머리 줄이다.
        const auto addRow = [&outRows]( const LocalizedMessage& label, const utf8* pCommand, const hashed_string& id, int32 argument )
        { outRows.push_back( PanelRow{ label.str(), id, PanelRow::makeCommand( pCommand ), argument } ); };

        addRow( SW_LOCALIZED_MESSAGE( "Estate", "Header" ).addInteger( "used", state.computeUsedContribution( *pCatalog ) ).addInteger( "total", pCatalog->getRoot()._contribution ), nullptr, hashed_string{}, 0 );
        for ( int32 index = 0; index < static_cast<int32>( nodes.size() ); ++index )
        {
            const EstateNodeDef& node = nodes[static_cast<size_t>( index )];
            if ( node._town == node._id )
                continue;
            const bool       bConnected = state.isConnected( *pCatalog, node._id );
            LocalizedMessage link       = bConnected ? SW_LOCALIZED_MESSAGE( "Estate", "Disconnect" ) : SW_LOCALIZED_MESSAGE( "Estate", "Connect" );
            addRow( link.addText( "node", node._id.c_str() ).addInteger( "cost", node._cost ), bConnected ? SW_FUNCTION_NAME_TEXT( EstateKioskComponent, disconnectNode ) : SW_FUNCTION_NAME_TEXT( EstateKioskComponent, connectNode ), node._id, 0 );
            if ( bConnected == false || node._product.empty() )
                continue;
            for ( const EstateWorkerDef& worker : pCatalog->getWorkers() )
            {
                if ( VectorUtil::findBy<&EstateHiredWorker::_worker>( state._hires, worker._id ) != nullptr )
                    continue;
                addRow( SW_LOCALIZED_MESSAGE( "Estate", "Hire" ).addText( "worker", worker._id.c_str() ).addInteger( "price", worker._hire ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, hireWorker ), worker._id, index );
            }
        }
        for ( const EstateHiredWorker& hired : state._hires )
        {
            addRow( SW_LOCALIZED_MESSAGE( "Estate", "Worker" ).addText( "worker", hired._worker.c_str() ).addText( "node", hired._node.c_str() ).addInteger( "stamina", hired._stamina ), nullptr, hired._worker, 0 );
            for ( const EstateFoodDef& food : pCatalog->getFoods() )
            {
                addRow( SW_LOCALIZED_MESSAGE( "Estate", "Feed" ).addText( "food", food._item.c_str() ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, feedWorker ), food._item.key(), static_cast<int32>( &hired - state._hires.data() ) );
            }
            addRow( SW_LOCALIZED_MESSAGE( "Estate", "Dismiss" ).addText( "worker", hired._worker.c_str() ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, dismissWorker ), hired._worker, 0 );
        }

        const GameObjectManager* const  pManager    = findManager();
        const GameObject* const         pController = pManager != nullptr ? PawnComponent::findControllerObject( *pManager, getOwner() ) : nullptr;
        const InventoryComponent* const pBag        = InventoryComponent::findForUser( getOwner() );
        const LifeSkillComponent* const pLifeSkill  = pController != nullptr ? pController->getComponent<LifeSkillComponent>() : nullptr;
        for ( int32 index = 0; index < static_cast<int32>( nodes.size() ); ++index )
        {
            const EstateNodeDef& town = nodes[static_cast<size_t>( index )];
            if ( town._town != town._id )
                continue;
            for ( const EstateStock& stock : state._stocks )
            {
                if ( stock._town != town._id || stock._count <= 0 )
                    continue;
                addRow( SW_LOCALIZED_MESSAGE( "Estate", "Warehouse" ).addText( "town", town._id.c_str() ).addText( "item", stock._item.c_str() ).addInteger( "count", stock._count ), nullptr, stock._item, 0 );
                const int32 price = state.computePrice( *pCatalog, town._id, stock._item, pLifeSkill );
                if ( price > 0 )
                    addRow( SW_LOCALIZED_MESSAGE( "Estate", "Sell" ).addInteger( "price", price ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, sellGoods ), stock._item, index );
                addRow( SW_LOCALIZED_MESSAGE( "Estate", "TakeAll" ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, withdrawGoods ), stock._item, index );
                for ( int32 other = 0; other < static_cast<int32>( nodes.size() ); ++other )
                {
                    const EstateNodeDef& target = nodes[static_cast<size_t>( other )];
                    if ( other == index || target._town != target._id )
                        continue;
                    addRow( SW_LOCALIZED_MESSAGE( "Estate", "Ship" ).addText( "town", target._id.c_str() ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, shipGoods ), stock._item, index * EstateKioskComponentInternal::kTownStride + other );
                }
            }
        }

        for ( int32 index = 0; index < static_cast<int32>( nodes.size() ); ++index )
        {
            const EstateNodeDef& town = nodes[static_cast<size_t>( index )];
            if ( town._town != town._id )
                continue;
            for ( const EstateGoodDef& good : pCatalog->getGoods() )
            {
                const int32 held = EstateKioskComponentInternal::countPlain( pBag, good._item.key() ); // 창고가 받는 보통 묶음만 — 품질 묶음은 줄에 세지 않는다
                if ( held <= 0 )
                    continue;
                addRow( SW_LOCALIZED_MESSAGE( "Estate", "Store" ).addText( "item", good._item.c_str() ).addInteger( "count", held ).addText( "town", town._id.c_str() ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, depositGoods ), good._item.key(), index );
            }
        }

        for ( const EstateJobDef& job : pCatalog->getJobs() )
        {
            addRow( SW_LOCALIZED_MESSAGE( "Estate", "Job" ).addText( "job", job._params._id.c_str() ).addInteger( "energy", job._params._energy ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, runJob ), job._params._id, 0 );
        }
        for ( const EstatePersonDef& person : pCatalog->getPeople() )
        {
            addRow( SW_LOCALIZED_MESSAGE( "Estate", "Talk" ).addText( "person", person._id.c_str() ).addInteger( "affinity", state.getAffinity( person._id ) ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, startTalk ), person._id, 0 );
        }
        if ( state._talkTurns <= 0 )
            return;
        for ( const hashed_string& topic : state._knowledges )
        {
            addRow( SW_LOCALIZED_MESSAGE( "Estate", "Topic" ).addText( "topic", topic.c_str() ).addInteger( "turns", state._talkTurns ).addInteger( "interest", state._talkInterest ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, pickTopic ), topic, 0 );
        }
    }

    bool EstateKioskComponent::pickEstateRow( int32 row )
    {
        vector<PanelRow> rows;
        populateRows( rows );
        return RowPanelScreen::pressRow( *this, rows, row );
    }

    bool EstateKioskComponent::connectNode( const hashed_string& id, int32 /*argument*/ )
    {
        EstateGameModeComponent* const pDirector = findDirector();
        return pDirector != nullptr && pDirector->connectNode( id );
    }

    bool EstateKioskComponent::disconnectNode( const hashed_string& id, int32 /*argument*/ )
    {
        EstateGameModeComponent* const pDirector = findDirector();
        return pDirector != nullptr && pDirector->disconnectNode( id );
    }

    bool EstateKioskComponent::hireWorker( const hashed_string& id, int32 argument )
    {
        EstateGameModeComponent* const pDirector = findDirector();
        return pDirector != nullptr && pDirector->hireWorker( id, EstateKioskComponentInternal::findNode( *pDirector, argument ) );
    }

    bool EstateKioskComponent::feedWorker( const hashed_string& id, int32 argument )
    {
        EstateGameModeComponent* const pDirector = findDirector();
        if ( pDirector == nullptr || VectorUtil::isValidIndex( pDirector->getState()._hires, argument ) == false )
            return false;
        const hashed_string worker = pDirector->getState()._hires[static_cast<size_t>( argument )]._worker; // 먹이면 고용 목록이 바뀔 수 있어 사본을 넘긴다
        return pDirector->feedWorker( worker, id );
    }

    bool EstateKioskComponent::dismissWorker( const hashed_string& id, int32 /*argument*/ )
    {
        EstateGameModeComponent* const pDirector = findDirector();
        return pDirector != nullptr && pDirector->dismissWorker( id );
    }

    bool EstateKioskComponent::sellGoods( const hashed_string& id, int32 argument )
    {
        EstateGameModeComponent* const pDirector = findDirector();
        return pDirector != nullptr && pDirector->sellGoods( EstateKioskComponentInternal::findNode( *pDirector, argument ), id, 1 );
    }

    bool EstateKioskComponent::withdrawGoods( const hashed_string& id, int32 argument )
    {
        EstateGameModeComponent* const pDirector = findDirector();
        if ( pDirector == nullptr )
            return false;
        const hashed_string town = EstateKioskComponentInternal::findNode( *pDirector, argument );
        return pDirector->withdrawGoods( town, id, pDirector->getState().getStock( town, id ) );
    }

    bool EstateKioskComponent::shipGoods( const hashed_string& id, int32 argument )
    {
        EstateGameModeComponent* const pDirector = findDirector();
        if ( pDirector == nullptr )
            return false;
        const hashed_string from = EstateKioskComponentInternal::findNode( *pDirector, argument / EstateKioskComponentInternal::kTownStride );
        const hashed_string to   = EstateKioskComponentInternal::findNode( *pDirector, argument % EstateKioskComponentInternal::kTownStride );
        return pDirector->shipGoods( from, to, id, pDirector->getState().getStock( from, id ) );
    }

    bool EstateKioskComponent::depositGoods( const hashed_string& id, int32 argument )
    {
        EstateGameModeComponent* const pDirector = findDirector();
        const int32                    held      = EstateKioskComponentInternal::countPlain( InventoryComponent::findForUser( getOwner() ), id );
        return pDirector != nullptr && pDirector->depositGoods( EstateKioskComponentInternal::findNode( *pDirector, argument ), id, held );
    }

    bool EstateKioskComponent::runJob( const hashed_string& id, int32 /*argument*/ )
    {
        EstateGameModeComponent* const pDirector = findDirector();
        return pDirector != nullptr && pDirector->runJob( id );
    }

    bool EstateKioskComponent::startTalk( const hashed_string& id, int32 /*argument*/ )
    {
        EstateGameModeComponent* const pDirector = findDirector();
        return pDirector != nullptr && pDirector->startTalk( id );
    }

    bool EstateKioskComponent::pickTopic( const hashed_string& id, int32 /*argument*/ )
    {
        EstateGameModeComponent* const pDirector = findDirector();
        return pDirector != nullptr && pDirector->pickTopic( id );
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
