// DebugDrawDevCommandsTest — `screen.message` 가 엔진의 디버그 드로우 큐에 화면 고정 줄을 띄운다(nogpu).
#include "pch.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/DebugDraw/DebugDrawQueueSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestDebugDrawDevCommands )

using namespace sw;

/** @brief [DebugDrawDevCommandsTest] 글과 시간을 받아 한 줄을 띄우고, 0 이하의 시간은 거절한다 */
SW_TEST_CASE( DebugDrawDevCommandsTest, ScreenMessageShowsALineForTheGivenTime )
{
    DebugDrawQueueSubsystem& queue = engine::EngineScopeUtil::getSubsystem<DebugDrawQueueSubsystem>();
    DebugDrawQueueSubsystemTestAccess::clear( queue );
    const DevCommandRegistration* const pCommand = engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>().findCommand( "screen.message" );
    SW_REQUIRE_NOT_NULL( pCommand );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::runTokens( *pCommand, { "screen.message", "late", "0" } ).has_value() );
    SW_EXPECT_TRUE( DevCommandRegistrySubsystem::runTokens( *pCommand, { "screen.message", "hello there", "2" } ).has_value() );

    DebugDrawQueueSubsystemTestAccess::endFrame( queue, GameSeconds{ 1.0f } );
    const size_t shownCount = queue.getVisibleScreenMessages().size();
    const string shownText  = shownCount == 1 ? queue.getVisibleScreenMessages()[0]._text : string{};
    DebugDrawQueueSubsystemTestAccess::clear( queue ); // 다음 케이스에 줄을 남기지 않는다
    SW_EXPECT_EQUAL( size_t( 1 ), shownCount );
    SW_EXPECT_EQUAL( string( "hello there" ), shownText );
}

SW_TEST_FILE_END()
