/**
 * @file TestNetKitSimulationGames.cpp
 * @brief 넷 키트의 한 프로세스 재생 게임(`Kit: turn relay` · `Kit: lockstep` · `Kit: mmo`)을 화면 없는 하니스(서버 1 + 클라이언트 N)로 돌려 키트가 실제로 오가는지 본다.
 * @details 게임은 에디터와 같은 길(`NetSimulationGameRegistry` 의 이름)로 만든다 — 등록이 빠지면 부하 시나리오의 `netsim.start` 가 지는 자리다.
 *          씬을 푸는 두 게임(`Kit: destruction` · `Kit: paired animation`)은 메시 · 클립 에셋이 있어야 해 부하 시나리오(`editor.load.net_kits`)가 본다.
 */
#include "pch.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchValue.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationGameRegistry.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"

#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Network/Session/Interface/NetSimulationHarnessTestAccess.h"

SW_TEST_FILE_BEGIN( TestNetKitSimulationGames )

using namespace sw;

namespace
{
    constexpr uint32 kTickLimit = 900; ///< 조건 하나를 기다리는 틱 상한(60 Hz 로 15 초)

    /** @brief 월드 @p _worldIndex(0 = 서버)의 값 @p _pKey 가 @p _minValue 에 닿았는지 묻는 조건입니다. */
    struct ValueQuery
    {
        int32       _worldIndex{ 0 };
        const utf8* _pKey{ nullptr };
        float64     _minValue{ 0.0 };
    };

    struct NetKitSimulationTestUtil
    {
        /** @brief 이름으로 등록된 게임을 만듭니다. 없으면 빈 포인터입니다. */
        static unique_ptr<INetSimulationGame> createGame( string_view name )
        {
            for ( const NetSimulationGameEntry* const pEntry : NetSimulationGameRegistry::getGames() )
            {
                if ( pEntry->_name == name )
                    return pEntry->_pfnCreate();
            }
            return nullptr;
        }

        /** @brief 월드의 감시 값(`INetSimulationSession::readValue`)입니다. 월드 · 세션 · 값이 없으면 −1 입니다. */
        static float64 readValue( const NetSimulationHarness& harness, int32 worldIndex, string_view key )
        {
            AutomationWatchValue         value{};
            const NetSimulationWorld*    pWorld     = harness.findWorld( worldIndex );
            const INetSimulationSession* pSession   = pWorld != nullptr ? pWorld->getSession() : nullptr;
            const bool                   bValueRead = pSession != nullptr && pSession->readValue( key, value );
            if ( bValueRead == false || value._bText )
                return -1.0;
            return value._number;
        }

        static bool hasReached( const NetSimulationHarness& harness, void* pContext )
        {
            const ValueQuery& query = *static_cast<const ValueQuery*>( pContext );
            return readValue( harness, query._worldIndex, query._pKey ) >= query._minValue;
        }
    };

    /** @brief 게임 @p name 을 서버 하나와 클라이언트 @p clientCount 로 띄운 하니스입니다. */
    struct NetKitHarnessFixture
    {
        unique_ptr<INetSimulationGame> _pGame;
        NetSimulationHarness           _harness{};

        NetKitHarnessFixture( string_view name, int32 clientCount )
            : _pGame{ NetKitSimulationTestUtil::createGame( name ) }
        {
            SW_REQUIRE_NOT_NULL( _pGame.get() );
            SW_REQUIRE_TRUE( _harness.initialize( GameInstanceSubsystem::getSubsystem<SceneSubsystem>().getSceneEngineSubsystems(), NetSimulationDesc{}, _pGame.get() ) );
            for ( int32 index = 0; index < clientCount; ++index )
            {
                SW_REQUIRE_TRUE( _harness.addClient( NetSimulationLinkConditions{} ).has_value() );
            }
        }

        [[nodiscard]] bool waitValue( int32 worldIndex, const utf8* pKey, float64 minValue )
        {
            ValueQuery query{ worldIndex, pKey, minValue };
            return NetSimulationHarnessTestAccess::stepUntil( _harness, &NetKitSimulationTestUtil::hasReached, &query, kTickLimit ).has_value();
        }

        [[nodiscard]] float64 readValue( int32 worldIndex, const utf8* pKey ) const { return NetKitSimulationTestUtil::readValue( _harness, worldIndex, pKey ); }
    };
} // namespace

