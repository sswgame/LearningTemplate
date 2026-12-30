#include "pch.h"

#include "Core/Container/span.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Engine/World/Scene/SceneTestNode.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestPlayerStateComponents )

// PlayerStateComponentsTest: 플레이어 상태 컴포넌트(조종자 오브젝트의 지갑 · 가방 · 퀘스트 일지 · 평판, 기능마다 하나): 각자의 저장 왕복과 열기 전에 받은 복원 바이트,
// 가방 없음 = 컴포넌트 없음(아이템 받기 계약도 가방 컴포넌트가 내보낸다), 폰에서 찾기, 씬 하나를 읽는 쪽의 "하나뿐" 규칙(nogpu, 헤드리스).

using namespace sw;

namespace
{
    /** @brief @p component 의 상태를 바이트로 떠 냅니다(`ComponentStateCodec::captureObject` 와 같은 길). */
    template <typename TComponent>
    vector<uint8> captureState( const TComponent& component )
    {
        return StateBytesTestUtil::computeStateBytes( component );
    }
} // namespace

/** @brief [PlayerStateComponentsTest] 지갑은 열기 없이 늘 열려 있고, 받은 복원 바이트를 바로 적용해 복원한 판(`isFreshGame` false)이 된다 */
SW_TEST_CASE( PlayerStateComponentsTest, WalletRoundTripsAndRestoresAtOnce )
{
    GameObjectManager manager;
    WalletComponent*  pWallet = manager.createGameObject( hashed_string( "Player" ) )->addComponent<WalletComponent>();
    SW_REQUIRE_NOT_NULL( pWallet );
    SW_EXPECT_TRUE( pWallet->isOpen() );
    SW_EXPECT_TRUE( pWallet->isFreshGame() );
    pWallet->getWallet().add( hashed_string( "Gold" ), 120 );

    WalletComponent* pRestored = manager.createGameObject( hashed_string( "Restored" ) )->addComponent<WalletComponent>();
    SW_REQUIRE_NOT_NULL( pRestored );
    ComponentStateCodec::restoreComponent( *pRestored, captureState( *pWallet ) );
    SW_EXPECT_FALSE( pRestored->isFreshGame() );
    SW_EXPECT_EQUAL( int64{ 120 }, pRestored->getWallet().getBalance( hashed_string( "Gold" ) ) );
}

/** @brief [PlayerStateComponentsTest] 가방은 열기 전에 받은 복원 바이트를 들고 있다가 `initialize` 가 적용해 복원한 판(`Restored`)으로 연다. 열기 전 캡처는 들고 있던 바이트 그대로다 */
SW_TEST_CASE( PlayerStateComponentsTest, InventoryRestoresHeldBytesWhenOpened )
{
    GameObjectManager   manager;
    InventoryComponent* pBag = manager.createGameObject( hashed_string( "Player" ) )->addComponent<InventoryComponent>();
    SW_REQUIRE_NOT_NULL( pBag );
    const ItemCatalog itemCatalog{};
    InventoryDesc     settings;
    settings._slotCount = 4;
    SW_REQUIRE_TRUE( pBag->initialize( itemCatalog, settings ) == GameStateInitResult::Fresh );
    SW_EXPECT_TRUE( pBag->initialize( itemCatalog, settings ) == GameStateInitResult::AlreadyInitialized );
    const hashed_string seedItem( "seed" );
    SW_REQUIRE_EQUAL( 2, pBag->requireInventory().addItem( seedItem, 2 ) );
    const vector<uint8> saved = captureState( *pBag );

    InventoryComponent* pRestored = manager.createGameObject( hashed_string( "Restored" ) )->addComponent<InventoryComponent>();
    SW_REQUIRE_NOT_NULL( pRestored );
    ComponentStateCodec::restoreComponent( *pRestored, vector<uint8>( saved ) ); // 열기 전 — 들고 있다
    SW_EXPECT_TRUE( captureState( *pRestored ) == saved );                       // 두 번째 캡처가 빈 판으로 세이브를 덮지 않는다
    SW_EXPECT_TRUE( pRestored->initialize( itemCatalog, settings ) == GameStateInitResult::Restored );
    SW_EXPECT_FALSE( pRestored->isFreshGame() );
    SW_EXPECT_EQUAL( 2, pRestored->requireInventory().getItemCount( seedItem ) );
}

