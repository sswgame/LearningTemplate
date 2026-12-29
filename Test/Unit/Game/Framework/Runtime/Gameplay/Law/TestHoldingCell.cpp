#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Law/CustodyState.h"
#include "Game/Framework/Runtime/Gameplay/Law/HoldingCellComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawState.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"

SW_TEST_FILE_BEGIN( TestHoldingCell )

// HoldingCellTest — 압송 · 수감(압수) · 개별 석방 · 반환 · 정원.

using namespace sw;

namespace
{
    constexpr const utf8* kLawXML  = R"(<LawCatalog currency="Dollar">
  <Crime id="theft" bounty="60" wanted="1"/>
  <Region id="keep" bountyPerJailDay="25"/>
</LawCatalog>)";
    constexpr const utf8* kItemXML = R"(<ItemCatalog><Item id="rope"/></ItemCatalog>)";

    GameObject* makeBody( GameObjectManager& manager, const utf8* pName, const float3& position )
    {
        GameObject* pObject = manager.createGameObject( hashed_string{ pName } );
        if ( pObject != nullptr && pObject->addComponent<SceneComponent>() != nullptr )
            pObject->getPrimarySceneComponent()->setWorldPosition( position );
        return pObject;
    }

    bool arrest( CustodyState& custody, LawState& law, const GameObject& who )
    {
        return law.reportCrime( hashed_string{ "theft" }, hashed_string{ "keep" } ) != 0 && custody.arrest( who.getObjectID(), hashed_string{ "keep" }, law ) > 0;
    }
} // namespace

SW_TEST_CASE( HoldingCellTest, EscortJailsConfiscatesAndReturns )
{
    LawCatalog  lawCatalog;
    ItemCatalog items;
    SW_REQUIRE_TRUE( lawCatalog.loadFromDetachedText( kLawXML, "HoldingCellTest" ) );
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kItemXML, "HoldingCellTest" ) );
    GameObjectManager manager;
    GameObject*       pCellObject = makeBody( manager, "Cell", float3{ 10.0f, 0.0f, 0.0f } );
    GameObject*       pFirst      = makeBody( manager, "First", float3{ 0.0f, 0.0f, 0.0f } );
    GameObject*       pSecond     = makeBody( manager, "Second", float3{ 0.0f, 0.0f, 0.0f } );
    const bool        bPlaced     = pCellObject != nullptr && pFirst != nullptr && pSecond != nullptr;
    SW_REQUIRE_TRUE( bPlaced );
    HoldingCellComponent* pCell = pCellObject->addComponent<HoldingCellComponent>();
    SW_REQUIRE_NOT_NULL( pCell );
    InventoryDesc settings;
    settings._slotCount = 4;
    for ( GameObject* pObject : { pCellObject, pFirst, pSecond } )
    {
        InventoryComponent* pBag = pObject->addComponent<InventoryComponent>();
        SW_REQUIRE_NOT_NULL( pBag );
        SW_REQUIRE_TRUE( pBag->initialize( items, settings ) == GameStateInitResult::Fresh );
    }
    const hashed_string rope{ "rope" };
    SW_EXPECT_EQUAL( 1, pFirst->getComponent<InventoryComponent>()->requireInventory().addItem( rope, 1 ) );
    SW_EXPECT_EQUAL( 1, pSecond->getComponent<InventoryComponent>()->requireInventory().addItem( rope, 1 ) );

    LawState     law{ lawCatalog };
    CustodyState custody{ lawCatalog };
    SW_EXPECT_FALSE( pCell->jail( custody, *pFirst ) ); // 체포하지 않았다
    SW_REQUIRE_TRUE( arrest( custody, law, *pFirst ) );
    SW_EXPECT_FALSE( pCell->escort( *pFirst, 1.0f ) ); // 기본 1.5 m/s 로 10 m
    SW_EXPECT_TRUE( pCell->escort( *pFirst, 10.0f ) );
    SW_REQUIRE_TRUE( pCell->jail( custody, *pFirst ) );
    SW_EXPECT_TRUE( custody.findStage( pFirst->getObjectID() ) == CustodyPhase::Jailed );
    SW_EXPECT_EQUAL( 0, pFirst->getComponent<InventoryComponent>()->countItem( rope ) );
    SW_EXPECT_EQUAL( 1, pCellObject->getComponent<InventoryComponent>()->countItem( rope ) );

    SW_REQUIRE_TRUE( arrest( custody, law, *pSecond ) );
    SW_EXPECT_FALSE( pCell->jail( custody, *pSecond ) ); // 보관함은 첫 죄수의 것을 맡고 있다
    SW_EXPECT_TRUE( custody.findStage( pSecond->getObjectID() ) == CustodyPhase::Arrested );
    pCell->returnBelongings( *pSecond ); // 남의 것은 주지 않는다
    SW_EXPECT_EQUAL( 1, pSecond->getComponent<InventoryComponent>()->countItem( rope ) );
    pCell->returnBelongings( *pFirst );
    SW_EXPECT_EQUAL( 1, pFirst->getComponent<InventoryComponent>()->countItem( rope ) );
    SW_EXPECT_TRUE( pCell->jail( custody, *pSecond ) );
    SW_EXPECT_EQUAL( 2, pCell->getCaptiveCount() );
}

SW_TEST_CASE( HoldingCellTest, ReleaseLetsOnlyOneOutAndCapacityRefuses )
{
    LawCatalog lawCatalog;
    SW_REQUIRE_TRUE( lawCatalog.loadFromDetachedText( kLawXML, "HoldingCellTest" ) );
    GameObjectManager manager;
    GameObject*       pCellObject = makeBody( manager, "Pen", float3{ 0.0f, 0.0f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pCellObject );
    HoldingCellComponent* pCell = pCellObject->addComponent<HoldingCellComponent>();
    SW_REQUIRE_NOT_NULL( pCell );

    CustodyState        custody{ lawCatalog };
    const hashed_string keep{ "keep" };
    vector<GameObject*> listCaptive;
    for ( const utf8* pName : { "A", "B", "C", "D", "E" } )
    {
        listCaptive.push_back( makeBody( manager, pName, float3{ 5.0f, 0.0f, 0.0f } ) );
        SW_REQUIRE_NOT_NULL( listCaptive.back() );
    }
    for ( size_t index = 0; index < 4; ++index )
    {
        SW_EXPECT_TRUE( pCell->capture( custody, *listCaptive[index], keep ) );
    }
    SW_EXPECT_FALSE( pCell->capture( custody, *listCaptive[4], keep ) ); // 정원 4
    SW_EXPECT_TRUE( custody.findStage( listCaptive[4]->getObjectID() ) == CustodyPhase::Free );

    SW_EXPECT_TRUE( pCell->release( *listCaptive[0] ) );
    SW_EXPECT_FALSE( pCell->release( *listCaptive[0] ) );
    SW_EXPECT_EQUAL( 3, pCell->getCaptiveCount() );
    SW_EXPECT_EQUAL( 3, pCell->open() );
}

SW_TEST_FILE_END()
