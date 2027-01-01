// CoopPawnNetSimulationTest — 협동 파티 여러 사람 플레이를 서버 월드와 클라이언트 월드 둘로 돌린다: 연결의 입력이 자기 자리의 서버 폰만 걷게 하고, 자리마다의 폰이 클라이언트에 서며, 서버에서 사라진 픽업이 클라이언트에서도 사라지고 떨군 픽업이 선다(nogpu, 루프백).
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"

#include "Engine/Gameplay/Time/RewindComponent.h"
#include "Engine/Gameplay/Time/TimeClockComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopPawnNetSessionComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyNetSessionComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Dev/Tools/Network/Session/Interface/NetSimulationHarnessTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestCoopPawnNetSimulation )

using namespace sw;

namespace
{
    constexpr const utf8* kPawnPrefab = "<Prefab formatVersion=\"0\" name=\"CoopPawn\"><GameObject _schemaVersion=\"0\" _name=\"CoopPawn\" _bActive=\"true\"><_listComponent>"
                                        "<CharacterControllerComponent _localID=\"11\" _componentName=\"CharacterControllerComponent\" _bActive=\"true\" _localPosition=\"0,0.05,0\""
                                        " _radius=\"0.3\" _halfHeight=\"0.6\" _gravityScale=\"1\" _layer=\"Character\" />"
                                        "<PawnComponent _localID=\"12\" _componentName=\"PawnComponent\" _bActive=\"true\" _moveAction=\"Move\" _lookAction=\"None\" _upAction=\"None\" />"
                                        "<CharacterMovementComponent _localID=\"13\" _componentName=\"CharacterMovementComponent\" _bActive=\"true\" _sprintButton=\"None\" _jumpButton=\"None\""
                                        " _walkSpeed=\"3.5\" _sprintSpeed=\"3.5\" />"
                                        "</_listComponent></GameObject></Prefab>";

    constexpr const utf8* kPickupPrefab = "<Prefab formatVersion=\"0\" name=\"Pickup\"><GameObject _schemaVersion=\"0\" _name=\"Pickup\" _bActive=\"true\"><_listComponent>"
                                          "<SceneComponent _localID=\"21\" _componentName=\"SceneComponent\" _bActive=\"true\" />"
                                          "<PickupComponent _localID=\"22\" _componentName=\"PickupComponent\" _bActive=\"true\" />"
                                          "</_listComponent></GameObject></Prefab>";

    struct CoopPawnNetSimulationGame final : public INetSimulationGame
    {
        string _prefabID{};

        /** @brief 바닥, 씬 픽업 둘, 자리 둘(0 번은 씬의 플레이어처럼 로컬 조종자가 있고 1 번은 없다), 협동 파티와 그 복제를 세웁니다. 폰 시작 자리는 원점입니다. */
        unique_ptr<INetSimulationSession> createSession( NetSimulationWorld& world ) override
        {
            GameObjectManager& manager = world.getObjectManager();
            (void)test::PhysicsTestBodies::addBox( manager, "Ground", float3{ 0.0f, -0.5f, 0.0f }, float3{ 60.0f, 0.5f, 60.0f }, PhysicsBodyType::Static );
            for ( const utf8* pName : { "HerbA", "HerbB" } )
            {
                GameObject* pHerb = manager.createGameObject( hashed_string( pName ) );
                pHerb->addComponent<SceneComponent>();
                pHerb->addComponent<PickupComponent>();
            }
            // 줍기를 되감을 수 있는 픽업 — 서버는 주워도 지우지 않고 꺼 둔다
            GameObject* const pRewindHerb = findObject( world, "HerbB" );
            pRewindHerb->addComponent<TimeClockComponent>();
            pRewindHerb->addComponent<RewindComponent>()->setUndoLifetime( true, false );
            PickupComponentTestAccess::setItem( *pRewindHerb->getComponent<PickupComponent>(), makeGem() );

            GameObject* pGroupObject = manager.createGameObject( hashed_string( "Group" ) );
            pGroupObject->addComponent<SceneComponent>();
            CoopGroupComponent* pGroup = pGroupObject->addComponent<CoopGroupComponent>();
            pGroupObject->addComponent<PartyNetSessionComponent>();
            pGroupObject->addComponent<CoopPawnNetSessionComponent>();

            vector<CoopSeatDef> listSeat( 2 );
            GameObject*         pFirst = manager.createGameObject( hashed_string( "Player0" ) );
            pFirst->addComponent<PlayerControllerComponent>();
            listSeat[0]._player = pFirst->getHandle();
            listSeat[1]._player = manager.createGameObject( hashed_string( "Player1" ) )->getHandle();

            test::ReflectedFieldRead::edit<vector<CoopSeatDef>>( *pGroup, "_listSeatDef" )  = std::move( listSeat );
            test::ReflectedFieldRead::edit<AssetRef<PrefabAsset>>( *pGroup, "_pawnPrefab" ) = string_view{ _prefabID };
            return nullptr;
        }

