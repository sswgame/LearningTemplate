// HideSeekNetSimulationTest — 숨바꼭질 여러 사람 플레이를 서버 월드와 클라이언트 월드 둘로 돌린다: 원격 붓칠이 클라이언트 몸에 닿고, 참가자가 판을 나가도 자리가 밀리지 않는다(nogpu, 루프백).
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/HideSeekComponent.h"
#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/HideSeekNetSessionComponent.h"
#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/HideSeekViewComponent.h"
#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/PaintColorComponent.h"
#include "Game/Framework/Runtime/Base/Network/SeatSessionMessage.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Dev/Tools/Network/Session/Interface/NetSimulationHarnessTestAccess.h"
#include "Unit/Dev/Tools/Network/Session/Interface/NetSimulationLinkConditionsTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestHideSeekNetSimulation )

using namespace sw;

namespace
{
    /** @brief 씬 파일 없이 판을 세우려고 참가자 태그를 넣습니다. */
    struct HideSeekTestAccess
    {
        static constexpr const utf8* kPlayerTagsField = "_playerTags";

        static void addPlayerTag( HideSeekComponent& game ) { test::ReflectedFieldRead::edit<TagContainer>( game, kPlayerTagsField ).addTag( "HideSeek.Player"_tag ); }
    };

    struct HideSeekNetSimulationGame final : public INetSimulationGame
    {
        static constexpr uint32      kPlayerCount = 3;
        static constexpr float32     kSpacing     = 8.0f; ///< 잡는 반지름보다 멀다
        static constexpr float32     kOutside     = 200.0f;
        static constexpr const utf8* kArrPlayerName[kPlayerCount]{ "Player0", "Player1", "Player2" };

        bool _bClientPawn{ false }; ///< 클라이언트의 1 번 자리 몸에도 폰을 둬 세션이 입력을 보내고 예측을 남기게 한다

        static GameObject* findPlayer( NetSimulationWorld& world, uint32 index ) { return world.getObjectManager().findGameObjectByName( hashed_string( kArrPlayerName[index] ) ); }

        static size_t countStrokes( NetSimulationWorld& world, uint32 index )
        {
            const GameObject*          pPlayer = findPlayer( world, index );
            const PaintColorComponent* pPaint  = pPlayer != nullptr ? pPlayer->getComponent<PaintColorComponent>() : nullptr;
            return pPaint != nullptr ? pPaint->getStrokes().size() : 0;
        }

        static bool isEveryClientConnected( const NetSimulationHarness& harness, void* /*pContext*/ ) { return NetSimulationHarnessTestAccess::isEveryClientConnected( harness ); }

        /** @brief 클라이언트 월드(번호 @p pContext)의 1 번 자리 몸에 붓 자국이 닿았으면 참입니다. */
        static bool hasRemoteStroke( const NetSimulationHarness& harness, void* pContext )
        {
            NetSimulationWorld* pWorld = NetSimulationHarnessTestAccess::findClient( harness, *static_cast<const int32*>( pContext ) );
            return pWorld != nullptr && countStrokes( *pWorld, 1 ) > 0;
        }

        unique_ptr<INetSimulationSession> createSession( NetSimulationWorld& world ) override
        {
            GameObjectManager& manager = world.getObjectManager();
            GameObject*        pMatch  = manager.createGameObject( hashed_string( "Match" ) );
            pMatch->addComponent<SceneComponent>();
            HideSeekTestAccess::addPlayerTag( *pMatch->addComponent<HideSeekComponent>() );
            pMatch->addComponent<HideSeekNetSessionComponent>();
            for ( uint32 index = 0; index < kPlayerCount; ++index )
            {
                GameObject* pPlayer = manager.createGameObject( hashed_string( kArrPlayerName[index] ) );
                pPlayer->addComponent<SceneComponent>()->setLocalPosition( float3{ kSpacing * static_cast<float32>( index ), 0.0f, 0.0f } );
                pPlayer->addTag( "HideSeek.Player"_tag );
                pPlayer->addComponent<PaintColorComponent>();
                pPlayer->addComponent<HideSeekViewComponent>();
                // 클라이언트 월드에는 폰을 두지 않는다 — 세션이 빈 입력을 덮어쓰지 않아 테스트가 보낸 입력이 남는다(예측 테스트만 1 번 자리에 둔다).
                const bool bClientSeat = _bClientPawn && index == 1;
                if ( world.isServer() || bClientSeat )
                    pPlayer->addComponent<PawnComponent>()->setButtonNames( { hashed_string( "HS.Brush" ) } );
            }
            return nullptr;
        }
    };

