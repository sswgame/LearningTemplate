#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Features/NetSimulation/NetSimulationSampleGame.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationGameRegistry.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Network/Session/Interface/NetSimulationHarnessTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestNetSimulationSampleGame )

// NetSimulationSampleGameTest — 본보기 게임을 화면 없는 하니스(월드가 씬을 가진다)로 돌린다: 연결마다 아바타 하나, 초점 월드의 입력만 움직임, 아레나 벽, 클라이언트 수렴, 이탈의 뒷정리.

using namespace sw;

namespace
{
    /** @struct NetSimulationSampleGameTestAccess @brief `NetSimulationSampleGame` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetSimulationSampleGameTestAccess
    {
        static constexpr const utf8* kFindAvatar = "findAvatar";

        static GameObject* findAvatar( NetSimulationWorld& world, uint32 netObjectID ) { return test::ReflectedMethod<GameObject*( NetSimulationWorld&, uint32 )>::callStatic<NetSimulationSampleGame>( kFindAvatar, world, netObjectID ); }
    };

    constexpr uint32 kConnectTickLimit  = 600;
    constexpr uint32 kFirstNetObjectID  = 1; ///< 첫 연결(0)의 아바타(복제 객체 id = 연결 id + 1)
    constexpr uint32 kSecondNetObjectID = 2;

    struct NetSimulationSampleGameTestUtil
    {
        /** @brief 오른쪽으로 계속 가는 입력입니다. 입력 초점이 있는 월드에서만 불립니다. */
        static float2 moveRight( const NetSimulationWorld& world )
        {
            (void)world;
            return float2{ 1.0f, 0.0f };
        }

        static bool isEveryLoopbackClientConnected( const NetSimulationHarness& harness, void* pContext )
        {
            (void)pContext;
            return NetSimulationHarnessTestAccess::isEveryClientConnected( harness );
        }

        [[nodiscard]] static bool findAvatarX( NetSimulationWorld& world, uint32 netObjectID, float32& outX )
        {
            const GameObject* pAvatar = NetSimulationSampleGameTestAccess::findAvatar( world, netObjectID );
            if ( pAvatar == nullptr || pAvatar->getPrimarySceneComponent() == nullptr )
                return false;
            outX = pAvatar->getPrimarySceneComponent()->getWorldPosition()._x;
            return true;
        }
    };

    /** @brief 클라이언트 둘이 붙은 하니스입니다. 아바타가 서는 데 몇 틱 더 돌립니다. */
    struct SampleHarnessFixture
    {
        NetSimulationSampleGame _game;
        NetSimulationHarness    _harness{};
        int32                   _firstClient{ 0 }; ///< 월드 번호(1 부터) — 0 은 만들지 못했다(위 단언이 진다)
        int32                   _secondClient{ 0 };

        SampleHarnessFixture()
            : _game{
                  NetSimulationSampleGame::Settings{ 8.0f, 5.0f, &NetSimulationSampleGameTestUtil::moveRight }
        }
        {
            SceneSubsystem& sceneManager = GameInstanceSubsystem::getSubsystem<SceneSubsystem>();
            const bool      bStarted     = _harness.initialize( sceneManager.getSceneEngineSubsystems(), NetSimulationDesc{}, &_game );
            SW_EXPECT_TRUE( bStarted );
            const expected<int32> firstClient  = _harness.addClient( NetSimulationLinkConditions{} );
            const expected<int32> secondClient = _harness.addClient( NetSimulationLinkConditions{} );
            SW_EXPECT_TRUE( firstClient.has_value() && secondClient.has_value() );
            _firstClient  = firstClient.value_or( 0 );
            _secondClient = secondClient.value_or( 0 );
            SW_EXPECT_TRUE( NetSimulationHarnessTestAccess::stepUntil( _harness, &NetSimulationSampleGameTestUtil::isEveryLoopbackClientConnected, nullptr, kConnectTickLimit ).has_value() );
            _harness.stepTicks( 10 );
        }
    };
} // namespace

