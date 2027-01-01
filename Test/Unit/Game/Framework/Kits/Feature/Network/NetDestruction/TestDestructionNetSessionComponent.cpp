#include "pch.h"

#define SW_TEST_INTERNAL // 상한 가드(`ScopedNetStateLimit`)가 넷 세션의 상한을 직접 바꾼다

#include "Core/Base/Constants.h"
#include "Core/Time/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Hash/Hash.h"

#include "Engine/World/Destruction/DestructionDamageEvent.h"
#include "Engine/World/Destruction/FractureComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/NetObjectTableSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Kits/Feature/Network/NetDestruction/DestructionNetSessionComponent.h"
#include "Game/Framework/Kits/Feature/Network/NetDestruction/DestructionReplicationServer.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/Replication/NetClock.h"
#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Network/Session/ScopedNetStateLimit.h"
#include "Unit/Engine/World/Object/Component/ComponentTestAccess.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Network/Message/NetMessageWriterTestAccess.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

namespace sw
{
    /** @brief 파괴 세션의 `PROPERTY( NoSave )` 칸을 읽는 도우미입니다. */
    struct DestructionNetSessionTestAccess
    {
        static constexpr const utf8* kComputeStateHash = "computeStateHash";

        static constexpr const utf8* kServerTickField = "_serverTick";
        static constexpr const utf8* kSessionField    = "_session";

        static uint32                       readServerTick( const DestructionNetSession& session ) { return test::ReflectedFieldRead::read<uint32>( session, kServerTickField ); }
        static const DestructionNetSession& getSession( const DestructionNetSessionComponent& component ) { return test::ReflectedFieldRead::readReference<DestructionNetSession>( component, kSessionField ); }
        static uint64                       computeStateHash( const DestructionNetSession& self ) { return test::ReflectedMethod<uint64()>::call( self, kComputeStateHash ); }
    };

    /**
     * @brief 같은 틱 그룹(`PostUpdate`)에서 파괴 세션 컴포넌트의 주 틱 뒤에 도는 서브틱으로 세션의 서버 틱 번호를 읽어 둡니다.
     * @details 세션이 틱 안에서 복제를 돌리면 이 서브틱은 이번 프레임에 오른 번호를 보고, 틱 뒤 큐에서 돌리면 아직 오르기 전 번호를 본다 — 둘을 가르는 관측점이다.
     *          선행 조건은 첫 서브틱에서 걸고 다음 프레임부터 든다(틱 중 바꿈은 틱 뒤에 든다).
     */
    REFLECT( HideInMenu )
    struct DestructionTickReaderTestComponent : public Component
    {
        REFLECT_BODY();
        static constexpr uint32 kReadSubTickID = 1;

        const DestructionNetSessionComponent* _pSession       = nullptr; ///< 테스트가 넣는다(같은 매니저의 오브젝트)
        uint32                                _seenServerTick = 0;       ///< 이번 프레임 서브틱이 본 세션의 서버 틱 번호
        uint8                                 _bBound         = SW_FALSE;

        explicit DestructionTickReaderTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onBeginPlay() override
        {
            Component::onBeginPlay();
            registerSubTick( TickGroup::PostUpdate, kReadSubTickID );
        }

