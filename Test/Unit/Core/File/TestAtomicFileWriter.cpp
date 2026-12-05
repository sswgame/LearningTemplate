#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"

#include "Framework/TestCaseRegistration.h"

// AtomicFileWriter — 조각으로 이어 쓰고 머리를 나중에 덮은 뒤 바꿔 끼우기, commit 없이 끝나면 원본이 그대로이고 임시 파일이 남지 않는다.
// AtomicWriteTemp — 지은 이름만 다시 읽고, 정리는 소유를 밝힌 대상의 버려진 임시만 지운다(이름만 닮은 사용자 파일은 남긴다).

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
    const sw::AbsolutePath path = sw::test::makeScratchPath( "stream.bin" );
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
    const sw::AbsolutePath path = sw::test::makeScratchPath( "keep.bin" );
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

/** @brief [AtomicWriteTempTest] `make` 가 지은 이름은 `tryParse` 가 같은 값으로 읽고, 옛 꼴 · 앞 0 을 붙인 이름은 읽지 않는다. */
SW_TEST_CASE( AtomicWriteTempTest, ParseReadsOnlyMadeNames )
{
    const sw::AbsolutePath                    target = sw::test::makeScratchPath( "parse.bin" );
    const sw::AtomicWriteTemp                 made   = sw::AtomicWriteTemp::make( target );
    const sw::optional<sw::AtomicWriteTemp> parsed = sw::AtomicWriteTemp::tryParse( made.getPath() );
    SW_REQUIRE_TRUE( parsed.has_value() );
    SW_EXPECT_TRUE( parsed->_targetPath == target );
    SW_EXPECT_EQUAL( parsed->_processID, made._processID );
    SW_EXPECT_EQUAL( parsed->_serial, made._serial );
    const sw::AbsolutePath folder = target.getParent();
    SW_EXPECT_FALSE( sw::AtomicWriteTemp::tryParse( folder.join( "x.tmp12_3" ) ).has_value() );
    SW_EXPECT_FALSE( sw::AtomicWriteTemp::tryParse( folder.join( "x.012_3.tmp" ) ).has_value() );
    SW_EXPECT_FALSE( sw::AtomicWriteTemp::tryParse( folder.join( ".12_3.tmp" ) ).has_value() );
}

/** @brief [AtomicWriteTempTest] 정리는 소유를 밝힌 대상의 버려진 임시만 지우고, 쓰는 중인 임시 · 남의 대상 임시 · 사용자 파일 `x.tmp12_3` 은 남긴다. */
SW_TEST_CASE( AtomicWriteTempTest, CleanupRemovesOnlyAbandonedTempsOfOwnedTargets )
{
    constexpr uint64       kDeadProcessID = 2147483644; // 있을 수 없는 pid(죽은 쓰는 쪽)
    const sw::AbsolutePath folder         = sw::test::makeScratchPath( "write_temps" );
    const sw::AbsolutePath owned          = folder.join( "owned.bin" );
    const sw::AbsolutePath abandoned      = sw::AtomicWriteTemp{ owned, kDeadProcessID, 0 }.getPath();
    const sw::AbsolutePath inFlight       = sw::AtomicWriteTemp::make( owned ).getPath();
    const sw::AbsolutePath otherTargetTemp        = sw::AtomicWriteTemp{ folder.join( "other.bin" ), kDeadProcessID, 0 }.getPath();
    const sw::AbsolutePath userFile       = folder.join( "x.tmp12_3" );
    for ( const sw::AbsolutePath& path : { abandoned, inFlight, otherTargetTemp, userFile } )
    {
        SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "x" ).has_value() );
    }

    SW_EXPECT_LOG( "FileUtil.AbandonedWriteTempRemoved" );
    const sw::vector<sw::AbsolutePath> listOwned{ owned };
    sw::FileUtil::removeAbandonedWriteTempFiles( folder, listOwned );
    SW_EXPECT_FALSE( sw::FileUtil::exists( abandoned ) );
    SW_EXPECT_TRUE( sw::FileUtil::exists( inFlight ) );
    SW_EXPECT_TRUE( sw::FileUtil::exists( otherTargetTemp ) );
    SW_EXPECT_TRUE( sw::FileUtil::exists( userFile ) );
}
