#include "pch.h"

#include "Editor/Panels/Session/Multiplayer/Model/MultiplayerSessionViewModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMultiplayerSessionArguments )

using namespace sw;
using namespace sw::editor;

// 인자를 모두 읽은 뒤 한 번에 넣는다. 뒤 인자가 틀리면 앞 인자(`listen`)의 변경도 다음 Play 구성에 남지 않는다.
SW_TEST_CASE( MultiplayerSessionArgumentsTest, StartArgumentsApplyAllOrNothing )
{
    EditorNetPlayParams params{};
    params._mode        = EditorNetMode::DedicatedServer;
    params._clientCount = 2;
    string scenePath    = "unchanged";

    SW_EXPECT_FALSE( MultiplayerSessionViewModel::parseStartArguments( { "listen", "3", "bogus" }, params, scenePath ) );
    SW_EXPECT_TRUE( params._mode == EditorNetMode::DedicatedServer );
    SW_EXPECT_EQUAL( 2, params._clientCount );
    SW_EXPECT_EQUAL( string( "unchanged" ), scenePath );

    SW_EXPECT_FALSE( MultiplayerSessionViewModel::parseStartArguments( { "listen", "scene=" }, params, scenePath ) );
    SW_EXPECT_TRUE( params._mode == EditorNetMode::DedicatedServer );

    SW_REQUIRE_TRUE( MultiplayerSessionViewModel::parseStartArguments( { "listen", "3", "scene=game/a.scene.xml" }, params, scenePath ) );
    SW_EXPECT_TRUE( params._mode == EditorNetMode::ListenHost );
    SW_EXPECT_EQUAL( 3, params._clientCount );
    SW_EXPECT_EQUAL( string( "game/a.scene.xml" ), scenePath );
}

SW_TEST_FILE_END()