/**
 * @brief [NetKitSimulationTest] 턴 중계 게임: 두 클라이언트가 서버가 정한 방에 앉아 판이 시작하고, 번갈아 낸 행동이 서버 기록과 두 클라이언트에 같은 수로 쌓인다
 * @details 변이: 게임의 정책이 방을 열어 주지 않으면(기본 정책 — 하니스의 연결은 계정이 없다) 시작을 기다리다 진다. 제 차례가 아닌 쪽이 내거나 한쪽만 내면 기록이 넷에 닿지 않는다.
 */
SW_TEST_CASE( NetKitSimulationTest, TurnRelayClientsTakeTurns, ._timeout = Duration::fromSeconds( 120 ) )
{
    constexpr float64    kActionCount = 4.0;
    NetKitHarnessFixture fixture{ "Kit: turn relay", 2 };
    SW_REQUIRE_TRUE( fixture.waitValue( 0, "Started", 1.0 ) );
    SW_EXPECT_TRUE( fixture.waitValue( 0, "Actions", kActionCount ) );
    SW_EXPECT_TRUE( fixture.waitValue( 1, "Actions", kActionCount ) );
    SW_EXPECT_TRUE( fixture.waitValue( 2, "Actions", kActionCount ) );
    // 두 클라이언트는 다른 자리(0 · 1)에 앉았다.
    SW_EXPECT_EQUAL( 1.0, fixture.readValue( 1, "Seat" ) + fixture.readValue( 2, "Seat" ) );
    SW_EXPECT_EQUAL( 1.0, fixture.readValue( 1, "Started" ) );
}

/**
 * @brief [NetKitSimulationTest] 락스텝 게임: 서버 월드와 클라이언트 월드가 같은 입력으로 틱을 넘기고 체크섬이 갈리지 않는다
 * @details 서버는 클라이언트가 붙기 전에 낸 입력을 클라이언트의 첫 입력을 받고 다시 보낸다 — 다시 보내지 않으면 클라이언트가 0 번의 첫 틱을 영영 받지 못해 틱이 오르지 않는다.
 *          변이: 두 월드가 다른 차례로 입력을 접으면 `Desynced` 가 1 이다.
 */
SW_TEST_CASE( NetKitSimulationTest, LockstepWorldsAdvanceInStep, ._timeout = Duration::fromSeconds( 120 ) )
{
    constexpr float64    kLockstepTicks = 60.0;
    NetKitHarnessFixture fixture{ "Kit: lockstep", 1 };
    SW_REQUIRE_TRUE( fixture.waitValue( 1, "Tick", kLockstepTicks ) );
    SW_REQUIRE_TRUE( fixture.waitValue( 0, "Tick", kLockstepTicks ) );
    fixture._harness.stepTicks( 30 ); // 그 틱들의 체크섬이 오가 비교될 틈
    SW_EXPECT_EQUAL( 0.0, fixture.readValue( 0, "Desynced" ) );
    SW_EXPECT_EQUAL( 0.0, fixture.readValue( 1, "Desynced" ) );
}

/**
 * @brief [NetKitSimulationTest] MMO 게임: 클라이언트는 관심 반경 안의 생물을 모두 보고, 그 뒤로 갱신을 받는다
 * @details 변이: 서버가 연결의 관찰자를 정하지 않으면 보이는 것이 없고, 생물을 틱마다 올리지 않으면 갱신 수가 오르지 않는다.
 */
SW_TEST_CASE( NetKitSimulationTest, MMOClientSeesTheCreaturesAroundItsAvatar, ._timeout = Duration::fromSeconds( 120 ) )
{
    constexpr float64    kCreatureCount = 64.0; // 게임이 원에 올리는 생물 수(`MMONetSimulationGame::kCreatureCount`) — 아바타까지 세면 65 다
    NetKitHarnessFixture fixture{ "Kit: mmo", 1 };
    SW_REQUIRE_TRUE( fixture.waitValue( 1, "NetObjects", kCreatureCount ) );
    SW_EXPECT_EQUAL( kCreatureCount + 1.0, fixture.readValue( 0, "NetObjects" ) );
    SW_EXPECT_TRUE( fixture.readValue( 0, "Visible" ) >= kCreatureCount );
    SW_EXPECT_TRUE( fixture.waitValue( 1, "Updates", 100.0 ) );
}

SW_TEST_FILE_END()
