#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Dev/Tools/Cook/CookCache.h"

#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/CookJob.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Asset/Cook/DerivedDataCacheTestAccess.h"

SW_TEST_FILE_BEGIN( TestCookCache )

// CookCacheTest — 쿠킹 출력 하나를 기록(.cookrec)과 DDC 로 만드는 저장소: 입력이 그대로면 굽지 않고 다시 쓰고, 입력 · 쿠커 버전이 바뀌면 다시 굽고,
// 입력을 기록하지 않은 작업은 실패, 요청에서 빠진 옛 출력만 지운다. 쿠커는 가짜다 — 입력 파일을 디스크 입구(`AssetIO::readBinaryFile`)로 읽어 접두어를 붙여 쓴다(nogpu).

using namespace sw;

namespace
{
    struct CookFixture
    {
        AbsolutePath _root{ test::makeScratchPath( "Cook" ) }; ///< 케이스 폴더
        AbsolutePath _inputPath{ _root.join( "Source/a.txt" ) };
        AbsolutePath _cookedDir{ _root.join( "Cooked" ) };
        CookCache    _cookCache{ makeNextRun() };
        int32        _bakeCount{ 0 };

        /** @brief 같은 기록 · DDC 폴더의 새 저장소입니다(다음 쿠킹 실행). */
        CookCache makeNextRun() const
        {
            return CookCache{
                _root.join( "Record" ), DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{ DerivedDataLayer{ _root.join( "DDC" ), DerivedDataAccess::ReadWrite } }
                    )
            };
        }

        AbsolutePath makeOutputPath( string_view outputID ) const { return _cookedDir.join( outputID ); }

        /** @brief 입력 파일을 읽어 `baked:` 를 붙여 씁니다. */
        CookResult cook( const CookCache& cookCache, const CookJobDesc& desc, string_view outputID )
        {
            const AbsolutePath outputPath = makeOutputPath( outputID );
            return cookCache.cookFile( desc, outputID, outputPath, [&]
            {
                ++_bakeCount;
                vector<uint8> bytes;
                if ( AssetIO::readBinaryFile( _inputPath, bytes ) == false )
                    return CookOutputResult::Failed;
                StringBuilder<constant::buffer::kMax256> text;
                text.appendFormat( "baked:%#", string_view( reinterpret_cast<const char*>( bytes.data() ), bytes.size() ) );
                return FileUtil::writeFile( outputPath, text.view() ).has_value() ? CookOutputResult::Written : CookOutputResult::Failed;
            } );
        }

        string readOutput( string_view outputID ) const
        {
            string text;
            (void)FileUtil::readTextFile( makeOutputPath( outputID ), text ); // 못 읽으면 빈 글이라 부르는 쪽의 비교가 진다
            return text;
        }
    };

    // 코드 지문을 고를 수 있는 공개 길은 셰이더 작업뿐이라 그것으로 가짜 쿠커의 지문(1 → 2)을 바꾼다.
    const CookJobDesc kDesc = CookJobDesc::makeShader( 1, "Test", 0 );
} // namespace

/**
 * @brief [CookCacheTest] 입력이 그대로면 두 번째 쿠킹은 굽지 않고, 지워진 출력은 DDC 에서 같은 바이트로 되살린다
 */
SW_TEST_CASE( CookCacheTest, ReusesWhileInputsAreUnchanged )
{
    CookFixture fixture;
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._inputPath, "one" ).has_value() );

    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cook( fixture._cookCache, kDesc, "x.bin" ) );
    SW_EXPECT_EQUAL( string( "baked:one" ), fixture.readOutput( "x.bin" ) );
    SW_EXPECT_TRUE( FileUtil::exists( fixture._cookCache.makeRecordPath( "x.bin" ) ) );

    const CookCache nextRun = fixture.makeNextRun();
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cook( nextRun, kDesc, "x.bin" ) );
    SW_REQUIRE_TRUE( FileUtil::removeFile( fixture.makeOutputPath( "x.bin" ) ).has_value() );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cook( nextRun, kDesc, "x.bin" ) );
    SW_EXPECT_EQUAL( string( "baked:one" ), fixture.readOutput( "x.bin" ) );
    SW_EXPECT_EQUAL( 1, fixture._bakeCount );
    SW_EXPECT_EQUAL( 2u, nextRun.getStats()._reusedCount );
}

