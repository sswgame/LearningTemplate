// 비춘 파일(`MappedFile`) — 바이트가 파일과 같고, 소유를 옮겨도 주소가 그대로이며, 없거나 빈 파일은 오류다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/MappedFile.h"
#include "Core/String/StringUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMappedFile )

using namespace sw;

/**
 * @brief [MappedFileTest] 비춘 바이트는 파일과 같고 소유를 옮겨도 주소가 그대로다
 * @details FreeType · HarfBuzz 가 이 주소를 쥔 채 글꼴 항목이 벡터 안에서 옮겨진다. 변이: 옮기기가 다시 비추면 주소 단언이, 옮긴 쪽을 비우지 않으면 소멸이 두 번이라 죽는다.
 */
SW_TEST_CASE( MappedFileTest, BytesMatchAndMoveKeepsTheAddress )
{
    const AbsolutePath path = test::TestRunner::makeScratchPath( "mapped.bin" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "mapped bytes" ).has_value() );
    expected<MappedFile> opened = MappedFile::open( path );
    SW_REQUIRE_TRUE( opened.has_value() );
    const span<const uint8> bytes = opened->getBytes();
    SW_EXPECT_EQUAL( string( "mapped bytes" ), string( StringUtil::viewBytes( bytes ) ) );

    MappedFile moved = std::move( *opened );
    SW_EXPECT_TRUE( moved.getBytes().data() == bytes.data() );
    SW_EXPECT_EQUAL( bytes.size(), moved.getBytes().size() );
    SW_EXPECT_TRUE( opened->getBytes().empty() );
    moved.preload(); // 바이트는 그대로다. 옮겨 간 쪽(빈 값)은 만질 것이 없다
    opened->preload();
    SW_EXPECT_EQUAL( string( "mapped bytes" ), string( StringUtil::viewBytes( moved.getBytes() ) ) );

    moved = MappedFile{}; // 거둔 뒤에는 파일을 지울 수 있다(Windows 는 비춘 파일을 지우지 못한다)
    SW_EXPECT_TRUE( FileUtil::removeFile( path ).has_value() );
}

/** @brief [MappedFileTest] 없는 파일과 빈 파일은 오류다 — 빈 범위를 성공으로 돌려주면 글꼴 엔진이 빈 글꼴을 읽는다 */
SW_TEST_CASE( MappedFileTest, MissingOrEmptyFileIsAnError )
{
    SW_EXPECT_LOG( "MappedFile.CouldNotMap" );
    SW_EXPECT_FALSE( MappedFile::open( test::TestRunner::makeScratchPath( "missing.bin" ) ).has_value() );
    const AbsolutePath emptyPath = test::TestRunner::makeScratchPath( "empty.bin" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( emptyPath, "" ).has_value() );
    SW_EXPECT_FALSE( MappedFile::open( emptyPath ).has_value() );
}

SW_TEST_FILE_END()
