// CookRecordStalenessTest — 쿠킹 기록(층 2)이 입력 종류마다 새것 · 낡음을 맞게 가린다. 기록을 디스크에 썼다 읽어 다음 실행처럼 판정한다.
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/CookJob.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Asset/Cook/CookRecordTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestCookRecordStaleness )

using namespace sw;
using sw::test::ScopedScratchDomain;

namespace
{
    struct CookRecordStalenessTestInternal
    {
        static CookJobDesc makeDesc() { return CookJobDesc::make( CookerID::Scene, 0, "Test" ); }

        /** @brief 끝난 작업 @p job 의 기록을 디스크에 썼다가 다시 읽습니다 — 판정은 쿠킹이 다음 실행에서 하듯 읽은 기록으로 한다. */
        static CookRecord roundTrip( const CookJob& job, const AbsolutePath& recordPath )
        {
            CookRecord record = CookRecord::make( job, uint64( 0x1234 ) );
            CookRecord loaded;
            if ( record.write( recordPath ) == false || CookRecord::read( recordPath, loaded ) == false )
            {
                fixed_string<constant::buffer::kMax512> text;
                formatstring( text, "could not write and read back the cook record %#", recordPath.str() );
                test::TestRunner::reportFailure( text );
            }
            return loaded;
        }

        /** @brief 기록 @p record 가 새것이고 입력이 하나뿐인지 봅니다. */
        static void expectFreshSingleInput( const CookRecord& record, const CookInputType type )
        {
            SW_EXPECT_TRUE( record.isFresh( makeDesc() ) );
            SW_REQUIRE_EQUAL( size_t( 1 ), record._listInput.size() );
            SW_EXPECT_TRUE( record._listInput[0]._type == type );
        }

        /** @brief 원본을 바꾼 뒤 기록 @p record 가 낡았고, 바뀐 입력이 그 종류인지 봅니다. */
        static void expectStale( const CookRecord& record, const CookInputType type )
        {
            SW_EXPECT_FALSE( record.isFresh( makeDesc() ) );
            const CookInput* pChanged = record.findChangedInput();
            SW_REQUIRE_NOT_NULL( pChanged );
            SW_EXPECT_TRUE( pChanged->_type == type );
            // 키는 기록한 입력 해시로 구한다 — 원본이 바뀌어도 키는 그대로이고, 낡음은 바뀐 입력이 말한다(`CookCache` 가 둘을 따로 묻는다).
            SW_EXPECT_TRUE( record.isKeyCurrent( makeDesc() ) );
        }
    };
} // namespace

/**
 * @brief [CookRecordStalenessTest] 입력 종류마다 기록 → 원본 수정 → 낡음 판정이 맞다(에셋 · 디스크 파일 · 목록 · 없던 에셋)
 * @details 기록은 디스크에 썼다가 읽은 것으로 판정한다(다음 쿠킹과 같은 길). 종류 하나라도 다시 풀기가 어긋나면(예전 `findLooseFile` 추측) 낡음을 못 보거나 늘 낡는다.
 */
