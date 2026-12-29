#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Dev/Tools/Diagnostics/ReflectionDocWriter.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestReflectionDocWriter )
using namespace sw;

namespace
{
    /** @struct ReflectionDocWriterTestAccess @brief `ReflectionDocWriter` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ReflectionDocWriterTestAccess
    {
        static constexpr const utf8* kMakeModuleFileName = "makeModuleFileName";

        static string makeModuleFileName( const hashed_string& moduleName ) { return test::ReflectedMethod<string( const hashed_string& )>::callStatic<ReflectionDocWriter>( kMakeModuleFileName, moduleName ); }
    };
} // namespace

// ReflectionDocWriterTest — 리플렉션 → Markdown API 문서(`App --write-reflection-docs`).

/**
 * @brief [ReflectionDocWriterTest] 등록된 타입으로 모듈별 문서와 목록을 쓴다 — 프로퍼티 · 함수 인자 · 이벤트 · 역할 플래그 · 열거형, 같은 등록이면 같은 바이트
 */
SW_TEST_CASE( ReflectionDocWriterTest, WritesModulePagesAndIndexDeterministically )
{
    const sw::AbsolutePath  firstDir  = sw::test::TestRunner::makeScratchPath( "docs_first" );
    const sw::AbsolutePath  secondDir = sw::test::TestRunner::makeScratchPath( "docs_second" );
    const sw::TypeRegistry& registry  = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const uint32            fileCount = sw::ReflectionDocWriter::writeMarkdown( registry, firstDir );
    SW_REQUIRE_TRUE( fileCount >= 2 );
    SW_EXPECT_EQUAL( fileCount, sw::ReflectionDocWriter::writeMarkdown( registry, secondDir ) );

    sw::string index;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( firstDir.join( "index.md" ), index ).has_value() );
    SW_EXPECT_TRUE_MSG( index.find( "[`sw::InvokeDemoSubject`](Engine.md#sw-invokedemosubject)" ) != sw::string::npos, index.c_str() );

    const sw::TypeInfo* pType = sw::InvokeDemoSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const sw::string pageName = ReflectionDocWriterTestAccess::makeModuleFileName( pType->_moduleName );
    sw::string       page;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( firstDir.join( pageName ), page ).has_value() );
    SW_EXPECT_TRUE( page.find( "## sw::InvokeDemoSubject" ) != sw::string::npos );
    SW_EXPECT_TRUE( page.find( "- `int32 heal(int32 amount, float32 multiplier = 1.5f)`" ) != sw::string::npos );
    SW_EXPECT_TRUE( page.find( "- `_onHpChanged(int32 newHp, string reason)`" ) != sw::string::npos );
    SW_EXPECT_TRUE( page.find( "| `_health` | `int32` |" ) != sw::string::npos );
    SW_EXPECT_TRUE( page.find( "RepNotify=onHealthReplicated" ) != sw::string::npos );
    SW_EXPECT_TRUE( page.find( "## sw::SampleStatus" ) != sw::string::npos );
    SW_EXPECT_TRUE( page.find( "| `Attacking` | 2 |" ) != sw::string::npos );

    sw::string secondPage;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( secondDir.join( pageName ), secondPage ).has_value() );
    SW_EXPECT_TRUE( page == secondPage );
}

/**
 * @brief [ReflectionDocWriterTest] 모듈 문서 한 장을 못 쓰면 실패(0)다 — 목록의 타입 링크가 없는 파일을 가리킨 채 명령이 성공하지 않는다
 */
SW_TEST_CASE( ReflectionDocWriterTest, OneUnwrittenPageFailsTheWrite )
{
    SW_EXPECT_LOG( "File.WriteFailed" );
    SW_EXPECT_LOG( "ReflectionDocWriter.SomeFilesNotWritten" );
    const sw::AbsolutePath  outputDir = sw::test::TestRunner::makeScratchPath( "docs_blocked" );
    const sw::TypeRegistry& registry  = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::TypeInfo*     pType     = sw::InvokeDemoSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    // 모듈 문서 자리에 폴더를 두어 그 한 장만 쓰지 못하게 한다(목록과 다른 모듈 문서는 써진다).
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( outputDir.join( ReflectionDocWriterTestAccess::makeModuleFileName( pType->_moduleName ) ).join( "child" ) ).has_value() );
    SW_EXPECT_EQUAL( uint32( 0 ), sw::ReflectionDocWriter::writeMarkdown( registry, outputDir ) );
}

SW_TEST_FILE_END()