SW_TEST_CASE( NetSimulationSampleGameTest, EveryConnectionGetsAnAvatarInEveryWorld, ._timeout = Duration::fromSeconds( 60 ) )
{
    SampleHarnessFixture        fixture;
    vector<NetSimulationWorld*> listClient;
    NetSimulationHarnessTestAccess::collectClients( fixture._harness, listClient );
    SW_REQUIRE_EQUAL( size_t( 2 ), listClient.size() );

    float32 x = 0.0f;
    SW_EXPECT_TRUE( NetSimulationSampleGameTestUtil::findAvatarX( NetSimulationHarnessTestAccess::getServer( fixture._harness ), kFirstNetObjectID, x ) );
    SW_EXPECT_TRUE( NetSimulationSampleGameTestUtil::findAvatarX( NetSimulationHarnessTestAccess::getServer( fixture._harness ), kSecondNetObjectID, x ) );
    for ( NetSimulationWorld* pClient : listClient )
    {
        SW_EXPECT_TRUE( NetSimulationSampleGameTestUtil::findAvatarX( *pClient, kFirstNetObjectID, x ) );
        SW_EXPECT_TRUE( NetSimulationSampleGameTestUtil::findAvatarX( *pClient, kSecondNetObjectID, x ) );
    }
    SW_EXPECT_NULL( NetSimulationSampleGameTestAccess::findAvatar( NetSimulationHarnessTestAccess::getServer( fixture._harness ), 3 ) ); // 서버 자신의 아바타는 없다
}

/** @brief 초점 없는 월드의 입력은 읽지 않는다. 초점을 받은 클라이언트의 아바타 하나만 움직이고 벽에서 멈춘다. 초점을 놓으면 선다. */
SW_TEST_CASE( NetSimulationSampleGameTest, OnlyTheFocusedClientMovesAndStopsAtTheWall, ._timeout = Duration::fromSeconds( 60 ) )
{
    SampleHarnessFixture fixture;
    NetSimulationWorld&  server      = NetSimulationHarnessTestAccess::getServer( fixture._harness );
    float32              firstStart  = 0.0f;
    float32              secondStart = 0.0f;
    SW_REQUIRE_TRUE( NetSimulationSampleGameTestUtil::findAvatarX( server, kFirstNetObjectID, firstStart ) );
    SW_REQUIRE_TRUE( NetSimulationSampleGameTestUtil::findAvatarX( server, kSecondNetObjectID, secondStart ) );

    fixture._harness.stepTicks( 60 ); // 초점 없음
    float32 firstX  = 0.0f;
    float32 secondX = 0.0f;
    SW_REQUIRE_TRUE( NetSimulationSampleGameTestUtil::findAvatarX( server, kFirstNetObjectID, firstX ) );
    SW_REQUIRE_TRUE( NetSimulationSampleGameTestUtil::findAvatarX( server, kSecondNetObjectID, secondX ) );
    SW_EXPECT_EQUAL( firstStart, firstX );
    SW_EXPECT_EQUAL( secondStart, secondX );

    SW_REQUIRE_TRUE( fixture._harness.setInputFocus( fixture._firstClient ) );
    fixture._harness.stepTicks( 60 );
    SW_REQUIRE_TRUE( NetSimulationSampleGameTestUtil::findAvatarX( server, kFirstNetObjectID, firstX ) );
    SW_REQUIRE_TRUE( NetSimulationSampleGameTestUtil::findAvatarX( server, kSecondNetObjectID, secondX ) );
    const bool bFirstMoved  = firstX != firstStart;
    const bool bSecondMoved = secondX != secondStart;
    SW_EXPECT_TRUE( bFirstMoved != bSecondMoved ); // 어느 쪽이 첫 연결인지는 도착 순서다 — 하나만 움직인다

    fixture._harness.stepTicks( 600 ); // 5 m/s 로 10 초 — 벽(8 − 아바타 절반 0.5)을 넘길 시간이다
    const uint32 movedNetObjectID = bFirstMoved ? kFirstNetObjectID : kSecondNetObjectID;
    float32      wallX            = 0.0f;
    SW_REQUIRE_TRUE( NetSimulationSampleGameTestUtil::findAvatarX( server, movedNetObjectID, wallX ) );
    SW_EXPECT_NEAR( 7.5f, wallX, 0.001f );

    SW_REQUIRE_TRUE( fixture._harness.setInputFocus( -1 ) );
    fixture._harness.stepTicks( 30 );
    // 클라이언트는 받은 위치로 다가가 붙는다 — 멈춘 뒤 서버와 같은 값이다.
    vector<NetSimulationWorld*> listClient;
    NetSimulationHarnessTestAccess::collectClients( fixture._harness, listClient );
    for ( NetSimulationWorld* pClient : listClient )
    {
        float32 shownX = 0.0f;
        SW_REQUIRE_TRUE( NetSimulationSampleGameTestUtil::findAvatarX( *pClient, movedNetObjectID, shownX ) );
        SW_EXPECT_NEAR( wallX, shownX, 0.001f );
    }
}

