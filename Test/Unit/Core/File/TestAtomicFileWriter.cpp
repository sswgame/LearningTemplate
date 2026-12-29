#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"

#include "Framework/TestCaseRegistration.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestAtomicFileWriter )

// AtomicFileWriter — 조각으로 이어 쓰고 머리를 나중에 덮은 뒤 바꿔 끼우기, commit 없이 끝나면 원본이 그대로이고 임시 파일이 남지 않는다.

namespace
{
    /** @brief @p folder 안의 파일 수입니다(임시 파일이 남았는지 본다). */
    size_t countFiles( const sw::AbsolutePath& folder )
    {
        sw::vector<sw::AbsolutePath> listFile;
        (void)sw::FileUtil::collectFiles( folder, "", listFile, sw::ScanDepth::TopOnly ); // 비었으면 빈 목록
        return listFile.size();
    }
} // namespace

/** @brief [AtomicFileWriterTest] 이어 쓴 조각과 나중에 덮은 머리가 바꿔 끼운 파일에 그대로 있다. */
SW_TEST_CASE( AtomicFileWriterTest, AppendedChunksAndPatchedHeaderLand )
{
    const sw::AbsolutePath path = sw::test::TestRunner::makeScratchPath( "stream.bin" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "old" ).has_value() );
    sw::AtomicFileWriter writer;
    SW_REQUIRE_TRUE( writer.open( path ).has_value() );
    const uint8 arrHeader[4]{ 0, 0, 0, 0 };
    const uint8 arrBody[3]{ 'a', 'b', 'c' };
    SW_REQUIRE_TRUE( writer.append( arrHeader, sizeof( arrHeader ) ).has_value() );
    SW_REQUIRE_TRUE( writer.append( arrBody, sizeof( arrBody ) ).has_value() );
    SW_REQUIRE_TRUE( writer.append( arrBody, sizeof( arrBody ) ).has_value() );
    const uint8 arrPatched[4]{ 'H', 'E', 'A', 'D' };
    SW_REQUIRE_TRUE( writer.writeAt( 0, arrPatched, sizeof( arrPatched ) ).has_value() );
    SW_EXPECT_FALSE( writer.writeAt( 8, arrPatched, sizeof( arrPatched ) ).has_value() ); // 쓴 끝(10)을 넘는다
    SW_EXPECT_EQUAL( writer.getSize(), static_cast<uint64>( 10 ) );
    SW_REQUIRE_TRUE( writer.commit().has_value() );

    sw::string text;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( path, text ).has_value() );
    SW_EXPECT_TRUE( text == "HEADabcabc" );
    SW_EXPECT_EQUAL( countFiles( path.getParent() ), size_t{ 1 } );
}

/** @brief [AtomicFileWriterTest] commit 없이 끝난 쓰기는 원본을 건드리지 않고 임시 파일을 지운다. */
SW_TEST_CASE( AtomicFileWriterTest, AbandonedWriteLeavesTheOriginal )
{
    const sw::AbsolutePath path = sw::test::TestRunner::makeScratchPath( "keep.bin" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "original" ).has_value() );
    {
        sw::AtomicFileWriter writer;
        SW_REQUIRE_TRUE( writer.open( path ).has_value() );
        const uint8 arrBody[3]{ 'x', 'y', 'z' };
        SW_REQUIRE_TRUE( writer.append( arrBody, sizeof( arrBody ) ).has_value() );
    }
    sw::string text;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( path, text ).has_value() );
    SW_EXPECT_TRUE( text == "original" );
    SW_EXPECT_EQUAL( countFiles( path.getParent() ), size_t{ 1 } );
}

/** @brief [AtomicFileWriterTest] int64 파일 오프셋 끝을 넘는 0 구간은 감겨 앞쪽에 쓰지 않고 거절한다. 쓰던 파일은 그대로 이어 쓸 수 있다. */
SW_TEST_CASE( AtomicFileWriterTest, ZeroRunPastTheOffsetLimitIsRejected )
{
    const sw::AbsolutePath path = sw::test::TestRunner::makeScratchPath( "zeros.bin" );
    sw::AtomicFileWriter   writer;
    SW_REQUIRE_TRUE( writer.open( path ).has_value() );
    const uint8 arrBody[3]{ 'a', 'b', 'c' };
    SW_REQUIRE_TRUE( writer.append( arrBody, sizeof( arrBody ) ).has_value() );
    const sw::expected<void> rejected = writer.appendZeros( std::numeric_limits<uint64>::max() );
    SW_REQUIRE_FALSE( rejected.has_value() );
    SW_EXPECT_TRUE( rejected.error().type() == sw::Error::Type::InvalidArgument );
    SW_EXPECT_EQUAL( writer.getSize(), static_cast<uint64>( 3 ) );
    SW_REQUIRE_TRUE( writer.commit().has_value() );
}

SW_TEST_FILE_END()