/** @brief [PlayerStateComponentsTest] 결함: 열기 전 가방을 뜨면 빈 판을 실어, 그것을 받은 가방이 새 판(`Fresh`) 대신 복원(`Restored`)으로 열려 디렉터가 시작 아이템을 건너뛰었다 — 열기 전에는 실을 것이 없다 */
SW_TEST_CASE( PlayerStateComponentsTest, UnopenedInventoryCapturesNothing )
{
    GameObjectManager   manager;
    InventoryComponent* pBag = manager.createGameObject( hashed_string( "Player" ) )->addComponent<InventoryComponent>();
    SW_REQUIRE_NOT_NULL( pBag );
    const vector<uint8> saved = captureState( *pBag );
    SW_EXPECT_TRUE( saved.empty() );

    InventoryComponent* pRestored = manager.createGameObject( hashed_string( "Restored" ) )->addComponent<InventoryComponent>();
    SW_REQUIRE_NOT_NULL( pRestored );
    ComponentStateCodec::restoreComponent( *pRestored, vector<uint8>( saved ) );
    const ItemCatalog itemCatalog{};
    InventoryDesc     settings;
    settings._slotCount = 4;
    SW_EXPECT_TRUE( pRestored->initialize( itemCatalog, settings ) == GameStateInitResult::Fresh );
    SW_EXPECT_TRUE( pRestored->isFreshGame() );
}

/** @brief [PlayerStateComponentsTest] 가방 슬롯 수는 반드시 적는다 — 기본 설정(슬롯 0)은 "가방 없음" 이 아니라 범위 밖 설정으로 거절한다 */
SW_TEST_CASE( PlayerStateComponentsTest, InventoryRefusesMissingSlotCount )
{
    SW_EXPECT_LOG( "ConfigRange.SettingsRefused" );
    GameObjectManager   manager;
    InventoryComponent* pBag = manager.createGameObject( hashed_string( "Player" ) )->addComponent<InventoryComponent>();
    SW_REQUIRE_NOT_NULL( pBag );
    SW_EXPECT_TRUE( pBag->initialize( ItemCatalog{}, InventoryDesc{} ) == GameStateInitResult::Refused );
    SW_EXPECT_FALSE( pBag->isOpen() );
}

/** @brief [PlayerStateComponentsTest] 퀘스트 일지는 카탈로그를 받아 열고, 열기 전에 받은 일지를 그 카탈로그로 읽는다 */
SW_TEST_CASE( PlayerStateComponentsTest, QuestLogRoundTripsWithItsCatalog )
{
    QuestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<QuestCatalog>
  <Quest id="intro"><Stage id="talk" next="end"><Objective type="Talk" target="elder"/></Stage><Stage id="end" complete="true"/></Quest>
</QuestCatalog>)",
                                                   "PlayerStateComponentsTest" ) );
    const hashed_string intro( "intro" );
    GameObjectManager   manager;
    QuestLogComponent*  pQuestLog = manager.createGameObject( hashed_string( "Player" ) )->addComponent<QuestLogComponent>();
    SW_REQUIRE_NOT_NULL( pQuestLog );
    SW_REQUIRE_TRUE( pQuestLog->initialize( catalog ) == GameStateInitResult::Fresh );
    (void)pQuestLog->requireQuestLog().start( intro, 1 );
    SW_REQUIRE_TRUE( pQuestLog->requireQuestLog().getStatus( intro ) == QuestStatus::Active );

    QuestLogComponent* pRestored = manager.createGameObject( hashed_string( "Restored" ) )->addComponent<QuestLogComponent>();
    SW_REQUIRE_NOT_NULL( pRestored );
    ComponentStateCodec::restoreComponent( *pRestored, captureState( *pQuestLog ) );
    SW_EXPECT_TRUE( pRestored->initialize( catalog ) == GameStateInitResult::Restored );
    SW_EXPECT_TRUE( pRestored->requireQuestLog().getStatus( intro ) == QuestStatus::Active );
}

