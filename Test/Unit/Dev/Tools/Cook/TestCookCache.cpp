#include "pch.h"

#include "Core/Base/ScopedRollback.h"
#include "Core/File/FileUtil.h"

#include "Dev/Tools/Cook/CookCache.h"

#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/CookJob.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Cook/CookCacheTestAccess.h"
#include "Unit/Engine/Data/Asset/Cook/CookRecordTestAccess.h"
#include "Unit/Engine/Data/Asset/Cook/DerivedDataCacheTestAccess.h"
#include "Unit/Engine/Data/Serialization/Compose/AssetTagsTestAccess.h"

SW_TEST_FILE_BEGIN( TestCookCache )

// CookCacheTest — 쿠킹 출력 하나를 기록(.cookrec)과 DDC 로 만드는 저장소: 입력이 그대로면 굽지 않고 다시 쓰고, 입력 · 쿠커 버전이 바뀌면 다시 굽고,
// 입력을 기록하지 않은 작업은 실패, 요청에서 빠진 옛 출력만 지운다. 쿠커는 가짜다 — 입력 파일을 디스크 입구(`AssetIO::readBinaryFile`)로 읽어 접두어를 붙여 쓴다(nogpu).

using namespace sw;

namespace
{
    struct CookFixture
    {
        AbsolutePath _root{ test::TestRunner::makeScratchPath( "Cook" ) }; ///< 케이스 폴더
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
        CookResult cook( const CookCache& cookCache, const CookJobDesc& desc, string_view outputID, CookTagUse tagUse = CookTagUse::Always )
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
            }, tagUse );
        }

        /** @brief 대상 축을 @p pTarget 으로 두고 새 실행으로 굽습니다(그 대상의 쿠킹 실행). */
        CookResult cookForTarget( const utf8* pTarget, const CookJobDesc& desc, string_view outputID, CookTagUse tagUse )
        {
            if ( engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisValue( AssetTags::kTargetAxis, pTarget ) == false )
                return CookResult::Failed;
            return cook( makeNextRun(), desc, outputID, tagUse );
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
    SW_EXPECT_TRUE( FileUtil::exists( CookCacheTestAccess::makeRecordPath( fixture._cookCache, "x.bin" ) ) );

    const CookCache nextRun = fixture.makeNextRun();
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cook( nextRun, kDesc, "x.bin" ) );
    SW_REQUIRE_TRUE( FileUtil::removeFile( fixture.makeOutputPath( "x.bin" ) ).has_value() );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cook( nextRun, kDesc, "x.bin" ) );
    SW_EXPECT_EQUAL( string( "baked:one" ), fixture.readOutput( "x.bin" ) );
    SW_EXPECT_EQUAL( 1, fixture._bakeCount );
    SW_EXPECT_EQUAL( 2u, CookCacheTestAccess::getStats( nextRun )._reusedCount );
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
    CookCache::PassResult pass;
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
    CookCache::PassResult pass;
    SW_EXPECT_TRUE( pass.claimOutput( "game/x/Door.prefab.bin", "game/x/Door.prefab.xml" ) );
    SW_EXPECT_FALSE( pass.claimOutput( "game/x/door.prefab.bin", "game/x/door.prefab.xml" ) );
    SW_EXPECT_EQUAL( 1u, pass._failedCount );
}

/** @brief [CookCacheTest] 바퀴 결과 알림은 실패 수를 더하고, 돌지 못한 바퀴는 오류로 알린다 */
SW_TEST_CASE( CookCacheTest, PassReportAddsFailures )
{
    CookCache::PassResult pass;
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
    SW_REQUIRE_TRUE( FileUtil::removeFile( CookCacheTestAccess::makeRecordPath( fixture._cookCache, "x.bin" ) ).has_value() );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cook( fixture.makeNextRun(), kDesc, "x.bin" ) );
    SW_EXPECT_TRUE( FileUtil::exists( CookCacheTestAccess::makeRecordPath( fixture._cookCache, "x.bin" ) ) );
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
    SW_EXPECT_FALSE( FileUtil::exists( CookCacheTestAccess::makeRecordPath( fixture._cookCache, "none.bin" ) ) );

    SW_EXPECT_EQUAL( CookResult::Skipped, fixture._cookCache.cookFile( kDesc, "skip.bin", fixture.makeOutputPath( "skip.bin" ), []
    { return CookOutputResult::Skipped; } ) );
    SW_EXPECT_FALSE( FileUtil::exists( CookCacheTestAccess::makeRecordPath( fixture._cookCache, "skip.bin" ) ) );
    SW_EXPECT_EQUAL( 1u, CookCacheTestAccess::getStats( fixture._cookCache )._failedCount );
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
    SW_EXPECT_TRUE( FileUtil::exists( CookCacheTestAccess::makeRecordPath( nextRun, "sub/gone.bin" ) ) ); // 기록은 남는다 — 소스가 돌아오면 DDC 로 다시 쓴다
}