        void onSubTick( uint32 subTickID, TickContext& context ) override
        {
            Component::onSubTick( subTickID, context );
            if ( subTickID != kReadSubTickID || _pSession == nullptr )
                return;
            if ( _bBound == SW_FALSE )
            {
                _bBound = SW_TRUE;
                (void)ComponentTestAccess::addTickPrerequisite( *this, kReadSubTickID, ComponentTestAccess::getTickHandle( *_pSession ), TickPrerequisiteType::OrderOnly );
            }
            _seenServerTick = DestructionNetSessionTestAccess::readServerTick( DestructionNetSessionTestAccess::getSession( *_pSession ) );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestDestructionNetSessionComponent )

// DestructionNetSessionComponentTest — 씬의 넷 링크(서버)에 붙은 파괴 세션이 틱 뒤 큐에서 프레임마다 한 번 복제를 돌리는지 본다(틱은 델타만 적는다).
// 관측점: 같은 틱 그룹에서 세션의 주 틱 뒤에 도는 서브틱이 세션 번호를 읽는다 — 틱 안에서 복제하면 오른 번호, 틱 뒤 큐면 오르기 전 번호가 보인다.

using namespace sw;

/**
 * @brief [DestructionNetSessionComponentTest] 서버 세션은 프레임마다 정확히 한 번, 틱이 아니라 틱 뒤 큐에서 복제를 돌린다(남의 파괴 컴포넌트를 쓰는 일이다)
 * @details 같은 그룹에서 세션의 주 틱 뒤에 도는 읽는 쪽 서브틱은 이번 프레임의 복제 전 번호를 봐야 한다. 틱 안에서 복제하던 옛 판은 오른 번호를 보여 진다.
 */
SW_TEST_CASE( DestructionNetSessionComponentTest, ServerSessionUpdatesOncePerFrameAfterTheTick )
{
    test::FakeNetPeers peers{ NetPeerRole::Server };
    NetMessageRouter   router;
    GameObjectManager  manager;
    SceneNetContext       link;
    link._pPeers  = &peers;
    link._pRouter = &router;
    link._role    = NetPeerRole::Server;
    SW_REQUIRE_TRUE( manager.getSubsystem<SceneNetContextSubsystem>().link( link, 0 ) );
    DestructionNetSessionComponent*     pComponent = manager.createGameObject( hashed_string( "DestructionNet" ) )->addComponent<DestructionNetSessionComponent>();
    DestructionTickReaderTestComponent* pReader    = manager.createGameObject( hashed_string( "Reader" ) )->addComponent<DestructionTickReaderTestComponent>();
    pReader->_pSession                             = pComponent;
    manager.beginPlay();
    SW_REQUIRE_TRUE( DestructionNetSessionTestAccess::getSession( *pComponent ).isActive() );

    const GameSeconds deltaTime{ constant::time::kDefaultFixedStepSeconds }; // 컴포넌트의 기본 틱 간격과 같다 — 첫 틱 빈도 검사를 지난다
    manager.update( deltaTime );                                             // 첫 프레임은 틱 그룹 바꿈 · 읽는 쪽의 선행 조건 걸기가 든다
    manager.update( deltaTime );
    const uint32 startTick = DestructionNetSessionTestAccess::readServerTick( DestructionNetSessionTestAccess::getSession( *pComponent ) );
    for ( uint32 frame = 1; frame <= 3; ++frame )
    {
        manager.update( deltaTime );
        SW_EXPECT_EQUAL( startTick + frame, DestructionNetSessionTestAccess::readServerTick( DestructionNetSessionTestAccess::getSession( *pComponent ) ) );
        // 틱 동안(세션 주 틱 뒤의 서브틱)은 이번 프레임의 복제 전 번호 — 복제는 그룹이 끝난 뒤 틱 뒤 큐에서 돈다.
        SW_EXPECT_EQUAL( startTick + frame - 1, pReader->_seenServerTick );
    }
    SW_EXPECT_TRUE( DestructionNetSessionTestAccess::getSession( *pComponent ).isActive() );
    // 플레이 중에 세션이 닫히면 복제가 멈춘다 — 같은 라우터로 새 세션이 열려도 닫힌 창구로 이어 가지 않는다.
    const uint32 lastTick = DestructionNetSessionTestAccess::readServerTick( DestructionNetSessionTestAccess::getSession( *pComponent ) );
    router.closeSession();
    manager.update( deltaTime );
    SW_EXPECT_FALSE( DestructionNetSessionTestAccess::getSession( *pComponent ).isActive() );
    SW_EXPECT_EQUAL( lastTick, DestructionNetSessionTestAccess::readServerTick( DestructionNetSessionTestAccess::getSession( *pComponent ) ) );
    manager.endPlay();
}

/**
 * @brief [DestructionNetSessionComponentTest] 플레이 중에 지워진 파괴 오브젝트는 세션의 해시 · 로그에서 빠진다(놓인 컴포넌트를 읽지 않는다)
 * @details 음성 대조: 세션이 컴포넌트를 맨 포인터로 들면 지운 뒤의 해시가 놓인 메모리를 읽는다(ASan 이 잡는다). 핸들이면 풀리지 않아 빈 목록의 해시다.
 */
SW_TEST_CASE( DestructionNetSessionComponentTest, DestroyedFractureObjectLeavesTheSession )
{
    SW_EXPECT_LOG( "ObjectValidation.RequiredEmptyAtBeginPlay" ); // 시험 주제는 세션 정리라 프로필 경로 없이 플레이를 시작한다
    test::FakeNetPeers peers{ NetPeerRole::Server };
    NetMessageRouter   router;
    GameObjectManager  manager;
    SceneNetContext       link;
    link._pPeers  = &peers;
    link._pRouter = &router;
    link._role    = NetPeerRole::Server;
    SW_REQUIRE_TRUE( manager.getSubsystem<SceneNetContextSubsystem>().link( link, 0 ) );
    GameObject* const pWall = manager.createGameObject( hashed_string( "Wall" ) );
    SW_REQUIRE_NOT_NULL( pWall->addComponent<FractureComponent>() );
    DestructionNetSessionComponent* pComponent = manager.createGameObject( hashed_string( "DestructionNet" ) )->addComponent<DestructionNetSessionComponent>();
    manager.beginPlay();
    vector<NetObjectID> listNetID;
    DestructionNetSessionTestAccess::getSession( *pComponent ).collectObjectIDs( listNetID );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listNetID.size() );

