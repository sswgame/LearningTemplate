/**
 * @file TestEditorNetPlayServerArguments.cpp
 * @brief 전용 서버의 디버그 채널 토큰이 명령줄이 아니라 표준 입력 줄로 넘어가는지 봅니다(nogpu).
 */
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Dev/Tools/Console/DevConsole.h"

#include "Editor/Common/Workspace/NetPlay/EditorNetPlayParams.h"
#include "Editor/Common/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorNetPlayServerArguments )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [EditorNetPlayServerArgumentsTest] 명령줄에는 토큰이 없고(다른 사용자가 프로세스 목록으로 읽는다), 표준 입력 줄은 서버 콘솔이 비밀 값 변수에 넣되 기록 · 출력에 남기지 않는다
 */
SW_TEST_CASE( EditorNetPlayServerArgumentsTest, TokenTravelsOnStandardInputOnly )
{
    const vector<string> listArgument = EditorNetPlaySessionSubsystem::makeDedicatedServerArguments( 7777, 7778, true, "-gv_firstScene=game/test/maps/a.scene.xml" );
    SW_EXPECT_EQUAL( size_t{ 5 }, listArgument.size() );
    for ( const string& argument : listArgument )
    {
        SW_EXPECT_TRUE( argument.find( "Token" ) == string::npos );
    }

    // 서버 쪽(`ServerDebugControl`)과 같은 이름 · 형식의 변수에 서버 콘솔이 쓴다.
    GlobalVariableManager variables;
    GlobalSecret          token;
    SW_REQUIRE_TRUE( variables.registerVariable( "gv_debugChannelToken", token, string{}, "test" ) );
    DevConsole console( &variables );
    SW_EXPECT_TRUE( console.submit( EditorNetPlaySessionSubsystem::makeDebugChannelTokenCommand( "0123abcd" ).reveal() ) == DevConsoleResult::Ok );
    SW_EXPECT_EQUAL( string_view( "0123abcd" ), token.reveal().view() );
    for ( const string& line : console.getHistory() )
    {
        SW_EXPECT_TRUE( line.find( "0123abcd" ) == string::npos );
    }
    for ( const auto& line : console.getOutput() )
    {
        SW_EXPECT_TRUE( line._text.find( "0123abcd" ) == string::npos );
    }
}

/**
 * @brief [EditorNetPlayServerArgumentsTest] 구성 칸의 PROPERTY 범위(리터럴만 받는다)가 코드 상수 `kMaxPlayerCount` · `kMinWindowSide` 와 같다
 * @details 위젯 · 명령줄 읽기 · 세션 시작 검사는 상수를 보고 프리셋 읽기는 PROPERTY 범위를 본다. 한쪽만 고치면 이 테스트가 진다.
 */
SW_TEST_CASE( EditorNetPlayServerArgumentsTest, PropertyRangesMatchTheConstants )
{
    const TypeInfo* pType = EditorNetPlayParams::StaticType();
    SW_REQUIRE_TRUE( pType != nullptr );
    const utf8* const arrPlayerCountField[] = { "_clientCount", "_windowColumnCount" };
    for ( const utf8* pName : arrPlayerCountField )
    {
        const PropertyInfo* pProperty = pType->findPropertyInHierarchy( hashed_string( pName ) );
        SW_REQUIRE_TRUE( pProperty != nullptr );
        SW_EXPECT_NEAR( static_cast<float32>( EditorNetPlayParams::kMaxPlayerCount ), pProperty->_metadata->_maxRange, 1e-4f );
    }
    const utf8* const arrWindowSideField[] = { "_windowWidth", "_windowHeight" };
    for ( const utf8* pName : arrWindowSideField )
    {
        const PropertyInfo* pProperty = pType->findPropertyInHierarchy( hashed_string( pName ) );
        SW_REQUIRE_TRUE( pProperty != nullptr );
        SW_EXPECT_NEAR( static_cast<float32>( EditorNetPlayParams::kMinWindowSide ), pProperty->_metadata->_minRange, 1e-4f );
    }
}

SW_TEST_FILE_END()