        /** @brief 되감는 테스트가 줍는 조각입니다(`initializeBag` 의 카탈로그에 있다). */
        static InventorySlot makeGem()
        {
            InventorySlot item;
            item._itemID = hashed_string( "gem" );
            item._count  = 1;
            return item;
        }

        /** @brief 월드에 @p items 의 빈 가방을 세웁니다. 못 열면 nullptr 입니다. */
        static InventoryComponent* initializeBag( NetSimulationWorld& world, ItemCatalog& items )
        {
            InventoryComponent* const pBag = world.getObjectManager().createGameObject( hashed_string( "Bag" ) )->addComponent<InventoryComponent>();
            InventoryDesc             bagDesc;
            bagDesc._slotCount = 2;
            const bool bLoaded = items.loadFromDetachedText( R"(<ItemCatalog><Item id="gem" name="Gem" category="Loot" maxStack="5" value="1"/></ItemCatalog>)", "TestCoopPawnNetSimulation" );
            return bLoaded && pBag->initialize( items, bagDesc ) == GameStateInitResult::Fresh ? pBag : nullptr;
        }

        static GameObject* findObject( NetSimulationWorld& world, const utf8* pName ) { return world.getObjectManager().findGameObjectByName( hashed_string( pName ) ); }

        static float3 getPosition( NetSimulationWorld& world, const utf8* pName )
        {
            const GameObject* pObject = findObject( world, pName );
            return pObject != nullptr ? pObject->getPrimarySceneComponent()->getWorldPosition() : float3{};
        }

        /** @brief 클라이언트 월드(번호 @p pContext)에 0 번 자리의 몸이 있으면 참입니다. */
        static bool hasFirstBody( const NetSimulationHarness& harness, void* pContext )
        {
            NetSimulationWorld* pWorld = NetSimulationHarnessTestAccess::findClient( harness, *static_cast<const int32*>( pContext ) );
            return pWorld != nullptr && findObject( *pWorld, "CoopPawn0" ) != nullptr;
        }

        /** @brief 클라이언트 월드(번호 @p pContext)에 두 자리의 몸이 있으면 참입니다. */
        static bool hasBothBodies( const NetSimulationHarness& harness, void* pContext )
        {
            NetSimulationWorld* pWorld = NetSimulationHarnessTestAccess::findClient( harness, *static_cast<const int32*>( pContext ) );
            return pWorld != nullptr && findObject( *pWorld, "CoopPawn0" ) != nullptr && findObject( *pWorld, "CoopPawn1" ) != nullptr;
        }

        /** @brief 월드에 @p pName 오브젝트가 있고 켜져 있으면 참입니다(클라이언트는 서버에서 사라진 씬 픽업을 끈다). */
        static bool isShown( NetSimulationWorld& world, const utf8* pName )
        {
            const GameObject* pObject = findObject( world, pName );
            return pObject != nullptr && pObject->isActiveInHierarchy();
        }

        /** @brief 클라이언트 월드(번호 @p pContext)에서 첫 픽업이 사라졌으면 참입니다. */
        static bool hasLostFirstHerb( const NetSimulationHarness& harness, void* pContext )
        {
            NetSimulationWorld* pWorld = NetSimulationHarnessTestAccess::findClient( harness, *static_cast<const int32*>( pContext ) );
            return pWorld != nullptr && isShown( *pWorld, "HerbA" ) == false;
        }

        /** @brief 클라이언트 월드(번호 @p pContext)에서 둘째 픽업(되감을 수 있는 것)이 사라졌으면 참입니다. */
        static bool hasLostSecondHerb( const NetSimulationHarness& harness, void* pContext )
        {
            NetSimulationWorld* pWorld = NetSimulationHarnessTestAccess::findClient( harness, *static_cast<const int32*>( pContext ) );
            return pWorld != nullptr && isShown( *pWorld, "HerbB" ) == false;
        }

