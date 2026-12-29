/**
 * @file EstateKioskComponent.cpp
 * @brief 거점 경영 화면입니다. 농부 폰에 붙고, 누른 줄을 거점 디렉터(`EstateGameModeComponent`)의 명령으로 넘깁니다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"
#include "Game/Framework/Kits/Feature/World/Estate/Component/EstateGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LifeSkillComponent.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class EstateKioskComponent
     * @brief 거점 · 일꾼 · 창고 · 작업 · 대화를 줄 목록으로 보이고 고르게 합니다.
     */
    REFLECT( Category = "UI", DisplayName = "Estate Counter", Tooltip = "Opens the estate management screen of the farm" )
    class EstateKioskComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit EstateKioskComponent( GameObject& owner );
        ~EstateKioskComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 거점 화면을 엽니다. 이미 열렸거나 거점 디렉터가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool openEstate();
        /** @brief 화면의 줄 @p row 를 누릅니다(개발 명령 · 시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool pickEstateRow( int32 row );
        /** @brief 지금 줄 목록을 만듭니다. */
        void populateRows( vector<PanelRow>& outListRow );

        FUNCTION( Watch = "EstateScreen.Open", Tooltip = "Whether the estate screen of the target is open" )
        bool isScreenOpen() const { return _screen.find() != nullptr; }

        // 줄 명령이다. 줄(`PanelRow::_command`)이 함수 이름으로 부른다(`RowPanelScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더하고 줄이 그 이름을 싣는다.
        // @p id 는 거점 · 일꾼 · 물건 · 작업 · 사람 · 화제 id, @p argument 는 거점 · 고용 번호다. 규칙이 거절하면 false 다.
        FUNCTION( Category = "Estate Row", Tooltip = "Connect the node id" )
        bool connectNode( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Disconnect the node id" )
        bool disconnectNode( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Hire the worker id at the node of index argument" )
        bool hireWorker( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Feed the food id to the hired worker of index argument" )
        bool feedWorker( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Dismiss the worker id" )
        bool dismissWorker( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Sell one of the item id from the town of index argument" )
        bool sellGoods( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Take all of the item id from the town of index argument" )
        bool withdrawGoods( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Ship all of the item id between two towns (argument: from * 1000 + to)" )
        bool shipGoods( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Store the carried item id in the town of index argument" )
        bool depositGoods( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Run the job id" )
        bool runJob( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Start talking to the person id" )
        bool startTalk( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Estate Row", Tooltip = "Pick the topic id in the talk" )
        bool pickTopic( const hashed_string& id, int32 argument );

    private:
        EstateGameModeComponent* findDirector() const;

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "Input", DisplayName = "Open Button", Tooltip = "Pawn button that opens the screen (empty: none)" )
        hashed_string _openButton{};
        PROPERTY( Category = "Scene", DisplayName = "Game Mode", Tooltip = "Object with the EstateGameModeComponent" )
        GameObjectHandle _gameMode{};
        PROPERTY( NoSave )
        UIOwnedScreen _screen;
    };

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
        _screen.reset();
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
        UISubsystem* const pUI    = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        const bool         bReady = pUI != nullptr && findDirector() != nullptr;
        if ( bReady == false || isScreenOpen() )
            return false;
        _screen = RowPanelScreen::openOwned<&EstateKioskComponent::populateRows>( *pUI, _panelDocument.path(), *this );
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
        // `pCommand` 는 누르면 부를 줄 명령 함수 이름이고, 없으면 머리 줄이다.
        const auto addRow = [&outListRow]( const LocalizedMessage& label, const utf8* pCommand, const hashed_string& id, int32 argument )
        { outListRow.push_back( PanelRow{ label.str(), id, PanelRow::makeCommand( pCommand ), argument } ); };

        addRow( SW_LOCALIZED_MESSAGE( "Estate", "Header" ).addInteger( "used", state.computeUsedContribution( *pCatalog ) ).addInteger( "total", pCatalog->getRoot()._contribution ), nullptr, hashed_string{}, 0 );
        for ( int32 index = 0; index < static_cast<int32>( listNode.size() ); ++index )
        {
            const EstateNodeDef& node = listNode[static_cast<size_t>( index )];
            if ( node._town == node._id )
                continue;
            const bool       bConnected = state.isConnected( *pCatalog, node._id );
            LocalizedMessage link       = bConnected ? SW_LOCALIZED_MESSAGE( "Estate", "Disconnect" ) : SW_LOCALIZED_MESSAGE( "Estate", "Connect" );
            addRow( link.addText( "node", node._id.c_str() ).addInteger( "cost", node._cost ), bConnected ? SW_FUNCTION_NAME_TEXT( EstateKioskComponent, disconnectNode ) : SW_FUNCTION_NAME_TEXT( EstateKioskComponent, connectNode ), node._id, 0 );
            if ( bConnected == false || node._product.empty() )
                continue;
            for ( const EstateWorkerDef& worker : pCatalog->getWorkers() )
            {
                if ( VectorUtil::findBy<&EstateHiredWorker::_worker>( state._listHire, worker._id ) != nullptr )
                    continue;
                addRow( SW_LOCALIZED_MESSAGE( "Estate", "Hire" ).addText( "worker", worker._id.c_str() ).addInteger( "price", worker._hire ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, hireWorker ), worker._id, index );
            }
        }
        for ( const EstateHiredWorker& hired : state._listHire )
        {
            addRow( SW_LOCALIZED_MESSAGE( "Estate", "Worker" ).addText( "worker", hired._worker.c_str() ).addText( "node", hired._node.c_str() ).addInteger( "stamina", hired._stamina ), nullptr, hired._worker, 0 );
            for ( const EstateFoodDef& food : pCatalog->getFoods() )
            {
                addRow( SW_LOCALIZED_MESSAGE( "Estate", "Feed" ).addText( "food", food._item.c_str() ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, feedWorker ), food._item.key(), static_cast<int32>( &hired - state._listHire.data() ) );
            }
            addRow( SW_LOCALIZED_MESSAGE( "Estate", "Dismiss" ).addText( "worker", hired._worker.c_str() ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, dismissWorker ), hired._worker, 0 );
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
                addRow( SW_LOCALIZED_MESSAGE( "Estate", "Warehouse" ).addText( "town", town._id.c_str() ).addText( "item", stock._item.c_str() ).addInteger( "count", stock._count ), nullptr, stock._item, 0 );
                const int32 price = state.computePrice( *pCatalog, town._id, stock._item, pLifeSkill );
                if ( price > 0 )
                    addRow( SW_LOCALIZED_MESSAGE( "Estate", "Sell" ).addInteger( "price", price ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, sellGoods ), stock._item, index );
                addRow( SW_LOCALIZED_MESSAGE( "Estate", "TakeAll" ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, withdrawGoods ), stock._item, index );
                for ( int32 other = 0; other < static_cast<int32>( listNode.size() ); ++other )
                {
                    const EstateNodeDef& target = listNode[static_cast<size_t>( other )];
                    if ( other == index || target._town != target._id )
                        continue;
                    addRow( SW_LOCALIZED_MESSAGE( "Estate", "Ship" ).addText( "town", target._id.c_str() ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, shipGoods ), stock._item, index * EstateKioskComponentInternal::kTownStride + other );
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
        for ( const hashed_string& topic : state._listKnowledge )
        {
            addRow( SW_LOCALIZED_MESSAGE( "Estate", "Topic" ).addText( "topic", topic.c_str() ).addInteger( "turns", state._talkTurns ).addInteger( "interest", state._talkInterest ), SW_FUNCTION_NAME_TEXT( EstateKioskComponent, pickTopic ), topic, 0 );
        }
    }

    bool EstateKioskComponent::pickEstateRow( int32 row )
    {
        return RowPanelScreen::pressRow<&EstateKioskComponent::populateRows>( *this, row );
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
        if ( pDirector == nullptr || VectorUtil::isValidIndex( pDirector->getState()._listHire, argument ) == false )
            return false;
        const hashed_string worker = pDirector->getState()._listHire[static_cast<size_t>( argument )]._worker; // 먹이면 고용 목록이 바뀔 수 있어 사본을 넘긴다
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
} // namespace sw

#include "EstateKioskComponent.cpp.gen.inl"
