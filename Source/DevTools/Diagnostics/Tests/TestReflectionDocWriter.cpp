#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "DevTools/Diagnostics/ReflectionDocWriter.h"

#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Reflection/Tests/ReflectionTestSamples.h"
#include "Engine/Reflection/TypeInfo.h"
#include "Engine/Reflection/TypeRegistry.h"

// ReflectionDocWriterTest — 리플렉션 → Markdown API 문서(`App --write-reflection-docs`).

/**
 * @brief [ReflectionDocWriterTest] 등록된 타입으로 모듈별 문서와 목록을 쓴다 — 프로퍼티 · 함수 인자 · 이벤트 · 역할 플래그 · 열거형, 같은 등록이면 같은 바이트
 */
SW_TEST_CASE( ReflectionDocWriterTest, WritesModulePagesAndIndexDeterministically )
{
    const sw::AbsolutePath  firstDir  = sw::test::makeScratchPath( "docs_first" );
    const sw::AbsolutePath  secondDir = sw::test::makeScratchPath( "docs_second" );
    const sw::TypeRegistry& registry  = sw::engine::getSubsystem<sw::TypeRegistry>();
    const uint32            fileCount = sw::ReflectionDocWriter::writeMarkdown( registry, firstDir );
    SW_REQUIRE_TRUE( fileCount >= 2 );
    SW_EXPECT_EQUAL( fileCount, sw::ReflectionDocWriter::writeMarkdown( registry, secondDir ) );

    sw::string index;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( firstDir.join( "index.md" ), index ).has_value() );
    SW_EXPECT_TRUE_MSG( index.find( "[`sw::InvokeDemoSubject`](Engine.md#sw-invokedemosubject)" ) != sw::string::npos, index.c_str() );

    const sw::TypeInfo* pType = sw::InvokeDemoSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const sw::string pageName = sw::ReflectionDocWriter::makeModuleFileName( pType->_moduleName );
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