        /** @brief 클라이언트 월드(번호 @p pContext)에 둘째 픽업이 보이면 참입니다. */
        static bool hasSecondHerb( const NetSimulationHarness& harness, void* pContext )
        {
            NetSimulationWorld* pWorld = NetSimulationHarnessTestAccess::findClient( harness, *static_cast<const int32*>( pContext ) );
            return pWorld != nullptr && isShown( *pWorld, "HerbB" );
        }

        /** @brief 클라이언트 월드(번호 @p pContext)에 떨군 픽업이 섰으면 참입니다. */
        static bool hasDroppedPickup( const NetSimulationHarness& harness, void* pContext )
        {
            NetSimulationWorld* pWorld = NetSimulationHarnessTestAccess::findClient( harness, *static_cast<const int32*>( pContext ) );
            return pWorld != nullptr && findObject( *pWorld, PickupComponent::kSpawnedName ) != nullptr;
        }

        /** @brief 클라이언트 월드(번호 @p pContext)에 떨군 픽업이 없으면 참입니다. */
        static bool hasNoDroppedPickup( const NetSimulationHarness& harness, void* pContext )
        {
            NetSimulationWorld* pWorld = NetSimulationHarnessTestAccess::findClient( harness, *static_cast<const int32*>( pContext ) );
            return pWorld != nullptr && findObject( *pWorld, PickupComponent::kSpawnedName ) == nullptr;
        }
    };

} // namespace

/** @brief [CoopPawnNetSimulationTest] 연결의 입력은 자기 자리의 서버 폰만 걷게 하고, 늦게 들어온 클라이언트에도 두 자리의 몸이 서며, 떠난 자리의 몸은 남는다 */
SW_TEST_CASE( CoopPawnNetSimulationTest, SeatInputDrivesItsOwnPawnAndBodiesReachClients, ._timeout = Duration::fromSeconds( 120 ) )
{
    constexpr uint32  kWaitTickLimit = 600;
    constexpr uint32  kMoveTicks     = 60;
    constexpr uint32  kLeaveTicks    = 60;
    constexpr float32 kMovedDistance = 1.0f; ///< 1 초에 3.5 m/s 라 지연 · 가속을 빼도 넘는다
    constexpr float32 kStill         = 0.1f;
    constexpr float32 kShown         = 1.0f; ///< 걷는 남의 몸은 보간 지연만큼 뒤에 있다

    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 클라이언트의 감독이 플레이어 조종자에게 폰을 쥐이는데 테스트에는 입력 맵이 없다

    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "coop_pawn.prefab.xml" ), string( kPawnPrefab ) ).has_value() );

    CoopPawnNetSimulationGame game;
    game._prefabID = test::ScopedScratchDomain::makeID( "coop_pawn.prefab.xml" ).str();
    NetSimulationHarness harness;
    SceneSubsystem&      sceneManager = GameInstanceSubsystem::getSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( harness.initialize( sceneManager.getSceneEngineSubsystems(), NetSimulationDesc{}, &game ) );
    const expected<int32> first = harness.addClient( NetSimulationLinkConditions{} );
    SW_REQUIRE_TRUE( first.has_value() );
    int32 firstIndex = *first;
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &CoopPawnNetSimulationGame::hasFirstBody, &firstIndex, kWaitTickLimit ).has_value() );

    // 클라이언트의 0 번 몸을 테스트의 원격 조종자가 쥐어 앞으로 걷는 의도를 낸다(입력 장치 자리). 조종자는 마지막 의도를 되풀이한다.
    NetSimulationWorld* pFirstClient = NetSimulationHarnessTestAccess::findClient( harness, firstIndex );
    SW_REQUIRE_NOT_NULL( pFirstClient );
    GameObject* pInputObject = pFirstClient->getObjectManager().createGameObject( hashed_string( "TestController" ) );
    SW_REQUIRE_NOT_NULL( pInputObject );
    RemoteControllerComponent* pRemote = RemoteControllerComponent::attachForConnection( *pInputObject, 1 );
    SW_REQUIRE_NOT_NULL( pRemote );
    PawnComponent* pClientPawn = CoopPawnNetSimulationGame::findObject( *pFirstClient, "CoopPawn0" )->getComponent<PawnComponent>();
    SW_REQUIRE_NOT_NULL( pClientPawn );
    pRemote->possess( *pClientPawn );
    ControlIntent intent{};
    intent._move = float2{ 0.0f, 1.0f };
    pRemote->receiveIntent( 1, intent );

    const float3 start = CoopPawnNetSimulationGame::getPosition( NetSimulationHarnessTestAccess::getServer( harness ), "CoopPawn0" );
    harness.stepTicks( kMoveTicks );
    SW_EXPECT_TRUE( float3::getHorizontalDistance( start, CoopPawnNetSimulationGame::getPosition( NetSimulationHarnessTestAccess::getServer( harness ), "CoopPawn0" ) ) > kMovedDistance );

    const expected<int32> second = harness.addClient( NetSimulationLinkConditions{} );
    SW_REQUIRE_TRUE( second.has_value() );
    int32 secondIndex = *second;
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &CoopPawnNetSimulationGame::hasBothBodies, &secondIndex, kWaitTickLimit ).has_value() );
    NetSimulationWorld* pSecondClient = NetSimulationHarnessTestAccess::findClient( harness, secondIndex );
    SW_REQUIRE_NOT_NULL( pSecondClient );
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &CoopPawnNetSimulationGame::hasBothBodies, &firstIndex, kWaitTickLimit ).has_value() ); // 먼저 온 클라이언트는 다음 스냅샷에 받는다

    const float3 secondStart = CoopPawnNetSimulationGame::getPosition( NetSimulationHarnessTestAccess::getServer( harness ), "CoopPawn1" );
    const float3 shownStart  = CoopPawnNetSimulationGame::getPosition( *pSecondClient, "CoopPawn0" );
    harness.stepTicks( kMoveTicks );
    SW_EXPECT_TRUE( float3::getHorizontalDistance( secondStart, CoopPawnNetSimulationGame::getPosition( NetSimulationHarnessTestAccess::getServer( harness ), "CoopPawn1" ) ) < kStill );
    const float3 shown = CoopPawnNetSimulationGame::getPosition( *pSecondClient, "CoopPawn0" );
    SW_EXPECT_TRUE( float3::getHorizontalDistance( shownStart, shown ) > kMovedDistance );
    SW_EXPECT_TRUE( float3::getHorizontalDistance( shown, CoopPawnNetSimulationGame::getPosition( NetSimulationHarnessTestAccess::getServer( harness ), "CoopPawn0" ) ) < kShown );

    NetSimulationHarnessTestAccess::removeClient( harness, firstIndex );
    harness.stepTicks( kLeaveTicks );
    SW_EXPECT_TRUE( CoopPawnNetSimulationGame::findObject( *pSecondClient, "CoopPawn0" ) != nullptr );
}