/**
 * @brief [CookCacheTest] 입력 · 설정이 같은 두 출력은 DDC 열쇠가 다르다 — 지워진 출력은 저마다 제 바이트로 되살아난다
 * @details 변이: 작업 키에서 출력 이름을 빼면 두 출력이 한 항목을 번갈아 덮어, 되살리기가 `CookCache.CookDDCEntryDoes` 경고와 함께 다시 굽는다(문화권마다의 번역 표가 그랬다).
 */
SW_TEST_CASE( CookCacheTest, OutputsOfTheSameInputsKeepTheirOwnEntry )
{
    CookFixture fixture;
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._inputPath, "one" ).has_value() );
    int32      bakeCount  = 0;
    const auto cookOutput = [&]( const CookCache& cookCache, string_view outputID )
    {
        const AbsolutePath outputPath = fixture.makeOutputPath( outputID );
        return cookCache.cookFile( kDesc, outputID, outputPath, [&]
        {
            ++bakeCount;
            vector<uint8> bytes;
            if ( AssetIO::readBinaryFile( fixture._inputPath, bytes ) == false )
                return CookOutputResult::Failed;
            return FileUtil::writeFile( outputPath, outputID ).has_value() ? CookOutputResult::Written : CookOutputResult::Failed;
        } );
    };
    for ( const string_view outputID : { string_view( "text.ko.locres" ), string_view( "text.en.locres" ) } )
    {
        SW_EXPECT_EQUAL( CookResult::Cooked, cookOutput( fixture._cookCache, outputID ) );
    }
    const CookCache nextRun = fixture.makeNextRun();
    for ( const string_view outputID : { string_view( "text.ko.locres" ), string_view( "text.en.locres" ) } )
    {
        SW_REQUIRE_TRUE( FileUtil::removeFile( fixture.makeOutputPath( outputID ) ).has_value() );
        SW_EXPECT_EQUAL( CookResult::Reused, cookOutput( nextRun, outputID ) );
        SW_EXPECT_EQUAL( string( outputID ), fixture.readOutput( outputID ) );
    }
    SW_EXPECT_EQUAL( 2, bakeCount );
}

/**
 * @brief [CookCacheTest] 한 바퀴에서 같은 출력을 두 항목이 잡으면 뒤의 것은 굽지 않고 실패로 센다
 * @details 변이: VAT 쿠커는 두 목록이 같은 (메시, 클립)을 고르면 같은 `.vat` 을 두 작업이 구워 기록 · DDC 가 번갈아 덮였다(대소문자만 다른 클립 이름도 같은 출력이다).
 */
SW_TEST_CASE( CookCacheTest, OutputClaimedTwiceFails )
{
    SW_EXPECT_LOG( "CookCache.OutputClaimedTwice" );
    CookPassResult pass;
    SW_EXPECT_TRUE( pass.claimOutput( "game/x/hero.run.vat", "game/x/a.vertexanimation.xml" ) );
    SW_EXPECT_TRUE( pass.claimOutput( "game/x/hero.walk.vat", "game/x/a.vertexanimation.xml" ) );
    SW_EXPECT_FALSE( pass.claimOutput( "game/x/hero.run.vat", "game/x/b.vertexanimation.xml" ) );
    SW_EXPECT_EQUAL( 1u, pass._failedCount );
}

/**
 * @brief [CookCacheTest] 대소문자만 다른 두 출력도 한 출력으로 잡는다
 * @details 변이: 프리팹 쿠커는 같은 판정을 소문자 집합으로 따로 들었다. 대소문자를 가리지 않는 파일 시스템에서 두 출력은 한 파일이다.
 */
SW_TEST_CASE( CookCacheTest, OutputClaimIgnoresCase )
{
    SW_EXPECT_LOG( "CookCache.OutputClaimedTwice" );
    CookPassResult pass;
    SW_EXPECT_TRUE( pass.claimOutput( "game/x/Door.prefab.bin", "game/x/Door.prefab.xml" ) );
    SW_EXPECT_FALSE( pass.claimOutput( "game/x/door.prefab.bin", "game/x/door.prefab.xml" ) );
    SW_EXPECT_EQUAL( 1u, pass._failedCount );
}

