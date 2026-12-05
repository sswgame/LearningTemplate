#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Destruction/Fracture/FractureComponent.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"
#include "Engine/Serialization/Layout/ReplicatedLayout.h"

#include "Game/Framework/Kits/Feature/Network/NetDestruction/DestructionNetSessionComponent.h"
#include "Game/Framework/Kits/Feature/Network/NetDestruction/DestructionReplicationServer.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"

#include <limits>

namespace sw
{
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
                (void)addSubTickPrerequisite( kReadSubTickID, _pSession->getTickHandle(), TickPrerequisiteKind::OrderOnly );
            }
            _seenServerTick = _pSession->getSession().getServerTick();
        }
    };
} // namespace sw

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
    NetLinkValue       link;
    link._pPeers  = &peers;
    link._pRouter = &router;
    link._role    = NetPeerRole::Server;
    SW_REQUIRE_TRUE( manager.getSubsystem<SceneNetLinkSubsystem>().link( link, 0 ) );
    DestructionNetSessionComponent*     pComponent = manager.createGameObject( hashed_string( "DestructionNet" ) )->addComponent<DestructionNetSessionComponent>();
    DestructionTickReaderTestComponent* pReader    = manager.createGameObject( hashed_string( "Reader" ) )->addComponent<DestructionTickReaderTestComponent>();
    pReader->_pSession                             = pComponent;
    manager.beginPlay();
    SW_REQUIRE_TRUE( pComponent->getSession().isActive() );

    const float32 deltaTime = constant::time::kDefaultFixedStepSeconds; // 컴포넌트의 기본 틱 간격과 같다 — 첫 틱 빈도 검사를 지난다
    manager.update( deltaTime );                                        // 첫 프레임은 틱 그룹 바꿈 · 읽는 쪽의 선행 조건 걸기가 든다
    manager.update( deltaTime );
    const uint32 startTick = pComponent->getSession().getServerTick();
    for ( uint32 frame = 1; frame <= 3; ++frame )
    {
        manager.update( deltaTime );
        SW_EXPECT_EQUAL( startTick + frame, pComponent->getSession().getServerTick() );
        // 틱 동안(세션 주 틱 뒤의 서브틱)은 이번 프레임의 복제 전 번호 — 복제는 그룹이 끝난 뒤 틱 뒤 큐에서 돈다.
        SW_EXPECT_EQUAL( startTick + frame - 1, pReader->_seenServerTick );
    }
    SW_EXPECT_TRUE( pComponent->getSession().isActive() );
    // 플레이 중에 세션이 닫히면 복제가 멈춘다 — 같은 라우터로 새 세션이 열려도 닫힌 창구로 이어 가지 않는다.
    const uint32 lastTick = pComponent->getSession().getServerTick();
    router.closeSession();
    manager.update( deltaTime );
    SW_EXPECT_FALSE( pComponent->getSession().isActive() );
    SW_EXPECT_EQUAL( lastTick, pComponent->getSession().getServerTick() );
    manager.endPlay();
}

/**
 * @brief [DestructionReplicationTest] 스키마 결합형 본문 — 잘린 해시 · 남는 바이트 · 빈 스냅숏은 깨진 메시지이고, 등록하지 않은 오브젝트의 온전한 해시는 소비하고 버린다
 */
SW_TEST_CASE( DestructionReplicationTest, BodyMessagesRejectTruncatedAndTrailingBytes )
{
    DestructionReplicationClient client;
    DestructionHashBody          hash;
    hash._netID      = 42;
    hash._eventCount = 3;
    hash._hash       = 0x0123456789ABCDEFull;
    NetMessageWriter writer;
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetDestructionMessage::Table, NetDestructionMessage::Hash>( hash ) ) );
    const vector<uint8> listExact = writer.getBytes();
    SW_EXPECT_TRUE( NetHandleResult::Handled == client.handleMessage( 0, listExact ) );

    const vector<uint8> listTruncated( listExact.begin(), listExact.end() - 1 );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == client.handleMessage( 0, listTruncated ) );
    vector<uint8> listTrailing = listExact;
    listTrailing.push_back( 0xFF );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == client.handleMessage( 0, listTrailing ) );

    DestructionSnapshotBody snapshot; // 바이트가 없다 — 서버는 이벤트가 없으면 보내지 않는다
    snapshot._netID = 42;
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetDestructionMessage::Table, NetDestructionMessage::Snapshot>( snapshot ) ) );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == client.handleMessage( 0, writer.getBytes() ) );

    // 클라이언트는 스냅숏 요청(클라이언트 → 서버)을 맡지 않는다.
    DestructionSnapshotRequestBody request;
    request._netID = 42;
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetDestructionMessage::Table, NetDestructionMessage::SnapshotRequest>( request ) ) );
    SW_EXPECT_TRUE( NetHandleResult::NotMine == client.handleMessage( 0, writer.getBytes() ) );
}