/** @brief [CoopPawnNetSimulationTest] 서버에서 사라진 씬 픽업은 접속해 있던 클라이언트와 늦게 들어온 클라이언트에서도 사라지고, 남은 픽업은 남는다 */
SW_TEST_CASE( CoopPawnNetSimulationTest, ServerPickupRemovalReachesClients, ._timeout = Duration::fromSeconds( 120 ) )
{
    constexpr uint32 kWaitTickLimit = 600;

    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" );

    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "coop_pawn.prefab.xml" ), string( kPawnPrefab ) ).has_value() );

    CoopPawnNetSimulationGame game;
    game._prefabID = test::ScopedScratchDomain::makeID( "coop_pawn.prefab.xml" ).str();
    NetSimulationHarness harness;
    SceneSubsystem&      sceneManager = GameInstanceSubsystem::getSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( harness.initialize( sceneManager.getSceneEngineSubsystems(), NetSimulationDesc{}, &game ) );
    const expected<int32> first = harness.addClient( NetSimulationLinkConditions{} );
    SW_REQUIRE_TRUE( first.has_value() );
    int32 firstIndex = *first;
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &CoopPawnNetSimulationGame::hasFirstBody, &firstIndex, kWaitTickLimit ).has_value() );
    NetSimulationWorld* pFirstClient = NetSimulationHarnessTestAccess::findClient( harness, firstIndex );
    SW_REQUIRE_NOT_NULL( pFirstClient );
    SW_EXPECT_TRUE( CoopPawnNetSimulationGame::isShown( *pFirstClient, "HerbA" ) );

    GameObject* pServerHerb = CoopPawnNetSimulationGame::findObject( NetSimulationHarnessTestAccess::getServer( harness ), "HerbA" );
    SW_REQUIRE_NOT_NULL( pServerHerb );
    NetSimulationHarnessTestAccess::getServer( harness ).getObjectManager().destroyGameObject( pServerHerb );
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &CoopPawnNetSimulationGame::hasLostFirstHerb, &firstIndex, kWaitTickLimit ).has_value() );
    SW_EXPECT_TRUE( CoopPawnNetSimulationGame::isShown( *pFirstClient, "HerbB" ) );

    const expected<int32> second = harness.addClient( NetSimulationLinkConditions{} );
    SW_REQUIRE_TRUE( second.has_value() );
    int32 secondIndex = *second;
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &CoopPawnNetSimulationGame::hasLostFirstHerb, &secondIndex, kWaitTickLimit ).has_value() );
    NetSimulationWorld* pSecondClient = NetSimulationHarnessTestAccess::findClient( harness, secondIndex );
    SW_REQUIRE_NOT_NULL( pSecondClient );
    SW_EXPECT_TRUE( CoopPawnNetSimulationGame::isShown( *pSecondClient, "HerbB" ) );
}

