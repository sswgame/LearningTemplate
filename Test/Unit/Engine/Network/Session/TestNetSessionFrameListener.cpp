#include "pch.h"

#include "Core/Log/Logger.h"

#include "Engine/Base/Frame/EngineFrameListener.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetSessionSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestNetSessionFrameListener )

using namespace sw;

namespace
{
    struct NetSessionFrameListenerTestUtil
    {
        /** @brief 지금 시계가 프레임 @p number 이면 true 입니다. */
        static bool isFrameClock( uint64 number )
        {
            LogClock   clock      = LogClock::Tick;
            uint64     readNumber = 0;
            const bool bHasClock  = Logger::tryGetClockNumber( clock, readNumber );
            return bHasClock && clock == LogClock::Frame && readNumber == number;
        }

        static bool hasClock()
        {
            LogClock clock  = LogClock::Tick;
            uint64   number = 0;
            return Logger::tryGetClockNumber( clock, number );
        }
    };
} // namespace

/** @brief [NetSessionFrameListenerTest] 세션이 서버이면 프레임 앞 훅이 로그 시계를 프레임 번호로 맞추고, 서버가 아니게 되면 뗀다. 처음부터 서버가 아니면 건드리지 않는다 */
SW_TEST_CASE( NetSessionFrameListenerTest, ListenHostShowsTheFrameClock )
{
    using Util = NetSessionFrameListenerTestUtil;
    Logger::clearClockNumber();

    NetSessionSubsystem session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    const EngineFrameListener listener = session.makeClientHostFrameListener();
    EngineFrameContext     context{};

    listener._onFrameBegin( context ); // 프레임 0 — 세션이 닫혀 있다
    SW_EXPECT_FALSE( Util::hasClock() );

    NetSessionParams params;
    params._role = NetSessionRole::Server; // 포트 0 — 운영체제가 고른다
    SW_REQUIRE_TRUE( session.initialize( params ) );

    listener._onFrameBegin( context ); // 프레임 1
    SW_EXPECT_TRUE( Util::isFrameClock( 1 ) );
    listener._onFrameBegin( context ); // 프레임 2
    SW_EXPECT_TRUE( Util::isFrameClock( 2 ) );

    session.shutdown();
    listener._onFrameBegin( context );
    SW_EXPECT_FALSE( Util::hasClock() );

    Logger::clearClockNumber();
}

/** @brief [NetSessionFrameListenerTest] 프레임 끝 훅은 종료 코드를 정하지 않고, 서버 틱을 모르는 세션에서는 상태 해시를 남기지 않는다 */
SW_TEST_CASE( NetSessionFrameListenerTest, FrameEndDoesNotAskToQuit )
{
    NetSessionSubsystem session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    const EngineFrameListener listener = session.makeClientHostFrameListener();
    EngineFrameContext     context{};
    SW_EXPECT_FALSE( listener._onFrameEnd( context ).has_value() ); // 종료 코드를 내지 않는다(kEngineFrameRunning)
}

/** @brief [NetSessionFrameListenerTest] 서버 루프가 끝낸 틱을 세션이 들어, 이력 · 보내기가 읽는 `tryGetServerTick` 이 그 틱을 준다. 세션을 열지 않은 서버도 같고, 닫으면 잊는다 */
SW_TEST_CASE( NetSessionFrameListenerTest, FinishedServerTickIsTheSessionTick )
{
    NetSessionSubsystem session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    uint64 tick = 0;
    SW_EXPECT_FALSE( NetSessionSubsystemTestAccess::tryGetServerTick( session, tick ) );

    session.finishServerTick( 7 ); // 세션을 열지 않은 서버
    SW_REQUIRE_TRUE( NetSessionSubsystemTestAccess::tryGetServerTick( session, tick ) );
    SW_EXPECT_EQUAL( static_cast<uint64>( 7 ), tick );

    NetSessionParams params;
    params._role = NetSessionRole::Server; // 포트 0: 운영체제가 고른다
    SW_REQUIRE_TRUE( session.initialize( params ) );
    session.finishServerTick( 8 );
    SW_REQUIRE_TRUE( NetSessionSubsystemTestAccess::tryGetServerTick( session, tick ) );
    SW_EXPECT_EQUAL( static_cast<uint64>( 8 ), tick );

    session.shutdown();
    SW_EXPECT_FALSE( NetSessionSubsystemTestAccess::tryGetServerTick( session, tick ) );
}

/** @brief [NetSessionFrameListenerTest] 결함: 클라이언트 세션을 닫거나 서버로 다시 연 뒤에도 `getServerAddress` 가 옛 서버 주소를 줬다(감사 NW-05) */
SW_TEST_CASE( NetSessionFrameListenerTest, ClosedClientForgetsTheServerAddress )
{
    NetSessionSubsystem session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    NetSessionParams clientParams;
    clientParams._role          = NetSessionRole::Client;
    clientParams._serverAddress = NetAddress::makeLoopback( NetSessionParams::kDefaultPort ); // 붙지 않아도 된다 — 주소만 본다
    SW_REQUIRE_TRUE( session.initialize( clientParams ) );
    SW_EXPECT_TRUE( session.getServerAddress() == clientParams._serverAddress );

    session.shutdown();
    SW_EXPECT_TRUE( session.getServerAddress() == NetAddress{} );

    SW_REQUIRE_TRUE( session.initialize( clientParams ) );
    NetSessionParams serverParams;
    serverParams._role = NetSessionRole::Server; // 포트 0: 운영체제가 고른다
    SW_REQUIRE_TRUE( session.initialize( serverParams ) );
    SW_EXPECT_TRUE( session.getServerAddress() == NetAddress{} );
    session.shutdown();
}

SW_TEST_FILE_END()