    /** @brief 왕복 지연이 있는 회선입니다. */
    NetSimulationLinkConditions makeLatency( int64 milliseconds )
    {
        NetEmulationConditions conditions;
        conditions._latency = Duration::fromMilliseconds( milliseconds );
        return NetSimulationLinkConditionsTestAccess::makeSymmetric( conditions );
    }

    float32 getPlayerX( NetSimulationWorld& world, uint32 index )
    { return HideSeekNetSimulationGame::findPlayer( world, index )->getPrimarySceneComponent()->getWorldPosition()._x; }

    void setPlayerX( NetSimulationWorld& world, uint32 index, float32 x )
    {
        SceneComponent* pScene   = HideSeekNetSimulationGame::findPlayer( world, index )->getPrimarySceneComponent();
        float3          position = pScene->getWorldPosition();
        position._x              = x;
        pScene->setLocalPosition( position );
    }
} // namespace

/** @brief [HideSeekNetSimulationTest] 첫 참가자가 판을 나가도 1 번 자리의 원격 붓칠은 같은 몸에 남고, 클라이언트의 그 몸에 닿는다 */
SW_TEST_CASE( HideSeekNetSimulationTest, RemoteBrushReachesItsSeatAfterAPlayerLeaves, ._timeout = Duration::fromSeconds( 120 ) )
{
    constexpr uint32 kConnectTickLimit = 600;
    constexpr uint32 kWarmUpTicks      = 20;
    constexpr uint32 kPaintTickLimit   = 300;

    SW_EXPECT_LOG( "Control.IntentButtonNotInInputMap" ); // 클라이언트의 감독이 플레이어 조종자에게 폰을 쥐이는데 테스트에는 입력 맵이 없다
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" );

    HideSeekNetSimulationGame game;
    NetSimulationHarness      harness;
    SceneSubsystem&           sceneManager = GameInstanceSubsystem::getSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( harness.initialize( sceneManager.getSceneEngineSubsystems(), NetSimulationDesc{}, &game ) );
    const expected<int32> client = harness.addClient( NetSimulationLinkConditions{} );
    SW_REQUIRE_TRUE( client.has_value() );
    int32 worldIndex = *client;
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &HideSeekNetSimulationGame::isEveryClientConnected, nullptr, kConnectTickLimit ).has_value() );
    harness.stepTicks( kWarmUpTicks );

    GameObject* pFirstPlayer = HideSeekNetSimulationGame::findPlayer( NetSimulationHarnessTestAccess::getServer( harness ), 0 );
    SW_REQUIRE_NOT_NULL( pFirstPlayer );
    pFirstPlayer->getPrimarySceneComponent()->setLocalPosition( float3{ 0.0f, 0.0f, HideSeekNetSimulationGame::kOutside } );
    harness.stepTicks( kWarmUpTicks );

    NetSimulationWorld* pClient = NetSimulationHarnessTestAccess::findClient( harness, worldIndex );
    SW_REQUIRE_NOT_NULL( pClient );
    // 자리를 받은 컴포넌트의 세션으로 보낸다. 따로 만든 세션은 자리를 몰라 아무것도 보내지 않는다.
    GameObject* pMatch = pClient->getObjectManager().findGameObjectByName( hashed_string( "Match" ) );
    SW_REQUIRE_NOT_NULL( pMatch );
    SeatNetSessionComponent* pNet = pMatch->getComponent<HideSeekNetSessionComponent>();
    SW_REQUIRE_NOT_NULL( pNet );
    SeatSessionClient& sender = test::ReflectedFieldRead::edit<SeatSessionClient>( *pNet, "_client" );
    SW_REQUIRE_TRUE( sender.getSeat() != SeatSessionMessage::kNoSeat );
    SeatInput input;
    input._buttonMask = 1u; // HS.Brush 를 누르고 있다
    sender.sendInput( input );

    SW_EXPECT_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &HideSeekNetSimulationGame::hasRemoteStroke, &worldIndex, kPaintTickLimit ).has_value() );
    SW_EXPECT_EQUAL( size_t{ 1 }, HideSeekNetSimulationGame::countStrokes( *pClient, 1 ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, HideSeekNetSimulationGame::countStrokes( *pClient, 2 ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, HideSeekNetSimulationGame::countStrokes( NetSimulationHarnessTestAccess::getServer( harness ), 2 ) );
}

/** @brief [HideSeekNetSimulationTest] 남의 몸은 상태 사이(4 틱)에도 틱마다 조금씩 가고, 순간 이동은 사이를 잇지 않는다 */
SW_TEST_CASE( HideSeekNetSimulationTest, RemoteBodyIsInterpolatedBetweenStates, ._timeout = Duration::fromSeconds( 120 ) )
{
    constexpr uint32  kConnectTickLimit = 600;
    constexpr uint32  kWarmUpTicks      = 60; ///< 걷는 동안 판 반경(30 m) 안에 있다
    constexpr uint32  kMeasureTicks     = 40;
    constexpr uint32  kArriveTickLimit  = 120;
    constexpr float32 kStep             = 0.1f; ///< 틱마다 6 m/s
    constexpr float32 kJump             = 50.0f;
    constexpr float32 kTolerance        = 0.01f;

    SW_EXPECT_LOG( "Control.IntentButtonNotInInputMap" ); // 서버의 감독이 호스트 폰을 플레이어 조종자에게 돌려주는데 테스트에는 입력 맵이 없다
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" );

    HideSeekNetSimulationGame game;
    NetSimulationHarness      harness;
    SceneSubsystem&           sceneManager = GameInstanceSubsystem::getSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( harness.initialize( sceneManager.getSceneEngineSubsystems(), NetSimulationDesc{}, &game ) );
    const expected<int32> client = harness.addClient( makeLatency( 80 ) );
    SW_REQUIRE_TRUE( client.has_value() );
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &HideSeekNetSimulationGame::isEveryClientConnected, nullptr, kConnectTickLimit ).has_value() );
    NetSimulationWorld* pClient = NetSimulationHarnessTestAccess::findClient( harness, *client );
    SW_REQUIRE_NOT_NULL( pClient );

    float32    serverX     = getPlayerX( NetSimulationHarnessTestAccess::getServer( harness ), 2 );
    const auto advanceHost = [&harness, &serverX]()
    {
        serverX += kStep;
        setPlayerX( NetSimulationHarnessTestAccess::getServer( harness ), 2, serverX );
        harness.stepTicks( 1 );
    };
    for ( uint32 tick = 0; tick < kWarmUpTicks; ++tick )
    {
        advanceHost();
    }
    uint32  movedTicks = 0;
    float32 previous   = getPlayerX( *pClient, 2 );
    for ( uint32 tick = 0; tick < kMeasureTicks; ++tick )
    {
        advanceHost();
        const float32 current = getPlayerX( *pClient, 2 );
        const float32 moved   = current - previous;
        previous              = current;
        SW_EXPECT_TRUE( -kTolerance <= moved && moved <= kStep * 2.5f ); // 보간 없이는 4 틱마다 4 걸음을 한 번에 간다
        if ( moved > kStep * 0.5f )
            ++movedTicks;
    }
    SW_EXPECT_TRUE( movedTicks >= kMeasureTicks * 3 / 4 );

    const float32 before = previous;
    serverX += kJump;
    setPlayerX( NetSimulationHarnessTestAccess::getServer( harness ), 2, serverX );
    bool bArrived = false;
    for ( uint32 tick = 0; tick < kArriveTickLimit && bArrived == false; ++tick )
    {
        harness.stepTicks( 1 );
        const float32 current  = getPlayerX( *pClient, 2 );
        const bool    bBetween = before + kJump * 0.25f < current && current < before + kJump * 0.75f;
        bArrived               = current > before + kJump * 0.75f;
        SW_EXPECT_TRUE( bBetween == false );
    }
    SW_EXPECT_TRUE( bArrived );
}