/** @brief [CoopPawnNetSimulationTest] 서버가 주운 씬 픽업은 되감기가 꺼 둔 채 들고 있는 동안에도 클라이언트에서 사라지고, 줍기를 되감으면 가방에서 빠져 클라이언트에 다시 보인다 */
SW_TEST_CASE( CoopPawnNetSimulationTest, RewoundServerPickupReturnsToClients, ._timeout = Duration::fromSeconds( 120 ) )
{
    constexpr uint32 kWaitTickLimit = 600;

    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" );

    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "coop_pawn.prefab.xml" ), string( kPawnPrefab ) ).has_value() );

    CoopPawnNetSimulationGame game;
    game._prefabID = test::ScopedScratchDomain::makeID( "coop_pawn.prefab.xml" ).str();
    ItemCatalog          items; // 서버 월드의 가방이 읽는다
    NetSimulationHarness harness;
    SW_REQUIRE_TRUE( harness.initialize( GameInstanceSubsystem::getSubsystem<SceneSubsystem>().getSceneEngineSubsystems(), NetSimulationDesc{}, &game ) );
    const expected<int32> added = harness.addClient( NetSimulationLinkConditions{} );
    SW_REQUIRE_TRUE( added.has_value() );
    int32 clientIndex = *added;
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &CoopPawnNetSimulationGame::hasFirstBody, &clientIndex, kWaitTickLimit ).has_value() );
    SW_REQUIRE_TRUE( CoopPawnNetSimulationGame::hasSecondHerb( harness, &clientIndex ) );

    GameObject* const pServerHerb = CoopPawnNetSimulationGame::findObject( NetSimulationHarnessTestAccess::getServer( harness ), "HerbB" );
    SW_REQUIRE_NOT_NULL( pServerHerb );
    InventoryComponent* const pBag = CoopPawnNetSimulationGame::initializeBag( NetSimulationHarnessTestAccess::getServer( harness ), items );
    SW_REQUIRE_NOT_NULL( pBag );
    PickupComponent* const pPickup = pServerHerb->getComponent<PickupComponent>();
    const hashed_string    gem     = CoopPawnNetSimulationGame::makeGem()._itemID;
    SW_REQUIRE_TRUE( PickupComponentTestAccess::giveTo( *pPickup, pBag->getOwner() ) );
    SW_REQUIRE_EQUAL( 1, pBag->countItem( gem ) );
    SW_REQUIRE_TRUE( pServerHerb->isDestroyed() );
    SW_REQUIRE_FALSE( pServerHerb->isPendingDestroy() ); // 지우지 않고 맡았다
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &CoopPawnNetSimulationGame::hasLostSecondHerb, &clientIndex, kWaitTickLimit ).has_value() );

    SW_REQUIRE_TRUE( CoopPawnNetSimulationGame::findObject( NetSimulationHarnessTestAccess::getServer( harness ), "HerbB" ) == pServerHerb ); // 아직 들고 있다
    SW_REQUIRE_TRUE( pServerHerb->getComponent<TimeClockComponent>()->setTimeScale( -1.0f ) );
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &CoopPawnNetSimulationGame::hasSecondHerb, &clientIndex, kWaitTickLimit ).has_value() );
    SW_EXPECT_FALSE( pServerHerb->isDestroyed() );
    SW_EXPECT_EQUAL( 0, pBag->countItem( gem ) ); // 조각은 한 곳에만 있다
    SW_EXPECT_EQUAL( 1, pPickup->getItem()._count );
}