/** @brief [PlayerStateComponentsTest] 평판은 열린 뒤에 받은 복원 바이트를 바로 적용한다(핫 리로드 · 같은 씬 불러오기) */
SW_TEST_CASE( PlayerStateComponentsTest, ReputationRestoresAfterOpen )
{
    const hashed_string     town( "Town" );
    const ReputationCatalog reputationCatalog{};
    GameObjectManager       manager;
    ReputationComponent*    pReputation = manager.createGameObject( hashed_string( "Player" ) )->addComponent<ReputationComponent>();
    SW_REQUIRE_NOT_NULL( pReputation );
    SW_REQUIRE_TRUE( pReputation->initialize( reputationCatalog ) == GameStateInitResult::Fresh );
    pReputation->requireReputation().setValue( town, 40 );

    ReputationComponent* pRestored = manager.createGameObject( hashed_string( "Restored" ) )->addComponent<ReputationComponent>();
    SW_REQUIRE_NOT_NULL( pRestored );
    SW_REQUIRE_TRUE( pRestored->initialize( reputationCatalog ) == GameStateInitResult::Fresh );
    ComponentStateCodec::restoreComponent( *pRestored, captureState( *pReputation ) );
    SW_EXPECT_FALSE( pRestored->isFreshGame() );
    SW_EXPECT_EQUAL( 40, pRestored->requireReputation().getValue( town ) );
}

/** @brief [PlayerStateComponentsTest] 가방이 없는 조종자는 가방 컴포넌트가 없는 것이다 — 아이템 받는 쪽도 없고, 가방 컴포넌트를 붙이면 그것이 계약을 내보낸다 */
SW_TEST_CASE( PlayerStateComponentsTest, NoBagMeansNoInventoryComponent )
{
    GameObjectManager manager;
    GameObject*       pController = manager.createGameObject( hashed_string( "Controller" ) );
    WalletComponent*  pWallet     = pController->addComponent<WalletComponent>();
    SW_REQUIRE_NOT_NULL( pWallet );
    SW_EXPECT_NULL( pWallet->getOwner().getComponent<InventoryComponent>() );
    SW_EXPECT_NULL( IItemCollector::findForTarget( *pController ) );

    InventoryComponent* pBag = pController->addComponent<InventoryComponent>();
    SW_REQUIRE_NOT_NULL( pBag );
    const ItemCatalog itemCatalog{};
    InventoryDesc     settings;
    settings._slotCount = 1;
    SW_REQUIRE_TRUE( pBag->initialize( itemCatalog, settings ) == GameStateInitResult::Fresh );
    IItemCollector* const pReceiver = IItemCollector::findForTarget( *pController );
    SW_REQUIRE_NOT_NULL( pReceiver );
    const hashed_string gem( "Gem" );
    SW_EXPECT_TRUE( pReceiver->receiveItem( gem, 1 ) == ItemGrantResult::Granted );
    SW_EXPECT_EQUAL( 1, pBag->requireInventory().getItemCount( gem ) );
    SW_EXPECT_TRUE( pReceiver->receiveItem( hashed_string( "Ore" ), 1 ) == ItemGrantResult::NoRoom ); // 슬롯 하나가 찼다 — 아무것도 넣지 않는다
    SW_EXPECT_EQUAL( 1, pReceiver->countItem( gem ) );
    SW_EXPECT_FALSE( pReceiver->consumeItem( gem, 2 ) ); // 모자라면 아무것도 쓰지 않는다
    SW_EXPECT_TRUE( pReceiver->consumeItem( gem, 1 ) );
    SW_EXPECT_EQUAL( 0, pReceiver->countItem( gem ) );
}

/** @brief [PlayerStateComponentsTest] 플레이어 상태는 폰을 쥔 조종자 오브젝트에서 찾힌다(형제 `PlayerStateComponent` 와 같은 길) */
SW_TEST_CASE( PlayerStateComponentsTest, FoundFromThePawn )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다 — 이 테스트는 찾는 길만 본다
    GameObjectManager          manager;
    GameObject*                pPawnObject = manager.createGameObject( hashed_string( "Pawn" ) );
    PawnComponent*             pPawn       = pPawnObject->addComponent<PawnComponent>();
    GameObject*                pController = manager.createGameObject( hashed_string( "Controller" ) );
    WalletComponent*           pWallet     = pController->addComponent<WalletComponent>();
    test::ReflectedFieldRead::edit<hashed_string>( *pWallet, "_currency" ) = hashed_string( "Gold" ); // 플레이를 시작하려면 채워야 하는 필수 칸이다
    PlayerControllerComponent* pPlayer     = pController->addComponent<PlayerControllerComponent>();
    manager.beginPlay();

    SW_EXPECT_NULL( PawnComponent::findControllerObject( manager, *pPawnObject ) ); // 아직 쥐지 않았다
    pPlayer->possess( *pPawn );
    GameObject* const pFound = PawnComponent::findControllerObject( manager, *pPawnObject );
    SW_REQUIRE_NOT_NULL( pFound );
    SW_EXPECT_TRUE( pFound->getComponent<WalletComponent>() == pWallet );
}