/** @brief [HideSeekNetSimulationTest] 지연이 있어도 예측한 내 걸음은 되돌리지 않고, 서버가 옮긴 몫만큼만 고친다 */
SW_TEST_CASE( HideSeekNetSimulationTest, LocalBodyIsCorrectedOnlyByTheServerDifference, ._timeout = Duration::fromSeconds( 120 ) )
{
    constexpr uint32  kConnectTickLimit = 600;
    constexpr uint32  kWarmUpTicks      = 60; ///< 걷는 동안 판 반경(30 m) 안에 있다
    constexpr uint32  kMeasureTicks     = 40;
    constexpr uint32  kCatchUpTicks     = 60;
    constexpr float32 kStep             = 0.1f;
    constexpr float32 kPush             = 1.0f;
    constexpr float32 kMatchTolerance   = 0.25f;
    constexpr float32 kStepTolerance    = 0.01f;

    SW_EXPECT_LOG( "Control.IntentButtonNotInInputMap" );
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" );

    HideSeekNetSimulationGame game;
    game._bClientPawn = true;
    NetSimulationHarness harness;
    SceneSubsystem&      sceneManager = GameInstanceSubsystem::getSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( harness.initialize( sceneManager.getSceneEngineSubsystems(), NetSimulationDesc{}, &game ) );
    const expected<int32> client = harness.addClient( makeLatency( 100 ) );
    SW_REQUIRE_TRUE( client.has_value() );
    SW_REQUIRE_TRUE( NetSimulationHarnessTestAccess::stepUntil( harness, &HideSeekNetSimulationGame::isEveryClientConnected, nullptr, kConnectTickLimit ).has_value() );
    NetSimulationWorld* pClient = NetSimulationHarnessTestAccess::findClient( harness, *client );
    SW_REQUIRE_NOT_NULL( pClient );

    GameObject* pServerMatch = NetSimulationHarnessTestAccess::getServer( harness ).getObjectManager().findGameObjectByName( hashed_string( "Match" ) );
    GameObject* pClientMatch = pClient->getObjectManager().findGameObjectByName( hashed_string( "Match" ) );
    SW_REQUIRE_NOT_NULL( pServerMatch );
    SW_REQUIRE_NOT_NULL( pClientMatch );
    HideSeekNetSessionComponent* pServerNet = pServerMatch->getComponent<HideSeekNetSessionComponent>();
    HideSeekNetSessionComponent* pClientNet = pClientMatch->getComponent<HideSeekNetSessionComponent>();
    SW_REQUIRE_NOT_NULL( pServerNet );
    SW_REQUIRE_NOT_NULL( pClientNet );

    // 이동기 대신 테스트가 걷는다: 클라이언트는 자리를 받은 뒤 프레임마다 한 걸음, 서버는 지난 갱신에 넣은 입력 차례만큼 간 자리에 둔다.
    const float32 base    = getPlayerX( NetSimulationHarnessTestAccess::getServer( harness ), 1 );
    float32       pushed  = 0.0f;
    const auto    advance = [&]()
    {
        if ( pClientNet->getLocalSeat() != SeatSessionMessage::kNoSeat )
            setPlayerX( *pClient, 1, getPlayerX( *pClient, 1 ) + kStep );
        const uint32 applied = test::ReflectedFieldRead::readReference<SeatPawnReplicationServer>( *pServerNet, "_replicationServer" ).getAppliedInput( 1 );
        if ( applied != 0 )
            setPlayerX( NetSimulationHarnessTestAccess::getServer( harness ), 1, base + kStep * static_cast<float32>( applied ) + pushed );
        harness.stepTicks( 1 );
    };
    for ( uint32 tick = 0; tick < kWarmUpTicks; ++tick )
    {
        advance();
    }
    float32 previous = getPlayerX( *pClient, 1 );
    for ( uint32 tick = 0; tick < kMeasureTicks; ++tick )
    {
        advance();
        const float32 current = getPlayerX( *pClient, 1 );
        SW_EXPECT_NEAR( kStep, current - previous, kStepTolerance ); // 지연만큼 뒤의 서버 자리로 끌려가지 않는다
        previous = current;
    }

    pushed = kPush;
    for ( uint32 tick = 0; tick < kCatchUpTicks; ++tick )
    {
        advance();
    }
    const SeatPawnReplicationClient& replicationClient = test::ReflectedFieldRead::readReference<SeatPawnReplicationClient>( *pClientNet, "_replicationClient" );
    const uint32                     sequence          = test::ReflectedFieldRead::read<uint32>( replicationClient, "_predictedSequence" );
    SW_EXPECT_NEAR( base + kStep * static_cast<float32>( sequence ) + kPush, getPlayerX( *pClient, 1 ), kMatchTolerance );
}

SW_TEST_FILE_END()