/** @brief [CoopPawnNetSimulationTest] 서버가 주운 떨군 픽업은 클라이언트에서 지워지고, 줍기를 되감으면 새 칸을 받아 클라이언트에 조각째 다시 선다 */
SW_TEST_CASE( CoopPawnNetSimulationTest, RewoundDroppedPickupStandsAgainOnClients, ._timeout = Duration::fromSeconds( 120 ) )
{
    constexpr uint32 kWaitTickLimit = 600;

    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" );

    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "coop_pawn.prefab.xml" ), string( kPawnPrefab ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "pickup.prefab.xml" ), string( kPickupPrefab ) ).has_value() );

    CoopPawnNetSimulationGame game;
    game._prefabID = test::ScopedScratchDomain::makeID( "coop_pawn.prefab.xml" ).str();
    ItemCatalog          items; // 서버 월드의 가방이 읽는다
    NetSimulationHarness harness;
    SW_REQUIRE_TRUE( harness.initialize( GameInstanceSubsystem::getSubsystem<SceneSubsystem>().getSceneEngineSubsystems(), NetSimulationDesc{}, &game ) );
    InventoryComponent* const pBag = CoopPawnNetSimulationGame::initializeBag( NetSimulationHarnessTestAccess::getServer( harness ), items );
    SW_REQUIRE_NOT_NULL( pBag );
    const InventorySlot gem      = CoopPawnNetSimulationGame::makeGem();
    GameObject* const   pDropped = PickupComponent::spawn( NetSimulationHarnessTestAccess::getServer( harness ).getObjectManager(), test::ScopedScratchDomain::makeID( "pickup.prefab.xml" ).str(), gem, float3{ 3.0f, 0.0f, 2.0f } );
    SW_REQUIRE_NOT_NULL( pDropped );
    TimeClockComponent* const pClock = pDropped->addComponent<TimeClockComponent>();
    pDropped->addComponent<RewindComponent>()->setUndoLifetime( true, false );
    const expected<int32> added = harness.addClient( NetSimulationLinkConditions{} );
    SW_REQUIRE_TRUE( added.has_value() );
    int32 clientIndex = *added;
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &CoopPawnNetSimulationGame::hasDroppedPickup, &clientIndex, kWaitTickLimit ).has_value() );

    SW_REQUIRE_TRUE( PickupComponentTestAccess::giveTo( *pDropped->getComponent<PickupComponent>(), pBag->getOwner() ) );
    SW_REQUIRE_FALSE( pDropped->isPendingDestroy() ); // 지우지 않고 맡았다
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &CoopPawnNetSimulationGame::hasNoDroppedPickup, &clientIndex, kWaitTickLimit ).has_value() );

    SW_REQUIRE_TRUE( pClock->setTimeScale( -1.0f ) );
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &CoopPawnNetSimulationGame::hasDroppedPickup, &clientIndex, kWaitTickLimit ).has_value() );
    SW_EXPECT_FALSE( pDropped->isDestroyed() );
    SW_EXPECT_EQUAL( 0, pBag->countItem( gem._itemID ) );
    NetSimulationWorld* const pClient = NetSimulationHarnessTestAccess::findClient( harness, clientIndex );
    SW_REQUIRE_NOT_NULL( pClient );
    const PickupComponent* const pShown = CoopPawnNetSimulationGame::findObject( *pClient, PickupComponent::kSpawnedName )->getComponent<PickupComponent>();
    SW_REQUIRE_NOT_NULL( pShown );
    SW_EXPECT_TRUE( pShown->getItem().isSameContent( gem ) );
}