    const GameSeconds deltaTime{ constant::time::kDefaultFixedStepSeconds };
    manager.update( deltaTime );
    manager.destroyGameObject( pWall );
    manager.update( deltaTime ); // 지연 파괴가 오브젝트를 놓는다
    manager.update( deltaTime ); // 놓인 뒤의 복제 · 해시 기록
    SW_EXPECT_EQUAL( Hasher{}.finish(), DestructionNetSessionTestAccess::computeStateHash( DestructionNetSessionTestAccess::getSession( *pComponent ) ) );
    manager.endPlay();
}

/**
 * @brief [DestructionNetSessionComponentTest] 결함: 지워진 파괴 오브젝트의 등록이 세션에 남아 목록이 플레이 내내 자랐다. 항목이 빠지고, 남은 오브젝트와 나중에 생긴 오브젝트는 제 번호로 찾는다
 */
SW_TEST_CASE( DestructionNetSessionComponentTest, DestroyedObjectsAreUnregistered )
{
    SW_EXPECT_LOG( "ObjectValidation.RequiredEmptyAtBeginPlay" ); // 시험 주제는 등록 해제라 프로필 경로 없이 플레이를 시작한다
    test::FakeNetPeers peers{ NetPeerRole::Server };
    NetMessageRouter   router;
    GameObjectManager  manager;
    SceneNetContext    link;
    link._pPeers  = &peers;
    link._pRouter = &router;
    link._role    = NetPeerRole::Server;
    SW_REQUIRE_TRUE( manager.getSubsystem<SceneNetContextSubsystem>().link( link, 0 ) );
    vector<GameObject*> listWall;
    for ( const utf8* pName : { "WallA", "WallB", "WallC" } )
    {
        listWall.push_back( manager.createGameObject( hashed_string( pName ) ) );
        SW_REQUIRE_NOT_NULL( listWall.back()->addComponent<FractureComponent>() );
    }
    DestructionNetSessionComponent* pComponent = manager.createGameObject( hashed_string( "DestructionNet" ) )->addComponent<DestructionNetSessionComponent>();
    manager.beginPlay();
    const DestructionNetSession& session  = DestructionNetSessionTestAccess::getSession( *pComponent );
    NetObjectTableSubsystem&     table    = manager.getSubsystem<NetObjectTableSubsystem>();
    const NetObjectID            removed  = table.findID( *listWall[0] );
    const NetObjectID            survivor = table.findID( *listWall[2] );
    vector<NetObjectID>          listNetID;
    session.collectObjectIDs( listNetID );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listNetID.size() );

