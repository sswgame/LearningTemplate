// HideSeekNetSimTest — 숨바꼭질 여러 사람 플레이를 서버 월드와 클라이언트 월드 둘로 돌린다: 원격 붓칠이 클라이언트 몸에 닿고, 참가자가 판을 나가도 자리가 밀리지 않는다(nogpu, 루프백).
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Dev/Game/Network/NetSimulation/NetSimHarness.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Network/SeatSessionMessage.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/HideSeekAvatarComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/HideSeekComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/HideSeekNetSessionComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/PaintColorComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

namespace sw
{
    /** @brief 씬 파일 없이 판을 세우려고 참가자 태그를 넣습니다. */
    struct HideSeekTestAccess
    {
        static void addPlayerTag( HideSeekComponent& game ) { game._playerTags.addTag( "HideSeek.Player"_tag ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestHideSeekNetSim )

using namespace sw;

namespace
{
    struct HideSeekNetSimGame final : public INetSimGame
    {
        static constexpr uint32      kPlayerCount = 3;
        static constexpr float32     kSpacing     = 8.0f; ///< 잡는 반지름보다 멀다
        static constexpr float32     kOutside     = 200.0f;
        static constexpr const utf8* kArrPlayerName[kPlayerCount]{ "Player0", "Player1", "Player2" };

        static GameObject* findPlayer( NetSimWorld& world, uint32 index ) { return world.getObjectManager().findGameObjectByName( hashed_string( kArrPlayerName[index] ) ); }

        static size_t countStrokes( NetSimWorld& world, uint32 index )
        {
            const GameObject*          pPlayer = findPlayer( world, index );
            const PaintColorComponent* pPaint  = pPlayer != nullptr ? pPlayer->getComponent<PaintColorComponent>() : nullptr;
            return pPaint != nullptr ? pPaint->getStrokes().size() : 0;
        }

        static bool isEveryClientConnected( const NetSimHarness& harness, void* /*pContext*/ ) { return harness.isEveryClientConnected(); }

        /** @brief 클라이언트 월드(번호 @p pContext)의 1 번 자리 몸에 붓 자국이 닿았으면 참입니다. */
        static bool hasRemoteStroke( const NetSimHarness& harness, void* pContext )
        {
            NetSimWorld* pWorld = harness.findClient( *static_cast<const int32*>( pContext ) );
            return pWorld != nullptr && countStrokes( *pWorld, 1 ) > 0;
        }

        unique_ptr<INetSimSession> createSession( NetSimWorld& world ) override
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
                pPlayer->addComponent<HideSeekAvatarComponent>();
                // 클라이언트 월드에는 폰을 두지 않는다 — 세션이 빈 입력을 덮어쓰지 않아 테스트가 보낸 입력이 남는다.
                if ( world.isServer() )
                    pPlayer->addComponent<PawnComponent>()->setButtonNames( { hashed_string( "HS.Brush" ) } );
            }
            return nullptr;
        }
    };
} // namespace

/** @brief [HideSeekNetSimTest] 첫 참가자가 판을 나가도 1 번 자리의 원격 붓칠은 같은 몸에 남고, 클라이언트의 그 몸에 닿는다 */
SW_TEST_CASE( HideSeekNetSimTest, RemoteBrushReachesItsSeatAfterAPlayerLeaves, ._timeout = Duration::fromSeconds( 120 ) )
{
    constexpr uint32 kConnectTickLimit = 600;
    constexpr uint32 kWarmUpTicks      = 20;
    constexpr uint32 kPaintTickLimit   = 300;

    SW_EXPECT_LOG( "Control.IntentButtonNotInInputMap" ); // 클라이언트의 감독이 플레이어 조종자에게 폰을 쥐이는데 테스트에는 입력 맵이 없다
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" );

    HideSeekNetSimGame game;
    NetSimHarness      harness;
    SceneSubsystem&    sceneManager = game::getSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( harness.initialize( sceneManager.getSceneEngineSubsystems(), NetSimDesc{}, &game ) );
    const expected<int32> client = harness.addClient( NetSimLinkConditions{} );
    SW_REQUIRE_TRUE( client.has_value() );
    int32 worldIndex = *client;
    SW_REQUIRE_TRUE( harness.stepUntil( &HideSeekNetSimGame::isEveryClientConnected, nullptr, kConnectTickLimit ).has_value() );
    harness.stepTicks( kWarmUpTicks );

    GameObject* pFirstPlayer = HideSeekNetSimGame::findPlayer( harness.getServer(), 0 );
    SW_REQUIRE_NOT_NULL( pFirstPlayer );
    pFirstPlayer->getPrimarySceneComponent()->setLocalPosition( float3{ 0.0f, 0.0f, HideSeekNetSimGame::kOutside } );
    harness.stepTicks( kWarmUpTicks );

    NetSimWorld* pClient = harness.findClient( worldIndex );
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

    SW_EXPECT_TRUE( harness.stepUntil( &HideSeekNetSimGame::hasRemoteStroke, &worldIndex, kPaintTickLimit ).has_value() );
    SW_EXPECT_EQUAL( size_t{ 1 }, HideSeekNetSimGame::countStrokes( *pClient, 1 ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, HideSeekNetSimGame::countStrokes( *pClient, 2 ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, HideSeekNetSimGame::countStrokes( harness.getServer(), 2 ) );
}

SW_TEST_FILE_END()