/**
 * @brief [CookRecordTest] 쓴 기록을 읽으면 키 · 출력 해시 · 파일 입력 · 목록 입력이 같고, 머리 줄이 다르거나 줄이 깨진 기록은 거절한다
 */
SW_TEST_CASE( CookRecordTest, RoundTripsAndRejectsBrokenRecords )
{
    const AbsolutePath root = test::TestRunner::makeScratchPath( "Record" );
    CookRecord         record;
    record._key        = 0x0123456789abcdefull;
    record._outputHash = 0xfedcba9876543210ull;
    record._listInput.push_back( CookInput{ ._type = CookInputType::Asset, ._source = "game/a b/x.xml", ._extension = {}, ._contentHash = 7 } );
    record._listInput.push_back( CookInput{ ._type = CookInputType::Listing, ._source = "game/folder", ._extension = ".material", ._contentHash = 9 } );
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
    shortHashText.appendFormat( "%#\nkey 0123\noutput 0123456789abcdef\n", CookRecordTestAccess::makeHeader() );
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
    const AbsolutePath root = test::TestRunner::makeScratchPath( "RecordOtherVersion" );
    CookRecord         readBack;
    const AbsolutePath oldFormat = root.join( "old.cookrec" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( oldFormat, "SWCOOKREC 4\nkey 0123456789abcdef\noutput 0123456789abcdef\nresource 0123456789abcdef game/x.xml\n" ).has_value() );
    SW_EXPECT_FALSE( CookRecord::read( oldFormat, readBack ) );
    SW_EXPECT_EQUAL( 0ull, readBack._key );
    SW_EXPECT_TRUE( CookRecordTestAccess::makeHeader() != "SWCOOKREC 4" ); // 판을 올렸다(입력 줄 머리가 열거자 이름)
}

/** @brief [CookCacheTest] 대상 플랫폼 태그가 다르면 다른 작업이다 — 쿠커가 읽는 글의 조건이 그 값으로 풀리는데 키에 없으면 한 DDC 열쇠에 플랫폼마다 다른 바이트를 번갈아 쓴다 */
SW_TEST_CASE( CookCacheTest, CookAxisTagsAreInTheJobKey )
{
    CookFixture fixture;
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._inputPath, "one" ).has_value() );
    AssetTags&        tags     = engine::EngineScopeUtil::getSubsystem<AssetTags>();
    const AssetTagSet previous = AssetTagsTestAccess::exchange( tags, tags.capture() );
    SW_EXPECT_TRUE( tags.setAxisValue( "platform", "windows" ) );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cook( fixture._cookCache, kDesc, "x.bin" ) );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cook( fixture.makeNextRun(), kDesc, "x.bin" ) );
    SW_EXPECT_TRUE( tags.setAxisValue( "quality", "low" ) ); // 읽을 때 정하는 축은 출력을 가르지 않는다
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cook( fixture.makeNextRun(), kDesc, "x.bin" ) );
    SW_EXPECT_TRUE( tags.setAxisValue( "platform", "android" ) );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cook( fixture.makeNextRun(), kDesc, "x.bin" ) );
    (void)AssetTagsTestAccess::exchange( tags, previous );
}

/**
 * @brief [CookCacheTest] 입력이 대상에 기대지 않는 글 쿠커의 출력은 클라이언트 · 서버 쿠킹의 키가 같아 한 번만 굽고, 오브젝트를 짓는 쿠커의 출력은 같은 입력이어도 대상마다 굽는다
 * @details 결함: 쿠킹 축 태그가 모든 작업 키에 들어, 서버 쿠킹이 클라이언트가 이미 구운 번역 표 67 개(바이트가 같다)를 세대마다 다시 구웠다.
 *          변이: `storeCooked` 가 `InputCondition` 출력도 태그를 더한 값으로 기록하면 서버 쿠킹이 Cooked 다. `reuseFreshOutput` 이 `Always` 에서도 태그 없는 키를 보면 씬의 서버 쿠킹이 Reused 다.
 */
SW_TEST_CASE( CookCacheTest, TargetFreeOutputIsCookedOnceForEveryTarget )
{
    CookFixture fixture;
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._inputPath, "<table><entry key=\"a\"/></table>" ).has_value() );
    AssetTags&        tags     = engine::EngineScopeUtil::getSubsystem<AssetTags>();
    const AssetTagSet previous = AssetTagsTestAccess::exchange( tags, tags.capture() );
    const ScopeExit   restoreTags{ [&tags, &previous]()
    { (void)AssetTagsTestAccess::exchange( tags, previous ); } };

    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cookForTarget( AssetTags::kClientTarget, kDesc, "text.locres", CookTagUse::InputCondition ) );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cookForTarget( AssetTags::kServerTarget, kDesc, "text.locres", CookTagUse::InputCondition ) );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cookForTarget( AssetTags::kClientTarget, kDesc, "text.locres", CookTagUse::InputCondition ) );
    SW_EXPECT_EQUAL( 1, fixture._bakeCount );

    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cookForTarget( AssetTags::kClientTarget, kDesc, "x.scene.bin", CookTagUse::Always ) );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cookForTarget( AssetTags::kServerTarget, kDesc, "x.scene.bin", CookTagUse::Always ) );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cookForTarget( AssetTags::kClientTarget, kDesc, "x.scene.bin", CookTagUse::Always ) );
    SW_EXPECT_EQUAL( 3, fixture._bakeCount );
}