/** @brief [CookCacheTest] 바퀴 결과 알림은 실패 수를 더하고, 돌지 못한 바퀴는 오류로 알린다 */
SW_TEST_CASE( CookCacheTest, PassReportAddsFailures )
{
    CookPassResult pass;
    pass._status = CookPassStatus::ListFailed;
    pass.addFailure();
    uint32 failedCount = 2;
    {
        SW_EXPECT_LOG( "CookCache.PassListFailed" );
        SW_EXPECT_EQUAL( 0u, pass.report( "Test cook", AbsolutePath{}, failedCount ) );
    }
    SW_EXPECT_EQUAL( 3u, failedCount );
}

/**
 * @brief [CookCacheTest] 입력 내용이나 쿠커 버전이 바뀌면 다시 굽는다
 */
SW_TEST_CASE( CookCacheTest, CooksAgainWhenInputOrVersionChanges )
{
    CookFixture fixture;
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._inputPath, "one" ).has_value() );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cook( fixture._cookCache, kDesc, "x.bin" ) );

    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._inputPath, "two" ).has_value() );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cook( fixture._cookCache, kDesc, "x.bin" ) );
    SW_EXPECT_EQUAL( string( "baked:two" ), fixture.readOutput( "x.bin" ) );

    const CookJobDesc nextVersion = CookJobDesc::makeShader( 2, kDesc._target, kDesc._settingsHash ); // 쿠커 코드가 바뀌면 지문이 바뀌어 다시 굽는다
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cook( fixture._cookCache, nextVersion, "x.bin" ) );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cook( fixture._cookCache, nextVersion, "x.bin" ) );
    SW_EXPECT_EQUAL( 3, fixture._bakeCount );
}

/**
 * @brief [CookCacheTest] 같은 출력을 다른 설정으로 번갈아 구워도 앞 설정의 기록이 남아 돌아오면 다시 쓰고, 지워진 표지 기록은 재사용이 되살린다
 * @details 결함: 기록이 출력마다 하나(`<기록 루트>/<출력 id>.cookrec`)라 서버 쿠킹(타입 표 · 축 태그가 달라 설정 해시가 다르다)이 클라이언트 쿠킹의 기록을 덮었다.
 *          묶음 검증이 Shipping → Shipping-Server → Pack.CookedContent 차례로 구우면 둘째 · 셋째가 DDC 에 항목이 있는데도 씬 197 개를 모두 다시 구웠다.
 *          변이: 재사용 판정이 표지 기록(`makeRecordPath`)을 읽게 되돌리면 셋째 쿠킹이 Cooked 다.
 */
SW_TEST_CASE( CookCacheTest, AlternatingSettingsKeepTheirOwnRecords )
{
    CookFixture fixture;
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._inputPath, "one" ).has_value() );
    CookJobDesc serverDesc   = kDesc;
    serverDesc._settingsHash = 1;

    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cook( fixture._cookCache, kDesc, "x.bin" ) );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cook( fixture.makeNextRun(), serverDesc, "x.bin" ) );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cook( fixture.makeNextRun(), kDesc, "x.bin" ) );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cook( fixture.makeNextRun(), serverDesc, "x.bin" ) );
    SW_EXPECT_EQUAL( 2, fixture._bakeCount );

    // 기록 루트만 지워져도(판정은 DDC 동작 기록이다) 재사용이 표지를 다시 쓴다 — 표지가 없으면 소스가 사라진 뒤 `removeUnrequestedOutputs` 가 출력을 남긴다.
    SW_REQUIRE_TRUE( FileUtil::removeFile( fixture._cookCache.makeRecordPath( "x.bin" ) ).has_value() );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cook( fixture.makeNextRun(), kDesc, "x.bin" ) );
    SW_EXPECT_TRUE( FileUtil::exists( fixture._cookCache.makeRecordPath( "x.bin" ) ) );
    SW_EXPECT_EQUAL( 2, fixture._bakeCount );
}

/**
 * @brief [CookCacheTest] 입력을 기록하지 않은 작업은 실패이고 기록을 남기지 않는다. 건너뛴 출력도 기록이 없다
 */