    const GameSeconds deltaTime{ constant::time::kDefaultFixedStepSeconds };
    manager.destroyGameObject( listWall[0] );
    manager.destroyGameObject( listWall[1] );
    manager.update( deltaTime );
    manager.update( deltaTime );
    session.collectObjectIDs( listNetID );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listNetID.size() );
    SW_EXPECT_EQUAL( survivor, listNetID[0] );
    SW_EXPECT_TRUE( session.findObjectName( survivor ) == string_view( "WallC" ) );
    SW_EXPECT_TRUE( session.findObjectName( removed ).empty() );

    GameObject* const pSpawned = manager.createGameObject( hashed_string( "WallD" ) );
    SW_REQUIRE_NOT_NULL( pSpawned->addComponent<FractureComponent>() );
    const NetObjectID spawnedID = table.registerSpawned( *pSpawned );
    manager.update( deltaTime );
    manager.update( deltaTime );
    SW_EXPECT_TRUE( session.findObjectName( spawnedID ) == string_view( "WallD" ) );
    manager.endPlay();
}

/**
 * @brief [DestructionReplicationTest] 스키마 결합형 본문 — 잘린 해시 · 남는 바이트는 깨진 메시지이고, 등록하지 않은 오브젝트의 온전한 해시 · 빈 스냅숏(상태 없음 답)은 소비하고 버린다
 */
