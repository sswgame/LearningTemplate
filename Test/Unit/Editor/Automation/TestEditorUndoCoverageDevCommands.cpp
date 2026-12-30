// EditorUndoCoverageDevCommands — 규모 무대 명령(`editor.undoScaleScene`)이 개수 인자를 공용 개수 읽기의 상한까지만 받는지.
#include "pch.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorUndoCoverageDevCommands )

using namespace sw;

/**
 * @brief [EditorUndoCoverageDevCommandsTest] 상한을 넘는 수 · 0 · 숫자가 아닌 글은 씬을 보기 전에 인자 오류(까닭 없는 실패)인지 검증
 * @details 상한 없이 받으면 큰 수 하나가 그만큼 오브젝트를 만들고 목록을 예약한다. 고치기 전에는 씬을 먼저 보고 "usage" 까닭을 붙인 실패라 까닭이 비지 않는다.
 */
SW_TEST_CASE( EditorUndoCoverageDevCommandsTest, ScaleSceneRejectsCountsPastTheLimit )
{
    const DevCommandRegistration* pCommand = editor::EditorSubsystem::getSubsystem<DevCommandRegistrySubsystem>().findCommand( "editor.undoScaleScene" );
    SW_REQUIRE_TRUE( pCommand != nullptr );
    for ( const utf8* pCount : { "4294967296000", "0", "many" } )
    {
        const DevCommandResult result = DevCommandRegistrySubsystem::runTokens( *pCommand, vector<string>{ "editor.undoScaleScene", pCount } );
        SW_REQUIRE_FALSE( result.has_value() );
        SW_EXPECT_TRUE_MSG( result.error()._reason.empty(), pCount );
    }
}

SW_TEST_FILE_END()