/** @brief [CoopPawnNetSimulationTest] 서버에서 사라질 때 클라이언트에서 이미 꺼져 있던 씬 픽업은, 클라이언트의 다른 장치가 나중에 켜도 다시 감춘다 */
SW_TEST_CASE( CoopPawnNetSimulationTest, GonePickupTurnedOnLaterStaysHidden, ._timeout = Duration::fromSeconds( 120 ) )
{
    constexpr uint32 kWaitTickLimit = 600;
    constexpr uint32 kRecheckTicks  = 4;

    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" );

    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "coop_pawn.prefab.xml" ), string( kPawnPrefab ) ).has_value() );

    CoopPawnNetSimulationGame game;
    game._prefabID = test::ScopedScratchDomain::makeID( "coop_pawn.prefab.xml" ).str();
    NetSimulationHarness harness;
    SW_REQUIRE_TRUE( harness.initialize( GameInstanceSubsystem::getSubsystem<SceneSubsystem>().getSceneEngineSubsystems(), NetSimulationDesc{}, &game ) );
    const expected<int32> added = harness.addClient( NetSimulationLinkConditions{} );
    SW_REQUIRE_TRUE( added.has_value() );
    int32 clientIndex = *added;
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &CoopPawnNetSimulationGame::hasFirstBody, &clientIndex, kWaitTickLimit ).has_value() );
    NetSimulationWorld* const pClient = NetSimulationHarnessTestAccess::findClient( harness, clientIndex );
    SW_REQUIRE_NOT_NULL( pClient );
    GameObject* const pClientHerb = CoopPawnNetSimulationGame::findObject( *pClient, "HerbA" );
    SW_REQUIRE_NOT_NULL( pClientHerb );
    pClientHerb->setActive( false );

    // 둘을 함께 지워 같은 레코드에 싣는다 — 켜져 있던 HerbB 가 사라지면 레코드가 온 것이다
    GameObjectManager& serverManager = NetSimulationHarnessTestAccess::getServer( harness ).getObjectManager();
    for ( const utf8* pName : { "HerbA", "HerbB" } )
    {
        serverManager.destroyGameObject( CoopPawnNetSimulationGame::findObject( NetSimulationHarnessTestAccess::getServer( harness ), pName ) );
    }
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &CoopPawnNetSimulationGame::hasLostSecondHerb, &clientIndex, kWaitTickLimit ).has_value() );

    pClientHerb->setActive( true );
    SW_REQUIRE_TRUE( CoopPawnNetSimulationGame::isShown( *pClient, "HerbA" ) );
    harness.stepTicks( kRecheckTicks );
    SW_EXPECT_FALSE( CoopPawnNetSimulationGame::isShown( *pClient, "HerbA" ) );
}

/** @brief [CoopPawnNetSimulationTest] 접속 앞에 떨군 픽업과 접속 뒤에 떨군 픽업이 클라이언트에 내구도째 같은 자리에 서고, 서버에서 사라지면 지워진다 */
SW_TEST_CASE( CoopPawnNetSimulationTest, DroppedPickupReachesClientsAndLeavesWithTheServerOne, ._timeout = Duration::fromSeconds( 120 ) )
{
    constexpr uint32 kWaitTickLimit = 600;
    constexpr int32  kDropCount     = 2; ///< 둘째는 첫째가 비운 칸을 이어 쓴다

    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" );

    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "coop_pawn.prefab.xml" ), string( kPawnPrefab ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "pickup.prefab.xml" ), string( kPickupPrefab ) ).has_value() );

    CoopPawnNetSimulationGame game;
    game._prefabID = test::ScopedScratchDomain::makeID( "coop_pawn.prefab.xml" ).str();
    NetSimulationHarness harness;
    SW_REQUIRE_TRUE( harness.initialize( GameInstanceSubsystem::getSubsystem<SceneSubsystem>().getSceneEngineSubsystems(), NetSimulationDesc{}, &game ) );
    GameObjectManager& serverManager = NetSimulationHarnessTestAccess::getServer( harness ).getObjectManager();

    int32 clientIndex = 0;
    for ( int32 drop = 0; drop < kDropCount; ++drop )
    {
        InventorySlot item;
        item._itemID          = hashed_string( "sword" );
        item._count           = 1;
        item._durability      = 12.0f + static_cast<float32>( drop );
        const float3 position = float3{ 3.0f, 0.0f, 2.0f + static_cast<float32>( drop ) };
        GameObject*  pDropped = PickupComponent::spawn( serverManager, test::ScopedScratchDomain::makeID( "pickup.prefab.xml" ).str(), item, position );
        SW_REQUIRE_NOT_NULL( pDropped );
        if ( drop == 0 )
        {
            const expected<int32> added = harness.addClient( NetSimulationLinkConditions{} );
            SW_REQUIRE_TRUE( added.has_value() );
            clientIndex = *added;
        }
        SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &CoopPawnNetSimulationGame::hasDroppedPickup, &clientIndex, kWaitTickLimit ).has_value() );

        NetSimulationWorld* pClient = NetSimulationHarnessTestAccess::findClient( harness, clientIndex );
        SW_REQUIRE_NOT_NULL( pClient );
        const PickupComponent* pShown = CoopPawnNetSimulationGame::findObject( *pClient, PickupComponent::kSpawnedName )->getComponent<PickupComponent>();
        SW_REQUIRE_NOT_NULL( pShown );
        SW_EXPECT_TRUE( pShown->getItem().isSameContent( item ) );
        SW_EXPECT_NEAR( 0.0f, float3::getDistance( position, CoopPawnNetSimulationGame::getPosition( *pClient, PickupComponent::kSpawnedName ) ), 1.0e-3f );

        serverManager.destroyGameObject( pDropped );
        SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &CoopPawnNetSimulationGame::hasNoDroppedPickup, &clientIndex, kWaitTickLimit ).has_value() );
        SW_EXPECT_TRUE( CoopPawnNetSimulationGame::isShown( *pClient, "HerbA" ) ); // 씬 픽업은 그대로다
    }
}

