/**
 * @file TestEditorNetPlayServerArguments.cpp
 * @brief 전용 서버의 디버그 채널 토큰이 명령줄이 아니라 표준 입력 줄로 넘어가는지 봅니다(nogpu).
 */
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Dev/Tools/Console/DevConsole.h"
#include "Dev/Tools/DevToolsVariables.h"

#include "Editor/Base/Workspace/NetPlay/EditorNetPlayParams.h"
#include "Editor/Base/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/GlobalVariable/GlobalVariableManagerTestAccess.h"
#include "Unit/Dev/Tools/Console/DevConsoleTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorNetPlayServerArguments )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorNetPlaySessionSubsystemTestAccess @brief `EditorNetPlaySessionSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorNetPlaySessionSubsystemTestAccess
    {
        static constexpr const utf8* kMakeDedicatedServerArguments = "makeDedicatedServerArguments";
        static constexpr const utf8* kMakeDebugChannelTokenCommand = "makeDebugChannelTokenCommand";

        static vector<string> makeDedicatedServerArguments( uint16 listenPort, uint16 debugChannelPort, bool bStartPaused, string_view firstSceneArgument ) { return test::ReflectedMethod<vector<string>( uint16, uint16, bool, string_view )>::callStatic<EditorNetPlaySessionSubsystem>( kMakeDedicatedServerArguments, listenPort, debugChannelPort, bStartPaused, firstSceneArgument ); }
        static SecretText     makeDebugChannelTokenCommand( string_view token ) { return test::ReflectedMethod<SecretText( string_view )>::callStatic<EditorNetPlaySessionSubsystem>( kMakeDebugChannelTokenCommand, token ); }
    };
} // namespace

/**
 * @brief [EditorNetPlayServerArgumentsTest] 명령줄에는 토큰이 없고(다른 사용자가 프로세스 목록으로 읽는다), 표준 입력 줄은 서버 콘솔이 비밀 값 변수에 넣되 기록 · 출력에 남기지 않는다
 */
SW_TEST_CASE( EditorNetPlayServerArgumentsTest, TokenTravelsOnStandardInputOnly )
{
    const vector<string> listArgument = EditorNetPlaySessionSubsystemTestAccess::makeDedicatedServerArguments( 7777, 7778, true, "-gv_firstScene=game/maps/test/a.scene.xml" );
    SW_EXPECT_EQUAL( size_t{ 5 }, listArgument.size() );
    for ( const string& argument : listArgument )
    {
        SW_EXPECT_TRUE( argument.find( "Token" ) == string::npos );
    }

    // 서버 쪽(`ServerDebugControl`)과 같은 이름 · 형식의 변수에 서버 콘솔이 쓴다.
    GlobalVariableManager variables;
    GlobalSecret          token;
    SW_REQUIRE_TRUE( GlobalVariableManagerTestAccess::registerVariable( variables, SW_GLOBAL_VARIABLE_NAME( gv_debugChannelToken ), token, string{}, "test" ) );
    DevConsole console( &variables );
    SW_EXPECT_TRUE( console.submit( EditorNetPlaySessionSubsystemTestAccess::makeDebugChannelTokenCommand( "0123abcd" ).reveal() ) == DevConsoleResult::Ok );
    SW_EXPECT_EQUAL( string_view( "0123abcd" ), token.reveal().view() );
    for ( const string& line : DevConsoleTestAccess::getHistory( console ) )
    {
        SW_EXPECT_TRUE( line.find( "0123abcd" ) == string::npos );
    }
    for ( const DevConsoleLine& line : console.getOutput() )
    {
        SW_EXPECT_TRUE( line._text.find( "0123abcd" ) == string::npos );
    }
}

SW_TEST_FILE_END()