SW_TEST_CASE( CookRecordStalenessTest, EachInputTypeGoesStaleWhenItsSourceChanges )
{
    using Internal = CookRecordStalenessTestInternal;
    const ScopedScratchDomain domain;
    const AbsolutePath        recordPath = test::TestRunner::makeScratchPath( "staleness.cookrec" );

    // 에셋: 에셋 id 로 읽은 파일의 내용이 바뀌면 낡는다.
    {
        const AbsolutePath diskPath = domain.makeDiskPath( "resource.txt" );
        SW_REQUIRE_TRUE( FileUtil::writeFile( diskPath, "one" ).has_value() );
        CookRecord record;
        {
            CookJob job( Internal::makeDesc() );
            string  text;
            SW_REQUIRE_TRUE( AssetIO::readTextAsset( ScopedScratchDomain::makeID( "resource.txt" ), text ) );
            record = Internal::roundTrip( job, recordPath );
        }
        Internal::expectFreshSingleInput( record, CookInputType::Asset );
        SW_REQUIRE_TRUE( FileUtil::writeFile( diskPath, "two" ).has_value() );
        Internal::expectStale( record, CookInputType::Asset );
    }

    // 디스크 파일: 콘텐츠 루트 밖 파일의 내용이 바뀌면 낡는다.
    {
        const AbsolutePath folder   = test::TestRunner::makeScratchPath( "Disk" );
        const AbsolutePath diskPath = folder.join( "disk.bin" );
        SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() && FileUtil::writeFile( diskPath, "one" ).has_value() );
        CookRecord record;
        {
            CookJob       job( Internal::makeDesc() );
            vector<uint8> bytes;
            SW_REQUIRE_TRUE( AssetIO::readBinaryFile( diskPath, bytes ) );
            record = Internal::roundTrip( job, recordPath );
        }
        Internal::expectFreshSingleInput( record, CookInputType::DiskFile );
        SW_REQUIRE_TRUE( FileUtil::writeFile( diskPath, "two" ).has_value() );
        Internal::expectStale( record, CookInputType::DiskFile );
    }

    // 목록: 읽은 파일은 그대로여도 같은 확장자의 파일이 하나 더 생기면 낡는다(폴더를 훑어 정한 출력).
    {
        const AbsolutePath folder = test::TestRunner::makeScratchPath( "Listing" );
        SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() && FileUtil::writeFile( folder.join( "a.entry" ), "a" ).has_value() );
        CookRecord record;
        {
            CookJob              job( Internal::makeDesc() );
            vector<AbsolutePath> listFile;
            SW_REQUIRE_TRUE( CookJob::collectFiles( folder, ".entry", listFile ) );
            record = Internal::roundTrip( job, recordPath );
        }
        Internal::expectFreshSingleInput( record, CookInputType::Listing );
        SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "other.txt" ), "x" ).has_value() ); // 다른 확장자는 목록이 아니다
        SW_EXPECT_TRUE( record.isFresh( Internal::makeDesc() ) );
        SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "b.entry" ), "b" ).has_value() );
        Internal::expectStale( record, CookInputType::Listing );
    }

    // 없던 에셋: 찾지 못한 것도 해시 없음으로 기록되어, 그 파일이 생기면 낡는다.
    {
        CookRecord record;
        {
            CookJob job( Internal::makeDesc() );
            CookJob::recordMissingRead( ScopedScratchDomain::makeID( "late.txt" ) );
            record = Internal::roundTrip( job, recordPath );
        }
        Internal::expectFreshSingleInput( record, CookInputType::Asset );
        SW_EXPECT_FALSE( record._listInput[0]._contentHash.has_value() );
        SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "late.txt" ), "late" ).has_value() );
        Internal::expectStale( record, CookInputType::Asset );
    }
}

/**
 * @brief [CookRecordStalenessTest] 해시 칸이 0 인 옛 기록은 없는 입력에도 있는 입력에도 새것이 아니다 — 0 을 "없음" 으로 읽으면 없던 입력의 옛 기록이 그대로 새것이 된다
 */
SW_TEST_CASE( CookRecordStalenessTest, ZeroHashRecordIsNeverFresh )
{
    using Internal = CookRecordStalenessTestInternal;
    const ScopedScratchDomain domain;
    const AbsolutePath        recordPath = test::TestRunner::makeScratchPath( "zero.cookrec" );
    const string              inputID{ ScopedScratchDomain::makeID( "zero.txt" ).view() };
    string                    text = CookRecordTestAccess::makeHeader();
    text.append( "\nkey 0000000000000001\noutput 0000000000001234\nAsset 0000000000000000 " ).append( inputID ).append( "\n" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( recordPath, text ).has_value() );

    CookRecord record;
    SW_REQUIRE_TRUE( CookRecord::read( recordPath, record ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), record._listInput.size() );
    SW_EXPECT_TRUE( record._listInput[0]._contentHash == uint64( 0 ) ); // 0 은 값이다
    SW_EXPECT_NOT_NULL( record.findChangedInput() );                    // 파일이 없다 — 지금 해시는 없음이다
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "zero.txt" ), "now" ).has_value() );
    SW_EXPECT_NOT_NULL( record.findChangedInput() );
    SW_EXPECT_FALSE( record.isFresh( Internal::makeDesc() ) );
}

SW_TEST_FILE_END()