SW_TEST_CASE( CookCacheTest, RejectsJobsWithoutInputs )
{
    CookFixture        fixture;
    const AbsolutePath outputPath = fixture.makeOutputPath( "none.bin" );
    SW_EXPECT_LOG( "Cook.NoInputRecorded" );
    const CookResult result = fixture._cookCache.cookFile( kDesc, "none.bin", outputPath, [&]
    { return FileUtil::writeFile( outputPath, "x" ).has_value() ? CookOutputResult::Written : CookOutputResult::Failed; } );
    SW_EXPECT_EQUAL( CookResult::Failed, result );
    SW_EXPECT_FALSE( FileUtil::exists( fixture._cookCache.makeRecordPath( "none.bin" ) ) );

    SW_EXPECT_EQUAL( CookResult::Skipped, fixture._cookCache.cookFile( kDesc, "skip.bin", fixture.makeOutputPath( "skip.bin" ), []
    { return CookOutputResult::Skipped; } ) );
    SW_EXPECT_FALSE( FileUtil::exists( fixture._cookCache.makeRecordPath( "skip.bin" ) ) );
    SW_EXPECT_EQUAL( 1u, fixture._cookCache.getStats()._failedCount );
}

/**
 * @brief [CookCacheTest] 이번 실행이 요청하지 않은 옛 출력만 지운다 — 건너뛴 출력은 요청이 아니고, 기록 없는 파일은 건드리지 않는다
 */
SW_TEST_CASE( CookCacheTest, RemovesOnlyUnrequestedRecordedOutputs )
{
    CookFixture fixture;
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._inputPath, "one" ).has_value() );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cook( fixture._cookCache, kDesc, "keep.bin" ) );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cook( fixture._cookCache, kDesc, "sub/gone.bin" ) );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cook( fixture._cookCache, kDesc, "skipped.bin" ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture.makeOutputPath( "authored.bin" ), "hand" ).has_value() );

    const CookCache nextRun = fixture.makeNextRun();
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cook( nextRun, kDesc, "keep.bin" ) );
    CookJobDesc noLongerCooked   = kDesc; // 설정이 바뀌어 기록이 낡아야 쿠커가 건너뛸 기회를 얻는다 — 입력 · 설정이 그대로면 기록이 이긴다
    noLongerCooked._settingsHash = 1;
    SW_EXPECT_EQUAL( CookResult::Skipped, nextRun.cookFile( noLongerCooked, "skipped.bin", fixture.makeOutputPath( "skipped.bin" ), []
    { return CookOutputResult::Skipped; } ) );

    uint32 failedCount = 0;
    SW_EXPECT_EQUAL( 2u, nextRun.removeUnrequestedOutputs( fixture._cookedDir, failedCount ) );
    SW_EXPECT_EQUAL( 0u, failedCount );
    SW_EXPECT_TRUE( FileUtil::exists( fixture.makeOutputPath( "keep.bin" ) ) );
    SW_EXPECT_FALSE( FileUtil::exists( fixture.makeOutputPath( "sub/gone.bin" ) ) );
    SW_EXPECT_FALSE( FileUtil::exists( fixture.makeOutputPath( "skipped.bin" ) ) );
    SW_EXPECT_TRUE( FileUtil::exists( fixture.makeOutputPath( "authored.bin" ) ) );
    SW_EXPECT_TRUE( FileUtil::exists( nextRun.makeRecordPath( "sub/gone.bin" ) ) ); // 기록은 남는다 — 소스가 돌아오면 DDC 로 다시 쓴다
}

/**
 * @brief [CookRecordTest] 쓴 기록을 읽으면 키 · 출력 해시 · 파일 입력 · 목록 입력이 같고, 머리 줄이 다르거나 줄이 깨진 기록은 거절한다
 */
