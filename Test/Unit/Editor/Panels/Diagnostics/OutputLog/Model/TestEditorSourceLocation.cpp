// EditorSourceLocationTest — 로그 행이 가리킨 경로로 IDE 명령을 짓는다. 경로는 로그 본문에서 온 바깥 글이다.
#include "pch.h"

#include "Core/Process/Process.h"

#include "Editor/Panels/Diagnostics/OutputLog/Model/EditorSourceLocation.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorSourceLocation )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorSourceLocationTestAccess @brief `EditorSourceLocation` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorSourceLocationTestAccess
    {
        static constexpr const utf8* kMakeOpenCommand = "makeOpenCommand";

        static expected<Process::Command> makeOpenCommand( string_view commandTemplate, const EditorSourceLocation& location ) { return test::ReflectedMethod<expected<Process::Command>( string_view, const EditorSourceLocation& )>::callStatic<EditorSourceLocation>( kMakeOpenCommand, commandTemplate, location ); }
    };
} // namespace

/**
 * @brief [EditorSourceLocationTest] 경로에 `%` 가 있으면 명령을 짓지 않는다. 기본 템플릿이 `cmd /c` 라 따옴표 안의 `%이름%` 도 펼쳐져 로그 본문이 명령 줄을 바꿨다
 */
SW_TEST_CASE( EditorSourceLocationTest, PercentInThePathIsRejected )
{
    constexpr string_view          kTemplate = "cmd /c code -g \"{file}:{line}\"";
    const expected<Process::Command> plain     = EditorSourceLocationTestAccess::makeOpenCommand( kTemplate, EditorSourceLocation{ "Source/a b.cpp", 7 } );
    SW_REQUIRE_TRUE( plain.has_value() );
    SW_EXPECT_TRUE( plain->_listArgument.back() == "Source/a b.cpp:7" );

    const expected<Process::Command> expanded = EditorSourceLocationTestAccess::makeOpenCommand( kTemplate, EditorSourceLocation{ "x%COMSPEC%.cpp", 1 } );
    SW_REQUIRE_FALSE( expanded.has_value() );
    SW_EXPECT_TRUE( expanded.error().type() == Error::Type::InvalidArgument );

    SW_EXPECT_FALSE( EditorSourceLocationTestAccess::makeOpenCommand( "", EditorSourceLocation{ "a.cpp", 1 } ).has_value() );
    SW_EXPECT_FALSE( EditorSourceLocationTestAccess::makeOpenCommand( kTemplate, EditorSourceLocation{} ).has_value() );
}

SW_TEST_FILE_END()