/**
 * @brief [DestructionReplicationTest] 손 본문 자세 — 남는 바이트 · 잘린 자세 · 유한하지 않은 자세는 깨진 메시지다(하나도 적용하지 않는다)
 */
SW_TEST_CASE( DestructionReplicationTest, PoseMessagesRejectTrailingBytesAndNonFinitePoses )
{
    DestructionReplicationClient client;
    BitWriter                    writer;
    DestructionExactPoseNetState pose; // 회전 기본값 — 단위 사원수
    writer.writeBits( NetDestructionMessage::kPose, 8 );
    writer.writeBits( 0, 8 );   // 월드 세대(라우터 없는 직접 전달)
    writer.writeBool( true );   // 멈춤 — 정확한 자세
    writer.writeVarUint( 42u ); // 오브젝트(등록 없음 — 소비하고 버린다)
    writer.writeVarUint( 3u );  // 틱
    writer.writeBool( true );   // 자세가 이어진다
    writer.writeVarUint( 5u );  // 덩어리
    SW_REQUIRE_TRUE( ReplicatedLayout::writeFull( pose, writer ) );
    writer.writeBool( false ); // 끝
    SW_EXPECT_TRUE( NetHandleResult::Handled == client.handleMessage( 0, writer.getBytes() ) );
    vector<uint8> listTrailing = writer.getBytes();
    listTrailing.push_back( 0xFF );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == client.handleMessage( 0, listTrailing ) );
    const vector<uint8> listTruncated( writer.getBytes().begin(), writer.getBytes().end() - 2 );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == client.handleMessage( 0, listTruncated ) );

    // 자리에 NaN 비트를 실은 자세 — 칸 선언의 범위가 거절한다.
    writer.clear();
    writer.writeBits( NetDestructionMessage::kPose, 8 );
    writer.writeBits( 0, 8 ); // 월드 세대(라우터 없는 직접 전달)
    writer.writeBool( true );
    writer.writeVarUint( 42u );
    writer.writeVarUint( 3u );
    writer.writeBool( true );
    writer.writeVarUint( 5u );
    writer.writeFloat( std::numeric_limits<float32>::quiet_NaN() );
    for ( int32 index = 0; index < 6; ++index )
    {
        writer.writeFloat( index == 5 ? 1.0f : 0.0f ); // 나머지 자리 · 회전(w = 1)
    }
    writer.writeBool( false );
    SW_EXPECT_TRUE( NetHandleResult::Malformed == client.handleMessage( 0, writer.getBytes() ) );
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
        SW_REQUIRE_TRUE( ( writer.writeMessage<NetDestructionMessage::Table, NetDestructionMessage::Hash>( hash ) ) );
        SW_EXPECT_TRUE( NetHandleResult::Handled == client.handleMessage( 0, writer.getBytes() ) );
    }
    SW_EXPECT_EQUAL( uint32{ 12 }, client.getStats()._overflowCount );

    // 0 번을 잃은 채 1 번부터 오는 사건은 앞선 사건으로 쌓인다 — 상한을 넘는 사건에서 다 버리고 스냅숏을 기다린다.
    const DestructionEventNetState eventState;
    for ( uint32 index = 1; index <= DestructionReplicationClient::kMaxFutureEventCount + 1; ++index )
    {
        BitWriter event;
        event.writeBits( NetDestructionMessage::kEvent, 8 );
        event.writeBits( 0, 8 ); // 월드 세대(라우터 없는 직접 전달)
        event.writeVarUint( 42u );
        event.writeVarUint( 3u ); // 틱
        event.writeVarUint( index );
        SW_REQUIRE_TRUE( ReplicatedLayout::writeFull( eventState, event ) );
        event.writeBool( false ); // 덩어리 자세 없음
        SW_EXPECT_TRUE( NetHandleResult::Handled == client.handleMessage( 0, event.getBytes() ) );
    }
    SW_EXPECT_EQUAL( uint32{ 12 } + static_cast<uint32>( DestructionReplicationClient::kMaxFutureEventCount ) + 1, client.getStats()._overflowCount );
    SW_EXPECT_EQUAL( uint32{ 1 }, client.getStats()._hashMismatchCount ); // 스냅숏 요청
}

#include "TestDestructionNetSessionComponent.cpp.gen.inl"