/** @brief [PlayerStateComponentsTest] 결함: 강화 비용이 씬의 하나뿐인 지갑에서 나가 접속한 플레이어가 남의 돈을 썼다. 값을 치르는 지갑은 조종자의 것, 없으면 자기 것이고 남의 것은 아니다 */
SW_TEST_CASE( PlayerStateComponentsTest, PayingWalletIsNeverSomeoneElses )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
    GameObjectManager manager;
    GameObject*       pStranger   = manager.createGameObject( hashed_string( "Stranger" ) );
    GameObject*       pPawnObject = manager.createGameObject( hashed_string( "Pawn" ) );
    GameObject*       pController = manager.createGameObject( hashed_string( "Controller" ) );
    const auto        addWallet   = []( GameObject& object )
    {
        WalletComponent* const pWallet                                        = object.addComponent<WalletComponent>();
        test::ReflectedFieldRead::edit<hashed_string>( *pWallet, "_currency" ) = hashed_string( "Gold" );
        return pWallet;
    };
    (void)addWallet( *pStranger );
    PawnComponent*             pPawn   = pPawnObject->addComponent<PawnComponent>();
    PlayerControllerComponent* pPlayer = pController->addComponent<PlayerControllerComponent>();
    manager.beginPlay();
    pPlayer->possess( *pPawn );

    SW_EXPECT_NULL( WalletComponent::findForObject( &manager, *pPawnObject ) );
    WalletComponent* const pOwn = addWallet( *pPawnObject );
    SW_EXPECT_TRUE( WalletComponent::findForObject( &manager, *pPawnObject ) == pOwn );
    WalletComponent* const pControllers = addWallet( *pController );
    SW_EXPECT_TRUE( WalletComponent::findForObject( &manager, *pPawnObject ) == pControllers );
}

/** @brief [PlayerStateComponentsTest] 씬 하나를 읽는 쪽(`findOpen`: 감시 값 · 치트 · 목표 표시)은 열린 것만 보고, 둘이면 오류로 멈춘다. 어느 플레이어인지 등록 순서로 고르지 않는다 */
SW_TEST_CASE( PlayerStateComponentsTest, SecondOpenComponentStopsTheSingleReader )
{
    SW_EXPECT_LOG( "PlayerComponent.SeveralOpen" );
    GameObjectManager  manager;
    QuestLogComponent* pFirst  = manager.createGameObject( hashed_string( "PlayerA" ) )->addComponent<QuestLogComponent>();
    QuestLogComponent* pSecond = manager.createGameObject( hashed_string( "PlayerB" ) )->addComponent<QuestLogComponent>();
    const QuestCatalog questCatalog{};
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_EXPECT_NULL( PlayerComponentUtil::findOpen<QuestLogComponent>( &manager ) ); // 아직 아무것도 열지 않았다
    SW_REQUIRE_TRUE( pFirst->initialize( questCatalog ) == GameStateInitResult::Fresh );
    SW_EXPECT_TRUE( PlayerComponentUtil::findOpen<QuestLogComponent>( &manager ) == pFirst );
    SW_REQUIRE_TRUE( pSecond->initialize( questCatalog ) == GameStateInitResult::Fresh );
    SW_EXPECT_NULL( PlayerComponentUtil::findOpen<QuestLogComponent>( &manager ) );
}