/**
 * @brief [CookCacheTest] 입력 글이 조건 원소 · 부모를 쓰거나 입력이 호스트가 읽지 않는 종류면 글 쿠커의 출력도 대상마다 굽고, 조건이 사라지거나 돌아오면 그 내용의 기록을 제 키에서 찾는다
 * @details 변이: `needsCookAxisTags` 가 늘 false 면 조건을 쓴 표 · 텍스처를 읽은 출력의 서버 쿠킹이 클라이언트 바이트를 되쓴다(둘째 쿠킹이 Reused).
 */
SW_TEST_CASE( CookCacheTest, TargetDependentInputsKeepTargetKeys )
{
    constexpr string_view kConditionText = "<table><_when _if=\"target.server\" hidden=\"true\"/></table>";
    CookFixture           fixture;
    AssetTags&            tags     = engine::EngineScopeUtil::getSubsystem<AssetTags>();
    const AssetTagSet     previous = AssetTagsTestAccess::exchange( tags, tags.capture() );
    const ScopeExit       restoreTags{ [&tags, &previous]()
    { (void)AssetTagsTestAccess::exchange( tags, previous ); } };

    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._inputPath, kConditionText ).has_value() );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cookForTarget( AssetTags::kClientTarget, kDesc, "text.locres", CookTagUse::InputCondition ) );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cookForTarget( AssetTags::kServerTarget, kDesc, "text.locres", CookTagUse::InputCondition ) );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cookForTarget( AssetTags::kClientTarget, kDesc, "text.locres", CookTagUse::InputCondition ) );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cookForTarget( AssetTags::kServerTarget, kDesc, "text.locres", CookTagUse::InputCondition ) );
    SW_EXPECT_EQUAL( 2, fixture._bakeCount );

    // 조건이 사라지면 다음 쿠킹이 태그 없는 키에 기록해 다른 대상이 되쓴다. 대상별 옛 기록은 낡은 채 남는다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._inputPath, "<table/>" ).has_value() );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cookForTarget( AssetTags::kServerTarget, kDesc, "text.locres", CookTagUse::InputCondition ) );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cookForTarget( AssetTags::kClientTarget, kDesc, "text.locres", CookTagUse::InputCondition ) );
    SW_EXPECT_EQUAL( 3, fixture._bakeCount );

    // 조건이 돌아오면 태그 없는 기록이 낡고, 대상마다 남아 있던 제 기록의 바이트를 되쓴다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._inputPath, kConditionText ).has_value() );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cookForTarget( AssetTags::kClientTarget, kDesc, "text.locres", CookTagUse::InputCondition ) );
    SW_EXPECT_EQUAL( string( "baked:" ).append( kConditionText ), fixture.readOutput( "text.locres" ) );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cookForTarget( AssetTags::kServerTarget, kDesc, "text.locres", CookTagUse::InputCondition ) );
    SW_EXPECT_EQUAL( 3, fixture._bakeCount );

    // 호스트가 읽지 않는 종류(전용 서버의 텍스처)는 서버에서 없는 입력으로 읽힌다 — 조건 글이 없어도 대상마다 굽는다.
    fixture._inputPath = fixture._root.join( "Source/a.dds" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._inputPath, "pixels" ).has_value() );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cookForTarget( AssetTags::kClientTarget, kDesc, "icon.bin", CookTagUse::InputCondition ) );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cookForTarget( AssetTags::kServerTarget, kDesc, "icon.bin", CookTagUse::InputCondition ) );
    SW_EXPECT_EQUAL( CookResult::Reused, fixture.cookForTarget( AssetTags::kClientTarget, kDesc, "icon.bin", CookTagUse::InputCondition ) );
    SW_EXPECT_EQUAL( 5, fixture._bakeCount );

    // 부모를 얹는 글(`_base`)도 대상마다 굽는다 — 펼치는 규칙 표는 작업 밖에서 읽힌 것일 수 있어 입력에 남지 않는다.
    fixture._inputPath = fixture._root.join( "Source/child.txt" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( fixture._inputPath, "<table _base=\"game/parent.strings.xml\"/>" ).has_value() );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cookForTarget( AssetTags::kClientTarget, kDesc, "child.locres", CookTagUse::InputCondition ) );
    SW_EXPECT_EQUAL( CookResult::Cooked, fixture.cookForTarget( AssetTags::kServerTarget, kDesc, "child.locres", CookTagUse::InputCondition ) );
    SW_EXPECT_EQUAL( 7, fixture._bakeCount );
}

SW_TEST_FILE_END()