/** @brief 등록할 때 뷰포트에 아레나 전체를 잡아 준다(기본 조정 값의 아레나). */
SW_TEST_CASE( NetSimulationSampleGameTest, RegistrationFramesTheArena )
{
    const NetSimulationSampleGame::Settings settings;
    const NetSimulationGameEntry*           pEntry = NetSimulationGameRegistry::find( NetSimulationSampleGame::kName );
    SW_REQUIRE_NOT_NULL( pEntry );
    SW_REQUIRE_TRUE( pEntry->_framing.has_value() );
    SW_EXPECT_NEAR( settings._arenaHalfSize * 3.0f, pEntry->_framing->_distance, 0.001f );
    SW_EXPECT_TRUE( pEntry->_framing->_floorSize > settings._arenaHalfSize * 2.0f ); // 바닥이 벽 밖으로 더 나간다
}

/** @brief 떠난 클라이언트의 아바타는 서버와 남은 클라이언트에서 사라진다. */
SW_TEST_CASE( NetSimulationSampleGameTest, LeavingClientsAvatarIsRemoved, ._timeout = Duration::fromSeconds( 60 ) )
{
    SampleHarnessFixture fixture;
    NetSimulationWorld&  server         = NetSimulationHarnessTestAccess::getServer( fixture._harness );
    float32              x              = 0.0f;
    const uint32         arrNetObject[] = { kFirstNetObjectID, kSecondNetObjectID };
    NetSimulationHarnessTestAccess::removeClient( fixture._harness, fixture._firstClient );
    fixture._harness.stepTicks( 30 );
    SW_EXPECT_EQUAL( 1, fixture._harness.getClientCount() );

    int32 serverAvatarCount = 0;
    for ( const uint32 netObjectID : arrNetObject )
    {
        serverAvatarCount += NetSimulationSampleGameTestUtil::findAvatarX( server, netObjectID, x ) ? 1 : 0;
    }
    SW_EXPECT_EQUAL( 1, serverAvatarCount );

    NetSimulationWorld* pRemaining = NetSimulationHarnessTestAccess::findClient( fixture._harness, fixture._secondClient );
    SW_REQUIRE_NOT_NULL( pRemaining );
    int32 clientAvatarCount = 0;
    for ( const uint32 netObjectID : arrNetObject )
    {
        clientAvatarCount += NetSimulationSampleGameTestUtil::findAvatarX( *pRemaining, netObjectID, x ) ? 1 : 0;
    }
    SW_EXPECT_EQUAL( 1, clientAvatarCount );
}

SW_TEST_FILE_END()