/** @brief [PlayerStateComponentsTest] 결함: 넷 서버가 씬의 플레이어에 원격 조종자를 덧붙이면 `findOpen` 이 그 일지를 원격 것으로 보고 건너뛰었다. 원격 조종자만 있는 플레이어만 뺀다 */
SW_TEST_CASE( PlayerStateComponentsTest, ScenePlayerDrivenByAConnectionIsStillRead )
{
    GameObjectManager manager;
    GameObject*       pScenePlayer  = manager.createGameObject( hashed_string( "PlayerController" ) );
    GameObject*       pRemotePlayer = manager.createGameObject( hashed_string( "CoopPlayer1" ) );
    SW_REQUIRE_NOT_NULL( pScenePlayer->addComponent<PlayerControllerComponent>() );
    SW_REQUIRE_NOT_NULL( RemoteControllerComponent::attachForConnection( *pScenePlayer, 1 ) );
    SW_REQUIRE_NOT_NULL( RemoteControllerComponent::attachForConnection( *pRemotePlayer, 2 ) );
    QuestLogComponent* pSceneLog  = pScenePlayer->addComponent<QuestLogComponent>();
    QuestLogComponent* pRemoteLog = pRemotePlayer->addComponent<QuestLogComponent>();
    SW_REQUIRE_NOT_NULL( pSceneLog );
    SW_REQUIRE_NOT_NULL( pRemoteLog );
    const QuestCatalog questCatalog{};
    SW_REQUIRE_TRUE( pSceneLog->initialize( questCatalog ) == GameStateInitResult::Fresh );
    SW_REQUIRE_TRUE( pRemoteLog->initialize( questCatalog ) == GameStateInitResult::Fresh );
    SW_EXPECT_TRUE( PlayerComponentUtil::findOpen<QuestLogComponent>( &manager ) == pSceneLog );
}

/** @brief [PlayerStateComponentsTest] 키트가 선택으로 빌리는 월드 상태는 설정에서 열지 않으면 없다 — 날씨 카탈로그가 없으면 날씨가 nullptr 이다 */
SW_TEST_CASE( PlayerStateComponentsTest, OptionalWorldStateIsNullWhenNotOpened )
{
    GameObjectManager   manager;
    GameStateComponent* pWorld = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameStateComponent>();
    SW_REQUIRE_NOT_NULL( pWorld );
    SW_REQUIRE_TRUE( pWorld->initialize( GameStateDesc{} ) == GameStateInitResult::Fresh );
    SW_EXPECT_NULL( pWorld->findWeather() );
}

/**
 * @brief [PlayerStateComponentsTest] 스트리밍 셀에 든 오브젝트의 PROPERTY 밖 상태(지갑)는 셀을 내렸다 올려도, 세이브를 지나 비운 매니저에 다시 지어도 남는다
 * @details 세이브의 컴포넌트 저장소(`ComponentStateCodec`)는 컴포넌트 id 로 짝짓는데 셀은 복원 뒤에 지어져 찾을 컴포넌트가 없다 — 떠 둔 엔티티가 함께 싣는다(`ComponentStateCodec`).
 */