SW_TEST_CASE( DestructionReplicationTest, BodyMessagesRejectTruncatedAndTrailingBytes )
{
    DestructionReplicationClient client;
    DestructionHashBody          hash;
    hash._netID      = 42;
    hash._eventCount = 3;
    hash._hash       = 0x0123456789ABCDEFull;
    NetMessageWriter writer;
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetDestructionMessage::Table, NetDestructionHashMessage>( hash ) ) );
    const vector<uint8> listExact = NetMessageWriterTestAccess::getBytes( writer );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( client, 0, listExact ) );

    const vector<uint8> listTruncated( listExact.begin(), listExact.end() - 1 );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == test::NetTestUtil::dispatchTo( client, 0, listTruncated ) );
    vector<uint8> listTrailing = listExact;
    listTrailing.push_back( 0xFF );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == test::NetTestUtil::dispatchTo( client, 0, listTrailing ) );

    DestructionSnapshotBody snapshot{ 42, NetStatePiece::make( vector<uint8>( 4, uint8{ 0 } ), 0 ) }; // 사건 수만 있고 스냅숏 바이트가 없다 — 서버가 보낼 상태가 없다는 답이다
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetDestructionMessage::Table, NetDestructionSnapshotMessage>( snapshot ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( client, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
    snapshot._piece = NetStatePiece::make( vector<uint8>( 3, uint8{ 0 } ), 0 ); // 사건 수가 잘렸다
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetDestructionMessage::Table, NetDestructionSnapshotMessage>( snapshot ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == test::NetTestUtil::dispatchTo( client, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );

    // 결함: 스냅숏이 신뢰 메시지 하나(64 KB)를 넘으면 오류만 남기고 늦은 참가 · 복구가 꺼졌다. 그보다 큰 상태도 조각으로 모인다
    const vector<uint8> bigState( 200000, uint8{ 3 } );
    for ( uint32 offset = 0; offset < bigState.size(); )
    {
        snapshot._piece = NetStatePiece::make( bigState, offset );
        offset += static_cast<uint32>( snapshot._piece._bytes.size() );
        SW_REQUIRE_TRUE( ( writer.writeMessage<NetDestructionMessage::Table, NetDestructionSnapshotMessage>( snapshot ) ) );
        SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( client, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
    }
    SW_EXPECT_TRUE( NetHandleResult::Malformed == test::NetTestUtil::dispatchTo( client, 0, NetMessageWriterTestAccess::getBytes( writer ) ) ); // 다 모은 뒤 되풀이된 뒤 조각은 이을 자리가 없다

    // 클라이언트는 스냅숏 요청(클라이언트 → 서버)을 맡지 않는다.
    DestructionSnapshotRequestBody request;
    request._netID = 42;
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetDestructionMessage::Table, NetDestructionSnapshotRequestMessage>( request ) ) );
    SW_EXPECT_TRUE( NetHandleResult::NotMine == test::NetTestUtil::dispatchTo( client, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
}

/**
 * @brief [DestructionReplicationTest] 등록하지 않은 오브젝트의 온전한 자세는 소비하고 버리며, 단위가 아닌 회전 · 남는 바이트는 깨진 메시지다(하나도 적용하지 않는다)
 */
SW_TEST_CASE( DestructionReplicationTest, PoseMessagesRejectTrailingBytesAndNonUnitRotations )
{
    DestructionReplicationClient client;
    NetMessageWriter             writer;
    DestructionPoseBody          body;
    body._netID    = 42; // 등록 없음
    body._listRest = { DestructionRestPose{ 5u, {} } };
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetDestructionMessage::Table, NetDestructionPoseMessage>( body, NetChannelType::Unreliable ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( client, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
    vector<uint8> listTrailing = NetMessageWriterTestAccess::getBytes( writer );
    listTrailing.push_back( 0xFF );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == test::NetTestUtil::dispatchTo( client, 0, listTrailing ) );

    body._listRest.push_back( DestructionRestPose{ 6u, { float3{}, quaternion{ 0.0f, 0.0f, 0.0f, 0.5f } } } );
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetDestructionMessage::Table, NetDestructionPoseMessage>( body, NetChannelType::Unreliable ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == test::NetTestUtil::dispatchTo( client, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
}

/**
 * @brief [DestructionReplicationTest] 결함: 앞선 사건 · 해시 비교가 서버가 보내는 만큼 끝없이 쌓였다 — 해시는 최근 것만 남기고, 앞선 사건이 넘치면 버리고 스냅숏을 요청한다
 */
SW_TEST_CASE( DestructionReplicationTest, ClientBuffersAreCapped )
{
    GameObjectManager            manager;
    FractureComponent*           pFracture = manager.createGameObject( hashed_string( "Wall" ) )->addComponent<FractureComponent>();
    DestructionReplicationClient client;
    client.registerObject( 42, *pFracture );

    DestructionHashBody hash;
    hash._netID = 42;
    NetMessageWriter writer;
    for ( uint32 index = 0; index < DestructionReplicationClient::kMaxHashCheckCount + 12; ++index )
    {
        hash._eventCount = index + 100; // 아직 오지 않은 사건 수 — 비교가 줄에서 기다린다
        SW_REQUIRE_TRUE( ( writer.writeMessage<NetDestructionMessage::Table, NetDestructionHashMessage>( hash ) ) );
        SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( client, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
    }
    SW_EXPECT_EQUAL( uint32{ 12 }, client.getStats()._overflowCount );

    // 0 번을 잃은 채 1 번부터 오는 사건은 앞선 사건으로 쌓인다 — 상한(설정)을 넘는 사건에서 다 버리고 스냅숏을 기다린다.
    constexpr uint32                kMaxFutureEventCount = 20;
    const test::ScopedNetStateLimit limit{ static_cast<int32>( kMaxFutureEventCount ), &NetLimitSettings::_maxFutureDestructionEvents };
    for ( uint32 index = 1; index <= kMaxFutureEventCount + 1; ++index )
    {
        SW_REQUIRE_TRUE( ( writer.writeMessage<NetDestructionMessage::Table, NetDestructionEventMessage>( DestructionEventBody{ 42u, 3u, index, {}, {} } ) ) );
        SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( client, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
    }
    SW_EXPECT_EQUAL( uint32{ 12 } + kMaxFutureEventCount + 1, client.getStats()._overflowCount );
    SW_EXPECT_EQUAL( uint32{ 1 }, client.getStats()._hashMismatchCount ); // 스냅숏 요청
}

/**
 * @brief [DestructionReplicationTest] 한 연결이 같은 오브젝트의 스냅숏을 간격 안에 다시 요청하면 줄에서 기다렸다가 간격이 지난 틱에 한 번만 간다
 * @details 작은 요청 하나가 큰 스냅숏을 부르므로 간격(`_snapshotInterval`)이 증폭을 막는다. 사건이 없는 오브젝트는 스냅숏을 보내지 않으므로
 *          자산 파일 없이 쪼개지는 2D 파괴물에 실제 사건 하나를 낸다(헤더가 없는 형식이라 이름으로 붙인다).
 */
SW_TEST_CASE( DestructionReplicationTest, RepeatedSnapshotRequestWaitsOutTheInterval )
{
    const test::ScopedDeterministicRunPolicy policy{ true }; // 프로필 읽기를 요청한 자리에서 끝낸다 — 상태가 서는 프레임이 워커에 달리지 않는다
    GameObjectManager                        manager;
    GameObject*                              pWall = manager.createGameObject( hashed_string( "Wall2D" ) );
    SW_REQUIRE_NOT_NULL( pWall );
    FractureBaseComponent* pFracture = TypeCastUtil::castTo<FractureBaseComponent>( manager.addComponentByName( pWall, hashed_string( "Fracture2DComponent" ) ) );
    SW_REQUIRE_NOT_NULL( pFracture );
    pFracture->setProfilePath( "engine/destruction/wood.destruction.xml" );
    manager.beginPlay();
    const GameSeconds deltaTime{ constant::time::kDefaultFixedStepSeconds };
    for ( uint32 frame = 0; frame < 4 && pFracture->isStateReady() == false; ++frame )
    {
        manager.update( deltaTime );
    }
    SW_REQUIRE_TRUE( pFracture->isStateReady() );
    DestructionDamageEvent event;
    event._position = float3{ 0.0f, 1.0f, 0.0f };
    event._strain   = 0.001f; // 사건 수만 올리고 갈라지지 않는다
    pFracture->applyDamage( event );
    manager.update( deltaTime );
    SW_REQUIRE_TRUE( pFracture->getState().getEventCount() == 1u );

    constexpr int32       kConnectionID = 7;
    constexpr NetObjectID kNetID        = 42;
    test::FakeNetPeers    peers{ NetPeerRole::Server };
    peers.connectInWorld( kConnectionID );
    DestructionReplicationDesc settings;
    settings._snapshotInterval = Duration::fromSeconds( 1.0 );
    DestructionReplicationServer server;
    server.initialize( &peers, &manager, settings );
    server.registerObject( kNetID, *pFracture );
    // 보낸 것은 상대가 바로 받은 것으로 친다 — 신뢰 창이 차서 미뤄지는 경우와 섞이지 않게 한다.
    auto step = [&server, &peers]( uint32 serverTick )
    {
        server.update( serverTick );
        (void)peers.takeSent();
    };
    const uint32 intervalTicks = static_cast<uint32>( settings._snapshotInterval.toSecondsFloat32() / NetClock::kTickStep + 0.5f );
    const uint32 firstTick     = 100;
    server.onPeerEnteredWorld( kConnectionID );
    step( firstTick );
    SW_REQUIRE_EQUAL( uint64{ 1 }, server.getStats()._snapshotCount );

    DestructionSnapshotRequestBody request;
    request._netID = kNetID;
    NetMessageWriter writer;
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetDestructionMessage::Table, NetDestructionSnapshotRequestMessage>( request ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( server, kConnectionID, NetMessageWriterTestAccess::getBytes( writer ) ) );
    step( firstTick + 1 );
    step( firstTick + intervalTicks - 1 );
    SW_EXPECT_EQUAL( uint64{ 1 }, server.getStats()._snapshotCount ); // 간격 안이라 줄에서 기다린다
    step( firstTick + intervalTicks + 1 );
    SW_EXPECT_EQUAL( uint64{ 2 }, server.getStats()._snapshotCount ); // 기다린 요청은 버리지 않았다
    step( firstTick + intervalTicks + 2 );
    SW_EXPECT_EQUAL( uint64{ 2 }, server.getStats()._snapshotCount ); // 한 요청에 한 번만 간다
    manager.endPlay();
}

/**
 * @brief [DestructionReplicationTest] 결함: 서버가 보낼 상태가 없는 스냅숏 요청을 답 없이 삼켜 클라이언트가 영영 기다렸다 — 서버는 "없음" 으로 답하고 클라이언트는 기다림을 푼다
 * @details 클라이언트는 앞선 사건이 넘쳐 스냅숏을 묻는다. 서버는 그 오브젝트를 모른다. 답을 받은 클라이언트는 다음 넘침에서 다시 묻는다(기다리는 동안은 다시 묻지 않는다).
 *          음성 대조: 서버가 모르는 번호의 요청을 소비만 하면 보낸 메시지가 없어 첫 단언이 지고, 클라이언트가 빈 스냅숏을 깨진 메시지로 버리면 두 번째 요청 수가 1 에 머문다.
 */
SW_TEST_CASE( DestructionReplicationTest, UnservableSnapshotRequestIsAnswered )
{
    GameObjectManager            manager;
    FractureComponent*           pFracture = manager.createGameObject( hashed_string( "Wall" ) )->addComponent<FractureComponent>();
    DestructionReplicationClient client;
    client.registerObject( 42, *pFracture );
    NetMessageWriter                writer;
    constexpr uint32                kMaxFutureEventCount = 20;
    const test::ScopedNetStateLimit limit{ static_cast<int32>( kMaxFutureEventCount ), &NetLimitSettings::_maxFutureDestructionEvents };
    const auto                      overflow = [&client, &writer]()
    {
        // 0 번을 잃은 채 1 번부터 오는 사건이 상한을 넘으면 스냅숏을 묻는다.
        for ( uint32 index = 1; index <= kMaxFutureEventCount + 1; ++index )
        {
            SW_REQUIRE_TRUE( ( writer.writeMessage<NetDestructionMessage::Table, NetDestructionEventMessage>( DestructionEventBody{ 42u, 3u, index, {}, {} } ) ) );
            SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( client, 0, NetMessageWriterTestAccess::getBytes( writer ) ) );
        }
    };
    overflow();
    SW_REQUIRE_EQUAL( uint32{ 1 }, client.getStats()._hashMismatchCount );
    overflow();
    SW_REQUIRE_EQUAL( uint32{ 1 }, client.getStats()._hashMismatchCount ); // 답을 기다리는 동안은 다시 묻지 않는다

    constexpr int32    kConnectionID = 7;
    test::FakeNetPeers peers{ NetPeerRole::Server };
    peers.connectInWorld( kConnectionID );
    GameObjectManager            serverManager;
    DestructionReplicationServer server;
    server.initialize( &peers, &serverManager, DestructionReplicationDesc{} );
    DestructionSnapshotRequestBody request;
    request._netID = 42; // 서버에 등록하지 않은 오브젝트
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetDestructionMessage::Table, NetDestructionSnapshotRequestMessage>( request ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( server, kConnectionID, NetMessageWriterTestAccess::getBytes( writer ) ) );
    const vector<test::FakeNetPeers::Sent> listSent = peers.takeSent();
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSent.size() );
    SW_EXPECT_EQUAL( kConnectionID, listSent[0]._connectionID );
    SW_EXPECT_TRUE( NetHandleResult::Handled == test::NetTestUtil::dispatchTo( client, 0, listSent[0]._bytes ) );

    overflow();
    SW_EXPECT_EQUAL( uint32{ 2 }, client.getStats()._hashMismatchCount ); // 기다림이 풀려 다시 묻는다
}

SW_TEST_FILE_END()

#include "TestDestructionNetSessionComponent.cpp.gen.inl"