/** @brief [CoopPawnNetSimulationTest] 자리 · 프리팹 경로 · 조각이 규칙 밖인 떨군 픽업 상태는 읽기를 거절하고, 빈 칸은 읽는다 */
SW_TEST_CASE( CoopPawnNetSimulationTest, DroppedPickupStateOutsideItsRangeIsRejected )
{
    const auto readBack = []( const CoopDroppedPickupNetState& source )
    {
        vector<uint8>             bytes;
        CoopDroppedPickupNetState loaded;
        return StateIO::writeBytes( source, bytes ) && StateIO::readBytes( bytes.data(), bytes.size(), loaded );
    };
    SW_EXPECT_TRUE( readBack( CoopDroppedPickupNetState{} ) );

    CoopDroppedPickupNetState state;
    state._serverObjectID = 7;
    state._prefabPath     = "pickup.prefab.xml";
    state._item._itemID   = hashed_string( "sword" );
    state._item._count    = 1;
    SW_EXPECT_TRUE( readBack( state ) );

    CoopDroppedPickupNetState farAway = state;
    farAway._position._z              = -2.0f * CoopPawnNetState::kMaxPosition;
    SW_EXPECT_FALSE( readBack( farAway ) );

    CoopDroppedPickupNetState noItem = state;
    noItem._item._count              = 0;
    SW_EXPECT_FALSE( readBack( noItem ) );

    CoopDroppedPickupNetState noPrefab = state;
    noPrefab._prefabPath.clear();
    SW_EXPECT_FALSE( readBack( noPrefab ) );

    CoopDroppedPickupNetState longPath = state;
    longPath._prefabPath               = string( constant::file::kMaxPathSize + 1u, 'a' );
    SW_EXPECT_FALSE( readBack( longPath ) );
}

/** @brief [CoopPawnNetSimulationTest] 결함: 씬 픽업이 256 개를 넘으면 픽업 소멸을 통째로 복제하지 않았다. 옛 상한을 넘는 목록도 쓴 대로 읽힌다 */
SW_TEST_CASE( CoopPawnNetSimulationTest, PickupStatePastTheOldCapRoundTrips )
{
    CoopPickupNetState manyPickups;
    for ( uint64 id = 1; id <= 3000; ++id )
    {
        manyPickups._listAliveID.push_back( id );
    }
    vector<uint8>      bytes;
    CoopPickupNetState loaded;
    SW_REQUIRE_TRUE( StateIO::writeBytes( manyPickups, bytes ) );
    SW_REQUIRE_TRUE( StateIO::readBytes( bytes.data(), bytes.size(), loaded ) );
    SW_EXPECT_TRUE( loaded._listAliveID == manyPickups._listAliveID );
}

/** @brief [CoopPawnNetSimulationTest] 범위를 벗어난 자리 좌표 · 자리 번호 · 개수를 담은 폰 상태는 읽기를 거절한다 */
SW_TEST_CASE( CoopPawnNetSimulationTest, StateOutsideItsRangeIsRejected )
{
    CoopPawnNetState state;
    state._listBody.resize( 2 );
    state._listBody[1]._position = float3{ 1.0f, 2.0f, 3.0f };
    state._ownSeat               = 1;

    const auto readBack = []( const CoopPawnNetState& source )
    {
        vector<uint8>    bytes;
        CoopPawnNetState loaded;
        return StateIO::writeBytes( source, bytes ) && StateIO::readBytes( bytes.data(), bytes.size(), loaded );
    };
    SW_EXPECT_TRUE( readBack( state ) );

    CoopPawnNetState farBody       = state;
    farBody._listBody[0]._position = float3{ CoopPawnNetState::kMaxPosition * 2.0f, 0.0f, 0.0f };
    SW_EXPECT_FALSE( readBack( farBody ) );

    CoopPawnNetState badSeat = state;
    badSeat._ownSeat         = CoopPawnNetState::kNoSeat + 1u;
    SW_EXPECT_FALSE( readBack( badSeat ) );

    CoopPawnNetState manyBodies = state;
    manyBodies._listBody.resize( CoopGroupComponent::kMaxSeat + 1u );
    SW_EXPECT_FALSE( readBack( manyBodies ) );
}

SW_TEST_FILE_END()