SW_TEST_CASE( PlayerStateComponentsTest, StreamingCellKeepsWalletAcrossUnloadAndSave )
{
    SceneDocument doc{};
    doc._name                                        = "Cells";
    doc._sceneSettings._bStreaming                   = true;
    doc._sceneSettings._cellGrid._cellSize           = 10.0f;
    doc._sceneSettings._cellGrid._loadingRadius      = 6.0f;
    doc._sceneSettings._unloadMargin                 = 0.0f;
    doc._sceneSettings._maxCellLoadsPerFrame         = 4;
    doc._sceneSettings._addToWorldBudgetMicroseconds = 1'000'000'000u;
    doc._bValid                                      = true;
    SceneDocument::StreamingCell cell{};
    cell._cell = StreamingCellCoord{ 0, 0 };
    cell._listGameObjectNode.push_back( test::SceneTestNode::make( 1, "Chest", "2,0,2", "_localID=\"1\" ", "<WalletComponent _localID=\"2\" _currency=\"Gold\" />" ) );
    doc._listStreamingCell.push_back( std::move( cell ) );

    Scene scene{ "Cells" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager&       objects   = *scene.getObjectManager();
    SceneStreamingSubsystem& streaming = objects.getSubsystem<SceneStreamingSubsystem>();
    const auto               moveTo    = [&objects, &streaming]( const float3& position )
    {
        const StreamingSource source{ position, streaming.getHostGrid().getLoadingRadius(), Priority::Normal };
        SW_EXPECT_TRUE( streaming.setExternalSources( span<const StreamingSource>( &source, 1 ) ) );
        streaming.update( GameSeconds{ 0.0f } );
        objects.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
        objects.mergePendingAdds();
    };
    const auto findWallet = [&objects]() -> WalletComponent*
    {
        GameObject* pChest = objects.findGameObjectByName( hashed_string( "Chest" ) );
        return pChest != nullptr ? pChest->getComponent<WalletComponent>() : nullptr;
    };
    const float3 nearPosition{ 2.0f, 0.0f, 2.0f };
    const float3 farPosition{ 500.0f, 0.0f, 500.0f };
    moveTo( nearPosition );
    SW_REQUIRE_NOT_NULL( findWallet() );
    findWallet()->getWallet().add( hashed_string( "Gold" ), 70 );

    moveTo( farPosition );
    SW_REQUIRE_TRUE( findWallet() == nullptr );
    moveTo( nearPosition );
    SW_REQUIRE_NOT_NULL( findWallet() );
    SW_EXPECT_EQUAL( int64{ 70 }, findWallet()->getWallet().getBalance( hashed_string( "Gold" ) ) );

    findWallet()->getWallet().add( hashed_string( "Gold" ), 5 );
    vector<uint8>                      bytes;
    SceneStreamingSubsystem::SaveState written; // 올라 있는 셀을 지금 떠서 싣는다
    SW_REQUIRE_TRUE( streaming.getHostGrid().captureSaveState( written ) );
    SW_REQUIRE_TRUE( StateIO::writeBytes( written, bytes ) );
    SceneStreamingSubsystem::SaveState state;
    SW_REQUIRE_TRUE( SceneStreamingSubsystem::readSaveState( bytes.data(), bytes.size(), state ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, state._listCell.size() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, state._listCell[0]._listNode.size() );
    SW_EXPECT_FALSE( state._listCell[0]._listNode[0]._componentStateBytes.empty() );
    findWallet()->getWallet().add( hashed_string( "Gold" ), 1000 ); // 저장 뒤의 것 — 복원이 덮는다

    objects.clear( ObjectDestructionTestAccess::getKey() );
    scene.rebindRestoredFileIDs( {} );
    streaming.getHostGrid().applySaveState( std::move( state ) );
    moveTo( nearPosition );
    SW_REQUIRE_NOT_NULL( findWallet() );
    SW_EXPECT_EQUAL( int64{ 75 }, findWallet()->getWallet().getBalance( hashed_string( "Gold" ) ) );
}

/**
 * @brief [PlayerStateComponentsTest] 셀 엔티티의 중첩 프리팹 부품 · 플레이 중 붙인 자식도 저마다 떠서, 셀을 내렸다 올리거나 세이브를 지나도 부품의 지갑 · 부품 기록 · 부착이 남고 지운 부품은 되살아나지 않는다
 * @details 예전에는 셀의 엔티티만 떴다 — 부품은 프리팹에서 다시 스폰돼 처음 상태가 되고, 붙인 자식은 부모와 함께 지워졌다.
 */
SW_TEST_CASE( PlayerStateComponentsTest, StreamingCellKeepsNestedPartsAndAttachedChildren )
{
    SceneDocument doc{};
    doc._name                                        = "Parts";
    doc._sceneSettings._bStreaming                   = true;
    doc._sceneSettings._cellGrid._cellSize           = 10.0f;
    doc._sceneSettings._cellGrid._loadingRadius      = 6.0f;
    doc._sceneSettings._unloadMargin                 = 0.0f;
    doc._sceneSettings._maxCellLoadsPerFrame         = 4;
    doc._sceneSettings._addToWorldBudgetMicroseconds = 1'000'000'000u;
    doc._bValid                                      = true;
    SceneDocument::StreamingCell cell{};
    cell._cell = StreamingCellCoord{ 0, 0 };
    cell._listGameObjectNode.push_back( test::SceneTestNode::make( 1, "Cart", "2,0,2", "_localID=\"1\" " ) );
    doc._listStreamingCell.push_back( std::move( cell ) );

    Scene scene{ "Parts" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager&               objects   = *scene.getObjectManager();
    SceneStreamingSubsystem&         streaming = objects.getSubsystem<SceneStreamingSubsystem>();
    PrefabInstanceRegistrySubsystem& parts     = objects.getSubsystem<PrefabInstanceRegistrySubsystem>();
    const auto                       moveTo    = [&objects, &streaming]( const float3& position )
    {
        const StreamingSource source{ position, streaming.getHostGrid().getLoadingRadius(), Priority::Normal };
        SW_EXPECT_TRUE( streaming.setExternalSources( span<const StreamingSource>( &source, 1 ) ) );
        streaming.update( GameSeconds{ 0.0f } );
        objects.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
        objects.mergePendingAdds();
    };
    const auto find = [&objects]( const utf8* pName )
    { return objects.findGameObjectByName( hashed_string( pName ) ); };
    const auto addChild = [&objects]( GameObject& parent, const utf8* pName )
    {
        GameObject* pChild = objects.createGameObject( hashed_string( pName ) );
        SW_EXPECT_TRUE( pChild->addComponent<SceneComponent>()->attachToComponent( parent.getPrimarySceneComponent() ) );
        return pChild;
    };
    const auto expectCart = [&]( const int64 balance )
    {
        GameObject* pCart  = find( "Cart" );
        GameObject* pWheel = find( "Wheel" );
        GameObject* pFlag  = find( "Flag" );
        const bool  bFound = pCart != nullptr && pWheel != nullptr && pFlag != nullptr && pWheel->getComponent<WalletComponent>() != nullptr && parts.isAttachedNestedPart( pWheel );
        SW_EXPECT_TRUE( bFound );
        if ( bFound == false )
            return;
        SW_EXPECT_TRUE( pWheel->getParent() == pCart );
        SW_EXPECT_TRUE( pFlag->getParent() == pWheel );
        SW_EXPECT_NULL( find( "Lantern" ) );
        SW_EXPECT_EQUAL( balance, pWheel->getComponent<WalletComponent>()->getWallet().getBalance( hashed_string( "Gold" ) ) );
        SW_EXPECT_EQUAL( string( "#00000000000000aa" ), parts.findNestedPart( pWheel->getObjectID() )->_partKey );
        SW_EXPECT_FALSE( parts.isAttachedNestedPart( pFlag ) );
    };
    const float3 nearPosition{ 2.0f, 0.0f, 2.0f };
    const float3 farPosition{ 500.0f, 0.0f, 500.0f };
    moveTo( nearPosition );
    SW_REQUIRE_NOT_NULL( find( "Cart" ) );
    GameObject* pWheel   = addChild( *find( "Cart" ), "Wheel" );
    GameObject* pLantern = addChild( *find( "Cart" ), "Lantern" );
    parts.registerNestedPart( pWheel->getObjectID(), find( "Cart" )->getObjectID(), "prefabs/wheel.prefab.xml", "#00000000000000aa", 0 );
    parts.registerNestedPart( pLantern->getObjectID(), find( "Cart" )->getObjectID(), "prefabs/lantern.prefab.xml", "#00000000000000bb", 0 );
    WalletComponent* const pWheelWallet = pWheel->addComponent<WalletComponent>();
    SW_REQUIRE_NOT_NULL( pWheelWallet );
    test::ReflectedFieldRead::edit<hashed_string>( *pWheelWallet, "_currency" ) = hashed_string( "Gold" ); // 필수 칸이다 — 비운 채 저장하면 다시 읽지 못한다
    pWheelWallet->getWallet().add( hashed_string( "Gold" ), 70 );
    (void)addChild( *pWheel, "Flag" );
    objects.destroyGameObject( pLantern );
    objects.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    objects.mergePendingAdds();

    moveTo( farPosition );
    SW_EXPECT_NULL( find( "Cart" ) );
    SW_EXPECT_NULL( find( "Wheel" ) );
    SW_EXPECT_NULL( find( "Flag" ) );
    moveTo( nearPosition );
    expectCart( 70 );

    find( "Wheel" )->getComponent<WalletComponent>()->getWallet().add( hashed_string( "Gold" ), 5 );
    vector<uint8>                      bytes;
    SceneStreamingSubsystem::SaveState written;
    SW_REQUIRE_TRUE( streaming.getHostGrid().captureSaveState( written ) );
    SW_REQUIRE_TRUE( StateIO::writeBytes( written, bytes ) );
    SceneStreamingSubsystem::SaveState state;
    SW_REQUIRE_TRUE( SceneStreamingSubsystem::readSaveState( bytes.data(), bytes.size(), state ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, state._listCell.size() );
    SW_EXPECT_EQUAL( size_t{ 3 }, state._listCell[0]._listNode.size() );
    objects.clear( ObjectDestructionTestAccess::getKey() );
    scene.rebindRestoredFileIDs( {} );
    streaming.getHostGrid().applySaveState( std::move( state ) );
    moveTo( nearPosition );
    expectCart( 75 );
}

SW_TEST_FILE_END()