SW_TEST_CASE( CookRecordTest, RoundTripsAndRejectsBrokenRecords )
{
    const AbsolutePath root = test::makeScratchPath( "Record" );
    CookRecord         record;
    record._key        = 0x0123456789abcdefull;
    record._outputHash = 0xfedcba9876543210ull;
    record._listInput.push_back( CookInput{ ._kind = CookInputKind::Asset, ._source = "game/a b/x.xml", ._extension = {}, ._contentHash = 7 } );
    record._listInput.push_back( CookInput{ ._kind = CookInputKind::Listing, ._source = "game/folder", ._extension = ".material", ._contentHash = 9 } );
    const AbsolutePath path = root.join( "x.cookrec" );
    SW_REQUIRE_TRUE( record.write( path ) );

    CookRecord readBack;
    SW_REQUIRE_TRUE( CookRecord::read( path, readBack ) );
    SW_EXPECT_EQUAL( record._key, readBack._key );
    SW_EXPECT_EQUAL( record._outputHash, readBack._outputHash );
    SW_REQUIRE_EQUAL( size_t( 2 ), readBack._listInput.size() );
    SW_EXPECT_TRUE( record._listInput[0] == readBack._listInput[0] );
    SW_EXPECT_TRUE( record._listInput[1] == readBack._listInput[1] );

    SW_EXPECT_FALSE( CookRecord::read( root.join( "missing.cookrec" ), readBack ) ); // 처음 굽는 작업 — 조용히 false

    SW_EXPECT_LOG( "Cook.RecordInvalid" ); // 같은 판인데 깨진 기록만 경고한다
    const AbsolutePath                       shortHash = root.join( "short.cookrec" );
    StringBuilder<constant::buffer::kMax128> shortHashText;
    shortHashText.appendFormat( "%#\nkey 0123\noutput 0123456789abcdef\n", CookRecord::makeHeader() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( shortHash, shortHashText.view() ).has_value() );
    SW_EXPECT_FALSE( CookRecord::read( shortHash, readBack ) );
    SW_EXPECT_EQUAL( 0ull, readBack._key ); // 거절한 기록은 빈 값으로 돌려준다
}

/**
 * @brief [CookRecordTest] 다른 판(`kCookFormat`)의 기록은 경고 없이 미스다 — 판을 올리면 모든 기록이 한 번 이 길로 온다
 * @details 결함: 판 번호를 올리지 않고 입력 줄 철자를 바꿔 옛 기록마다 `Cook.RecordInvalid` 경고가 났고, 그 경고를 본 시나리오가 UnhandledLog 로 졌다.
 *          이 케이스는 로그를 기대하지 않는다 — 경고가 나면 케이스가 진다.
 */
SW_TEST_CASE( CookRecordTest, OtherFormatVersionIsSilentMiss )
{
    const AbsolutePath root = test::makeScratchPath( "RecordOtherVersion" );
    CookRecord         readBack;
    const AbsolutePath oldFormat = root.join( "old.cookrec" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( oldFormat, "SWCOOKREC 4\nkey 0123456789abcdef\noutput 0123456789abcdef\nresource 0123456789abcdef game/x.xml\n" ).has_value() );
    SW_EXPECT_FALSE( CookRecord::read( oldFormat, readBack ) );
    SW_EXPECT_EQUAL( 0ull, readBack._key );
    SW_EXPECT_TRUE( CookRecord::makeHeader() != "SWCOOKREC 4" ); // 판을 올렸다(입력 줄 머리가 열거자 이름)
}

/** @brief [CookCacheTest] 대상 플랫폼 태그가 다르면 다른 작업이다 — 쿠커가 읽는 글의 조건이 그 값으로 풀리는데 키에 없으면 한 DDC 열쇠에 플랫폼마다 다른 바이트를 번갈아 쓴다 */
SW_TEST_CASE( CookCacheTest, CookAxisTagsAreInTheJobKey )
{
    CookFixture fixture;
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._inputPath, "one" ).has_value() );
    AssetTags&        tags     = engine::getSubsystem<AssetTags>();
    const AssetTagSet previous = tags.exchange( tags.capture() );
    SW_EXPECT_TRUE( tags.setAxisValue( "platform", "windows" ) );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cook( fixture._cookCache, kDesc, "x.bin" ) );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cook( fixture.makeNextRun(), kDesc, "x.bin" ) );
    SW_EXPECT_TRUE( tags.setAxisValue( "quality", "low" ) ); // 읽을 때 정하는 축은 출력을 가르지 않는다
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cook( fixture.makeNextRun(), kDesc, "x.bin" ) );
    SW_EXPECT_TRUE( tags.setAxisValue( "platform", "android" ) );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cook( fixture.makeNextRun(), kDesc, "x.bin" ) );
    (void)tags.exchange( previous );
}

SW_TEST_FILE_END()
