#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/CookJob.h"

#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestCookJob )

using namespace sw;

/**
 * @brief [CookJobTest] 콘텐츠 루트 밖 디스크 파일 · 목록은 절대 경로의 디스크 입력으로 기록되어, 기록 뒤에 다시 풀어도 같은 파일 · 폴더의 해시가 나온다
 * @details 예전에는 입력 한 칸에 에셋 id 와 디스크 경로를 함께 담고 다시 풀 때 모양으로 추측했다 — 종류를 기록에 남긴다(`CookInputType`).
 */
SW_TEST_CASE( CookJobTest, RecordsDiskReadsAsAbsoluteDiskInputs )
{
    const AbsolutePath folder   = test::TestRunner::makeScratchPath( "Source" );
    const AbsolutePath filePath = folder.join( "a.txt" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() && FileUtil::writeFile( filePath, "one" ).has_value() );

    CookJob              job( CookJobDesc::make( CookerID::Scene, 0, "Test" ) );
    vector<uint8>        bytes;
    vector<AbsolutePath> listFile;
    SW_REQUIRE_TRUE( AssetIO::readBinaryFile( filePath, bytes ) );
    SW_REQUIRE_TRUE( CookJob::collectFiles( folder, ".txt", listFile ) );

    SW_REQUIRE_EQUAL( size_t( 2 ), job.getInputs().size() );
    for ( const CookInput& input : job.getInputs() )
    {
        SW_EXPECT_TRUE( PathUtil::isAbsolutePath( input._source ) );
        SW_EXPECT_TRUE( input._type == CookInputType::DiskFile || input._type == CookInputType::Listing ); // 콘텐츠 루트 밖이라 에셋으로 기록되지 않는다
        SW_EXPECT_TRUE( input._contentHash.has_value() );
        SW_EXPECT_TRUE( input._contentHash == input.computeCurrentHash().value() );
    }
}

/**
 * @brief [CookJobTest] 같은 입력인지는 종류 · 출처 · 확장자로만 가린다 — 내용 해시가 달라도 같은 입력이고(`==` 는 다르다) — 동치는 `makeSourceKey` 가 정한다
 */
SW_TEST_CASE( CookJobTest, SameSourceIgnoresTheContentHash )
{
    const CookInput first{ CookInputType::Listing, "a/folder", ".material", 1 };
    CookInput       changed = first;
    changed._contentHash    = 2;
    SW_EXPECT_FALSE( first == changed );
    SW_EXPECT_EQUAL( first.makeSourceKey(), changed.makeSourceKey() );

    CookInput otherType       = first;
    otherType._type           = CookInputType::DiskFile;
    CookInput otherSource     = first;
    otherSource._source       = "b/folder";
    CookInput otherExtension  = first;
    otherExtension._extension = ".mesh";
    for ( const CookInput& other : { otherType, otherSource, otherExtension } )
    {
        SW_EXPECT_TRUE( first.makeSourceKey() != other.makeSourceKey() );
    }
}

/** @brief [CookJobTest] BOM 이 있는 글을 읽은 입력도 지금 파일의 해시와 같다 — BOM 을 뗀 글로 기록하면 바뀌지 않은 에셋을 늘 다시 굽는다 */
SW_TEST_CASE( CookJobTest, TextWithByteOrderMarkStaysFresh )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              diskFile = test::TestRunner::makeScratchPath( "bom.txt" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "bom.xml" ), "\xEF\xBB\xBF<A/>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( diskFile, "\xEF\xBB\xBFone" ).has_value() );

    const CookJob job{ CookJobDesc::make( CookerID::Scene, 0 ) };
    string        text;
    SW_REQUIRE_TRUE( AssetIO::readTextAsset( test::ScopedScratchDomain::makeID( "bom.xml" ), text ) );
    SW_EXPECT_EQUAL( string( "<A/>" ), text );
    SW_REQUIRE_TRUE( AssetIO::readTextFile( diskFile, text ) );
    SW_EXPECT_EQUAL( string( "one" ), text );
    SW_REQUIRE_EQUAL( size_t{ 2 }, job.getInputs().size() );
    for ( const CookInput& input : job.getInputs() )
    {
        SW_EXPECT_TRUE( input._contentHash.has_value() );
        SW_EXPECT_TRUE( input._contentHash == input.computeCurrentHash().value() );
    }
}

/** @brief [CookJobTest] 작업 안에서 "없음" 을 물은 것도 입력(해시 없음)이다 — 있을 때만 읽는 에셋(층 파일)이 나중에 생기면 다시 굽는다. 있는 것은 뒤따르는 읽기가 기록한다 */
SW_TEST_CASE( CookJobTest, ExistenceQueriesRecordTheMissingAsset )
{
    const test::ScopedScratchDomain domain;
    const AssetID                   missingID = test::ScopedScratchDomain::makeID( "layer.xml" );
    const AssetID                   presentID = test::ScopedScratchDomain::makeID( "base.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "base.xml" ), "<A/>" ).has_value() );

    const CookJob job{ CookJobDesc::make( CookerID::Scene, 0 ) };
    SW_EXPECT_FALSE( AssetIO::hasAsset( missingID ) );
    SW_EXPECT_TRUE( AssetIO::hasAsset( presentID ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, job.getInputs().size() );
    const CookInput& input = job.getInputs().front();
    SW_EXPECT_TRUE( input._type == CookInputType::Asset );
    SW_EXPECT_FALSE( input._contentHash.has_value() );
    SW_EXPECT_FALSE( input.computeCurrentHash().value().has_value() ); // 없는 입력은 오류가 아니라 없음이다

    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "layer.xml" ), "<A/>" ).has_value() );
    SW_EXPECT_TRUE( input.computeCurrentHash().value() != input._contentHash ); // 생겼다 — 기록은 낡았다
}

/** @brief [CookJobTest] 없는 폴더의 목록 입력은 해시 없음이고, 빈 폴더는 값이 있다 — 폴더가 생기면 기록과 달라 다시 굽는다 */
SW_TEST_CASE( CookJobTest, MissingFolderListingHasNoHash )
{
    const AbsolutePath folder = test::TestRunner::makeScratchPath( "ListingFolder" );
    const CookInput    listing{ CookInputType::Listing, folder.str(), ".txt", nullopt };
    SW_EXPECT_FALSE( listing.computeCurrentHash().value().has_value() );

    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    SW_EXPECT_TRUE( listing.computeCurrentHash().value().has_value() );
    SW_EXPECT_TRUE( listing.computeCurrentHash().value() != listing._contentHash );
}

SW_TEST_FILE_END()
